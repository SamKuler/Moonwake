#pragma once

#include <juce_dsp/juce_dsp.h>

// Sine-equivalent full-scale amplitude. The display applies its own 0 VU reference.
class VuMeter
{
public:
    using Interpolator = juce::dsp::Oversampling<float>;
    VuMeter (size_t channels, double rate, size_t maxFrames, Interpolator::FilterType filter)
        : input (channels, rate < 96000 ? 2 : rate < 192000 ? 1 : 0, filter), needles (channels)
    {
        input.initProcessing (maxFrames);
        const auto vuRate = rate * static_cast<double> (input.getOversamplingFactor());
        // 99% travel in 300 ms with 1.25% overshoot.
        const auto movement = juce::dsp::IIR::Coefficients<double>::makeLowPass (vuRate, 2.150487675, 0.615220315);
        for (auto& needle : needles) needle.coefficients = movement;
        reset();
    }

    void reset() noexcept
    {
        input.reset();
        for (auto& needle : needles) needle.reset();
    }

    template <typename Publish>
    void process (juce::dsp::AudioBlock<const float> block, Publish publish) noexcept
    {
        // Interpolate before rectification to reduce phase error on high notes.
        const auto samples = input.processSamplesUp (block);
        for (size_t c = 0; c < needles.size(); ++c)
        {
            auto& needle = needles[c];
            const auto* data = samples.getChannelPointer (c);
            double value = 0;
            for (size_t i = 0; i < samples.getNumSamples(); ++i)
                value = needle.processSample (std::abs (data[i]));
            publish (c, static_cast<float> (std::max (0.0, value) * juce::MathConstants<double>::halfPi));
        }
    }

private:
    Interpolator input;
    std::vector<juce::dsp::IIR::Filter<double>> needles;
};
