#include "VirtualSpeakers.h"
#include "SpatialHeadphones.h"
#include "SpatialSpeakers.h"

namespace Spatial
{
namespace
{
constexpr LayoutChoice selections[] {
    { Layout::stereo, OutputLayout::stereo },
    { Layout::twoOne, OutputLayout::twoOne },
    { Layout::lcr, OutputLayout::lcr },
    { Layout::quad, OutputLayout::quad },
    { Layout::fiveZero, OutputLayout::fiveZero },
    { Layout::fiveOne, OutputLayout::fiveOne },
    { Layout::fiveOneTwo, OutputLayout::fiveOneTwo },
    { Layout::fiveOneFour, OutputLayout::fiveOneFour },
    { Layout::sixOne, OutputLayout::sixOne },
    { Layout::sevenZero, OutputLayout::sevenZero },
    { Layout::sevenOne, OutputLayout::sevenOne },
    { Layout::sevenOneTwo, OutputLayout::sevenOneTwo },
    { Layout::sevenOneFour, OutputLayout::sevenOneFour },
    { Layout::sevenOneSix, OutputLayout::sevenOneSix },
    { Layout::nineOneFour, OutputLayout::nineOneFour },
    { Layout::nineOneSix, OutputLayout::nineOneSix }
};
}

std::span<const LayoutChoice> virtualLayouts() noexcept { return selections; }

OutputLayout virtualLayout (OutputLayout source, Layout choice) noexcept
{
    for (const auto& selection : selections)
        if (selection.choice == choice) return selection.target;
    return source;
}

void VirtualSpeakers::prepare()
{
    const auto layouts = outputLayouts();
    destinations.resize (layouts.size());
    for (const auto& layout : layouts)
    {
        auto& plan = destinations[static_cast<size_t> (layout.layout)];
        plan.channels = layout.channels.size();
        plan.lfe = layout.channels.getChannelIndexForType (juce::AudioChannelSet::LFE);
    }

    for (const auto& selection : selections)
    {
        auto& destination = destinations[static_cast<size_t> (selection.target)];
        destination.from.resize (layouts.size());
        const auto channels = toAudioChannelSet (selection.target);
        Speakers speakers;
        speakers.prepare (channels);
        juce::AudioBuffer<float> image (channels.size(), 1);

        for (const auto& source : layouts)
        {
            if (source.layout == selection.target) continue;
            auto& routes = destination.from[static_cast<size_t> (source.layout)];
            routes.clear();
            for (int input = 0; input < source.channels.size(); ++input)
            {
                const auto type = source.channels.getTypeOfChannel (input);
                if (const auto exact = channels.getChannelIndexForType (type); exact >= 0)
                {
                    routes.push_back ({ input, exact, 1.0f });
                    continue;
                }
                if (type == juce::AudioChannelSet::LFE) continue;

                // Capture one unit-power VBAP image without a ramp from the previous speaker.
                constexpr float impulse = 1.0f;
                const auto p = speakerPosition (type);
                speakers.reset();
                image.clear();
                speakers.render (0, &impulse, 1, p.azimuth, p.elevation, image.getArrayOfWritePointers());
                for (int output = 0; output < channels.size(); ++output)
                    if (const auto gain = image.getSample (output, 0); gain > 0.0f)
                        routes.push_back ({ input, output, gain });
            }
        }
    }
}

const float* VirtualSpeakers::route (OutputLayout source, OutputLayout target, const float* const* inputs,
                                     float* const* outputs, int count) const noexcept
{
    using Ops = juce::FloatVectorOperations;
    const auto& destination = destinations[static_cast<size_t> (target)];
    if (source == target)
    {
        for (int ch = 0; ch < destination.channels; ++ch)
            Ops::copy (outputs[ch], inputs[ch], count);
        return nullptr;
    }

    for (int ch = 0; ch < destination.channels; ++ch)
        Ops::clear (outputs[ch], count);
    for (const auto& path : destination.from[static_cast<size_t> (source)])
        Ops::addWithMultiply (outputs[path.output], inputs[path.input], path.gain, count);
    const int lfe = destinations[static_cast<size_t> (source)].lfe;
    return destination.lfe < 0 && lfe >= 0 ? inputs[lfe] : nullptr;
}
}
