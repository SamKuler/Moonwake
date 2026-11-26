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
    static constexpr int bands = 512;
    // Logarithmic 20 Hz–Nyquist bands, quantised from -120 to 0 dBFS.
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
    int historySeconds = 15;
    uint64_t epoch = 0, droppedFrames = 0;
    std::array<float, fftSize / 2 + 1> spectrumPower {};
    std::array<std::array<float, 2>, 256> xy {};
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
