#include "MovieVideo.h"
#include "audio/ObjectAudioInput.h"

#import <AVFoundation/AVFoundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <mkvparser/mkvreader.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

namespace
{
void checkVideo (OSStatus result, const char* operation)
{
    if (result != noErr)
        throw std::runtime_error (std::string (operation) + " (" + std::to_string (result) + ")");
}

using VideoPicture = std::unique_ptr<std::remove_pointer_t<CVPixelBufferRef>, decltype (&CVPixelBufferRelease)>;
constexpr int64_t unknown = INT64_MIN;
constexpr int32_t timeScale = 1000000000;
constexpr double tick = 1.0 / timeScale;
constexpr size_t window = 17; // H.264 and HEVC allow 16 reordered pictures.

struct Packet
{
    int64_t offset, size, pts;
};
}

struct MovieVideo::Impl
{
    mkvparser::MkvReader file;
    std::vector<Packet> packets;
    std::map<int64_t, size_t> keyframes;
    std::map<int64_t, VideoPicture> pictures;
    std::vector<uint8_t> bytes;
    size_t cursor = 0;
    CMVideoFormatDescriptionRef description = nullptr;
    VTDecompressionSessionRef session = nullptr;
    double audioOrigin = 0, duration = 1.0 / 30;
    int64_t first = unknown, current = unknown, anchor = unknown;

    ~Impl()
    {
        if (session) { VTDecompressionSessionInvalidate (session); CFRelease (session); }
        if (description) CFRelease (description);
    }

    void addPacket (Packet packet, bool key)
    {
        if (packet.offset < 0 || packet.size <= 0 || packet.size > 64 * 1024 * 1024 || packet.pts == unknown)
            throw std::runtime_error ("Invalid movie video sample.");
        if (key) keyframes.emplace (packet.pts, packets.size());
        packets.push_back (packet);
    }

    void openMatroska (uint64_t videoId)
    {
        mkvparser::EBMLHeader header;
        long long pos = 0;
        if (header.Parse (&file, pos) != 0) throw std::runtime_error ("Invalid Matroska header.");
        mkvparser::Segment* raw = nullptr;
        const auto result = mkvparser::Segment::CreateInstance (&file, pos, raw);
        std::unique_ptr<mkvparser::Segment> segment (raw);
        if (result != 0 || ! segment || segment->Load() != 0 || ! segment->GetTracks())
            throw std::runtime_error ("Cannot read Matroska segment.");
        const auto* track = segment->GetTracks()->GetTrackByNumber (static_cast<long> (videoId));
        if (! track || track->GetType() != mkvparser::Track::kVideo || ! track->GetCodecId())
            throw std::runtime_error ("Missing movie video track.");
        const auto* video = static_cast<const mkvparser::VideoTrack*> (track);
        const std::string_view codec (track->GetCodecId());
        const bool hevc = codec == "V_MPEGH/ISO/HEVC";
        if (! hevc && codec != "V_MPEG4/ISO/AVC")
            throw std::runtime_error ("Movie playback requires H.264 or HEVC video.");
        size_t length = 0;
        const auto* configBytes = track->GetCodecPrivate (length);
        if (! configBytes || ! length) throw std::runtime_error ("Missing video configuration.");
        if (track->GetDefaultDuration()) duration = static_cast<double> (track->GetDefaultDuration()) * tick;
        @autoreleasepool
        {
            NSData* config = [NSData dataWithBytes:configBytes length:length];
            NSDictionary* extensions = @{ (__bridge NSString*) kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms:
                                           @{ (hevc ? @"hvcC" : @"avcC"): config } };
            checkVideo (CMVideoFormatDescriptionCreate (nullptr, hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264,
                                                        static_cast<int32_t> (video->GetWidth()), static_cast<int32_t> (video->GetHeight()),
                                                        (__bridge CFDictionaryRef) extensions, &description), "Read video configuration");
        }
        for (const auto* cluster = segment->GetFirst(); cluster && ! cluster->EOS(); cluster = segment->GetNext (cluster))
        {
            const mkvparser::BlockEntry* entry = nullptr;
            auto status = cluster->GetFirst (entry);
            while (status == 0 && entry && ! entry->EOS())
            {
                const auto* block = entry->GetBlock();
                if (block->GetTrackNumber() == track->GetNumber())
                {
                    if (block->GetFrameCount() != 1) throw std::runtime_error ("Unsupported laced video block.");
                    const auto& frame = block->GetFrame (0);
                    addPacket ({ frame.pos, frame.len, block->GetTime (cluster) }, block->IsKey());
                }
                status = cluster->GetNext (entry, entry);
            }
            if (status < 0) throw std::runtime_error ("Cannot read movie video blocks.");
        }
    }

    void openMovie (const std::string& path, uint64_t videoId)
    {
        @autoreleasepool
        {
            NSString* filename = [NSString stringWithUTF8String:path.c_str()];
            if (! filename) throw std::runtime_error ("Invalid movie path.");
            NSURL* url = [NSURL fileURLWithPath:filename];
            AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:@{
                AVURLAssetReferenceRestrictionsKey: @(AVAssetReferenceRestrictionForbidAll) }];
            AVAssetTrack* track = [asset trackWithTrackID:static_cast<CMPersistentTrackID> (videoId)];
            AVSampleCursor* sample = [track makeSampleCursorAtFirstSampleInDecodeOrder];
            if (! sample) throw std::runtime_error ("Missing movie video samples.");
            description = [sample copyCurrentSampleFormatDescription];
            if (! description) throw std::runtime_error ("Missing video configuration.");
            const auto format = CMFormatDescriptionGetMediaSubType (description);
            if (format != kCMVideoCodecType_H264 && format != kCMVideoCodecType_HEVC)
                throw std::runtime_error ("Movie playback requires H.264 or HEVC video.");
            if (track.nominalFrameRate > 0) duration = 1.0 / track.nominalFrameRate;
            // The sample cursor reports media time. An edit can remove the initial
            // composition delay of reordered pictures, or add a lead-in.
            std::vector<CMTimeMapping> edits;
            for (AVAssetTrackSegment* segment in track.segments)
                if (! segment.empty) edits.push_back (segment.timeMapping);
            do
            {
                const auto range = sample.currentSampleStorageRange;
                auto time = sample.presentationTimeStamp;
                if (! edits.empty())
                {
                    const auto edit = std::find_if (edits.begin(), edits.end(), [time] (const auto& e)
                    { return CMTimeCompare (time, CMTimeRangeGetEnd (e.source)) < 0; });
                    const auto& mapping = edit != edits.end() ? *edit : edits.back();
                    time = CMTimeMapTimeFromRangeToRange (time, mapping.source, mapping.target);
                }
                const auto pts = CMTimeConvertScale (time, timeScale, kCMTimeRoundingMethod_Default);
                if (! CMTIME_IS_NUMERIC (pts)) throw std::runtime_error ("Missing movie sample timestamp.");
                addPacket ({ range.offset, range.length, pts.value }, sample.currentSampleSyncInfo.sampleIsFullSync);
            } while ([sample stepInDecodeOrderByCount:1] == 1);
        }
    }

    void open (const std::string& path, int audioStream)
    {
        const juce::File source (juce::String::fromUTF8 (path.c_str()));
        juce::FileInputStream input (source);
        if (! input.openedOk()) throw std::runtime_error ("Could not open movie file.");
        ObjectAudio::Input directory (input, {}, &source, audioStream);
        if (! directory.hasVideo()) return;
        audioOrigin = directory.audioStart();
        if (file.Open (path.c_str()) != 0) throw std::runtime_error ("Could not read movie samples.");
        if (directory.mov()) openMovie (path, directory.videoTrackId());
        else openMatroska (directory.videoTrackId());
        if (keyframes.empty()) throw std::runtime_error ("Missing video keyframe.");
        first = keyframes.begin()->first;
    }

    void resetDecoder()
    {
        // An open GOP can begin with a non-IDR keyframe. Its reference list must not inherit
        // pictures decoded at the old playhead.
        if (session)
        {
            VTDecompressionSessionInvalidate (session);
            CFRelease (session);
            session = nullptr;
        }
        @autoreleasepool
        {
            NSDictionary* output = @{ (__bridge NSString*) kCVPixelBufferIOSurfacePropertiesKey: @{} };
            checkVideo (VTDecompressionSessionCreate (nullptr, description, nullptr, (__bridge CFDictionaryRef) output,
                                                       nullptr, &session), "Open video decoder");
        }
    }

    void decode (const Packet& packet, bool display, int64_t target)
    {
        // VideoToolbox completes synchronously. Only the current compressed frame needs storage.
        const auto length = static_cast<size_t> (packet.size);
        bytes.resize (length);
        if (file.Read (packet.offset, static_cast<long> (length), bytes.data()) != 0)
            throw std::runtime_error ("Cannot read movie video sample.");
        CMBlockBufferRef block = nullptr;
        checkVideo (CMBlockBufferCreateWithMemoryBlock (nullptr, bytes.data(), length, kCFAllocatorNull, nullptr,
                                                        0, length, 0, &block), "Prepare video block");
        const auto pts = CMTimeMake (packet.pts, timeScale);
        const CMSampleTimingInfo timing { kCMTimeInvalid, pts, kCMTimeInvalid };
        CMSampleBufferRef sample = nullptr;
        const auto status = CMSampleBufferCreateReady (nullptr, block, description, 1, 1, &timing, 1, &length, &sample);
        CFRelease (block);
        checkVideo (status, "Prepare video sample");

        __block CVPixelBufferRef image = nullptr;
        __block OSStatus error = noErr;
        const auto result = VTDecompressionSessionDecodeFrameWithOutputHandler (
            session, sample, display ? 0 : kVTDecodeFrame_DoNotOutputFrame, nullptr,
            ^(OSStatus code, VTDecodeInfoFlags, CVImageBufferRef buffer, CMTime, CMTime)
            {
                error = code;
                if (display && buffer) image = CVPixelBufferRetain (buffer);
            });
        CFRelease (sample);
        VideoPicture picture (image, CVPixelBufferRelease);
        checkVideo (result, "Submit video sample");
        checkVideo (error, "Decode video frame");
        if (! display) return;
        if (! picture) throw std::runtime_error ("The decoder did not return a video frame.");
        pictures.insert_or_assign (packet.pts, std::move (picture));
        // Keep only the most recent eligible picture and references still ahead of the playhead.
        auto future = pictures.upper_bound (target);
        if (future != pictures.begin()) pictures.erase (pictures.begin(), std::prev (future));
        if (pictures.size() > window) throw std::runtime_error ("Invalid video presentation order.");
    }

    CVPixelBufferRef frameAt (double seconds)
    {
        const auto target = std::max (first, static_cast<int64_t> (std::llround (seconds * timeScale)));
        if (current == unknown || target < current || (target - current > timeScale && cursor < packets.size()))
        {
            const auto key = std::prev (keyframes.upper_bound (target));
            cursor = key->second;
            anchor = key->first;
            pictures.clear();
            resetDecoder();
        }
        while (cursor < packets.size())
        {
            auto best = unknown;
            for (auto i = cursor; i < std::min (cursor + window, packets.size()); ++i)
                if (packets[i].pts >= anchor && packets[i].pts <= target)
                    best = std::max (best, packets[i].pts);
            if (best == unknown) break;
            const auto& front = packets[cursor++];
            // Open GOPs can contain leading pictures that need an earlier keyframe.
            if (front.pts >= anchor) decode (front, front.pts >= best, target);
        }
        auto chosen = pictures.upper_bound (target);
        if (chosen == pictures.begin()) throw std::runtime_error ("No video frame at the requested position.");
        --chosen;
        current = chosen->first;
        pictures.erase (pictures.begin(), chosen);
        return chosen->second.get();
    }

    double nextFramePTS() const
    {
        auto nextTime = std::numeric_limits<double>::infinity();
        if (auto frame = pictures.upper_bound (current); frame != pictures.end())
            nextTime = static_cast<double> (frame->first) * tick;
        for (auto i = cursor; i < std::min (cursor + window, packets.size()); ++i)
            if (packets[i].pts > current)
                nextTime = std::min (nextTime, static_cast<double> (packets[i].pts) * tick);
        return nextTime;
    }
};

MovieVideo::MovieVideo (const std::string& path, int audioStream) : impl (std::make_unique<Impl>())
{
    impl->open (path, audioStream);
}
MovieVideo::~MovieVideo() = default;
bool MovieVideo::hasVideo() const { return impl->description != nullptr; }
double MovieVideo::audioStart() const { return impl->audioOrigin; }
double MovieVideo::videoStart() const { return static_cast<double> (impl->first) * tick; }
double MovieVideo::frameDuration() const { return impl->duration; }
CVPixelBufferRef MovieVideo::frameAt (double seconds) { return impl->frameAt (seconds); }
double MovieVideo::framePTS() const { return static_cast<double> (impl->current) * tick; }
double MovieVideo::nextFramePTS() const { return impl->nextFramePTS(); }
