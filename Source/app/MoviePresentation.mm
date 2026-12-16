#include "MoviePresentation.h"
#include "MovieVideo.h"

#import <AVFoundation/AVFoundation.h>

#include <atomic>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace
{
CMTime mediaTime (double seconds) { return CMTimeMakeWithSeconds (seconds, 1000000); }

void enqueue (id<AVQueuedSampleBufferRendering> renderer, CVPixelBufferRef image, double pts)
{
    CMVideoFormatDescriptionRef format = nullptr;
    if (CMVideoFormatDescriptionCreateForImageBuffer (nullptr, image, &format) != noErr)
        throw std::runtime_error ("Could not describe the video frame.");
    const CMSampleTimingInfo timing { kCMTimeInvalid, mediaTime (pts), kCMTimeInvalid };
    CMSampleBufferRef sample = nullptr;
    const auto status = CMSampleBufferCreateReadyWithImageBuffer (nullptr, image, format, &timing, &sample);
    CFRelease (format);
    if (status != noErr) throw std::runtime_error ("Could not prepare the video frame.");
    [renderer enqueueSampleBuffer:sample];
    CFRelease (sample);
}
}

struct MoviePresentation::State
{
    State (std::string file, int stream) : path (std::move (file)), audioStream (stream)
    {
        display.videoGravity = AVLayerVideoGravityResizeAspect;
        if (CMTimebaseCreateWithSourceClock (nullptr, CMClockGetHostTimeClock(), &clock) != noErr)
            throw std::runtime_error ("Could not initialise the video clock.");
        display.controlTimebase = clock;
        if (@available (macOS 14.0, *))
            renderer = display.sampleBufferRenderer;
        else
            renderer = display;
    }
    ~State() { CFRelease (clock); }

    void fill (uint64_t request)
    {
        if (! movie)
        {
            movie = std::make_unique<MovieVideo> (path, audioStream);
            if (! movie->hasVideo()) throw std::runtime_error ("No video track in movie.");
        }
        if (queuedRequest != request)
        {
            [renderer flush];
            queuedRequest = request;
            next = -std::numeric_limits<double>::infinity();
        }
        const auto rate = CMTimebaseGetRate (clock);
        const auto now = CMTimeGetSeconds (CMTimebaseGetTime (clock)) + movie->audioStart();
        // Schedule by actual PTS. Keep a small lead across message-thread refreshes.
        const auto through = now + rate * 0.12;
        while (next <= through && generation.load() == request && renderer.readyForMoreMediaData)
        {
            auto* picture = movie->frameAt (std::max (now, next));
            if (generation.load() != request) return;
            enqueue (renderer, picture, movie->framePTS() - movie->audioStart());
            next = movie->nextFramePTS();
        }
        AVQueuedSampleBufferRenderingStatus status;
        if (@available (macOS 14.0, *)) status = display.sampleBufferRenderer.status;
        else status = display.status;
        if (status == AVQueuedSampleBufferRenderingStatusFailed)
            throw std::runtime_error ("The video display could not present the decoded frames.");
    }

    std::string path, error;
    const int audioStream;
    AVSampleBufferDisplayLayer* display = [AVSampleBufferDisplayLayer layer];
    id<AVQueuedSampleBufferRendering> renderer = nil;
    CMTimebaseRef clock = nullptr;
    dispatch_queue_t queue = dispatch_queue_create ("com.samkuler.moonwake.video", DISPATCH_QUEUE_SERIAL);
    std::atomic<uint64_t> generation { 1 };
    std::atomic_bool busy { false };
    std::unique_ptr<MovieVideo> movie;
    uint64_t queuedRequest = 0;
    double next = 0;
};

MoviePresentation::MoviePresentation (std::string path, int audioStream)
    : state (std::make_shared<State> (std::move (path), audioStream)) {}

MoviePresentation::~MoviePresentation()
{
    ++state->generation;
    auto active = state;
    dispatch_async (active->queue, ^{ active->movie.reset(); });
}

AVSampleBufferDisplayLayer* MoviePresentation::layer() const { return state->display; }

std::string MoviePresentation::update (double audioSeconds, double rate)
{
    auto active = state;
    const auto drift = std::abs (CMTimeGetSeconds (CMTimebaseGetTime (active->clock)) - audioSeconds);
    const auto changedRate = std::abs (rate - CMTimebaseGetRate (active->clock)) > 1e-6;
    if (drift > 0.08 || (rate <= 0 && drift > 0.000001)) ++active->generation;
    if (changedRate || drift > (rate <= 0 ? 0.000001 : 0.015))
        CMTimebaseSetRateAndAnchorTime (active->clock, rate, mediaTime (audioSeconds),
                                        CMClockGetTime (CMClockGetHostTimeClock()));

    if (active->busy.load()) return {};
    if (! active->error.empty()) return active->error;
    if (active->queuedRequest == active->generation.load() && rate <= 0 && active->next > audioSeconds + active->movie->audioStart()) return {};
    active->busy.store (true);
    const auto request = active->generation.load();
    dispatch_async (active->queue, ^{
        @autoreleasepool
        {
            try { active->fill (request); }
            catch (const std::exception& e) { active->error = e.what(); }
            active->busy.store (false);
        }
    });
    return {};
}
