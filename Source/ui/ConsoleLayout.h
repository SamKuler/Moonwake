#pragma once

#include "audio/ConsoleState.h"
#include "i18n/AudioLabels.h"
#include "skin/SkinTokenStore.h"
#include "JuceSkinAdapter.h"
#include <juce_graphics/juce_graphics.h>

namespace ConsoleLayout
{
inline constexpr std::array busFormats { ConsoleBusFormat::mono, ConsoleBusFormat::stereo, ConsoleBusFormat::outputLayout };

inline juce::String busFormatName (ConsoleBusFormat format, OutputLayout layout)
{
    if (format == ConsoleBusFormat::mono) return I18n::tr ("studio.consoleMonoFixed");
    if (format == ConsoleBusFormat::stereo) return I18n::tr ("studio.consoleStereoFixed");
    return I18n::format ("studio.consoleMatchLayout", {{ "layout", localisedOutputLayoutName (layout) },
                                                        { "count", juce::String (getChannelCount (layout)) }});
}

constexpr int tabWidth = 288;
constexpr int toolbarHeight = 32;
constexpr int toolbarControlHeight = toolbarHeight - 4;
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

    int panelGap (int fallback = 8) const { return pixels ("panelGap", fallback, 0, 20); }
    float panelRadius (int fallback = 7) const { return static_cast<float> (pixels ("panelRadius", fallback, 0, 24)); }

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
    static constexpr int inlineSendWidth = 104;
    static constexpr int maxRackRows = 3;

    // The add action occupies the next cell, including in compact icon mode.
    static int rackRows (int items, int columns = 1)
    {
        return juce::jmin (maxRackRows, 1 + items / columns);
    }

    static int insertColumns (bool tiles, int width, bool master)
    {
        if (!tiles) return 1;
        const int well = width - (master ? 16 : width < 66 ? 8 : 12);
        return juce::jmax (2, (well - 3) / (well < 56 ? 22 : 25));
    }

    StripRows (juce::Rectangle<int> area, const ConsoleState& state, bool loudness, bool showVu, bool mapVisible, bool tiles,
               int stripWidth, int masterWidth, OutputLayout layout, const StripMetrics& metrics)
    {
        const bool small = area.getHeight() < 560;
        const bool compact = area.getHeight() < 480;
        const int routeHeight = metrics.pixels ("routeHeight", compact ? 22 : small ? 26 : 28, 22, 32);
        slotHeight = tiles ? metrics.pixels ("tileHeight", 21, 21, 26)
                           : metrics.pixels ("insertHeight", small ? 20 : 22, 20, 26);
        const bool stackedSends = stripWidth < inlineSendWidth;
        if (state.showSendsRack)
        {
            const int pitch = metrics.pixels ("sendHeight", compact ? 38 : 40, 38, 60);
            sendSlotHeight = stackedSends ? pitch - 4 : pitch / 2;
        }
        int sendHeight = loudness ? 38 : 0;
        int insertDepth = 0;
        const auto speakers = toAudioChannelSet (layout);
        for (const auto& channel : state.channels)
        {
            if (channel.kind == ConsoleChannelKind::speaker && speakers.getChannelIndexForType (channel.speaker) < 0)
                continue;
            const bool master = channel.kind == ConsoleChannelKind::master;
            if (sendSlotHeight && !master)
                sendHeight = juce::jmax (sendHeight, sendSlotHeight * rackRows (static_cast<int> (channel.sends.size())));
            const int columns = insertColumns (tiles, master ? masterWidth : stripWidth, master);
            insertDepth = juce::jmax (insertDepth, rackRows (channel.inserts.size(), columns));
        }

        header = area.removeFromTop (metrics.pixels ("headerHeight", compact ? 36 : small ? 38 : 42, 36, 46));
        if (state.showPreRack) pre = area.removeFromTop (routeHeight);
        if (state.showRoutingRack) output = area.removeFromBottom (compact ? 22 : small ? 28 : 30);
        switches = area.removeFromBottom (metrics.pixels ("switchHeight", compact ? 24 : small ? 30 : 34, 24, 36));
        values = area.removeFromBottom (metrics.pixels ("valueHeight", compact ? 22 : small ? 24 : 26, 22, 30));

        const int eqHeight = mapVisible ? 64 : state.showEqMiniRack ? metrics.pixels ("eqHeight", compact ? 24 : small ? 38 : 44, 24, 52) : 0;
        if (state.showInsertsRack) inserts = area.removeFromTop (insertDepth * slotHeight + 4);
        if (eqHeight > 0) eq = area.removeFromTop (eqHeight);
        if (sendHeight > 0) sends = area.removeFromTop (sendHeight);
        if (showVu)
        {
            // A stereo Master splits its strip between two dials on the same row.
            const int masterDialWidth = getChannelCount (layout) == 2 ? masterWidth / 2 : masterWidth;
            const int baseline = compact ? 48 : 56;
            const int preferred = juce::jlimit (baseline, compact ? 72 : 96, juce::jmin (stripWidth, masterDialWidth) / 2 + 16);
            const int available = juce::jmax (baseline, area.getHeight() - (compact ? 134 : 170));
            vu = area.removeFromTop (juce::jmin (preferred, available));
        }
        fader = area;
    }

    int slotHeight = 0, sendSlotHeight = 0;
    juce::Rectangle<int> header, pre, inserts, eq, sends, vu, fader, values, switches, output;
};
constexpr int compactHeader = 30;
constexpr int rackPadding = 4;
constexpr int compactRack = 66;
constexpr int rackRow = compactRack + rackPadding * 2;
}
