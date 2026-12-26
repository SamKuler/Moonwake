#pragma once

#include "audio/ConsoleState.h"
#include "skin/SkinTokenStore.h"
#include "JuceSkinAdapter.h"
#include <juce_graphics/juce_graphics.h>

namespace ConsoleLayout
{
inline constexpr std::array busFormats { ConsoleBusFormat::mono, ConsoleBusFormat::stereo, ConsoleBusFormat::outputLayout };

inline juce::String busFormatName (ConsoleBusFormat format, OutputLayout layout)
{
    if (format == ConsoleBusFormat::mono) return "Mono (1 ch, fixed)";
    if (format == ConsoleBusFormat::stereo) return "Stereo (2 ch, fixed)";
    return "Match Layout (" + outputLayoutDisplayName (layout) + ", " + juce::String (getChannelCount (layout)) + " ch)";
}

constexpr int tabWidth = 288;
constexpr int toolbarHeight = 32;
constexpr int sideHeader = 38;

struct StripMetrics
{
    explicit StripMetrics (const juce::Component& mixer)
    {
        if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&mixer.getLookAndFeel()))
            tokens = skin->tokensFor (mixer, SkinRenderTarget::channelMixer);
    }

    int pixels (const char* key, int fallback, int minimum, int maximum) const
    {
        if (tokens)
            if (const auto* value = tokens->find<double> (juce::String ("metrics.console.") + key))
                return juce::roundToInt (juce::jlimit<double> (minimum, maximum, *value));
        return fallback;
    }

    float opacity (const char* key, float fallback) const
    {
        if (tokens)
            if (const auto* value = tokens->find<double> (juce::String ("metrics.console.") + key))
                return static_cast<float> (juce::jlimit (0.0, 1.0, *value));
        return fallback;
    }

    const SkinTokenStore* tokens = nullptr;
};

// A rack occupies the same row in every channel, including channels with no effects.
struct StripRows
{
    static int tilesPerRow (int wellWidth)
    {
        return juce::jmax (2, (wellWidth - 3) / (wellWidth < 56 ? 22 : 25));
    }

    StripRows (juce::Rectangle<int> area, const ConsoleState& state, bool loudness, bool tiles,
               int stripWidth, int masterWidth, OutputLayout layout, const StripMetrics& metrics)
    {
        const bool small = area.getHeight() < 560;
        const bool compact = area.getHeight() < 480;
        const int routeHeight = metrics.pixels ("routeHeight", compact ? 22 : small ? 26 : 28, 22, 32);
        slotHeight = tiles ? metrics.pixels ("tileHeight", 21, 21, 26)
                           : metrics.pixels ("insertHeight", small ? 20 : 22, 20, 26);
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

        header = area.removeFromTop (metrics.pixels ("headerHeight", compact ? 36 : small ? 38 : 42, 36, 46));
        if (state.showPreRack) pre = area.removeFromTop (routeHeight);
        if (state.showRoutingRack) output = area.removeFromBottom (compact ? 24 : small ? 28 : 30);
        if (state.showSendsRack && postSend) post = area.removeFromBottom (routeHeight);
        switches = area.removeFromBottom (metrics.pixels ("switchHeight", compact ? 26 : small ? 30 : 34, 26, 36));
        values = area.removeFromBottom (metrics.pixels ("valueHeight", compact ? 22 : small ? 24 : 26, 22, 30));

        const int eqHeight = state.showEqMiniRack ? metrics.pixels ("eqHeight", compact ? 30 : small ? 38 : 44, 30, 52) : 0;
        showPreSend = state.showSendsRack && (preSend || (hasAux && ! postSend));
        const int sendHeight = loudness ? 38 : showPreSend ? routeHeight : 0;
        if (state.showInsertsRack)
        {
            // Keep the fader usable even when a long chain is loaded on a different page.
            const int available = area.getHeight() - eqHeight - sendHeight;
            const int room = available - (small ? 150 : 176);
            // Keep the add and overflow actions in reach at the smallest overview height.
            const int minRows = juce::jlimit (1, 3, (available - 100 - 8) / slotHeight - 1);
            depth = tiles ? juce::jlimit (2, 3, needed)
                          : juce::jlimit (minRows, juce::jmax (minRows, (room - 8) / slotHeight - 1), needed);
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
