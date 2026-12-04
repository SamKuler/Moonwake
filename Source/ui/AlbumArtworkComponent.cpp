#include "AlbumArtworkComponent.h"

#include "JuceSkinAdapter.h"

#include <cmath>

namespace
{
constexpr juce::Point<float> tonearmPivot { 0.89f, 0.11f };
const juce::Point<float> restingNeedle { 0.757f + 0.08f * std::cos (2.29f), 0.630f + 0.08f * std::sin (2.29f) };
constexpr double playbackMoveMilliseconds = 720.0;
float ease (double value)
{
    const auto t = static_cast<float> (juce::jlimit (0.0, 1.0, value));
    return t * t * (3.0f - 2.0f * t);
}
}

AlbumArtworkComponent::AlbumArtworkComponent (Display mode) : display (mode)
{
    tapeMachine.onReady = [this] { repaint(); };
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

AlbumArtworkComponent::~AlbumArtworkComponent() { tapeMachine.onReady = {}; }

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
    const auto resolution = std::max ({ 1, outgoing.getWidth(), outgoing.getHeight(),
                                       ambience.getWidth(), ambience.getHeight() });
    const auto scale = static_cast<float> (resolution) / std::max ({ 1.0f, bounds.getWidth(), bounds.getHeight() });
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

void AlbumArtworkComponent::setImage (juce::String id, juce::String name, juce::Image cover, juce::Image blur, float brightness)
{
    const auto& source = cover.isValid() ? cover : blur;
    const double ratio = source.isValid() ? static_cast<double> (source.getWidth()) / source.getHeight() : 1.0;
    if (display == Display::ambience) cover = {};
    if (stableId == id && title == name && artwork == cover && ambience == blur
        && juce::approximatelyEqual (ambienceBrightness, brightness) && juce::approximatelyEqual (aspectRatio, ratio)) return;
    aspectRatio = ratio;
    stableId = std::move (id);
    title = std::move (name);
    artwork = std::move (cover);
    if (ambience != blur)
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        const int duration = display == Display::ambience && isShowing() && skin
            ? skin->pageFadeDurationFor (*this, SkinRenderTarget::artwork) : 0;
        const auto bounds = lastAmbienceBounds.isEmpty() ? getLocalBounds().toFloat() : lastAmbienceBounds;
        outgoing = duration > 0 ? blendedAmbience (bounds) : juce::Image {};
        outgoingBrightness = outgoing.isValid() ? outgoingBrightness + (ambienceBrightness - outgoingBrightness) * blend : 0.0f;
        fade.cancel();
        ambience = std::move (blur);
        blend = duration > 0 ? 0.0f : 1.0f;
        if (duration > 0)
            fade.start (0, 1, duration, [this] (float t) { blend = t; repaint(); },
                        [this] { outgoing = {}; });
    }
    ambienceBrightness = brightness;
    updateRotationTimer();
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
                           hasImage = artwork.isValid() || ambience.isValid() || outgoing.isValid(), ratio = aspectRatio,
                           brightness = outgoingBrightness + (ambienceBrightness - outgoingBrightness) * blend,
                           additional = extraContext] (
                              std::string_view path)
        -> std::optional<SkinExpressionValue>
    {
        if (path == "artwork.hasTrack") return SkinExpressionValue (hasTrack);
        if (path == "artwork.hasImage") return SkinExpressionValue (hasImage);
        if (path == "artwork.aspectRatio") return SkinExpressionValue (ratio);
        if (path == "artwork.ambienceBrightness") return SkinExpressionValue (static_cast<double> (brightness));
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
                auto transform = juce::RectanglePlacement (juce::RectanglePlacement::fillDestination)
                    .getTransformToFit (image.getBounds().toFloat(), style->bounds);
                if (display == Display::ambience)
                {
                    const auto centre = style->bounds.getCentre();
                    transform = transform.followedBy (juce::AffineTransform::scale (1.18f, 1.18f, centre.x, centre.y))
                        .followedBy (juce::AffineTransform::rotation (static_cast<float> (0.035 * std::sin (ambienceMotionSeconds * 0.07)), centre.x, centre.y))
                        .translated (style->bounds.getWidth() * static_cast<float> (0.025 * std::sin (ambienceMotionSeconds * 0.11)),
                                     style->bounds.getHeight() * static_cast<float> (0.025 * std::sin (ambienceMotionSeconds * 0.09)));
                }
                graphics.drawImageTransformed (image, transform, false);
            }
        }
    }
    const auto mechanical = display == Display::cover && artworkStyle != ArtworkStyle::cover;
    if (! mechanical)
        static_cast<void> (adapter->drawCustomComponent (
            graphics, *this, SkinRenderTarget::artwork, context, "cover"));

    if (display == Display::cover && (artwork.isValid() || mechanical))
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
            drawVinyl (graphics, imageBounds, context);
        else if (artworkStyle == ArtworkStyle::tapeMachine)
            tapeMachine.draw (graphics, imageBounds, tapeFrame());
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
    if (style == ArtworkStyle::tapeMachine) prepareTapeArtwork();
    if (artworkStyle == style) return;
    // SkinLayoutHost transitions the page, including its outgoing artwork.
    artworkStyle = style;
    updateRotationTimer();
    repaint();
}

void AlbumArtworkComponent::setPlaybackActive (bool active)
{
    playbackActive = active;
    updateRotationTimer();
}

float AlbumArtworkComponent::tonearmAngleForProgress (double progress)
{
    const auto radius = static_cast<float> (0.46 - 0.185 * juce::jlimit (0.0, 1.0, progress));
    const auto toCentre = juce::Point<float> (0.5f, 0.5f) - tonearmPivot;
    const auto distance = toCentre.getDistanceFromOrigin();
    const auto armLength = restingNeedle.getDistanceFrom (tonearmPivot);
    const auto along = (armLength * armLength - radius * radius + distance * distance) / (2.0f * distance);
    const auto across = std::sqrt (juce::jmax (0.0f, armLength * armLength - along * along));
    const auto direction = toCentre / distance;
    const auto needle = tonearmPivot + direction * along + juce::Point<float> (direction.y, -direction.x) * across;
    return std::atan2 (needle.y - tonearmPivot.y, needle.x - tonearmPivot.x)
         - std::atan2 (restingNeedle.y - tonearmPivot.y, restingNeedle.x - tonearmPivot.x);
}

juce::Point<float> AlbumArtworkComponent::needlePosition (float angle, float lift)
{
    return restingNeedle.transformedBy (juce::AffineTransform::rotation (angle, tonearmPivot.x, tonearmPivot.y)
        .followedBy (juce::AffineTransform::scale (1.0f - 0.015f * lift, 1.0f - 0.025f * lift,
                                                  tonearmPivot.x, tonearmPivot.y)));
}

bool AlbumArtworkComponent::canAnimateArtwork() const
{
    const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    return display == Display::cover && artworkStyle != ArtworkStyle::cover
        && isShowing() && skin != nullptr && ! skin->reduceMotionFor (*this, SkinRenderTarget::artwork);
}

void AlbumArtworkComponent::setPlaybackPosition (juce::String id, double position, double duration)
{
    setPlaybackPositionAt (std::move (id), position, duration, juce::Time::getMillisecondCounterHiRes());
}

void AlbumArtworkComponent::setPlaybackPositionAt (juce::String id, double position, double duration, double now)
{
    updatePlaybackMotion (now);
    const bool valid = id.isNotEmpty() && std::isfinite (position) && std::isfinite (duration) && duration > 0.0;
    const bool changedTrack = id != playbackTrackId;
    const auto elapsed = juce::jmax (0.0, now - lastPlaybackUpdate) / 1000.0;
    const bool jumped = valid && hasPlaybackPosition
        && (position < lastPlaybackPosition - 0.65 || position > lastPlaybackPosition + elapsed + 0.65);
    targetTonearmAngle = valid ? tonearmAngleForProgress (position / duration) : -0.48f;
    targetProgress = valid ? juce::jlimit (0.0, 1.0, position / duration) : 0.5;
    targetPosition = valid ? juce::jlimit (0.0, duration, position) : 0.0;
    const auto animate = canAnimateArtwork();
    if (animate && (changedTrack || valid != hasPlaybackPosition || jumped))
    {
        trackedProgress = targetProgress;
        trackedPosition = targetPosition;
        playbackMove = PlaybackMove { now, tonearmAngle, tonearmLift, changedTrack && valid,
                                     visualProgress - trackedProgress, visualPosition - trackedPosition };
    }
    else if (! animate)
    {
        playbackMove.reset();
        tonearmAngle = targetTonearmAngle;
        tonearmLift = 0.0f;
        visualProgress = trackedProgress = targetProgress;
        visualPosition = trackedPosition = targetPosition;
    }
    playbackTrackId = std::move (id);
    hasPlaybackPosition = valid;
    lastPlaybackPosition = valid ? juce::jlimit (0.0, duration, position) : 0.0;
    lastPlaybackUpdate = now;
    updateRotationTimer();
    repaint();
}

void AlbumArtworkComponent::updatePlaybackMotion (double now)
{
    const auto elapsed = juce::jmax (0.0, now - lastMotionTick);
    lastMotionTick = now;
    const auto previousProgress = visualProgress;
    const auto previousPosition = visualPosition;
    // Keep the transport clock running during winding. The seek offset fades
    // out onto that same clock, preserving its velocity at the handoff.
    const auto smoothing = 1.0 - std::exp (-elapsed / 120.0);
    trackedProgress += (targetProgress - trackedProgress) * smoothing;
    trackedPosition += (targetPosition - trackedPosition) * smoothing;
    if (playbackMove)
    {
        const auto move = *playbackMove;
        const auto phase = (now - move.started) / playbackMoveMilliseconds;
        tonearmLift = phase < 0.2 ? move.lift + (1.0f - move.lift) * ease (phase / 0.2)
                                 : 1.0f - ease ((phase - 0.75) / 0.25);
        if (move.changingTrack)
        {
            const auto outerAngle = tonearmAngleForProgress (0.0);
            tonearmAngle = phase < 0.55 ? move.angle + (outerAngle - move.angle) * ease ((phase - 0.2) / 0.35)
                : outerAngle + (targetTonearmAngle - outerAngle) * ease ((phase - 0.55) / 0.2);
        }
        else tonearmAngle = move.angle + (targetTonearmAngle - move.angle) * ease ((phase - 0.2) / 0.55);
        const auto wind = artworkStyle == ArtworkStyle::tapeMachine ? ease (phase) : ease ((phase - 0.2) / 0.55);
        visualProgress = trackedProgress + move.progressOffset * (1.0 - wind);
        visualPosition = trackedPosition + move.positionOffset * (1.0 - wind);
        if (phase >= 1.0)
        {
            tonearmAngle = targetTonearmAngle;
            tonearmLift = 0.0f;
            playbackMove.reset();
        }
    }
    else
    {
        tonearmAngle += (targetTonearmAngle - tonearmAngle) * static_cast<float> (smoothing);
        visualProgress = trackedProgress;
        visualPosition = trackedPosition;
        if (! playbackActive && std::abs (targetPosition - visualPosition) < 0.01)
        {
            tonearmAngle = targetTonearmAngle;
            visualProgress = trackedProgress = targetProgress;
            visualPosition = trackedPosition = targetPosition;
        }
    }
    if (artworkStyle == ArtworkStyle::tapeMachine && canAnimateArtwork() && hasPlaybackPosition)
    {
        const auto distance = (visualPosition - previousPosition) * 0.24;
        tapeSupplyAngle += 2.0 * distance / (TapeMachineArtwork::tapeRadius (previousProgress, true)
                                           + TapeMachineArtwork::tapeRadius (visualProgress, true));
        tapeTakeupAngle += 2.0 * distance / (TapeMachineArtwork::tapeRadius (previousProgress, false)
                                           + TapeMachineArtwork::tapeRadius (visualProgress, false));
        tapeTravel += distance;
    }
    const auto engagement = playbackActive && hasPlaybackPosition ? 1.0f - tonearmLift : 0.0f;
    tapeEngagement += (engagement - tapeEngagement) * static_cast<float> (1.0 - std::exp (-elapsed / 80.0));
    if (std::abs (tapeEngagement - engagement) < 0.001f) tapeEngagement = engagement;
}

TapeMachineArtwork::Frame AlbumArtworkComponent::tapeFrame() const
{
    return { visualProgress, tapeSupplyAngle, tapeTakeupAngle, tapeTravel, visualPosition,
             tapeEngagement, hasPlaybackPosition, playbackActive && hasPlaybackPosition };
}

void AlbumArtworkComponent::visibilityChanged()
{
    if (display == Display::cover && isShowing()) updatePlaybackMotion (juce::Time::getMillisecondCounterHiRes());
    updateRotationTimer();
}
void AlbumArtworkComponent::parentHierarchyChanged() { updateRotationTimer(); }
void AlbumArtworkComponent::lookAndFeelChanged()
{
    updateRotationTimer();
}

void AlbumArtworkComponent::updateRotationTimer()
{
    if (display == Display::ambience)
    {
        const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        const bool animate = playbackActive && ambience.isValid() && isShowing() && skin != nullptr
            && ! skin->reduceMotionFor (*this, SkinRenderTarget::artwork);
        if (animate && ! isTimerRunning())
        {
            lastRotationTick = juce::Time::getMillisecondCounterHiRes();
            startTimerHz (15);
        }
        else if (! animate) stopTimer();
        return;
    }
    const auto animated = canAnimateArtwork();
    const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (display != Display::cover || artworkStyle == ArtworkStyle::cover
        || (skin != nullptr && skin->reduceMotionFor (*this, SkinRenderTarget::artwork)))
    {
        playbackMove.reset();
        tonearmAngle = targetTonearmAngle;
        tonearmLift = 0.0f;
        visualProgress = trackedProgress = targetProgress;
        visualPosition = trackedPosition = targetPosition;
        tapeEngagement = playbackActive && hasPlaybackPosition ? 1.0f : 0.0f;
    }
    const auto tape = artworkStyle == ArtworkStyle::tapeMachine;
    const auto engagement = playbackActive && hasPlaybackPosition ? 1.0f : 0.0f;
    const auto rotating = animated && ((playbackActive && (! tape || hasPlaybackPosition))
        || playbackMove.has_value() || (tape && std::abs (tapeEngagement - engagement) > 0.001f));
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
    if (display == Display::ambience)
    {
        ambienceMotionSeconds += juce::jlimit (0.0, 0.2, (now - lastRotationTick) / 1000.0);
        lastRotationTick = now;
        repaint();
        return;
    }
    constexpr auto radiansPerMillisecond = juce::MathConstants<double>::twoPi / 3600.0;
    if (playbackActive)
        rotation = std::fmod (rotation + (now - lastRotationTick) * radiansPerMillisecond,
                             juce::MathConstants<double>::twoPi);
    lastRotationTick = now;
    updatePlaybackMotion (now);
    repaint();
}

void AlbumArtworkComponent::drawVinyl (juce::Graphics& graphics, juce::Rectangle<float> bounds,
                                     const SkinRenderContext& context)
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
    }
    const auto area = bounds.withSizeKeepingCentre (diameter, diameter);
    graphics.drawImageTransformed (vinylScene, juce::RectanglePlacement (juce::RectanglePlacement::centred)
        .getTransformToFit (vinylScene.getBounds().toFloat(), area), false);

    // Concentric grooves keep the same silhouette as the record turns.
    const auto label = area.withSizeKeepingCentre (diameter * 0.50f, diameter * 0.50f);
    {
        juce::Graphics::ScopedSaveState saved (graphics);
        juce::Path circle;
        circle.addEllipse (label);
        graphics.reduceClipRegion (circle);
        if (artwork.isValid())
        {
            const auto transform = juce::RectanglePlacement (juce::RectanglePlacement::fillDestination)
                .getTransformToFit (artwork.getBounds().toFloat(), label)
                .followedBy (juce::AffineTransform::rotation (static_cast<float> (rotation), area.getCentreX(), area.getCentreY()));
            graphics.drawImageTransformed (artwork, transform, false);
        }
        else if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
        {
            const auto placeholderArea = label.withSizeKeepingCentre (label.getWidth() * std::sqrt (2.0f),
                                                                       label.getHeight() * std::sqrt (2.0f));
            graphics.addTransform (juce::AffineTransform::translation (placeholderArea.getX(), placeholderArea.getY()));
            auto placeholder = context;
            placeholder.bounds = placeholder.contentBounds = { 0.0f, 0.0f, placeholderArea.getWidth(), placeholderArea.getHeight() };
            static_cast<void> (adapter->drawCustomComponent (
                graphics, *this, SkinRenderTarget::artwork, std::move (placeholder), "vinyl:label"));
        }
    }
    graphics.setColour (juce::Colour (0xffb2b6bc).withAlpha (0.32f));
    graphics.drawEllipse (label, diameter / static_cast<float> (size));
    const auto spindle = area.withSizeKeepingCentre (diameter * 0.024f, diameter * 0.024f);
    graphics.setColour (juce::Colour (0xff08090b));
    graphics.fillEllipse (spindle);
    graphics.setColour (juce::Colour (0xff898d94));
    graphics.drawEllipse (spindle, diameter / static_cast<float> (size));
    drawTonearm (graphics, area);
}

void AlbumArtworkComponent::drawTonearm (juce::Graphics& graphics, juce::Rectangle<float> area)
{
    juce::Graphics::ScopedSaveState savedState (graphics);
    graphics.addTransform (juce::AffineTransform::translation (area.getX(), area.getY()));
    auto& g = graphics;
    const auto side = area.getWidth();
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
    const auto motion = juce::AffineTransform::rotation (tonearmAngle, side * tonearmPivot.x, side * tonearmPivot.y)
        .followedBy (juce::AffineTransform::scale (1.0f - 0.015f * tonearmLift, 1.0f - 0.025f * tonearmLift,
                                                  side * tonearmPivot.x, side * tonearmPivot.y));
    arm.applyTransform (motion);
    cartridge.applyTransform (motion);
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
        g.addTransform (juce::AffineTransform::rotation (0.156f, side * 0.89f, side * 0.11f).followedBy (motion));
        const auto counterweight = juce::Rectangle<float> (side * 0.8525f, side * 0.024f, side * 0.075f, side * 0.042f);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xffa6adb4), 0, counterweight.getY(),
                           juce::Colour (0xff4d535a), 0, counterweight.getBottom(), false));
        g.fillRoundedRectangle (counterweight, side * 0.006f);
    }
    g.setColour (juce::Colour (0xff78818a));
    g.fillPath (cartridge);
    g.setColour (juce::Colour (0xffd1d5d9).withAlpha (0.7f));
    g.strokePath (cartridge, juce::PathStrokeType (side * 0.0015f));
    {
        juce::Graphics::ScopedSaveState saved (g);
        g.addTransform (cartridgeTransform.followedBy (motion));
        g.setColour (juce::Colour (0xff24282d));
        g.fillRoundedRectangle (side * 0.034f, side * -0.012f, side * 0.033f, side * 0.024f, side * 0.003f);
        for (float y : { -0.006f, 0.006f })
            g.drawLine (side * 0.010f, side * y, side * 0.027f, side * y, side * 0.003f);
        g.setColour (juce::Colour (0xffbb9579));
        g.fillRect (side * 0.071f, side * -0.003f, side * 0.009f, side * 0.006f);
    }
    g.setColour (juce::Colour (0xff33383e));
    g.fillEllipse (side * 0.874f, side * 0.094f, side * 0.032f, side * 0.032f);
    g.setColour (juce::Colour (0xffaeb5bc));
    g.drawEllipse (side * 0.874f, side * 0.094f, side * 0.032f, side * 0.032f, side * 0.002f);
}
