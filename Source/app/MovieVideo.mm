#include "MovieVideo.h"
#include "audio/ObjectAudioInput.h"

#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>

extern "C" {
#include <libavformat/avformat.h>
}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <map>
#include <stdexcept>
#include <sys/stat.h>
#include <type_traits>

namespace
{
void checkAv (int result, const char* operation)
{
    if (result >= 0) return;
    char message[AV_ERROR_MAX_STRING_SIZE] {};
    av_strerror (result, message, sizeof (message));
    throw std::runtime_error (std::string (operation) + ": " + message);
}

void checkVideo (OSStatus result, const char* operation)
{
    if (result != noErr)
        throw std::runtime_error (std::string (operation) + " (" + std::to_string (result) + ")");
}

struct PacketDeleter
{
    void operator() (AVPacket* packet) const { av_packet_free (&packet); }
};
using Packet = std::unique_ptr<AVPacket, PacketDeleter>;
using VideoPicture = std::unique_ptr<std::remove_pointer_t<CVPixelBufferRef>, decltype (&CVPixelBufferRelease)>;
}

struct MovieVideo::Impl
{
    // H.264 and HEVC allow up to 16 reordered pictures. Use compressed packets for lookahead.
    static constexpr size_t window = 17;
    static constexpr size_t maxPacketBytes = 64 * 1024 * 1024;

    FILE* file = nullptr;
    AVIOContext* io = nullptr;
    AVFormatContext* format = nullptr;
    AVStream* video = nullptr;
    CMVideoFormatDescriptionRef description = nullptr;
    VTDecompressionSessionRef session = nullptr;
    double audioOrigin = 0, tick = 0, duration = 0;
    int64_t first = AV_NOPTS_VALUE, current = AV_NOPTS_VALUE, anchor = AV_NOPTS_VALUE;
    std::deque<Packet> packets;
    std::map<int64_t, VideoPicture> pictures;
    bool ended = false;

    ~Impl()
    {
        if (session) { VTDecompressionSessionInvalidate (session); CFRelease (session); }
        if (description) CFRelease (description);
        avformat_close_input (&format);
        if (io) av_freep (&io->buffer);
        avio_context_free (&io);
        if (file) std::fclose (file);
    }

    static int read (void* handle, uint8_t* bytes, int length)
    {
        auto* input = static_cast<FILE*> (handle);
        const auto count = std::fread (bytes, 1, static_cast<size_t> (length), input);
        return count ? static_cast<int> (count) : std::feof (input) ? AVERROR_EOF : AVERROR (EIO);
    }

    static int64_t seek (void* handle, int64_t pos, int whence)
    {
        auto* input = static_cast<FILE*> (handle);
        whence &= ~AVSEEK_FORCE;
        if (whence == AVSEEK_SIZE)
        {
            struct stat info {};
            return fstat (fileno (input), &info) == 0 ? info.st_size : AVERROR (errno);
        }
        return fseeko (input, pos, whence) == 0 ? ftello (input) : AVERROR (errno);
    }

    Packet next (AVStream* audio = nullptr)
    {
        Packet packet (av_packet_alloc());
        if (! packet) throw std::bad_alloc();
        for (;;)
        {
            const int status = av_read_frame (format, packet.get());
            if (status == AVERROR_EOF)
            {
                checkAv (io->error, "Read movie file");
                return {};
            }
            checkAv (status, "Read movie packet");
            if (packet->size > 0 && (packet->stream_index == video->index
                || (audio && packet->stream_index == audio->index)))
            {
                if (packet->pts == AV_NOPTS_VALUE || (packet->flags & AV_PKT_FLAG_CORRUPT))
                    throw std::runtime_error ("Invalid movie packet or missing presentation timestamp.");
                return packet;
            }
            av_packet_unref (packet.get());
        }
    }

    void open (const std::string& path, int audioStream)
    {
        file = std::fopen (path.c_str(), "rb");
        if (! file) throw std::runtime_error ("Could not open movie file.");
        constexpr int capacity = 65536;
        auto* bytes = static_cast<unsigned char*> (av_malloc (capacity));
        if (! bytes) throw std::bad_alloc();
        io = avio_alloc_context (bytes, capacity, 0, file, read, nullptr, seek);
        if (! io) { av_free (bytes); throw std::bad_alloc(); }
        format = avformat_alloc_context();
        if (! format) throw std::bad_alloc();
        format->pb = io;
        format->flags |= AVFMT_FLAG_CUSTOM_IO | AVFMT_FLAG_NOPARSE | AVFMT_FLAG_NOFILLIN;
        format->io_open = [] (AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) { return AVERROR (EPERM); };
        checkAv (avformat_open_input (&format, nullptr, nullptr, nullptr), "Open movie");

        AVStream* audio = nullptr;
        for (unsigned i = 0; i < format->nb_streams; ++i)
        {
            auto* stream = format->streams[i];
            const auto& codec = *stream->codecpar;
            if (codec.codec_type == AVMEDIA_TYPE_VIDEO
                && ! (stream->disposition & (AV_DISPOSITION_ATTACHED_PIC | AV_DISPOSITION_TIMED_THUMBNAILS
                                             | AV_DISPOSITION_STILL_IMAGE))
                && (! video || (stream->disposition & AV_DISPOSITION_DEFAULT)))
                video = stream;
            if (! ObjectAudio::audioTrackCodec (*stream)
                || av_packet_side_data_get (codec.coded_side_data, codec.nb_coded_side_data, AV_PKT_DATA_ENCRYPTION_INIT_INFO))
                continue;
            if (stream->index == audioStream || (audioStream == -1 && ObjectAudio::preferAudioTrack (*stream, audio)))
                audio = stream;
        }
        if (! video) return;
        if (audioStream != -1 && ! audio)
            throw std::runtime_error ("The selected audio track is unavailable in this movie.");

        const auto& codec = *video->codecpar;
        const bool hevc = codec.codec_id == AV_CODEC_ID_HEVC;
        if (! hevc && codec.codec_id != AV_CODEC_ID_H264)
            throw std::runtime_error ("Movie playback requires H.264 or HEVC video.");
        if (codec.extradata_size <= 0)
            throw std::runtime_error ("Missing video configuration.");

        tick = av_q2d (video->time_base);
        const auto rate = video->avg_frame_rate;
        duration = rate.num > 0 && rate.den > 0 ? av_q2d (av_inv_q (rate)) : 1.0 / 30.0;

        // Matroska track headers do not carry the offset between the first audio and video blocks.
        while (first == AV_NOPTS_VALUE || audio)
        {
            auto packet = next (audio);
            if (! packet) throw std::runtime_error ("Missing movie track data.");
            if (packet->stream_index == video->index)
            {
                if (first == AV_NOPTS_VALUE) first = packet->pts;
            }
            else
            {
                audioOrigin = static_cast<double> (packet->pts) * av_q2d (audio->time_base);
                audio = nullptr;
            }
        }

        @autoreleasepool
        {
            NSData* config = [NSData dataWithBytes:codec.extradata length:static_cast<NSUInteger> (codec.extradata_size)];
            NSDictionary* extensions = @{ (__bridge NSString*) kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms:
                                           @{ (hevc ? @"hvcC" : @"avcC"): config } };
            checkVideo (CMVideoFormatDescriptionCreate (nullptr, hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264,
                                                        codec.width, codec.height, (__bridge CFDictionaryRef) extensions,
                                                        &description), "Read video configuration");
        }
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

    void decode (const AVPacket& packet, bool display, int64_t target)
    {
        // With asynchronous and temporal processing disabled, both the bytes and callback live through DecodeFrame.
        CMBlockBufferRef block = nullptr;
        const auto length = static_cast<size_t> (packet.size);
        checkVideo (CMBlockBufferCreateWithMemoryBlock (nullptr, packet.data, length, kCFAllocatorNull, nullptr,
                                                        0, length, 0, &block), "Prepare video block");
        const auto pts = CMTimeMakeWithSeconds (static_cast<double> (packet.pts) * tick, video->time_base.den);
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
        const auto target = std::max (first, static_cast<int64_t> (std::floor (seconds / tick + 1.0e-6)));
        if (current == AV_NOPTS_VALUE || target < current
            || (static_cast<double> (target - current) * tick > 1.0 && ! (ended && packets.empty())))
        {
            packets.clear();
            pictures.clear();
            // MOV's sample index is in decode order. A keyframe with a matching DTS
            // can be presented after the requested time when B-frames precede it.
            auto seekTime = target;
            for (;;)
            {
                checkAv (av_seek_frame (format, video->index, seekTime, AVSEEK_FLAG_BACKWARD), "Seek to video keyframe");
                auto packet = next();
                if (! packet) throw std::runtime_error ("Missing video keyframe.");
                if (packet->pts <= target)
                {
                    anchor = packet->pts;
                    packets.push_back (std::move (packet));
                    break;
                }
                if (packet->dts == AV_NOPTS_VALUE || packet->dts > seekTime)
                    throw std::runtime_error ("Missing video picture before the requested time.");
                seekTime = packet->dts - 1;
            }
            resetDecoder();
            ended = false;
        }

        for (;;)
        {
            while (! ended && packets.size() < window)
            {
                auto packet = next();
                if (! packet) { ended = true; break; }
                // Open GOPs may put leading pictures after the seek point in decode order.
                // They belong to the previous presentation interval and can reference it.
                if (packet->pts < anchor) continue;
                size_t bytes = static_cast<size_t> (packet->size);
                for (const auto& pending : packets) bytes += static_cast<size_t> (pending->size);
                if (bytes > maxPacketBytes) throw std::runtime_error ("Video packet queue exceeds 64 MiB.");
                packets.push_back (std::move (packet));
            }
            int64_t best = AV_NOPTS_VALUE;
            for (const auto& packet : packets)
                if (packet->pts <= target) best = std::max (best, packet->pts);
            if (best == AV_NOPTS_VALUE) break;
            const auto& front = *packets.front();
            decode (front, front.pts >= best, target);
            packets.pop_front();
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
        for (const auto& packet : packets)
            nextTime = std::min (nextTime, static_cast<double> (packet->pts) * tick);
        return nextTime;
    }
};

MovieVideo::MovieVideo (const std::string& path, int audioStream) : impl (std::make_unique<Impl>())
{
    impl->open (path, audioStream);
}
MovieVideo::~MovieVideo() = default;
bool MovieVideo::hasVideo() const { return impl->video != nullptr; }
double MovieVideo::audioStart() const { return impl->audioOrigin; }
double MovieVideo::videoStart() const { return static_cast<double> (impl->first) * impl->tick; }
double MovieVideo::frameDuration() const { return impl->duration; }
CVPixelBufferRef MovieVideo::frameAt (double seconds) { return impl->frameAt (seconds); }
double MovieVideo::framePTS() const { return static_cast<double> (impl->current) * impl->tick; }
double MovieVideo::nextFramePTS() const { return impl->nextFramePTS(); }
