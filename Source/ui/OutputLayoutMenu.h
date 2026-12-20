#pragma once

#include "audio/AppleSpatialMixer.h"
#include "audio/MonitorMode.h"
#include <juce_gui_basics/juce_gui_basics.h>

inline juce::String monitoringChoiceName (MonitorMode mode)
{
    switch (mode)
    {
        case MonitorMode::speakers: return "Direct output";
        case MonitorMode::before: return monitorModeDisplayName (mode);
        case MonitorMode::binaural: return juce::String::fromUTF8 ("Mix → HRTF");
        case MonitorMode::apple: return juce::String::fromUTF8 ("Mix → Apple");
    }
    return {};
}

inline juce::String monitoringDescription (MonitorMode mode)
{
    switch (mode)
    {
        case MonitorMode::speakers: return "Send the mix directly to the built-in speakers or external outputs.";
        case MonitorMode::before: return "Render for headphones first. Mixer and Master plug-ins process two channels.";
        case MonitorMode::binaural: return "Mix the channels first. Moonwake HRTF renders the Master output for headphones.";
        case MonitorMode::apple: return "Mix the channels first. Apple renders the Master output with fixed speaker positions.";
    }
    return {};
}

inline void addMonitoringChoices (juce::PopupMenu& menu, OutputLayout mix, MonitorMode selected,
                                  int availableChannels, int firstId, bool bypassed = false,
                                  bool hardwareInput = false)
{
    for (const auto mode : { MonitorMode::speakers, MonitorMode::before, MonitorMode::binaural, MonitorMode::apple })
    {
        if (mode == MonitorMode::speakers) menu.addSectionHeader ("Built-in or external speakers");
        if (mode == MonitorMode::before) menu.addSectionHeader ("Headphones");
        const int required = getChannelCount (deviceLayoutFor (mix, mode));
        auto label = monitoringChoiceName (mode);
        juce::String reason;
        if (mode == MonitorMode::apple && ! AppleSpatialMixer::available()) reason = "unavailable";
        else if (mode == MonitorMode::before && hardwareInput) reason = "hardware inputs must be mixed first";
        else if (availableChannels < required)
        {
            if (mode == MonitorMode::speakers && availableChannels > 0)
                reason << "select a mix with up to " << availableChannels << " channels";
            else
                reason << "requires " << required << " outputs";
        }
        if (reason.isNotEmpty()) label << " (" << reason << ")";
        else if (mode == selected && bypassed && mode != MonitorMode::speakers)
            label << " (off)";
        menu.addItem (firstId + static_cast<int> (mode), label, reason.isEmpty(), mode == selected);
    }
}

// Keep an open menu and its pending selection intact while device capabilities stay the same.
inline bool updateOutputLayoutMenu (juce::ComboBox& menu, int availableChannels,
                                    const char* channelUnit)
{
    int itemIndex = 0;
    bool changed = false;
    for (const auto& layout : outputLayouts())
        if (layout.channels.size() <= availableChannels)
        {
            changed |= menu.getItemId (itemIndex) != static_cast<int> (layout.layout) + 1;
            ++itemIndex;
        }
    if (! changed && itemIndex == menu.getNumItems()) return false;

    menu.hidePopup();
    menu.clear (juce::dontSendNotification);
    for (const auto& layout : outputLayouts())
        if (layout.channels.size() <= availableChannels)
            menu.addItem (juce::String (layout.name) + " / " + juce::String (layout.channels.size())
                              + " " + channelUnit,
                          static_cast<int> (layout.layout) + 1);
    if (availableChannels >= 2 && availableChannels < maximumOutputChannels)
    {
        menu.addSeparator();
        menu.addSectionHeading ("More layouts with headphone monitoring");
    }
    return true;
}
