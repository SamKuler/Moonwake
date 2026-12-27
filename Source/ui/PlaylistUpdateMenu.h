#pragma once

#include "i18n/TranslationManager.h"
#include "ui/SkinMenu.h"

namespace PlaylistUpdateMenu
{
inline void show (juce::Component& anchor, const juce::String& name, std::function<void (bool keepCopy)> confirm)
{
    juce::PopupMenu menu;
    menu.addSectionHeader (name);
    menu.addSectionHeader (I18n::tr ("library.replacePlaylistOrderWarning"));
    menu.addSectionHeader (I18n::tr ("library.playlistEditLossWarning"));
    menu.addItem (1, I18n::tr ("library.cancel"));
    menu.addItem (2, I18n::tr ("library.copyThenUpdatePlaylist"));
    menu.addItem (3, I18n::tr ("library.replacePlaylistTracks"));
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&anchor),
        [safe = juce::Component::SafePointer<juce::Component> (&anchor), callback = std::move (confirm)] (int result)
        {
            if (safe && safe->isShowing() && (result == 2 || result == 3)) callback (result == 2);
        });
}
}
