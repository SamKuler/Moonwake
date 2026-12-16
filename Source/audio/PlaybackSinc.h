#pragma once

#include <juce_dsp/juce_dsp.h>
#include <numeric>

#if JUCE_MAC || JUCE_IOS
 #include <Accelerate/Accelerate.h>
#endif

// Worker-side, centred FIR. Both sides of a gapless boundary share the native
// input window. Lookahead supplies the right half without delaying the clock.
class PlaybackSinc
{
public:
    static constexpr int maximumRadius = 768;

    void prepare (double inputPerOutput)
    {
        const auto scale = std::max (1., inputPerOutput);
        if (juce::exactlyEqual (scale, currentScale)) return;
        currentScale = scale;
        // The transition band follows the lower Nyquist frequency. Widen the
        // kernel in native frames as more input samples fall in an output frame.
        radius = std::min (maximumRadius, static_cast<int> (std::ceil (96. * scale)));
        const auto width = static_cast<size_t> (2 * radius);
        const auto sinc = juce::dsp::FilterDesign<float>::designFIRLowpassWindowMethod (
            static_cast<float> (.478 / scale), phases, width * phases,
            juce::dsp::WindowingFunction<float>::blackmanHarris);
        bank.resize ((phases + 1) * width);
        for (size_t phase = 0; phase <= phases; ++phase)
        {
            auto* kernel = bank.data() + phase * width;
            for (size_t i = 0; i < width; ++i)
                kernel[i] = sinc->getRawCoefficients()[(i + 1) * phases - phase];
            const auto dc = std::accumulate (kernel, kernel + width, 0.);
            juce::FloatVectorOperations::multiply (kernel, static_cast<float> (1. / dc), static_cast<int> (width));
        }
    }

    int lookahead() const noexcept { return radius + 1; }

    void render (const juce::AudioBuffer<float>& input, int end, double first, double step,
                 juce::AudioBuffer<float>& output, int frames, int channels,
                 juce::SmoothedValue<float>* blend = nullptr) const noexcept
    {
        for (int i = 0; i < frames; ++i)
        {
            const auto at = first + i * step;
            const auto frame = static_cast<int> (std::floor (at));
            const auto phase = (at - frame) * phases;
            const auto p = static_cast<int> (phase);
            const auto fraction = static_cast<float> (phase - p);
            const auto left = frame + 1 - radius;
            const auto start = std::max (left, 0);
            const auto count = std::min (frame + radius + 1, end) - start;
            const auto* kernel = bank.data() + p * (2 * radius) + (start - left);
            const auto wet = blend ? blend->getNextValue() : 1.f;
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto* samples = input.getReadPointer (ch, start);
                const auto value = dot (samples, kernel, count);
                const auto filtered = fraction == 0.f ? value
                    : value + fraction * (dot (samples, kernel + 2 * radius, count) - value);
                auto& dest = output.getWritePointer (ch)[i];
                dest = wet == 1.f ? filtered : dest + wet * (filtered - dest);
            }
        }
    }

private:
    static float dot (const float* samples, const float* kernel, int count) noexcept
    {
       #if JUCE_MAC || JUCE_IOS
        float result;
        vDSP_dotpr (samples, 1, kernel, 1, &result, static_cast<vDSP_Length> (count));
        return result;
       #else
        return std::inner_product (kernel, kernel + count, samples, 0.f);
       #endif
    }

    static constexpr int phases = 256;
    int radius = 0;
    double currentScale = 0;
    std::vector<float> bank;
};
