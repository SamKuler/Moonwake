#include "AlbumArtworkComponent.h"

#include "JuceSkinAdapter.h"

AlbumArtworkComponent::AlbumArtworkComponent (Display mode) : display (mode)
{
    if (display == Display::ambience)
    {
        setInterceptsMouseClicks (false, false);
        setAccessible (false);
    }
}

void AlbumArtworkComponent::paintAmbience (juce::Graphics& g, juce::Rectangle<float> bounds, float layerOpacity) const
{
    const auto draw = [&] (const juce::Image& image, float opacity)
    {
        if (image.isNull() || opacity <= 0) return;
        juce::Graphics::ScopedSaveState saved (g);
        g.setOpacity (opacity * layerOpacity);
        g.drawImageTransformed (image, juce::RectanglePlacement (juce::RectanglePlacement::fillDestination)
            .getTransformToFit (image.getBounds().toFloat(), bounds), false);
    };
    draw (outgoing, ambience.isValid() ? 1.0f : 1.0f - blend);
    draw (ambience, blend);
}

void AlbumArtworkComponent::setImage (juce::String id, juce::String name, juce::Image cover, juce::Image blur)
{
    if (display == Display::ambience) cover = {};
    if (stableId == id && title == name && artwork == cover && ambience == blur) return;
    stableId = std::move (id);
    title = std::move (name);
    artwork = std::move (cover);
    if (ambience != blur)
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        const int duration = display == Display::ambience && isShowing() && skin
            ? skin->pageFadeDurationFor (*this, SkinRenderTarget::artwork) : 0;
        if (duration > 0 && fade.isRunning())
        {
            // Flatten an interrupted fade at thumbnail resolution before releasing its images.
            const auto scale = 64.0 / std::max ({ 1, getWidth(), getHeight() });
            juce::Image mixed (juce::Image::ARGB, std::max (1, juce::roundToInt (getWidth() * scale)),
                               std::max (1, juce::roundToInt (getHeight() * scale)), true, juce::SoftwareImageType());
            juce::Graphics graphics (mixed);
            paintAmbience (graphics, mixed.getBounds().toFloat());
            outgoing = std::move (mixed);
        }
        else outgoing = duration > 0 ? ambience : juce::Image {};
        fade.cancel();
        ambience = std::move (blur);
        blend = duration > 0 ? 0.0f : 1.0f;
        if (duration > 0)
            fade.start (0, 1, duration, [this] (float t) { blend = t; repaint(); },
                        [this] { outgoing = {}; });
    }
    repaint();
}

void AlbumArtworkComponent::paint (juce::Graphics& graphics)
{
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (adapter == nullptr)
        return;

    SkinRenderContext context;
    context.primaryText = title;
    context.secondaryText = stableId;
    context.iconName = stableId.isEmpty() ? "empty" : "track";
    context.bounds = getLocalBounds().toFloat();
    context.contentBounds = context.bounds;
    const auto aspectRatio = artwork.isValid() && artwork.getHeight() > 0
                               ? static_cast<double> (artwork.getWidth())
                                   / artwork.getHeight()
                               : 1.0;
    context.extraLookup = [hasTrack = stableId.isNotEmpty(),
                           hasImage = artwork.isValid() || ambience.isValid() || outgoing.isValid(), aspectRatio, additional = extraContext] (
                              std::string_view path)
        -> std::optional<SkinExpressionValue>
    {
        if (path == "artwork.hasTrack") return SkinExpressionValue (hasTrack);
        if (path == "artwork.hasImage") return SkinExpressionValue (hasImage);
        if (path == "artwork.aspectRatio") return SkinExpressionValue (aspectRatio);
        return additional ? additional (path) : std::nullopt;
    };
    static_cast<void> (adapter->drawCustomSlot (
        graphics, *this, SkinRenderTarget::artwork, "frame.background",
        SkinRenderTarget::surface, context, "cover:background"));
    if (ambience.isValid() || outgoing.isValid())
    {
        if (const auto style = adapter->artworkAmbienceStyleFor (*this, context);
            style && style->visible && style->opacity > 0.0f)
        {
            juce::Graphics::ScopedSaveState savedState (graphics);
            juce::Path clipPath;
            clipPath.addRoundedRectangle (style->bounds, style->cornerRadius);
            graphics.reduceClipRegion (clipPath);
            if (outgoing.isValid() && ambience.isValid())
            {
                graphics.beginTransparencyLayer (style->opacity);
                paintAmbience (graphics, style->bounds);
                graphics.endTransparencyLayer();
            }
            else paintAmbience (graphics, style->bounds, style->opacity);
        }
    }
    static_cast<void> (adapter->drawCustomComponent (
        graphics, *this, SkinRenderTarget::artwork, context, "cover"));

    if (display == Display::cover && artwork.isValid())
    {
        const auto presentation = getProperties().getWithDefault (
            JuceSkinAdapter::presentationProperty, "contain").toString();
        const juce::RectanglePlacement placement (
            presentation == "cover"
                ? juce::RectanglePlacement::fillDestination
                : juce::RectanglePlacement::centred);
        const auto imageStyle = adapter->artworkImageStyleFor (*this, context);
        const auto imageBounds = imageStyle ? imageStyle->bounds : context.bounds;
        juce::Graphics::ScopedSaveState savedState (graphics);
        if (imageStyle && imageStyle->clip)
        {
            juce::Path clipPath;
            clipPath.addRoundedRectangle (imageBounds, imageStyle->cornerRadius);
            graphics.reduceClipRegion (clipPath);
        }
        graphics.drawImageTransformed (
            artwork,
            placement.getTransformToFit (artwork.getBounds().toFloat(), imageBounds),
            false);
    }

    static_cast<void> (adapter->drawCustomSlot (
        graphics, *this, SkinRenderTarget::artwork, "frame.overlay",
        SkinRenderTarget::surface, std::move (context), "cover:overlay"));
}
