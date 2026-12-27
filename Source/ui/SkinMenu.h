#pragma once

#include "skin/PlayerComponentCatalog.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace SkinMenu
{
inline std::unique_ptr<juce::Drawable> icon (juce::StringRef name)
{
    if (name.isEmpty()) return {};
    const auto path = PlayerComponentCatalog::fallbackIconPath (name);
    jassert (path != nullptr);
    if (! path) return {};
    auto image = std::make_unique<juce::DrawablePath>();
    image->setName (name);
    image->setPath (*path);
    image->setFill (juce::Colours::transparentBlack);
    image->setStrokeFill (juce::Colours::black);
    image->setStrokeType (juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    return image;
}

inline juce::PopupMenu::Item item (juce::StringRef glyph, juce::String title)
{
    return juce::PopupMenu::Item (std::move (title)).setImage (icon (glyph));
}

inline void add (juce::PopupMenu& menu, juce::StringRef glyph, int id, juce::String title,
                 bool enabled = true, bool checked = false)
{
    menu.addItem (id, std::move (title), enabled, checked, icon (glyph));
}

inline void add (juce::PopupMenu& menu, juce::StringRef glyph, juce::String title,
                 bool enabled, bool checked, std::function<void()> action)
{
    menu.addItem (item (glyph, std::move (title)).setEnabled (enabled).setTicked (checked).setAction (std::move (action)));
}

inline void add (juce::PopupMenu& menu, juce::StringRef glyph, juce::String title, std::function<void()> action)
{
    add (menu, glyph, std::move (title), true, false, std::move (action));
}

inline void subMenu (juce::PopupMenu& menu, juce::StringRef glyph, juce::String title,
                     juce::PopupMenu children, bool enabled = true)
{
    menu.addSubMenu (std::move (title), std::move (children), enabled, icon (glyph));
}

// JUCE copies each level and paints rows independently. Empty drawables keep
// the leading column aligned without changing menu labels, IDs or callbacks.
inline void alignColumns (juce::PopupMenu& menu)
{
    bool leading = false;
    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
    {
        auto& row = it.getItem();
        if (row.subMenu) alignColumns (*row.subMenu);
        leading |= row.isTicked || row.image != nullptr;
    }
    if (! leading) return;
    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
    {
        auto& row = it.getItem();
        if (! row.image && ! row.isTicked && ! row.isSeparator && ! row.isSectionHeader)
            row.image = std::make_unique<juce::DrawablePath>();
    }
}

// JUCE uses the target for placement. A root popup must also inherit its
// renderer explicitly; nested menus then inherit from their parent window.
inline void show (juce::PopupMenu menu, const juce::PopupMenu::Options& options,
                  std::function<void (int)> onResult = {})
{
    auto* anchor = options.getTargetComponent();
    jassert (anchor != nullptr);
    if (anchor == nullptr) return;
    alignColumns (menu);
    menu.setLookAndFeel (&anchor->getLookAndFeel());
    if (onResult) menu.showMenuAsync (options, std::move (onResult));
    else menu.showMenuAsync (options);
}
}
