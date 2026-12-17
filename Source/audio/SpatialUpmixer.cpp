#include "SpatialUpmixer.h"
#include "SpatialHeadphones.h"
#include "SpatialMonitor.h"

#include <algorithm>
#include <bitset>
#include <cmath>

namespace Spatial
{
namespace
{
using Set = juce::AudioChannelSet;
constexpr std::array supportedSources { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::sevenOne };

// ChannelRouter seats a 5.1 surround pair on the side speakers of a 7.x or 9.x bus.
int speaker (const Set& bus, Set::ChannelType role) noexcept
{
    if (const int exact = bus.getChannelIndexForType (role); exact >= 0) return exact;
    if (role == Set::leftSurround) return bus.getChannelIndexForType (Set::leftSurroundSide);
    if (role == Set::rightSurround) return bus.getChannelIndexForType (Set::rightSurroundSide);
    return -1;
}

struct Additions
{
    bool centre = false;
    std::bitset<maximumOutputChannels> surround, height;
};

Additions additions (OutputLayout source, OutputLayout destination) noexcept
{
    if (std::find (supportedSources.begin(), supportedSources.end(), source) == supportedSources.end()) return {};
    const Set* input = nullptr;
    const Set* bus = nullptr;
    for (const auto& layout : outputLayouts())
    {
        if (layout.layout == source) input = &layout.channels;
        if (layout.layout == destination) bus = &layout.channels;
    }
    if (! input || ! bus || speaker (*bus, Set::leftSurround) < 0) return {};
    std::bitset<maximumOutputChannels> occupied;
    for (int i = 0; i < input->size(); ++i)
    {
        const int output = speaker (*bus, input->getTypeOfChannel (i));
        if (output < 0) return {}; // A downmix would lose an original speaker.
        occupied.set (static_cast<size_t> (output));
    }
    Additions added;
    for (int i = 0; i < bus->size(); ++i)
    {
        const auto index = static_cast<size_t> (i);
        const auto role = bus->getTypeOfChannel (i);
        if (occupied[index] || role == Set::LFE) continue;
        if (role == Set::centre) added.centre = true;
        else if (speakerPosition (role).elevation > 0) added.height.set (index);
        else added.surround.set (index);
    }
    return added;
}
}

UpmixTargets upmixTargets (OutputLayout source, OutputLayout destination) noexcept
{
    const auto added = additions (source, destination);
    return { added.centre, added.surround.any(), added.height.any() };
}

bool canUpmix (OutputLayout source, OutputLayout destination) noexcept
{
    const auto target = upmixTargets (source, destination);
    return target.center || target.surround || target.height;
}

bool canUpmix (const Monitor& monitor, OutputLayout destination) noexcept
{
    return (monitor.input == Input::stereo || monitor.input == Input::surround)
        && canUpmix (monitor.layout, destination);
}

void Upmixer::prepare (OutputLayout destination, double rate)
{
    const auto bus = toAudioChannelSet (destination);
    front = { speaker (bus, Set::left), speaker (bus, Set::right) };
    surround = { speaker (bus, Set::leftSurround), speaker (bus, Set::rightSurround) };
    rear = { speaker (bus, Set::leftSurroundRear), speaker (bus, Set::rightSurroundRear) };
    centre = speaker (bus, Set::centre);
    plans.clear();
    for (const auto source : supportedSources)
    {
        const auto added = additions (source, destination);
        if (added.surround.none() && added.height.none()) continue;
        auto& plan = plans.emplace_back (Plan { source, {} });
        for (int ch = 0; ch < bus.size(); ++ch)
        {
            const auto index = static_cast<size_t> (ch);
            const bool upper = added.height[index];
            if (! upper && ! added.surround[index]) continue;
            const auto role = bus.getTypeOfChannel (ch);
            const auto direction = speakerPosition (role);
            const auto angle = std::abs (direction.azimuth);
            const bool right = direction.azimuth > 0;
            // Interpolate the donors at 30, 90 and 135 degrees. A later arrival
            // for the upper ring keeps the direct image on the original bed.
            const double seconds = .003 + .00007 * angle + (upper ? .0021 : 0) + (right ? .0009 : 0);
            plan.sends.push_back ({ ch, right ? 1u : 0u, role == Set::centreSurround, upper,
                                    std::clamp ((90.f - angle) / 60.f, 0.f, 1.f),
                                    std::clamp ((angle - 90.f) / 45.f, 0.f, 1.f),
                                    static_cast<float> (std::round (rate * seconds)),
                                    static_cast<float> (std::round (rate * (.0021 + .00017 * ch))) });
        }
        // Spread a fixed ambience power budget across the added speakers.
        plan.gain = std::min (.32f, .45f * std::sqrt (2.f / static_cast<float> (plan.sends.size())));
    }
    const juce::dsp::ProcessSpec spec { rate, 1, static_cast<uint32_t> (bus.size()) };
    highpass.prepare (spec);
    highpass.setType (juce::dsp::FirstOrderTPTFilterType::highpass);
    highpass.setCutoffFrequency (150.f);
    delay.setMaximumDelayInSamples (static_cast<int> (std::ceil (rate * .020)));
    diffuser.setMaximumDelayInSamples (static_cast<int> (std::ceil (rate * .005)));
    delay.prepare (spec);
    diffuser.prepare (spec);
    averaging = static_cast<float> (1. - std::exp (-1. / (.025 * rate)));
    for (auto* gain : { &mix, &centreGain, &surroundGain, &heightGain }) gain->reset (rate, .01);
    diffusion.reset (rate, .03);
    reset();
}

void Upmixer::clearHistory() noexcept
{
    midPower = sidePower = 0;
    highpass.reset();
    delay.reset();
    diffuser.reset();
}

void Upmixer::reset() noexcept
{
    if (mix.getCurrentValue() > 0) clearHistory();
    mix.setCurrentAndTargetValue (0);
    current = OutputLayout::mono;
}

void Upmixer::process (juce::AudioBuffer<float>& buffer, int start, int count, OutputLayout source,
                       const Parameters& settings) noexcept
{
    const bool stereo = source == OutputLayout::stereo;
    const bool enabled = settings.upmix && (! stereo || ! movable (settings.mode));
    const float amount = enabled ? settings.upmixAmount : 0.f;
    const bool fresh = source != current || mix.getCurrentValue() <= 0;
    if (source != current)
    {
        reset();
        current = source;
        mix.setCurrentAndTargetValue (amount);
    }
    mix.setTargetValue (amount);
    if (amount <= 0 && ! mix.isSmoothing()) return;
    const auto plan = std::find_if (plans.begin(), plans.end(), [source] (const Plan& p) { return p.source == source; });
    if (plan == plans.end()) return;

    const auto target = [fresh] (juce::SmoothedValue<float>& value, float next)
    {
        if (fresh) value.setCurrentAndTargetValue (next);
        else value.setTargetValue (next);
    };
    target (centreGain, settings.upmixCenter);
    target (surroundGain, settings.upmixSurround);
    target (heightGain, settings.upmixHeight);
    target (diffusion, .9f * settings.upmixAmbience);

    const juce::ScopedNoDenormals noDenormals;
    auto* const* pcm = buffer.getArrayOfWritePointers();
    for (int i = start; i < start + count; ++i)
    {
        const float wet = mix.getNextValue();
        if (wet <= 0) { clearHistory(); break; }
        const float centreLevel = centreGain.getNextValue();
        const float horizontal = surroundGain.getNextValue();
        const float upper = heightGain.getNextValue();
        const float feedback = diffusion.getNextValue();
        auto& left = pcm[front[0]][i];
        auto& right = pcm[front[1]][i];
        const float mid = .5f * (left + right), side = .5f * (left - right);
        midPower += averaging * (mid * mid - midPower);
        sidePower += averaging * (side * side - sidePower);
        // Normalised positive cross-power rejects hard-panned and antiphase material.
        const float shared = std::max (0.f, midPower - sidePower) / (midPower + sidePower + 1.e-15f);
        const std::array fronts { left - shared * mid, right - shared * mid };
        if (stereo && centre >= 0)
        {
            const float gain = centreLevel * shared * wet;
            const float reduction = mid * (1.f - std::sqrt (1.f - .5f * gain * gain));
            left -= reduction;
            right -= reduction;
            pcm[centre][i] = gain * mid;
        }
        const auto sides = stereo ? std::array { .8f * fronts[0] - .2f * fronts[1], .8f * fronts[1] - .2f * fronts[0] }
                                  : std::array { pcm[surround[0]][i], pcm[surround[1]][i] };
        const auto backs = source == OutputLayout::sevenOne ? std::array { pcm[rear[0]][i], pcm[rear[1]][i] } : sides;
        for (const auto& send : plan->sends)
        {
            const auto s = send.side;
            const auto ch = send.output;
            const float input = send.backCentre ? .5f * (backs[0] + backs[1])
                : sides[s] + send.front * (fronts[s] - sides[s]) + send.rear * (backs[s] - sides[s]);
            delay.pushSample (ch, highpass.processSample (ch, input));
            const float early = delay.popSample (ch, send.delay);
            // Zero feedback gives one delayed arrival. Higher values extend the all-pass tail.
            const float diffuse = diffuser.popSample (ch, send.diffusion) - feedback * early;
            diffuser.pushSample (ch, early + feedback * diffuse);
            pcm[ch][i] = wet * plan->gain * (send.upper ? upper : horizontal) * diffuse;
        }
    }
}
}
