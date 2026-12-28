#pragma once

#include "audio/ConsoleState.h"
#include "i18n/TranslationManager.h"
#include <algorithm>

inline juce::String consoleChannelDisplayName (const ConsoleChannelState& channel)
{
    // A user-created bus named "Master" must keep its original name.
    if (channel.kind == ConsoleChannelKind::master && channel.name == "Master")
        return I18n::tr ("studio.master");
    return channel.name;
}

// A translated master name may coincide with a user bus. Qualify destinations
// only in the display layer, leaving the editable names and routing IDs intact.
inline juce::String consoleChannelTargetName (const ConsoleState& state, const ConsoleChannelState& channel)
{
    const auto name = consoleChannelDisplayName (channel);
    int matches = 0, sameKind = 0, ordinal = 0;
    for (const auto& other : state.channels)
    {
        if (consoleChannelDisplayName (other) != name) continue;
        ++matches;
        if (other.kind == channel.kind) ++sameKind;
        if (other.id == channel.id) ordinal = sameKind;
    }
    if (matches < 2) return name;
    auto role = channel.kind == ConsoleChannelKind::master ? I18n::tr ("studio.masterOutput")
              : channel.kind == ConsoleChannelKind::speaker ? I18n::tr ("studio.speaker")
                                                           : I18n::tr ("studio.virtualBus");
    if (sameKind > 1) role += " " + juce::String (ordinal);
    const auto qualified = role + juce::String::fromUTF8 (" · ") + name;
    auto result = qualified;
    for (int n = 2; std::any_of (state.channels.begin(), state.channels.end(),
            [&] (const auto& other) { return consoleChannelDisplayName (other) == result; }); ++n)
        result = qualified + " (" + juce::String (n) + ")";
    return result;
}

inline juce::String consoleInsertPowerTitle (const EffectSlotState& slot, bool globalBypass)
{
    if (globalBypass)
        return I18n::format ("studio.enableAndEndGlobalBypass", {{ "name", slot.pluginName }});
    return (slot.bypassed ? I18n::tr ("studio.enable") : I18n::tr ("studio.bypass")) + slot.pluginName;
}
