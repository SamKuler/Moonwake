#include "ConsoleStripProcessor.h"

ConsoleStripProcessor::ConsoleStripProcessor (int width, double rate, const ConsoleChannelState& state)
    : configuredEq (state.equalizer)
{
    setParameters (state, rate);
    const OutputEqualizerProcessor::Coefficients initial (configuredEq, rate);
    for (auto& path : paths)
    {
        path.filters.resize (static_cast<size_t> (width));
        for (auto& filter : path.filters) filter.prepare (initial, rate);
        path.trim.reset (rate, 0.01);
        path.fader.reset (rate, 0.02);
        path.trim.setCurrentAndTargetValue (trim.load());
        path.fader.setCurrentAndTargetValue (fader.load());
    }
}

void ConsoleStripProcessor::setParameters (const ConsoleChannelState& state, double rate)
{
    trim.store (juce::Decibels::decibelsToGain (state.trimDb) * (state.polarityInverted ? -1.0f : 1.0f));
    fader.store (state.muted || juce::exactlyEqual (state.faderDb, -60.0f) ? 0.0f : std::pow (10.0f, state.faderDb / 20.0f));
    if (configuredEq == state.equalizer) return;
    configuredEq = state.equalizer;
    const OutputEqualizerProcessor::Coefficients settings (configuredEq, rate);
    ++eq.revision;
    for (size_t i = 0; i < settings.sections.size(); ++i)
        if ((settings.activeSections & (1U << i)) != 0)
            for (size_t j = 0; j < settings.sections[i].size(); ++j)
                eq.coefficients[i][j].store (settings.sections[i][j]);
    eq.sections.store (settings.activeSections);
    ++eq.revision;
}

namespace
{
void applyLevel (juce::AudioBuffer<float>& buffer, juce::SmoothedValue<float>& smoother, float target)
{
    smoother.setTargetValue (target);
    if (! smoother.isSmoothing())
    {
        if (! juce::exactlyEqual (target, 1.0f)) buffer.applyGain (target);
        return;
    }
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        const auto gain = smoother.getNextValue();
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.getWritePointer (ch)[i] *= gain;
    }
}
}

void ConsoleStripProcessor::processPre (juce::AudioBuffer<float>& buffer, bool dry) noexcept
{
    applyLevel (buffer, paths[dry].trim, trim.load());
}

void ConsoleStripProcessor::processFader (juce::AudioBuffer<float>& buffer, bool dry) noexcept
{
    applyLevel (buffer, paths[dry].fader, fader.load());
}

void ConsoleStripProcessor::processEq (juce::AudioBuffer<float>& buffer, bool dry) noexcept
{
    auto& path = paths[dry];
    const auto revision = eq.revision.load();
    if (revision != path.revision && (revision & 1U) == 0 && ! path.filters.front().isSmoothing())
    {
        OutputEqualizerProcessor::Coefficients settings;
        settings.activeSections = eq.sections.load();
        for (size_t i = 0; i < settings.sections.size(); ++i)
            if ((settings.activeSections & (1U << i)) != 0)
                for (size_t j = 0; j < settings.sections[i].size(); ++j)
                    settings.sections[i][j] = eq.coefficients[i][j].load();
        if (revision == eq.revision.load())
        {
            for (auto& filter : path.filters) filter.update (settings);
            path.revision = revision;
        }
    }
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        path.filters[static_cast<size_t> (ch)].process (buffer.getWritePointer (ch), buffer.getNumSamples());
}
