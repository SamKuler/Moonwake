#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace ResetMenu
{
inline void add (juce::PopupMenu& menu, const juce::String& title, bool enabled,
                 std::function<void()> apply, const juce::String& confirmation = {})
{
    if (! enabled || confirmation.isEmpty())
    {
        menu.addItem (title, enabled, false, std::move (apply));
        return;
    }

    juce::PopupMenu confirm;
    confirm.addItem (confirmation, std::move (apply));
    menu.addSubMenu (title, std::move (confirm));
}
}
