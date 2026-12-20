#pragma once

#include "skin/PlayerComponentCatalog.h"
#include <juce_gui_basics/juce_gui_basics.h>

inline void drawMusicThumbnail (juce::Graphics& g, juce::Rectangle<float> bounds, const juce::Image& image,
                                const char* glyph, juce::Colour ink)
{
    const auto radius = std::string_view (glyph) == "artist" ? bounds.getWidth() * .5f
                                                            : juce::jmin (6.0f, bounds.getWidth() * .11f);
    if (image.isValid())
    {
        const juce::Graphics::ScopedSaveState state (g);
        juce::Path crop;
        crop.addRoundedRectangle (bounds, radius);
        g.reduceClipRegion (crop);
        g.drawImage (image, bounds, juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination);
        return;
    }
    g.setColour (ink.withMultipliedAlpha (0.12f));
    g.fillRoundedRectangle (bounds, radius);
    if (const auto path = PlayerComponentCatalog::fallbackIconPath (glyph))
    {
        const auto icon = bounds.reduced (bounds.getWidth() * .26f);
        g.setColour (ink.withMultipliedAlpha (.8f));
        const auto transform = path->getTransformToScaleToFit (icon, true);
        g.strokePath (*path, juce::PathStrokeType (juce::jlimit (1.0f, 2.0f, bounds.getWidth() * .045f),
                                                   juce::PathStrokeType::curved, juce::PathStrokeType::rounded), transform);
    }
}
