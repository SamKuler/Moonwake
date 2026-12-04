#pragma once

#include "lyrics/LyricsAppearance.h"
#include <juce_data_structures/juce_data_structures.h>
#include <juce_graphics/juce_graphics.h>

struct DesktopLyricsPreferences
{
    bool open = false, locked = false, clickThrough = false, pinned = true;
    bool translation = true, romanization = false;
    int lines = 2;
    float opacity = 0.9f;
    LyricsAppearance appearance;
    juce::Rectangle<int> bounds;

    bool operator== (const DesktopLyricsPreferences& other) const
    {
        return open == other.open && locked == other.locked && clickThrough == other.clickThrough
            && pinned == other.pinned && translation == other.translation && romanization == other.romanization
            && lines == other.lines && juce::exactlyEqual (opacity, other.opacity)
            && appearance == other.appearance && bounds == other.bounds;
    }

    [[nodiscard]] juce::ValueTree toTree() const
    {
        juce::ValueTree tree ("DesktopLyrics");
        const auto put = [&] (const char* name, juce::var value) { tree.setProperty (name, value, nullptr); };
        put ("open", open);
        put ("locked", locked);
        put ("clickThrough", clickThrough);
        put ("pinned", pinned);
        put ("translation", translation);
        put ("romanization", romanization);
        put ("lines", lines);
        put ("opacity", opacity);
        put ("font", appearance.fontFamily);
        put ("size", appearance.textScale);
        put ("lineSpacing", appearance.lineSpacingScale);
        if (appearance.textSizePoints) put ("textSizePoints", *appearance.textSizePoints);
        if (appearance.lineGapPoints) put ("lineGapPoints", *appearance.lineGapPoints);
        put ("bounds", bounds.toString());
        return tree;
    }

    static DesktopLyricsPreferences fromTree (const juce::ValueTree& tree)
    {
        DesktopLyricsPreferences p;
        p.open = tree.getProperty ("open", p.open);
        p.locked = tree.getProperty ("locked", p.locked);
        p.clickThrough = tree.getProperty ("clickThrough", p.locked);
        p.pinned = tree.getProperty ("pinned", p.pinned);
        p.translation = tree.getProperty ("translation", p.translation);
        p.romanization = tree.getProperty ("romanization", p.romanization);
        p.lines = juce::jlimit (1, 3, static_cast<int> (tree.getProperty ("lines", p.lines)));
        const float alpha = tree.getProperty ("opacity", p.opacity);
        if (std::isfinite (alpha)) p.opacity = juce::jlimit (0.25f, 1.0f, alpha);
        p.appearance.fontFamily = tree["font"].toString();
        p.appearance.textScale = tree.getProperty ("size", 1.0);
        p.appearance.lineSpacingScale = tree.getProperty ("lineSpacing", 1.0);
        if (tree.hasProperty ("textSizePoints")) p.appearance.textSizePoints = static_cast<float> (tree["textSizePoints"]);
        if (tree.hasProperty ("lineGapPoints")) p.appearance.lineGapPoints = static_cast<float> (tree["lineGapPoints"]);
        p.appearance = p.appearance.normalised();
        p.bounds = juce::Rectangle<int>::fromString (tree["bounds"].toString());
        return p;
    }

    [[nodiscard]] juce::Rectangle<int> restoredBounds (juce::Rectangle<int> workArea) const
    {
        auto r = bounds;
        if (r.isEmpty())
            r = juce::Rectangle<int> (600, 116).withCentre ({ workArea.getCentreX(), workArea.getBottom() - 116 });
        return r.withSize (juce::jlimit (240, 8192, r.getWidth()), juce::jlimit (64, 8192, r.getHeight()))
                .constrainedWithin (workArea);
    }
};
