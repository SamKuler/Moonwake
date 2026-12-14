#pragma once

#include "audio/OutputLayout.h"

#include <array>

// Front is at the top. Positions are schematic so adjacent speakers remain
// distinct even in the compact console. Indexing follows the device buffer.
struct SpeakerMeterLayout
{
    struct Speaker
    {
        float x = 0.5f, y = 0.5f;
        int bankRow = 0, bankIndex = 0, bankCount = 1;
    };
    std::array<Speaker, maximumOutputChannels> speakers {};
    int bankRows = 1;

    explicit SpeakerMeterLayout (const juce::Array<juce::AudioChannelSet::ChannelType>& channels)
    {
        using C = juce::AudioChannelSet;
        const bool rearCentre = channels.indexOf (C::centreSurround) >= 0;
        const bool wide = channels.indexOf (C::wideLeft) >= 0;
        std::array<int, 2> counts {};
        const auto place = [&] (C::ChannelType type, float x, float y, int row = 0)
        {
            const auto index = channels.indexOf (type);
            if (index >= 0)
                speakers[static_cast<size_t> (index)] = { x, y, row, counts[static_cast<size_t> (row)]++ };
        };
        place (C::left, 0.22f, 0.0f);
        place (C::centre, 0.50f, 0.0f);
        place (C::right, 0.78f, 0.0f);
        place (C::wideLeft, 0.0f, 0.25f);
        place (C::wideRight, 1.0f, 0.25f);
        place (C::leftSurroundSide, 0.0f, wide ? 0.57f : 0.50f);
        place (C::rightSurroundSide, 1.0f, wide ? 0.57f : 0.50f);
        place (C::leftSurround, 0.06f, 0.83f);
        place (C::rightSurround, 0.94f, 0.83f);
        place (C::leftSurroundRear, 0.15f, 1.0f);
        place (C::centreSurround, 0.50f, 1.0f);
        place (C::rightSurroundRear, 0.85f, 1.0f);
        place (C::topFrontLeft, 0.30f, 0.25f, 1);
        place (C::topFrontRight, 0.70f, 0.25f, 1);
        place (C::topSideLeft, 0.30f, 0.50f, 1);
        place (C::topSideRight, 0.70f, 0.50f, 1);
        place (C::topRearLeft, 0.30f, 0.75f, 1);
        place (C::topRearRight, 0.70f, 0.75f, 1);
        bankRows = counts[1] > 0 ? 2 : 1;
        place (C::LFE, rearCentre ? 0.30f : 0.50f, 1.0f, bankRows - 1);
        jassert (counts[0] + counts[1] == channels.size());
        for (int i = 0; i < channels.size(); ++i)
        {
            auto& speaker = speakers[static_cast<size_t> (i)];
            speaker.bankCount = counts[static_cast<size_t> (speaker.bankRow)];
        }
    }
};
