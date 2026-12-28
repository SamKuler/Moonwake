#pragma once

#include "ui/SkinMenu.h"

namespace PlaylistUpdateMenu
{
inline void show (juce::Component& anchor, const juce::String& name, std::function<void (bool keepCopy)> confirm)
{
    juce::PopupMenu menu;
    menu.addSectionHeader (name);
    menu.addSectionHeader ("Use the tracks and order from the source?");
    menu.addSectionHeader ("This replaces local edits and clears the undo history.");
    menu.addItem (1, "Cancel");
    menu.addItem (2, "Keep a copy and update");
    menu.addItem (3, "Replace tracks");
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&anchor),
        [safe = juce::Component::SafePointer<juce::Component> (&anchor), callback = std::move (confirm)] (int result)
        {
            if (safe && safe->isShowing() && (result == 2 || result == 3)) callback (result == 2);
        });
}
}
