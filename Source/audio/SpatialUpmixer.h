#pragma once

#include "OutputLayout.h"

#include <juce_dsp/juce_dsp.h>
#include <array>
#include <vector>

namespace Spatial
{
struct Monitor;
struct Parameters;
struct UpmixTargets
{
    bool center = false, surround = false, height = false;
};
[[nodiscard]] UpmixTargets upmixTargets (OutputLayout source, OutputLayout destination) noexcept;
[[nodiscard]] bool canUpmix (OutputLayout source, OutputLayout destination) noexcept;
[[nodiscard]] bool canUpmix (const Monitor&, OutputLayout destination) noexcept;

// Operates on the speaker bus after ChannelRouter has placed the source channels.
class Upmixer
{
public:
    void prepare (OutputLayout destination, double sampleRate);
    void reset() noexcept;
    void process (juce::AudioBuffer<float>&, int start, int count, OutputLayout source, const Parameters&) noexcept;

private:
    struct Send
    {
        int output;
        size_t side;
        bool backCentre, upper;
        float front, rear, delay, diffusion;
    };
    struct Plan
    {
        OutputLayout source;
        std::vector<Send> sends;
        float gain = 0;
    };
    void clearHistory() noexcept;

    std::vector<Plan> plans;
    std::array<int, 2> front {}, surround {}, rear {};
    int centre = -1;
    juce::dsp::FirstOrderTPTFilter<float> highpass;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> delay, diffuser;
    juce::SmoothedValue<float> mix, centreGain, surroundGain, heightGain, diffusion;
    float averaging = 0, midPower = 0, sidePower = 0;
    OutputLayout current = OutputLayout::mono;
};
}
