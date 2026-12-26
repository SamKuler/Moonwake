#pragma once

#include "audio/ConsoleState.h"
#include "i18n/TranslationManager.h"

inline juce::String consoleChannelDisplayName (const ConsoleChannelState& channel)
{
    // A user-created bus named "Master" must keep its original name.
    if (channel.kind == ConsoleChannelKind::master && channel.name == "Master")
        return I18n::tr ("studio.master");
    return channel.name;
}
