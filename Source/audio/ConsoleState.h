#pragma once

#include "audio/OutputCalibration.h"
#include "plugins/EffectChainState.h"
#include <juce_graphics/juce_graphics.h>

using ConsoleChannelId = juce::String;
enum class ConsoleChannelKind { speaker, virtualBus, master };
enum class ConsoleBusFormat { mono, stereo, outputLayout };
enum class ConsoleBusRole { group, aux };
enum class ConsoleSendTap { preFader, postFader };
enum class ConsoleVuTap { preFx, preFader, postFader };

struct ConsoleSendState
{
    juce::String id;
    ConsoleChannelId targetChannelId;
    float gainDb = -60.0f;
    ConsoleSendTap tap = ConsoleSendTap::postFader;
    bool enabled = true;
    int targetSlot = -1;
    float pan = 0.0f;
    int targetRightSlot = -1; // Optional second logical output for a custom speaker pair.
};

struct ConsoleOutputRouteState
{
    ConsoleChannelId targetChannelId = "master";
    int targetSlot = -1;
    float pan = 0.0f;
    int targetRightSlot = -1;
};

struct ConsoleChannelState
{
    ConsoleChannelId id;
    ConsoleChannelKind kind = ConsoleChannelKind::virtualBus;
    juce::String name;
    juce::Colour colour;
    ConsoleBusFormat busFormat = ConsoleBusFormat::stereo;
    ConsoleBusRole role = ConsoleBusRole::group;
    juce::AudioChannelSet::ChannelType speaker = juce::AudioChannelSet::unknown;
    float trimDb = 0.0f;
    bool polarityInverted = false;
    EffectChainState inserts;
    OutputEqualizer equalizer;
    std::vector<ConsoleSendState> sends;
    ConsoleOutputRouteState outputRoute;
    float faderDb = 0.0f;
    bool muted = false;
    bool solo = false;
    bool soloSafe = false;
};

struct ConsoleState
{
    int schemaVersion = 2;
    std::vector<ConsoleChannelState> channels;
    ConsoleChannelId selectedChannelId = "master";
    bool inspectorExpanded = true;
    bool showPreRack = true;
    bool showEqMiniRack = true;
    bool showInsertsRack = true;
    bool showSendsRack = true;
    bool showRoutingRack = true;

    ConsoleChannelState* findChannel (const ConsoleChannelId&);
    const ConsoleChannelState* findChannel (const ConsoleChannelId&) const;
};

inline constexpr int maximumConsoleVirtualChannels = 16;
inline constexpr int maximumConsoleSends = 8;
[[nodiscard]] ConsoleState makeDefaultConsoleState();
[[nodiscard]] ConsoleChannelId consoleSpeakerId (juce::AudioChannelSet::ChannelType);
[[nodiscard]] int consoleChannelWidth (const ConsoleChannelState&, OutputLayout);
[[nodiscard]] juce::Result validateConsoleState (const ConsoleState&, OutputLayout);
void ensureConsoleSpeakersForLayout (ConsoleState&, OutputLayout);

// Layout-width routes can retain a logical speaker across changes in device channel order.
// Raw nonnegative indices and -1 (automatic) remain valid editing inputs.
void anchorConsoleRoutes (ConsoleState&, OutputLayout);
[[nodiscard]] int resolveConsoleSlot (int slot, OutputLayout);
