#include "AlbumArtworkComponent.h"

#include "JuceSkinAdapter.h"
#include "UiContentTransition.h"

#include <cmath>

AlbumArtworkComponent::AlbumArtworkComponent (Display mode) : display (mode)
{
    if (display == Display::ambience)
    {
        setInterceptsMouseClicks (false, false);
        setAccessible (false);
    }
}

AlbumArtworkComponent::~AlbumArtworkComponent() = default;

juce::Image AlbumArtworkComponent::blendedAmbience (juce::Rectangle<float> bounds) const
{
    if (blend >= 1.0f) return ambience;
    if (blend <= 0.0f) return outgoing;
    const auto scale = 64.0 / std::max ({ 1.0f, bounds.getWidth(), bounds.getHeight() });
    const int width = std::max (1, juce::roundToInt (bounds.getWidth() * scale));
    const int height = std::max (1, juce::roundToInt (bounds.getHeight() * scale));
    const auto fitted = [width, height] (const juce::Image& image)
    {
        juce::Image result (juce::Image::ARGB, width, height, true, juce::SoftwareImageType());
        if (image.isValid())
        {
            juce::Graphics graphics (result);
            graphics.drawImageWithin (image, 0, 0, width, height, juce::RectanglePlacement::fillDestination);
        }
        return result;
    };
    auto result = fitted (outgoing);
    const auto incoming = fitted (ambience);
    juce::Image::BitmapData previous (result, juce::Image::BitmapData::readWrite);
    juce::Image::BitmapData next (incoming, juce::Image::BitmapData::readOnly);
    const auto weight = static_cast<juce::uint32> (juce::roundToInt (blend * 256.0f));
    for (int y = 0; y < height; ++y)
    {
        auto* dst = reinterpret_cast<juce::PixelARGB*> (previous.getLinePointer (y));
        const auto* src = reinterpret_cast<const juce::PixelARGB*> (next.getLinePointer (y));
        for (int x = 0; x < width; ++x) dst[x].tween (src[x], weight);
    }
    return result;
}

void AlbumArtworkComponent::setImage (juce::String id, juce::String name, juce::Image cover, juce::Image blur)
{
    const auto& source = cover.isValid() ? cover : blur;
    const double ratio = source.isValid() ? static_cast<double> (source.getWidth()) / source.getHeight() : 1.0;
    if (display == Display::ambience) cover = {};
    if (stableId == id && title == name && artwork == cover && ambience == blur && juce::approximatelyEqual (aspectRatio, ratio)) return;
    aspectRatio = ratio;
    stableId = std::move (id);
    title = std::move (name);
    if (artwork != cover) vinyl = {};
    artwork = std::move (cover);
    updateRotationTimer();
    if (ambience != blur)
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        const int duration = display == Display::ambience && isShowing() && skin
            ? skin->pageFadeDurationFor (*this, SkinRenderTarget::artwork) : 0;
        const auto bounds = lastAmbienceBounds.isEmpty() ? getLocalBounds().toFloat() : lastAmbienceBounds;
        outgoing = duration > 0 ? blendedAmbience (bounds) : juce::Image {};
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
    context.extraLookup = [hasTrack = stableId.isNotEmpty(),
                           hasImage = artwork.isValid() || ambience.isValid() || outgoing.isValid(), ratio = aspectRatio, additional = extraContext] (
                              std::string_view path)
        -> std::optional<SkinExpressionValue>
    {
        if (path == "artwork.hasTrack") return SkinExpressionValue (hasTrack);
        if (path == "artwork.hasImage") return SkinExpressionValue (hasImage);
        if (path == "artwork.aspectRatio") return SkinExpressionValue (ratio);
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
            lastAmbienceBounds = style->bounds;
            const auto image = blendedAmbience (lastAmbienceBounds);
            if (image.isValid())
            {
                graphics.setOpacity (style->opacity);
                graphics.drawImageTransformed (image, juce::RectanglePlacement (juce::RectanglePlacement::fillDestination)
                    .getTransformToFit (image.getBounds().toFloat(), style->bounds), false);
            }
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
        if (artworkStyle == ArtworkStyle::vinyl)
            drawVinyl (graphics, imageBounds);
        else
            graphics.drawImageTransformed (
                artwork,
                placement.getTransformToFit (artwork.getBounds().toFloat(), imageBounds),
                false);
    }

    static_cast<void> (adapter->drawCustomSlot (
        graphics, *this, SkinRenderTarget::artwork, "frame.overlay",
        SkinRenderTarget::surface, std::move (context), "cover:overlay"));
}

void AlbumArtworkComponent::setArtworkStyle (ArtworkStyle style)
{
    if (artworkStyle == style) return;
    const auto change = [this, style]
    {
        artworkStyle = style;
        updateRotationTimer();
        repaint();
    };
    auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (skin != nullptr && isShowing())
    {
        if (styleTransition == nullptr)
            styleTransition = std::make_unique<UiContentTransition> (*this, *skin, SkinRenderTarget::artwork);
        styleTransition->replace (getLocalBounds(), change);
    }
    else change();
}

void AlbumArtworkComponent::setPlaybackActive (bool active)
{
    playbackActive = active;
    updateRotationTimer();
}

void AlbumArtworkComponent::visibilityChanged() { updateRotationTimer(); }
void AlbumArtworkComponent::parentHierarchyChanged() { updateRotationTimer(); }
void AlbumArtworkComponent::lookAndFeelChanged()
{
    styleTransition.reset();
    updateRotationTimer();
}

void AlbumArtworkComponent::updateRotationTimer()
{
    const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    const auto rotating = display == Display::cover && artworkStyle == ArtworkStyle::vinyl
        && playbackActive && artwork.isValid() && isShowing() && skin != nullptr
        && ! skin->reduceMotionFor (*this, SkinRenderTarget::artwork);
    if (rotating && ! isTimerRunning())
    {
        lastRotationTick = juce::Time::getMillisecondCounterHiRes();
        startTimerHz (60);
    }
    else if (! rotating) stopTimer();
}

void AlbumArtworkComponent::timerCallback()
{
    updateRotationTimer();
    if (! isTimerRunning()) return;
    const auto now = juce::Time::getMillisecondCounterHiRes();
    constexpr auto radiansPerMillisecond = juce::MathConstants<double>::twoPi / 1800.0;
    rotation = std::fmod (rotation + (now - lastRotationTick) * radiansPerMillisecond,
                         juce::MathConstants<double>::twoPi);
    lastRotationTick = now;
    repaint();
}

void AlbumArtworkComponent::drawVinyl (juce::Graphics& graphics, juce::Rectangle<float> bounds)
{
    const auto diameter = std::min (bounds.getWidth(), bounds.getHeight());
    const auto size = juce::jlimit (1, 2048, juce::roundToInt (diameter * 2.0f));
    if (vinyl.isNull() || vinyl.getWidth() != size)
    {
        vinyl = juce::Image (juce::Image::ARGB, size, size, true, juce::SoftwareImageType());
        juce::Graphics g (vinyl);
        const auto side = static_cast<float> (size);
        const auto centre = side * 0.5f;
        const auto disc = vinyl.getBounds().toFloat().reduced (2.0f);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff383b40), centre * 0.62f, centre * 0.45f,
                                               juce::Colour (0xff0a0b0e), side, side, false));
        g.fillEllipse (disc);
        g.setColour (juce::Colour (0xff62666c).withAlpha (0.5f));
        g.drawEllipse (disc.reduced (1.0f), 1.5f);
        for (int groove = 0; groove < 36; ++groove)
        {
            const auto radius = side * (0.195f + static_cast<float> (groove) * 0.0081f);
            g.setColour (juce::Colour (groove % 3 == 0 ? 0xff45494e : 0xff17191c).withAlpha (0.64f));
            g.drawEllipse (centre - radius, centre - radius, 2 * radius, 2 * radius, 1.0f);
        }
        const auto label = disc.withSizeKeepingCentre (side * 0.35f, side * 0.35f);
        {
            juce::Graphics::ScopedSaveState save (g);
            juce::Path circle;
            circle.addEllipse (label);
            g.reduceClipRegion (circle);
            g.drawImageTransformed (artwork, juce::RectanglePlacement (juce::RectanglePlacement::fillDestination)
                .getTransformToFit (artwork.getBounds().toFloat(), label), false);
        }
        g.setColour (juce::Colour (0xffb2b6bc).withAlpha (0.32f));
        g.drawEllipse (label, 1.0f);
        const auto spindle = side * 0.012f;
        g.setColour (juce::Colour (0xff08090b));
        g.fillEllipse (centre - spindle, centre - spindle, spindle * 2, spindle * 2);
        g.setColour (juce::Colour (0xff898d94));
        g.drawEllipse (centre - spindle, centre - spindle, spindle * 2, spindle * 2, 1.0f);
    }
    const auto area = bounds.withSizeKeepingCentre (diameter, diameter);
    const auto transform = juce::AffineTransform::rotation (static_cast<float> (rotation), static_cast<float> (size) * 0.5f, static_cast<float> (size) * 0.5f)
        .followedBy (juce::RectanglePlacement (juce::RectanglePlacement::centred)
            .getTransformToFit (vinyl.getBounds().toFloat(), area));
    graphics.drawImageTransformed (vinyl, transform, false);
}
