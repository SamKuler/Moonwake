#pragma once

#include "ui/SkinMenu.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace ResetMenu
{
inline void add (juce::PopupMenu& menu, const juce::String& title, bool enabled,
                 std::function<void()> apply, const juce::String& confirmation = {})
{
    if (! enabled || confirmation.isEmpty())
    {
        SkinMenu::add (menu, "reset", title, enabled, false, std::move (apply));
        return;
    }

    juce::PopupMenu confirm;
    SkinMenu::add (confirm, "reset", confirmation, std::move (apply));
    SkinMenu::subMenu (menu, "reset", title, std::move (confirm));
}
}
