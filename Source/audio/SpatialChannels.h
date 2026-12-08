#pragma once

#include "OutputLayout.h"

namespace Spatial
{
// WAVE can declare BL/BR and SL/SR together, whereas JUCE uses Lrs/Rrs
// for the rear pair in its canonical 7.x layouts. Map identities before sorting.
inline auto speakerRole (const juce::AudioChannelSet& set, juce::AudioChannelSet::ChannelType type)
{
    using C = juce::AudioChannelSet;
    if (set.getChannelIndexForType (C::leftSurroundSide) >= 0)
    {
        if (set.getChannelIndexForType (C::leftSurround) >= 0)
        {
            if (type == C::leftSurround) return C::leftSurroundRear;
            if (type == C::rightSurround) return C::rightSurroundRear;
        }
        else if (set.getChannelIndexForType (C::leftSurroundRear) < 0)
        {
            if (type == C::leftSurroundSide) return C::leftSurround;
            if (type == C::rightSurroundSide) return C::rightSurround;
        }
    }
    return type;
}

inline const OutputLayoutDescription* speakerLayout (const juce::AudioChannelSet& input)
{
    if (input.size() <= 2 || input.size() > maximumOutputChannels || input.isDiscreteLayout()) return nullptr;
    juce::AudioChannelSet canonical;
    for (auto ch : input.getChannelTypes()) canonical.addChannel (speakerRole (input, ch));
    for (const auto& item : outputLayouts())
        if (item.channels.size() == input.size() && item.channels == canonical) return &item;
    return nullptr;
}
}
