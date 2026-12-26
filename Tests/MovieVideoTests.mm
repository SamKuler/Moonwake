#include <juce_core/juce_core.h>

#if JUCE_MAC && MOONWAKE_OBJECT_AUDIO
#import <AVFoundation/AVFoundation.h>
#include "app/MoviePresentation.h"
#include "app/MovieVideo.h"
#include "library/TrackMetadataReader.h"

namespace
{
class MovieVideoTests final : public juce::UnitTest
{
public:
    MovieVideoTests() : UnitTest ("Movie video timing", "app") {}

    void runTest() override
    {
        const auto root = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/ContainerTiming");
        beginTest ("Movie edits remove B-frame composition delay at the start and after seeks");
        MovieVideo reordered (root.getChildFile ("reordered.mp4").getFullPathName().toStdString());
        expect (reordered.hasVideo());
        expectWithinAbsoluteError (reordered.videoStart(), 0.0, 1.0e-6);
        for (int frame : { 0, 3, 4, 33, 47, 14, 1, 0 })
        {
            expect (reordered.frameAt ((frame + 0.1) / 24.0) != nullptr);
            expectWithinAbsoluteError (reordered.framePTS(), frame / 24.0, 1.0e-6);
        }

        beginTest ("Audio-only Matroska has no picture");
        const auto audioFile = root.getChildFile ("fixed-10000000.mka");
        const MovieVideo audio (audioFile.getFullPathName().toStdString());
        expect (! audio.hasVideo());
        TrackMetadataReader metadata;
        const auto audioTrack = metadata.read (audioFile, false);
        expect (audioTrack.ok && ! audioTrack.track.hasVideo, audioTrack.error);

        beginTest ("TrueHD time zero uses the first audio packet after the video lead-in");
        MovieVideo lossless (root.getChildFile ("truehd.mkv").getFullPathName().toStdString());
        expectWithinAbsoluteError (lossless.audioStart(), 0.375, 1.0e-6);
        checkFrame (lossless, lossless.audioStart(), 9);

        beginTest ("The default and explicitly selected soundtracks align to their own first audio packets");
        const auto multi = root.getChildFile ("multitrack.mkv").getFullPathName().toStdString();
        const auto checkOrigin = [this, &multi] (int stream, double start, int frame)
        {
            MovieVideo selected (multi, stream);
            expectWithinAbsoluteError (selected.audioStart(), start, 1.0e-6);
            checkFrame (selected, selected.audioStart(), frame);
        };
        checkOrigin (-1, 0.25, 6);
        checkOrigin (1, 0.5, 12);

        beginTest ("The picture at the first audio block accounts for the track offset");
        const auto file = root.getChildFile ("movie.mkv");
        const auto track = metadata.read (file, false);
        expect (track.ok && track.track.hasVideo && track.track.formatName == "E-AC-3 JOC", track.error);
        MovieVideo movie (file.getFullPathName().toStdString());
        expect (movie.hasVideo());
        if (! movie.hasVideo()) return;
        expectWithinAbsoluteError (movie.audioStart(), 0.25, 1.0e-6);
        expectWithinAbsoluteError (movie.videoStart(), 0.0, 1.0e-6);
        expectWithinAbsoluteError (movie.frameDuration(), 1.0 / 24, 1.0e-6);
        checkFrame (movie, movie.audioStart(), 6);

        beginTest ("B-frames are presented in timestamp order across open GOPs");
        for (int frame = 0; frame < 120; ++frame)
            checkFrame (movie, frame == 0 ? 0.0 : movie.nextFramePTS(), frame);

        beginTest ("Seeking returns the picture at the playhead, including the last frame and rewind");
        checkFrame (movie, 1.77, 42);
        checkFrame (movie, 3.99, 95);
        checkFrame (movie, 2.042, 49);
        checkFrame (movie, 8.0, 119);
        checkFrame (movie, 0.0, 0);

        if (@available (macOS 14.4, *))
        {
            beginTest ("The display follows the last seek, holds the paused picture and resumes at the audio rate");
            MoviePresentation picture (multi, 1);
            const auto layer = picture.layer();
            layer.frame = CGRectMake (0, 0, 160, 96);
            expect (picture.update (0, 1).empty());
            expect (picture.update (3.7, 1).empty());
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000;
            do
            {
                const auto error = picture.update (1.25, 0);
                if (! error.empty()) { expect (false, juce::String (error)); return; }
                CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.005, false);
            }
            while (! layer.readyForDisplay && juce::Time::getMillisecondCounterHiRes() < deadline);
            expect (layer.readyForDisplay);
            CMTimebaseRef clock = layer.controlTimebase;
            if (clock == nullptr) { expect (false, "Missing audio-driven video clock"); return; }
            expectWithinAbsoluteError (CMTimeGetSeconds (CMTimebaseGetTime (clock)), 1.25, 1.0e-6);
            expectWithinAbsoluteError (CMTimebaseGetRate (clock), 0.0, 1.0e-6);
            expect (picture.update (1.25, 1.25).empty());
            expectWithinAbsoluteError (CMTimebaseGetRate (clock), 1.25, 1.0e-6);
        }
    }

private:
    void checkFrame (MovieVideo& movie, double time, int frame)
    {
        auto* pixels = movie.frameAt (time);
        const auto pts = [] (int n) { return std::round (1000.0 * n / 24) / 1000; };
        expectWithinAbsoluteError (movie.framePTS(), pts (frame), 1.0e-6);
        if (frame < 119) expectWithinAbsoluteError (movie.nextFramePTS(), pts (frame + 1), 1.0e-6);
        else expect (std::isinf (movie.nextFramePTS()));

        // Each authored picture has a distinct luma, including the reordered B-frames.
        expect (CVPixelBufferGetWidth (pixels) == 160 && CVPixelBufferGetHeight (pixels) == 96);
        const auto lock = CVPixelBufferLockBaseAddress (pixels, kCVPixelBufferLock_ReadOnly);
        expect (lock == kCVReturnSuccess);
        if (lock != kCVReturnSuccess) return;
        const auto* luma = static_cast<const uint8_t*> (CVPixelBufferGetBaseAddressOfPlane (pixels, 0));
        expect (luma != nullptr);
        if (luma) expectWithinAbsoluteError (static_cast<int> (*luma), 24 + frame * 7 % 201, 1);
        CVPixelBufferUnlockBaseAddress (pixels, kCVPixelBufferLock_ReadOnly);
    }
};
static MovieVideoTests movieVideoTests;
}
#endif
