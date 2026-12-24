#pragma once

#include "audio/ConsoleState.h"
#include <juce_graphics/juce_graphics.h>

namespace ConsoleLayout
{
constexpr int tabWidth = 288;
constexpr int toolbarHeight = 32;
constexpr int sideHeader = 38;

// A rack occupies the same row in every channel, including channels with no effects.
struct StripRows
{
    static int tilesPerRow (int wellWidth)
    {
        return juce::jmax (2, (wellWidth - 3) / (wellWidth < 56 ? 22 : 25));
    }

    StripRows (juce::Rectangle<int> area, const ConsoleState& state, bool loudness, bool tiles,
               int stripWidth, int masterWidth, OutputLayout layout)
    {
        const bool small = area.getHeight() < 560;
        const bool compact = area.getHeight() < 480;
        const int routeHeight = compact ? 22 : small ? 26 : 28;
        slotHeight = tiles ? 21 : small ? 20 : 22;
        bool preSend = false, postSend = false, hasAux = false;
        int needed = 0;
        const auto speakers = toAudioChannelSet (layout);
        for (const auto& channel : state.channels)
        {
            if (channel.kind == ConsoleChannelKind::speaker && speakers.getChannelIndexForType (channel.speaker) < 0)
                continue;
            hasAux |= channel.kind == ConsoleChannelKind::virtualBus && channel.role == ConsoleBusRole::aux;
            for (const auto& send : channel.sends)
            {
                preSend |= send.tap == ConsoleSendTap::preFader;
                postSend |= send.tap == ConsoleSendTap::postFader;
            }

            const int well = channel.kind == ConsoleChannelKind::master ? masterWidth - 16
                                                                       : stripWidth - (stripWidth < 66 ? 8 : 12);
            const int slots = channel.inserts.size();
            needed = juce::jmax (needed, tiles ? 1 + slots / tilesPerRow (well) : slots);
        }

        header = area.removeFromTop (compact ? 36 : small ? 38 : 42);
        if (state.showPreRack) pre = area.removeFromTop (routeHeight);
        if (state.showRoutingRack) output = area.removeFromBottom (compact ? 24 : small ? 28 : 30);
        if (state.showSendsRack && postSend) post = area.removeFromBottom (routeHeight);
        switches = area.removeFromBottom (compact ? 26 : small ? 30 : 34);
        values = area.removeFromBottom (compact ? 22 : small ? 24 : 26);

        const int eqHeight = state.showEqMiniRack ? (compact ? 30 : small ? 38 : 44) : 0;
        showPreSend = state.showSendsRack && (preSend || (hasAux && ! postSend));
        const int sendHeight = loudness ? 38 : showPreSend ? routeHeight : 0;
        if (state.showInsertsRack)
        {
            // Keep the fader usable even when a long chain is loaded on a different page.
            const int room = area.getHeight() - eqHeight - sendHeight - (small ? 150 : 176);
            depth = tiles ? juce::jlimit (2, 3, needed)
                          : juce::jlimit (3, juce::jmax (3, (room - 8) / slotHeight - 1), needed);
            inserts = area.removeFromTop (tiles ? depth * slotHeight + 9 : (depth + 1) * slotHeight + 8);
        }
        if (eqHeight > 0) eq = area.removeFromTop (eqHeight);
        if (sendHeight > 0) sends = area.removeFromTop (sendHeight);
        fader = area;
    }

    bool showPreSend = false;
    int slotHeight = 0, depth = 0;
    juce::Rectangle<int> header, pre, inserts, eq, sends, fader, values, switches, post, output;
};
constexpr int compactHeader = 30;
constexpr int rackPadding = 4;
constexpr int compactRack = 66;
constexpr int rackRow = compactRack + rackPadding * 2;
}
