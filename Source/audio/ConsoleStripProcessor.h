#pragma once

#include "ConsoleState.h"
#include "OutputCalibrationProcessor.h"
#include <atomic>

// Strip DSP state is independent for the inserted and insert-bypassed signal paths.
class ConsoleStripProcessor
{
public:
    ConsoleStripProcessor (int width, double rate, const ConsoleChannelState&);
    void setParameters (const ConsoleChannelState&, double rate);
    void processPre (juce::AudioBuffer<float>&, bool dry) noexcept;
    void processEq (juce::AudioBuffer<float>&, bool dry) noexcept;
    void processFader (juce::AudioBuffer<float>&, bool dry) noexcept;

private:
    struct EqTargets
    {
        std::array<std::array<std::atomic<double>, 5>, OutputEqualizerProcessor::maxSections> coefficients {};
        std::atomic<unsigned> sections { 0 }, revision { 0 };
    } eq;
    struct Path
    {
        std::vector<OutputEqualizerProcessor> filters;
        juce::SmoothedValue<float> trim, fader;
        unsigned revision = 0;
    };
    std::array<Path, 2> paths;
    std::atomic<float> trim { 1.0f }, fader { 1.0f };
    OutputEqualizer configuredEq;
};
