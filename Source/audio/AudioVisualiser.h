#pragma once

#include "audio/OutputLayout.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

enum class VisualiserScale;

struct VisualiserChannelPair
{
    int left = 0, right = 1;
    bool operator== (const VisualiserChannelPair&) const = default;
};

struct VisualiserHistoryRow
{
    static constexpr int bands = 2049;
    // Code 0 is silence/below -160 dBFS. Finite codes 1..255 span -160..0 dBFS.
    static constexpr float floorDb = -160.f, floorPower = 1.e-16f;
    std::array<uint8_t, bands> spectrum {};
    std::array<float, 2> minimum {}, maximum {};
    uint32_t sampleCount = 0;
    double seconds = 0.0;
};

using VisualiserPeakToken = uint64_t;

struct VisualiserPeakSnapshot
{
    VisualiserPeakToken token = 0;
    uint64_t revision = 0;
    std::vector<float> bands;
};

struct AudioVisualiserSnapshot
{
    static constexpr int fftSize = 4096, framesPerSecond = 30, maxHistorySeconds = 60;
    static float maximumSampleMagnitude() noexcept;
    double sampleRate = 0;
    juce::StringArray channelLabels;
    VisualiserChannelPair pair;
    int historySeconds = maxHistorySeconds;
    uint64_t epoch = 0, droppedFrames = 0;
    uint64_t streamStartSample = 0, nextInputSample = 0;
    std::array<float, fftSize / 2 + 1> spectrumPower {};
    static constexpr int curveBands = 1024, melBands = 256;
    std::vector<VisualiserPeakSnapshot> peakHolds;
    std::array<std::array<float, 2>, 256> xy {};
    static constexpr int rawCapacity = 32768, trailCapacity = 16384;
    using StereoSample = std::array<float, 2>;
    std::vector<StereoSample> raw, trail; // Chronological, contiguous since the last packet gap.
    int trailStride = 1;
    double rawEndSeconds = 0, trailEndSeconds = 0;
    float correlation = 0.0f;
    std::vector<VisualiserHistoryRow> history; // Oldest first.
};

// prepare/release require a detached producer. Other controls and snapshot
// run off the audio thread. beginBlock captures routing and epoch before render.
class AudioVisualiser final
{
public:
    AudioVisualiser();
    ~AudioVisualiser();
    void prepare (double sampleRate, const juce::AudioChannelSet&);
    void release();
    void setActive (bool);
    void configure (VisualiserChannelPair, int historySeconds);
    void reset();
    using PeakToken = VisualiserPeakToken;
    [[nodiscard]] PeakToken addPeakHold (VisualiserScale, double maximumHz, int bands, uint64_t firstSample = 0);
    [[nodiscard]] uint64_t updatePeakHold (PeakToken, VisualiserScale, double maximumHz, int bands);
    // Clear retains complete analysis frames after the latest shared capture.
    [[nodiscard]] uint64_t clearPeakHold (PeakToken);
    void removePeakHold (PeakToken);
    [[nodiscard]] uint64_t beginBlock() const noexcept;
    void push (const juce::AudioBuffer<float>&, int start, int count, uint64_t epoch) noexcept;
    [[nodiscard]] AudioVisualiserSnapshot snapshot() const;
    // Capture publishes one frame and starts its per-token post-boundary peak interval.
    [[nodiscard]] AudioVisualiserSnapshot capture();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
