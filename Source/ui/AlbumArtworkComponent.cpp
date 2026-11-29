#include "AlbumArtworkComponent.h"

#include "JuceSkinAdapter.h"
#include "UiContentTransition.h"

#include <cmath>

AlbumArtworkComponent::AlbumArtworkComponent (Display mode) : display (mode)
{
    addChildComponent (open);
    open.setTitle ("Show now playing");
    open.setTooltip (open.getTitle());
    open.setColour (juce::DrawableButton::backgroundColourId, juce::Colours::transparentBlack);
    open.setColour (juce::DrawableButton::backgroundOnColourId, juce::Colours::transparentBlack);
    open.setMouseCursor (juce::MouseCursor::PointingHandCursor);
    open.setEnabled (false);
    if (display == Display::ambience)
    {
        setInterceptsMouseClicks (false, false);
        setAccessible (false);
    }
}

AlbumArtworkComponent::~AlbumArtworkComponent() = default;

void AlbumArtworkComponent::setOpenAction (std::function<void()> action)
{
    if (display == Display::ambience) return;
    open.onClick = std::move (action);
    const bool interactive = open.onClick != nullptr;
    open.setEnabled (interactive);
    open.setVisible (interactive);
    setMouseCursor (interactive ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void AlbumArtworkComponent::resized() { open.setBounds (getLocalBounds()); }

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

    context.state.focused = open.isEnabled() && JuceSkinAdapter::hasVisibleKeyboardFocus (open);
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
    if (vinylScene.isNull() || vinylScene.getWidth() != size)
    {
        vinylScene = juce::Image (juce::Image::ARGB, size, size, true, juce::SoftwareImageType());
        juce::Graphics g (vinylScene);
        const auto side = static_cast<float> (size);
        const auto centre = side * 0.5f;
        const auto disc = vinylScene.getBounds().toFloat().reduced (2.0f);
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

        const auto point = [side] (float x, float y) { return juce::Point<float> (x * side, y * side); };
        const auto pivot = juce::Rectangle<float> (side * 0.842f, side * 0.062f, side * 0.096f, side * 0.096f);
        juce::Path arm;
        arm.startNewSubPath (point (0.901f, 0.037f));
        arm.lineTo (point (0.821f, 0.548f));
        arm.quadraticTo (point (0.819f, 0.565f), point (0.805f, 0.579f));
        arm.lineTo (point (0.757f, 0.630f));
        const auto cartridgeTransform = juce::AffineTransform::rotation (2.29f)
            .translated (side * 0.757f, side * 0.630f);
        juce::Path cartridge;
        cartridge.addRoundedRectangle (0.0f, side * -0.017f, side * 0.075f, side * 0.034f, side * 0.004f);
        cartridge.applyTransform (cartridgeTransform);
        juce::Path hardwareShadow;
        juce::PathStrokeType (side * 0.017f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
            .createStrokedPath (hardwareShadow, arm);
        hardwareShadow.addEllipse (pivot);
        hardwareShadow.addPath (cartridge);
        juce::DropShadow (juce::Colours::black.withAlpha (0.38f), juce::roundToInt (side * 0.009f),
                          { juce::roundToInt (side * 0.005f), juce::roundToInt (side * 0.008f) })
            .drawForPath (g, hardwareShadow);

        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff71777e), side * 0.855f, side * 0.07f,
                                               juce::Colour (0xff24282d), side * 0.925f, side * 0.16f, false));
        g.fillEllipse (pivot);
        g.setColour (juce::Colour (0xffaeb4bb).withAlpha (0.55f));
        g.drawEllipse (pivot.reduced (side * 0.002f), side * 0.0015f);
        g.setColour (juce::Colour (0xff444950));
        g.strokePath (arm, juce::PathStrokeType (side * 0.017f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (juce::Colour (0xffaeb5bc));
        g.strokePath (arm, juce::PathStrokeType (side * 0.011f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (juce::Colour (0xffeff1f2).withAlpha (0.70f));
        g.strokePath (arm, juce::PathStrokeType (side * 0.003f),
                      juce::AffineTransform::translation (side * -0.0015f, side * -0.0015f));
        {
            juce::Graphics::ScopedSaveState saved (g);
            g.addTransform (juce::AffineTransform::rotation (0.156f, side * 0.89f, side * 0.11f));
            const auto counterweight = juce::Rectangle<float> (side * 0.8525f, side * 0.024f, side * 0.075f, side * 0.042f);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xffa6adb4), 0, counterweight.getY(),
                                                   juce::Colour (0xff4d535a), 0, counterweight.getBottom(), false));
            g.fillRoundedRectangle (counterweight, side * 0.006f);
        }
        g.setColour (juce::Colour (0xff33383e));
        g.fillEllipse (side * 0.874f, side * 0.094f, side * 0.032f, side * 0.032f);
        g.setColour (juce::Colour (0xffaeb5bc));
        g.drawEllipse (side * 0.874f, side * 0.094f, side * 0.032f, side * 0.032f, side * 0.002f);
        g.setColour (juce::Colour (0xff78818a));
        g.fillPath (cartridge);
        g.setColour (juce::Colour (0xffd1d5d9).withAlpha (0.7f));
        g.strokePath (cartridge, juce::PathStrokeType (side * 0.0015f));
        {
            juce::Graphics::ScopedSaveState saved (g);
            g.addTransform (cartridgeTransform);
            g.setColour (juce::Colour (0xff24282d));
            g.fillRoundedRectangle (side * 0.034f, side * -0.012f, side * 0.033f, side * 0.024f, side * 0.003f);
            for (float y : { -0.006f, 0.006f })
                g.drawLine (side * 0.010f, side * y, side * 0.027f, side * y, side * 0.003f);
            g.setColour (juce::Colour (0xffbb9579));
            g.fillRect (side * 0.071f, side * -0.003f, side * 0.009f, side * 0.006f);
        }
    }
    const auto area = bounds.withSizeKeepingCentre (diameter, diameter);
    graphics.drawImageTransformed (vinylScene, juce::RectanglePlacement (juce::RectanglePlacement::centred)
        .getTransformToFit (vinylScene.getBounds().toFloat(), area), false);

    // Concentric grooves keep the same silhouette as the record turns; light and hardware stay fixed.
    const auto label = area.withSizeKeepingCentre (diameter * 0.50f, diameter * 0.50f);
    {
        juce::Graphics::ScopedSaveState saved (graphics);
        juce::Path circle;
        circle.addEllipse (label);
        graphics.reduceClipRegion (circle);
        const auto transform = juce::RectanglePlacement (juce::RectanglePlacement::fillDestination)
            .getTransformToFit (artwork.getBounds().toFloat(), label)
            .followedBy (juce::AffineTransform::rotation (static_cast<float> (rotation), area.getCentreX(), area.getCentreY()));
        graphics.drawImageTransformed (artwork, transform, false);
    }
    graphics.setColour (juce::Colour (0xffb2b6bc).withAlpha (0.32f));
    graphics.drawEllipse (label, diameter / static_cast<float> (size));
    const auto spindle = area.withSizeKeepingCentre (diameter * 0.024f, diameter * 0.024f);
    graphics.setColour (juce::Colour (0xff08090b));
    graphics.fillEllipse (spindle);
    graphics.setColour (juce::Colour (0xff898d94));
    graphics.drawEllipse (spindle, diameter / static_cast<float> (size));
}
