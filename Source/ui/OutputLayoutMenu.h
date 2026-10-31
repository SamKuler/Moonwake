#pragma once

#include "audio/OutputLayout.h"
#include <juce_gui_basics/juce_gui_basics.h>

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
    return true;
}
