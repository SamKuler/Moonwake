#pragma once

#include "skin/PlayerComponentCatalog.h"
#include "ui/JuceSkinAdapter.h"

inline juce::Rectangle<float> takeMusicThumbnail (juce::Rectangle<float>& title,
                                                  const JuceSkinAdapter& skin, const juce::Component& owner,
                                                  SkinRenderTarget target)
{
    const auto side = title.getHeight();
    if (title.getWidth() <= side) return {};
    const auto inset = target == SkinRenderTarget::onlineCatalog
        ? skin.metricTokenFor (owner, target, "metrics.thumbnail.entityInset", 6.f)
        : skin.metricTokenFor (owner, target, "metrics.thumbnail.inset", 4.f);
    return title.removeFromLeft (side).reduced (juce::jlimit (0.f, side * .5f, inset));
}

inline void drawMusicThumbnail (juce::Graphics& g, JuceSkinAdapter& skin, const juce::Component& owner,
                                SkinRenderTarget target, juce::Rectangle<float> bounds, const juce::Image& image,
                                const char* glyph, juce::Colour ink, bool mosaicCell = false)
{
    if (bounds.isEmpty()) return;
    const auto side = juce::jmin (bounds.getWidth(), bounds.getHeight());
    const auto radius = mosaicCell ? 0.f : juce::jlimit (0.f, side * .5f, std::string_view (glyph) == "artist"
        ? skin.metricTokenFor (owner, target, "metrics.thumbnail.artistRadius", side * .5f)
        : skin.metricTokenFor (owner, target, "metrics.thumbnail.radius", juce::jmin (6.f, side * .11f)));
    const juce::Graphics::ScopedSaveState state (g);
    juce::Path crop;
    crop.addRoundedRectangle (bounds, radius);
    g.reduceClipRegion (crop);
    if (image.isValid())
    {
        const bool contain = skin.metricTokenFor (owner, target, "metrics.thumbnail.contain", 0.f) >= .5f;
        g.drawImage (image, bounds, juce::RectanglePlacement::centred
            | (contain ? 0 : juce::RectanglePlacement::fillDestination));
        return;
    }
    if (skin.hasSlotStyle (owner, target, "thumbnail.placeholder"))
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = bounds;
        context.state.enabled = owner.isEnabled();
        skin.drawCustomSlot (g, owner, target, "thumbnail.placeholder", SkinRenderTarget::surface,
                             context);
        return;
    }
    g.fillAll (skin.colourTokenFor (owner, target, "colors.thumbnail.placeholder", ink.withMultipliedAlpha (.12f)));
    if (const auto path = PlayerComponentCatalog::fallbackIconPath (glyph))
    {
        const auto inset = skin.metricTokenFor (owner, target, "metrics.thumbnail.symbolInset", side * .26f);
        const auto icon = bounds.reduced (juce::jlimit (0.f, side * .5f, inset));
        if (icon.isEmpty()) return;
        g.setColour (skin.colourTokenFor (owner, target, "colors.thumbnail.symbol", ink.withMultipliedAlpha (.8f)));
        const auto transform = path->getTransformToScaleToFit (icon, true);
        g.strokePath (*path, juce::PathStrokeType (juce::jlimit (1.0f, 2.0f, side * .045f),
                                                   juce::PathStrokeType::curved, juce::PathStrokeType::rounded), transform);
    }
}
