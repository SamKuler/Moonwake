#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ObjectAudio
{
// OAMD room coordinates increase to the right, back and up.
struct HeadphoneFrame;
struct Position
{
    float x, y, z;
};

struct Point
{
    uint64_t id;
    float x, y, z;
    std::vector<Position> trail;
    uint32_t ordinal = 0;
};

struct ObjectSignal
{
    uint64_t id;
    uint32_t ordinal;
    float peak;
};

struct BedSignal
{
    juce::AudioChannelSet::ChannelType speaker;
    float peak;
};

struct Scene
{
    bool available = false;
    std::vector<Point> points;
    double positionSeconds = 0.0;
    bool editable = false;
    std::shared_ptr<const std::vector<ObjectSignal>> signals {};
    std::shared_ptr<const std::vector<BedSignal>> bed {};
};

// Written by one decoder. Queries use the consumed, trimmed reader clock on the UI thread.
class SceneTimeline
{
public:
    explicit SceneTimeline (double sampleRate);
    ~SceneTimeline();
    [[nodiscard]] Scene at (double positionSeconds, double sinceSeconds = 0.0) const;

    void appendHeadphones (std::shared_ptr<const HeadphoneFrame>);
    std::shared_ptr<const HeadphoneFrame> headphonesAt (int64_t frame) const;

    // A bound update replaces the set of active points. Times are on the signed
    // OAMD sample clock. Each kept interval is concatenated onto the reader clock.
    struct Target { uint64_t id; uint32_t ordinal; Position position; };
    struct Update { int64_t sample; uint32_t ramp; std::vector<Target> active; };
    struct Interval { int64_t begin, end; };
    void append (int64_t readerStart, uint64_t epoch, std::span<const Update>, std::span<const Interval>);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
