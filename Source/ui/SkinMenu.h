#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace SkinMenu
{
// JUCE uses the target for placement. A root popup must also inherit its
// renderer explicitly; nested menus then inherit from their parent window.
inline void show (juce::PopupMenu menu, const juce::PopupMenu::Options& options,
                  std::function<void (int)> onResult = {})
{
    auto* anchor = options.getTargetComponent();
    jassert (anchor != nullptr);
    if (anchor == nullptr) return;
    menu.setLookAndFeel (&anchor->getLookAndFeel());
    if (onResult) menu.showMenuAsync (options, std::move (onResult));
    else menu.showMenuAsync (options);
}
}
