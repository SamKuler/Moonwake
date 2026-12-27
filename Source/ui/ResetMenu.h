#pragma once

#include "i18n/TranslationManager.h"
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

inline void addLyricsClear (juce::PopupMenu& menu, bool systemAudio, int action)
{
    juce::PopupMenu confirm;
    confirm.addItem (action, I18n::tr ("player.confirmClearLyricsCopies"));
    menu.addSubMenu (systemAudio ? I18n::tr ("player.clearSavedLyricsForThisSong")
                                 : I18n::tr ("player.useAutomaticLyrics"), std::move (confirm));
}
}
