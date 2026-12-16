#pragma once

#include "audio/AudioPresentation.h"
#include <juce_core/juce_core.h>
#include <ooa/ooa.h>
#include <span>
#include <optional>

struct AVPacket;
struct AVRational;
struct AVStream;

namespace ObjectAudio
{
const char* audioTrackCodec (const AVStream&);
// Compare eligible audio streams in container order for both audio and video playback.
bool preferAudioTrack (const AVStream& candidate, const AVStream* current);

struct Packet
{
    std::span<const uint8_t> bytes;
    uint64_t offset = 0;
    std::optional<uint64_t> anchor;
    ooa_time pts {}, dts {};
};
class Input
{
public:
    Input (juce::InputStream&, std::function<bool()>, const juce::File* localFile = nullptr, int stream = -1);
    ~Input();
    bool supportedCodec() const;
    const std::vector<AudioTrack>& tracks() const;
    int selectedTrack() const;
    bool hasVideo() const;
    bool mov() const;
    juce::String codecName() const;
    Packet next();

    // The lossless decoder consumes demuxed access units directly. The packet
    // remains valid until the next read, seek or rewind.
    bool trueHD() const;
    const AVPacket* nextPacket();
    AVRational timeBase() const;
    int64_t durationTicks() const;
    bool seekToPTS (int64_t);
    void checkFile() const;

    void checkCancellation() const;
    void rewind();
    bool canProbeMovie() const;
    int64_t finishMovie (unsigned rate, const ooa_api_v1&);
    bool canSeek() const;
    int64_t seek (int64_t target);
    juce::String programme() const;
    void record (const ooa_frame_info&);
    int64_t finishIndex (unsigned rate);
    void visit (int64_t begin, int64_t end, const std::function<void (int64_t, int64_t)>&) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
