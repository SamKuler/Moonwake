#pragma once

#include "OutputCalibration.h"
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <atomic>

// Each channel owns its history. The strip shares one set of coefficients across channels.
class OutputEqualizerProcessor
{
public:
    static constexpr size_t sectionsPerBand = outputEqSlopes.back() / 12;
    static constexpr size_t maxSections = outputEqBandCount * sectionsPerBand;
    static_assert (maxSections <= std::numeric_limits<unsigned>::digits);
    struct Coefficients
    {
        Coefficients() = default;
        Coefficients (const OutputEqualizer&, double sampleRate) noexcept;
        std::array<std::array<double, 5>, maxSections> sections {};
        unsigned activeSections = 0;
    };

    void prepare (const Coefficients&, double sampleRate) noexcept;
    void update (const Coefficients&) noexcept;
    void reset() noexcept;
    [[nodiscard]] bool isSmoothing() const noexcept { return mix.isSmoothing(); }
    [[nodiscard]] float process (float sample) noexcept;
    void process (float* samples, int count) noexcept;

private:
    struct Bank
    {
        void configure (const Coefficients&, const Bank* previous = nullptr) noexcept;
        void reset() noexcept;
        [[nodiscard]] double process (double sample) noexcept;

        struct FilterState { double state1 = 0.0, state2 = 0.0; };
        std::array<FilterState, maxSections> filters {};
        Coefficients coefficients;
    };
    Bank active, incoming;
    juce::SmoothedValue<double> mix;
};

// Control-thread targets are published atomically; history belongs to the audio callback.
class OutputCalibrationProcessor
{
public:
    OutputCalibrationProcessor();
    void setCalibration (const juce::AudioChannelSet&, const std::vector<OutputChannelCalibration>&);
    void prepare (double sampleRate);
    void setHeadphoneEqualizer (const OutputEqualizer& eq) noexcept { headphoneTargets.store (eq); }
    void prepareHeadphones (double rate) noexcept;
    void processHeadphones (juce::AudioBuffer<float>&, int frames) noexcept;
    void setTestSignal (CalibrationTestSignal) noexcept;
    void stopTestSignal() noexcept;
    [[nodiscard]] bool isTestSignalActive() const noexcept;
    bool renderTestSignal (juce::AudioBuffer<float>&) noexcept;
    void process (juce::AudioBuffer<float>&) noexcept;

private:
    struct EqualizerTargets
    {
        void store (const OutputEqualizer&) noexcept;
        void read (unsigned& observed, OutputEqualizer&) const noexcept;

        struct Band
        {
            std::atomic<double> frequencyHz { 0.0 }, gainDb { 0.0 }, q { 0.0 };
            std::atomic<int> slopeDbPerOctave { 12 };
            std::atomic<OutputEqType> type { OutputEqType::peak };
            std::atomic<bool> bypassed { false };
        };
        std::array<Band, OutputEqualizer{}.bands.size()> bands;
        std::atomic<bool> bypassed { false };
        std::atomic<unsigned> revision { 0 };
    };

    template<size_t Width>
    struct EqualizerState
    {
        void prepare (const EqualizerTargets&, double sampleRate) noexcept;
        void update (const EqualizerTargets&, double sampleRate) noexcept;
        unsigned observed = 0;
        OutputEqualizer target;
        OutputEqualizer applied;
        std::array<OutputEqualizerProcessor, Width> filters;
    };

    std::array<EqualizerTargets, maximumOutputChannels> equalizerTargets;
    std::array<EqualizerState<1>, maximumOutputChannels> equalizers;
    EqualizerTargets headphoneTargets;
    EqualizerState<2> headphones;
    std::array<std::atomic<float>, maximumOutputChannels> gainTargets;
    std::array<std::atomic<double>, maximumOutputChannels> delayTargets;
    std::array<juce::SmoothedValue<float>, maximumOutputChannels> gains;
    std::array<juce::SmoothedValue<double>, maximumOutputChannels> delays;
    juce::AudioChannelSet channelLayout = juce::AudioChannelSet::stereo();
    juce::AudioBuffer<float> history;
    int writePosition = 0;
    double sampleRate = 48000.0;
    std::atomic<int> signalChannel { -1 };
    std::atomic<int> signalKind { 0 };
    std::atomic<float> signalGain { 0.0f };
    std::atomic<double> signalFrequency { 1000.0 };
    std::atomic<bool> signalLowFrequency { false };
    std::atomic<unsigned> signalRevision { 0 };
    unsigned observedSignalRevision = 0;
    bool wasTestSignalActive = false;
    CalibrationTestSignal::Kind activeSignalKind = CalibrationTestSignal::Kind::off;
    int activeSignalChannel = -1;
    float activeSignalGain = 0.0f;
    double activeSignalFrequency = 1000.0;
    bool activeSignalLowFrequency = false;
    double phase = 0.0;
    juce::SmoothedValue<float> signalEnvelope;
    juce::dsp::BallisticsFilter<float> testPeakEnvelope;
    std::array<float, maximumOutputChannels> lastOutput {};
    std::array<float, maximumOutputChannels> stopOutput {};
    int stopFadeRemaining = 0;
    int stopFadeLength = 240;
    std::array<float, 16> noiseRows {};
    uint32_t noiseCounter = 0, noiseSeed = 0x51f15e5dU;
    float lowPass = 0.0f;
    float nextWhiteNoise() noexcept;
};
