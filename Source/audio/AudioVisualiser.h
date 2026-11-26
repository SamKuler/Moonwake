#pragma once

#include "audio/OutputLayout.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

struct VisualiserChannelPair
{
    int left = 0, right = 1;
    bool operator== (const VisualiserChannelPair&) const = default;
};

struct VisualiserHistoryRow
{
    static constexpr int bands = 2049;
    // One-sided FFT bins from DC to Nyquist, quantised from -120 to 0 dBFS.
    std::array<uint8_t, bands> spectrum {};
    std::array<float, 2> minimum {}, maximum {};
    double seconds = 0.0;
};

struct AudioVisualiserSnapshot
{
    static constexpr int fftSize = 4096, framesPerSecond = 30, maxHistorySeconds = 60;
    double sampleRate = 0;
    juce::StringArray channelLabels;
    VisualiserChannelPair pair;
    int historySeconds = maxHistorySeconds;
    uint64_t epoch = 0, droppedFrames = 0;
    std::array<float, fftSize / 2 + 1> spectrumPower {};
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
    [[nodiscard]] uint64_t beginBlock() const noexcept;
    void push (const juce::AudioBuffer<float>&, int start, int count, uint64_t epoch) noexcept;
    [[nodiscard]] AudioVisualiserSnapshot snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
