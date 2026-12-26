#pragma once

#include "audio/AudioPresentation.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <ooa/ooa.h>
#include <span>
#include <optional>

namespace ObjectAudio
{
const ooa_api_v1& api();
juce::AudioChannelSet::ChannelType channelType (uint32_t role);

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

    uint64_t videoTrackId() const;
    double audioStart() const;
    bool trueHD() const;
    std::span<const uint8_t> losslessUnit (size_t index);
    int64_t losslessLength (unsigned frames, unsigned rate) const;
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
