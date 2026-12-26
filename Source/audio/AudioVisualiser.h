#pragma once

#include "audio/OutputLayout.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

enum class VisualiserScale;
enum class BandMeasure { scaleDefault, peak, rms, energy };

struct VisualiserChannelPair
{
    int left = 0, right = 1;
    bool operator== (const VisualiserChannelPair&) const = default;
};

enum class VisualiserChannelMode { leftRight, midSide, left, right, mid, side };

struct VisualiserInput
{
    VisualiserChannelPair pair;
    VisualiserChannelMode mode = VisualiserChannelMode::leftRight;
    bool operator== (const VisualiserInput&) const = default;
};

struct VisualiserHistoryRow
{
    static constexpr int bands = 2049;
    // Code 0 is silence/below -160 dBFS. Finite codes 1..255 span -160..0 dBFS.
    static constexpr float floorDb = -160.f, floorPower = 1.e-16f;
    using Spectrum = std::array<uint8_t, bands>;
    // Immutable bins are shared by signal projections, live frames and frozen displays.
    std::shared_ptr<const Spectrum> spectrum, spectrumSecondary;
    std::array<float, 2> minimum {}, maximum {}, rms {};
    uint32_t sampleCount = 0;     // New waveform samples since the preceding row.
    uint32_t spectrumSamples = 0; // Full sample span of the overlapping analysis windows.
    double seconds = 0.0;
};

using VisualiserPeakToken = uint64_t;

struct VisualiserPeakSnapshot
{
    VisualiserPeakToken token = 0;
    uint64_t revision = 0;
    std::vector<float> bands, bandsSecondary;
};

struct AudioVisualiserSnapshot
{
    static constexpr int fftSize = 4096, framesPerSecond = 30, maxHistorySeconds = 60;
    static constexpr int maxChannels = maximumOutputChannels;
    static float maximumSampleMagnitude() noexcept;
    double sampleRate = 0;
    juce::StringArray channelLabels;
    VisualiserChannelPair pair;
    VisualiserChannelMode inputMode = VisualiserChannelMode::leftRight;
    bool inputAvailable = false;
    int historySeconds = maxHistorySeconds;
    uint64_t epoch = 0, droppedFrames = 0;
    uint64_t streamStartSample = 0, nextInputSample = 0;
    std::array<float, fftSize / 2 + 1> spectrumPower {}, spectrumPowerSecondary {};
    // The live curve can use a longer observation below the crossover. History
    // keeps its original time resolution and storage format.
    static constexpr int bassFftSize = 4 * fftSize, bassBins = 193;
    using BassPowers = std::array<float, bassBins>;
    std::array<BassPowers, 2> bassPower {};
    uint64_t bassEndSample = 0;
    std::span<const float> bass (size_t channel, uint64_t boundary) const
    {
        if (bassEndSample < bassFftSize || bassEndSample - bassFftSize < boundary) return {};
        return bassPower[channel];
    }
    static constexpr int curveBands = 1024;
    std::vector<VisualiserPeakSnapshot> peakHolds;
    static constexpr int rawCapacity = 32768, trailCapacity = 16384, trailSlice = 64;
    static constexpr int defaultObservationMs = 80;
    using StereoSample = std::array<float, 2>;
    std::span<const StereoSample> observation (std::span<const StereoSample> samples, int milliseconds) const
    {
        const auto count = static_cast<size_t> (std::llround (sampleRate * milliseconds / 1000.0));
        return samples.last (std::min (samples.size(), count));
    }
    static float correlationOf (std::span<const StereoSample>);
    struct TrailSample { uint64_t position; StereoSample value; };
    std::vector<StereoSample> raw; // Contiguous since the last packet gap.
    std::vector<TrailSample> trail; // Chronological runs of consecutive samples.
    double rawEndSeconds = 0;
    [[nodiscard]] uint64_t rawEndPosition() const
    {
        return streamStartSample + static_cast<uint64_t> (std::llround (rawEndSeconds * sampleRate)) + 1;
    }
    float correlation = 0.0f;
    std::vector<VisualiserHistoryRow> history; // Oldest first.
};

// prepare/release require a detached producer. Other controls and snapshot
// run off the audio thread. beginBlock captures the collection generation before render.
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
    using InputToken = uint64_t;
    // Identical inputs share a subscription. Token zero is the default input.
    [[nodiscard]] InputToken addInput (VisualiserInput);
    void removeInput (InputToken);
    using PeakToken = VisualiserPeakToken;
    [[nodiscard]] PeakToken addPeakHold (VisualiserScale, double maximumHz, int bands, uint64_t firstSample = 0,
                                         InputToken input = 0, bool combineChannels = false, BandMeasure = BandMeasure::scaleDefault);
    [[nodiscard]] uint64_t updatePeakHold (PeakToken, VisualiserScale, double maximumHz, int bands, bool combineChannels = false,
                                           BandMeasure = BandMeasure::scaleDefault);
    [[nodiscard]] uint64_t clearPeakHold (PeakToken);
    void removePeakHold (PeakToken);
    [[nodiscard]] uint64_t beginBlock() const noexcept;
    void push (const juce::AudioBuffer<float>&, int start, int count, uint64_t epoch) noexcept;
    [[nodiscard]] AudioVisualiserSnapshot snapshot (InputToken input = 0) const;
    [[nodiscard]] AudioVisualiserSnapshot capture (InputToken input = 0);
    // One worker checkpoint and clear boundary for every input in a UI update.
    [[nodiscard]] std::vector<AudioVisualiserSnapshot> captureInputs (std::span<const InputToken>);

private:
    friend class SourceMonitor;
    // A file boundary can change the input layout within one device callback.
    void prepareInput (double sampleRate);
    void changeInput (OutputLayout layout, int channels, bool discrete) noexcept;
    struct Impl;
    std::unique_ptr<Impl> impl;
};
