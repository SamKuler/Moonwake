#pragma once

#include <juce_core/juce_core.h>
#include <ooa/ooa.h>
#include <span>
#include <optional>

namespace ObjectAudio
{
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
    Input (juce::InputStream&, std::function<bool()>);
    ~Input();
    bool supportedCodec() const;
    bool mov() const;
    juce::String codecName() const;
    Packet next();
    void checkCancellation() const;
    void rewind();
    juce::String programme() const;
    void record (const ooa_frame_info&);
    int64_t finishIndex (unsigned rate);
    void visit (int64_t begin, int64_t end, const std::function<void (int64_t, int64_t)>&) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
