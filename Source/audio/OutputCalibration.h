#pragma once

#include "OutputLayout.h"

#include <array>
#include <map>
#include <vector>

enum class OutputEqType { lowShelf, peak, highShelf, highPass, lowPass };

inline constexpr std::array outputEqSlopes { 6, 12, 18, 24, 36, 48 };
inline constexpr int outputEqBandCount = 8;

struct OutputEqBand
{
    double frequencyHz = 1000.0;
    double gainDb = 0.0;
    double q = 0.707;
    OutputEqType type = OutputEqType::peak;
    bool bypassed = false;
    int slopeDbPerOctave = 12;

    [[nodiscard]] bool usesGain() const noexcept
    {
        return type != OutputEqType::highPass && type != OutputEqType::lowPass;
    }

    [[nodiscard]] bool isActive() const noexcept
    {
        return ! bypassed && (! usesGain() || ! juce::exactlyEqual (gainDb, 0.0));
    }

    [[nodiscard]] bool usesQ() const noexcept { return usesGain() || slopeDbPerOctave != 6; }

    bool operator== (const OutputEqBand& other) const
    {
        return type == other.type && bypassed == other.bypassed && slopeDbPerOctave == other.slopeDbPerOctave
            && juce::exactlyEqual (frequencyHz, other.frequencyHz)
            && juce::exactlyEqual (gainDb, other.gainDb) && juce::exactlyEqual (q, other.q);
    }
};

struct OutputEqualizer
{
    std::array<OutputEqBand, outputEqBandCount> bands {{
        { 63.0, 0.0, 0.707, OutputEqType::lowShelf },
        { 125.0 }, { 250.0 }, { 500.0 }, { 1000.0 }, { 2000.0 }, { 4000.0 },
        { 8000.0, 0.0, 0.707, OutputEqType::highShelf }
    }};
    bool bypassed = false;

    bool operator== (const OutputEqualizer&) const = default;
};

using HeadphoneEqualizers = std::map<juce::String, OutputEqualizer>;

inline constexpr double minimumOutputEqFrequencyHz = 20.0;
inline constexpr double maximumOutputEqFrequencyHz = 20000.0;
inline constexpr double minimumOutputEqGainDb = -18.0;
inline constexpr double maximumOutputEqGainDb = 18.0;
inline constexpr double minimumOutputEqQ = 0.1;
inline constexpr double maximumOutputEqQ = 10.0;

[[nodiscard]] bool isValidOutputEqualizer (const OutputEqualizer&);

struct OutputEqualizerResponse
{
    struct Point
    {
        double frequencyHz;
        float gainDb = 0.0f;
    };
    std::vector<Point> points;
    double nyquistHz = 24000.0;
};

[[nodiscard]] OutputEqualizerResponse calculateOutputEqualizerResponse (const OutputEqualizer&, double sampleRate);

struct OutputChannelCalibration
{
    juce::AudioChannelSet::ChannelType channel = juce::AudioChannelSet::unknown;
    float trimDb = 0.0f;
    double delayMs = 0.0;
    bool inverted = false;
    OutputEqualizer equalizer {};

    bool operator== (const OutputChannelCalibration& other) const
    {
        return channel == other.channel && juce::exactlyEqual (trimDb, other.trimDb)
            && juce::exactlyEqual (delayMs, other.delayMs) && inverted == other.inverted
            && equalizer == other.equalizer;
    }
};

inline constexpr float minimumCalibrationTrimDb = -24.0f;
inline constexpr float maximumCalibrationTrimDb = 12.0f;
inline constexpr double maximumCalibrationDelayMs = 200.0;

[[nodiscard]] bool isValidOutputCalibration (const OutputChannelCalibration&);
[[nodiscard]] std::vector<OutputChannelCalibration> defaultOutputCalibration();

struct CalibrationTestSignal
{
    static double maximumFrequencyHz (double outputRate) noexcept
    {
        return outputRate > 0.0 ? juce::jmin (20000.0, outputRate * 0.45) : 20000.0;
    }

    enum class Kind { off, pinkNoise, sine };
    Kind kind = Kind::off;
    juce::AudioChannelSet::ChannelType channel = juce::AudioChannelSet::unknown;
    float levelDbFS = -30.0f;
    double frequencyHz = 1000.0;
};
