#include "i18n/TranslationManager.h"
#include "AlbumArtworkComponent.h"

#include "JuceSkinAdapter.h"
#include "VinylArm.h"
#include "skin/SkinComponentBindings.h"
#include "skin/SkinTokenStore.h"

#include <cmath>
#include <limits>
#include <utility>

namespace
{
// In record diameters, with zero angle pointing straight down from the bearing.
const auto tonearmPivot = juce::Point<float> (.5f, .5f) + VinylArm::pivot / VinylArm::diameter;
constexpr float armLength = VinylArm::length / VinylArm::diameter;
constexpr int tapeWindMilliseconds = 720;
constexpr double windingSpeed = TapeMachineArtwork::travelPerSecond * 5 / 1000; // Deck widths per ms.
constexpr double recordSpeed = juce::MathConstants<double>::twoPi / 1.8; // 33 1/3 rpm

void turnReels (TapeMachineArtwork::Frame& frame, double distance, double progress)
{
    const auto turn = [&] (bool supply)
    {
        return 2.0 * distance / (TapeMachineArtwork::tapeRadius (frame.progress, supply)
                               + TapeMachineArtwork::tapeRadius (progress, supply));
    };
    frame.supplyAngle += turn (true);
    frame.takeupAngle += turn (false);
    frame.travel += distance;
}

void wind (TapeMachineArtwork::Frame& frame, double seconds, double progress,
           double maxDistance = std::numeric_limits<double>::max())
{
    const auto distance = (seconds - frame.positionSeconds) * TapeMachineArtwork::travelPerSecond;
    turnReels (frame, std::clamp (distance, -maxDistance, maxDistance), progress);
    frame.positionSeconds = seconds;
    frame.progress = progress;
}

float ease (double value)
{
    const auto t = static_cast<float> (juce::jlimit (0.0, 1.0, value));
    return t * t * (3.0f - 2.0f * t);
}

ArtworkScene::Materials artworkMaterials (const SkinTokenStore* tokens)
{
    ArtworkScene::Materials result;
    if (tokens == nullptr) return result;
    const auto read = [tokens] (const char* key, auto& colour)
    {
        if (const auto* value = tokens->find<juce::Colour> (key)) colour = *value;
    };
    read ("colors.artwork.paper", result.paper);
    read ("colors.artwork.ink", result.ink);
    read ("colors.artwork.shadow", result.shadow);
    read ("colors.artwork.reflection", result.reflection);
    read ("colors.artwork.vinyl.indicator", result.vinylIndicator);
    read ("colors.artwork.tape.indicator", result.tapeIndicator);
    read ("colors.artwork.tape.needle", result.tapeNeedle);
    read ("colors.artwork.tape.oxide", result.tapeOxide);
    read ("colors.artwork.tape.text", result.tapeText);
    read ("colors.artwork.tape.engraving", result.tapeEngraving);
    read ("colors.artwork.tape.roller", result.tapeRoller);
    return result;
}
}

AlbumArtworkComponent::AlbumArtworkComponent (Display mode) : display (mode)
{
    tapeMachine.onReady = [this] { repaint(); };
    addChildComponent (open);
    I18n::bind (*this, [this]
    {
        open.setTitle (I18n::tr ("player.showNowPlaying"));
        open.setTooltip (open.getTitle());
        updateDeckFocus();
    });
    open.setColour (juce::DrawableButton::backgroundColourId, juce::Colours::transparentBlack);
    open.setColour (juce::DrawableButton::backgroundOnColourId, juce::Colours::transparentBlack);
    open.setMouseCursor (juce::MouseCursor::PointingHandCursor);
    open.setEnabled (false);
    if (display != Display::cover)
    {
        setInterceptsMouseClicks (false, false);
        setAccessible (false);
    }
}

AlbumArtworkComponent::~AlbumArtworkComponent() { tapeMachine.onReady = {}; }

void AlbumArtworkComponent::setOpenAction (std::function<void()> action)
{
    if (display != Display::cover) return;
    open.onClick = std::move (action);
    const bool interactive = open.onClick != nullptr;
    open.setEnabled (interactive);
    open.setVisible (interactive);
    setMouseCursor (interactive ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void AlbumArtworkComponent::resized()
{
    cancelGesture();
    scene.geometry = {};
    open.setBounds (getLocalBounds());
}

void AlbumArtworkComponent::setTransport (Transport controls)
{
    if (transport != controls)
    {
        cancelGesture();
        transport = controls;
        updateDeckFocus();
    }
    if (scene.panel.pressed != Part::none && ! available (scene.panel.pressed)) cancelGesture();
    if (scene.panel.hover != Part::none && ! available (scene.panel.hover)) hover (Part::none);
    if (controls.volume != nullptr && ! juce::approximatelyEqual (scene.panel.gain, static_cast<float> (controls.volume->getValue())))
    {
        scene.panel.gain = static_cast<float> (controls.volume->getValue());
        repaint();
    }
}

double AlbumArtworkComponent::speedRatio() const
{
    if (artworkStyle == ArtworkStyle::vinyl) return sourceEffects.vinyl.ratio();
    if (artworkStyle == ArtworkStyle::tapeMachine) return sourceEffects.tape.ratio();
    return 1;
}

void AlbumArtworkComponent::setSourceEffects (SourceEffects value, bool supported)
{
    if (sourceEffects == value && supported == rateAvailable) return;
    sourceEffects = value;
    rateAvailable = supported;
    mediaRate = supported ? value.playbackRate() : 1.;
    scene.deck.vinyl = value.vinyl;
    scene.deck.speedEnabled = supported && value.active (SourceDeck::vinyl);
    updateRotationTimer();
    repaint();
}

void AlbumArtworkComponent::editVinyl (VinylSource value)
{
    auto next = sourceEffects;
    next.vinyl = value;
    if (next == sourceEffects) return;
    setSourceEffects (next, rateAvailable);
    if (onSourceEffectsChange) onSourceEffectsChange (next);
}

void AlbumArtworkComponent::setSpeedTrim (float percent)
{
    auto next = sourceEffects;
    next.setTrim (SourceDeck::vinyl, percent);
    editVinyl (next.vinyl);
}

void AlbumArtworkComponent::toggleRecordSpeed()
{
    auto next = sourceEffects.vinyl;
    next.fast = ! next.fast;
    editVinyl (next);
}

bool AlbumArtworkComponent::animateDeck (double elapsed, bool snap)
{
    auto& d = scene.deck;
    bool moving = false;
    const auto approach = [&] (float& value, bool enabled, double time)
    {
        const float target = enabled ? 1.f : 0.f;
        const auto distance = static_cast<float> (elapsed / time);
        value = snap ? target : std::clamp (target, value - distance, value + distance);
        moving |= ! juce::approximatelyEqual (value, target);
    };
    approach (d.selector, d.vinyl.fast, 135);
    approach (d.key, scene.panel.pressed == Part::play && scene.panel.hover == Part::play, 65);
    approach (d.lamp, d.illuminated, 215);
    approach (d.latch, d.vinyl.locked, 90);
    approach (d.pilot, playbackActive, 110);
    return moving;
}

void AlbumArtworkComponent::updateDeckFocus()
{
    const auto interactive = artworkStyle != ArtworkStyle::cover && transport.play != nullptr;
    const auto name = artworkStyle == ArtworkStyle::vinyl ? I18n::tr ("player.recordPlayer") : I18n::tr ("player.tapeMachineLabel");
    if (interactive == getWantsKeyboardFocus() && (! interactive || getTitle() == name)) return;
    setWantsKeyboardFocus (interactive);
    setTitle (interactive ? name : "");
    setDescription (interactive ? I18n::tr ("player.spaceToPlayOrPauseLeftOr") : "");
    invalidateAccessibilityHandler();
}

bool AlbumArtworkComponent::activate (Part part)
{
    auto* button = buttonFor (part);
    if (! available (part) || button == nullptr || ! button->onClick) return false;
    if (button->getClickingTogglesState()) button->triggerClick();
    else button->onClick();
    return true;
}

bool AlbumArtworkComponent::keyPressed (const juce::KeyPress& key)
{
    if (! getWantsKeyboardFocus() || key.getModifiers().isCommandDown()
        || key.getModifiers().isCtrlDown() || key.getModifiers().isAltDown()) return false;
    const auto code = key.getKeyCode();
    if (code == juce::KeyPress::spaceKey || code == juce::KeyPress::returnKey) return activate (Part::play);
    if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey)
    {
        const bool forward = code == juce::KeyPress::rightKey;
        if (key.getModifiers().isShiftDown()) return activate (forward ? Part::next : Part::previous);
        if (! available (Part::ruler)) return false;
        transport.seek->setValue ((targetPosition + (forward ? 5.0 : -5.0)) / playbackDuration, juce::sendNotificationSync);
        return true;
    }
    if ((code == juce::KeyPress::upKey || code == juce::KeyPress::downKey) && available (Part::volume))
    {
        adjustVolume (transport.volume->getValue() + (code == juce::KeyPress::upKey ? .02 : -.02));
        return true;
    }
    return false;
}

std::unique_ptr<juce::AccessibilityHandler> AlbumArtworkComponent::createAccessibilityHandler()
{
    if (! getWantsKeyboardFocus()) return Component::createAccessibilityHandler();
    juce::AccessibilityActions actions;
    actions.addAction (juce::AccessibilityActionType::press, [this] { activate (Part::play); });
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::button, std::move (actions));
}

juce::Button* AlbumArtworkComponent::buttonFor (Part part) const
{
    if (part == Part::play || part == Part::cue) return transport.play;
    if (part == Part::previous) return transport.previous;
    if (part == Part::next) return transport.next;
    if (part == Part::shuffle) return transport.shuffle;
    if (part == Part::repeat) return transport.repeat;
    if (part == Part::queue) return transport.queue;
    if (part == Part::processing) return transport.processing;
    return nullptr;
}

bool AlbumArtworkComponent::available (Part part) const
{
    if (! isEnabled() || ! isShowing()) return false;
    if (part == Part::sleeve)
        return presentation.threeDimensional || (artworkStyle == ArtworkStyle::tapeMachine && onToggleTapeSleeve);
    if (artworkStyle == ArtworkStyle::cover) return false;
    if (part == Part::lamp || part == Part::rpm || part == Part::lock || part == Part::pitch)
        return artworkStyle == ArtworkStyle::vinyl && presentation.threeDimensional;
    if (auto* button = buttonFor (part)) return button->isEnabled();
    if (part == Part::reference) return transport.reference != nullptr && transport.reference->isEnabled();
    if (part == Part::volume) return transport.volume != nullptr && transport.volume->isEnabled();
    const auto canSeek = part == Part::supply || part == Part::takeup || part == Part::record
        || part == Part::pickup || part == Part::ruler;
    return canSeek && hasPlaybackPosition && transport.seek != nullptr && transport.seek->isEnabled();
}

void AlbumArtworkComponent::hover (Part part)
{
    if (part == scene.panel.hover) return;
    scene.panel.hover = part;
    auto cursor = juce::MouseCursor::PointingHandCursor;
    juce::String hint;
    if (part == Part::sleeve)
    {
        if (presentation.threeDimensional && (presentation.showCover || artworkStyle == ArtworkStyle::cover))
        {
            cursor = juce::MouseCursor::DraggingHandCursor;
            hint = I18n::tr ("player.dragToTurnTheCoverAltClick");
            if (artworkStyle == ArtworkStyle::tapeMachine) hint += I18n::tr ("player.clickToFold");
        }
        else hint = presentation.showCover ? I18n::tr ("player.returnCoverToTheTapeDeck") : I18n::tr ("player.enlargeCover");
    }
    else if (part == Part::cue) hint = playbackActive ? I18n::tr ("player.liftStylusAndPause") : I18n::tr ("player.lowerStylusAndPlay");
    else if (part == Part::lamp) hint = I18n::tr ("player.toggleCueLight");
    else if (part == Part::pitch || part == Part::rpm || part == Part::lock)
    {
        if (part == Part::pitch)
        {
            cursor = juce::MouseCursor::UpDownResizeCursor;
            hint = I18n::tr ("player.dragOrScrollToAdjustPitchShift");
        }
        else if (part == Part::rpm) hint = I18n::tr ("player.switchBetween33RPM1And45");
        else hint = scene.deck.vinyl.locked ? I18n::tr ("player.restorePitchTrim") : I18n::tr ("player.bypassPitchTrimAndUseTheExact");
        if (! scene.deck.speedEnabled)
            hint += rateAvailable ? I18n::tr ("player.visualOnlyEnableInArtworkOptions") : I18n::tr ("player.visualOnlyForThisSource");
    }
    else if (auto* button = buttonFor (part)) hint = button->getTooltip();
    else if (part == Part::volume)
    {
        cursor = juce::MouseCursor::UpDownResizeCursor;
        hint = I18n::tr ("player.dragOrScrollToAdjustVolumeHold");
    }
    else if (part == Part::reference)
    {
        cursor = juce::MouseCursor::UpDownResizeCursor;
        hint = I18n::tr ("player.dragToSet0VUTo18");
    }
    else if (part == Part::ruler)
    {
        cursor = juce::MouseCursor::LeftRightResizeCursor;
        hint = I18n::tr ("player.clickOrDragToSeek");
    }
    else if (part != Part::none)
    {
        cursor = juce::MouseCursor::DraggingHandCursor;
        hint = part == Part::pickup ? I18n::tr ("player.dragTheStylusTowardsTheCentreTo")
             : part == Part::record ? I18n::tr ("player.turnTheRecordToSeek") : I18n::tr ("player.turnTheReelToWindTheTape");
    }
    else cursor = juce::MouseCursor::NormalCursor;
    setMouseCursor (cursor);
    setTooltip (hint);
    repaint();
}

void AlbumArtworkComponent::cancelGesture()
{
    gesture = {};
    const auto wasPressed = scene.panel.pressed != Part::none;
    scene.panel.pressed = Part::none;
    if (wasPressed)
    {
        updateRotationTimer();
        repaint();
    }
    hover (Part::none);
}

void AlbumArtworkComponent::press (Point p, bool resetSleeve)
{
    const auto part = scene.geometry.partAt (p);
    if (! available (part)) return;
    if (resetSleeve && part == Part::sleeve)
    {
        scene.sleevePose = {};
        return repaint();
    }
    hover (part);
    scene.panel.pressed = part;
    gesture.last = gesture.origin = p;
    gesture.initialPose = scene.sleevePose;
    if (artworkStyle == ArtworkStyle::vinyl) updateRotationTimer();
    if (part == Part::pitch)
    {
        const auto& rail = scene.geometry.pitch;
        if (! scene.geometry.carriage.contains (p))
            setSpeedTrim ((rail.getCentreY() - p.y) * 16.f / (rail.getHeight() * .824f));
        gesture.pitch = scene.deck.vinyl.pitch;
        return;
    }
    if (part == Part::rpm || part == Part::lock || part == Part::lamp) return repaint();
    if (part == Part::reference) setTapeReference (p);
    else if (part == Part::volume) gesture.gain = transport.volume->getValue();
    else if (part != Part::sleeve && buttonFor (part) == nullptr)
    {
        if (part == Part::pickup)
        {
            gesture.offset = scene.geometry.stylus - p;
            gesture.rest = armEase (parked);
        }
        gesture.startPosition = visualPosition;
        if (part == Part::record) gesture.spin = rotation;
        gesture.preview = tapeFrame();
        gesture.lastWindMs = juce::Time::getMillisecondCounterHiRes();
        if (part == Part::ruler) drag (p, false);
    }
    repaint();
}

void AlbumArtworkComponent::setTapeReference (Point p)
{
    const auto& lever = scene.geometry.reference;
    const auto fraction = juce::jlimit (0.0f, 1.0f, (lever.getBottom() - p.y) / lever.getHeight());
    transport.reference->setValue (transport.reference->proportionOfLengthToValue (fraction), juce::sendNotificationSync);
    repaint();
}

void AlbumArtworkComponent::adjustVolume (double gain)
{
    transport.volume->setValue (gain, juce::sendNotificationSync);
    scene.panel.gain = static_cast<float> (transport.volume->getValue());
    repaint();
}

void AlbumArtworkComponent::drag (Point p, bool fine)
{
    const auto part = scene.panel.pressed;
    if (! available (part)) return cancelGesture();
    if (part == Part::reference) return setTapeReference (p);
    const auto last = std::exchange (gesture.last, p);
    if (part == Part::sleeve && presentation.threeDimensional
        && (presentation.showCover || artworkStyle == ArtworkStyle::cover))
    {
        const auto delta = p - gesture.origin;
        if (! gesture.turning && delta.getDistanceFromOrigin() < 4) return;
        gesture.turning = true;
        const auto rotationDelta = delta * (juce::MathConstants<float>::pi / scene.geometry.sleeveSize);
        scene.sleevePose = { std::remainder (gesture.initialPose.x + rotationDelta.x, juce::MathConstants<float>::twoPi),
                             std::clamp (gesture.initialPose.y + rotationDelta.y, -1.05f, 1.05f) };
        return repaint();
    }
    if (part == Part::pitch)
    {
        const auto dy = (last.y - p.y) * 16.f / (scene.geometry.pitch.getHeight() * .824f);
        gesture.pitch = std::clamp (gesture.pitch + dy * (fine ? .12f : 1.f), -8.f, 8.f);
        setSpeedTrim (std::abs (gesture.pitch) < (fine ? .015f : .12f) ? 0.f : gesture.pitch);
        return;
    }
    if (part == Part::rpm)
    {
        if (std::abs (p.x - gesture.origin.x) > 3) gesture.turning = true;
        if (gesture.turning && scene.deck.vinyl.fast != (p.x > scene.geometry.rpm.getCentreX())) toggleRecordSpeed();
        return;
    }
    if (part == Part::sleeve || part == Part::lock || part == Part::lamp || buttonFor (part) != nullptr)
        return hover (scene.geometry.partAt (p) == part ? part : Part::none);
    if (part == Part::volume)
    {
        gesture.gain = juce::jlimit (0.0, 1.0, gesture.gain + (last.y - p.y) / (fine ? 720.0 : 160.0));
        return adjustVolume (gesture.gain);
    }
    auto& frame = *gesture.preview;
    if (part == Part::ruler)
    {
        const auto& ruler = scene.geometry.ruler;
        const auto ratio = juce::jlimit (0.0f, 1.0f, (p.x - ruler.getX()) / ruler.getWidth());
        const auto now = juce::Time::getMillisecondCounterHiRes();
        const auto elapsed = now - std::exchange (gesture.lastWindMs, now);
        wind (frame, ratio * playbackDuration, ratio, std::clamp (elapsed, 0.0, 50.0) * windingSpeed);
        return repaint();
    }
    const auto from = scene.geometry.onDisc (part, last + gesture.offset);
    const auto to = scene.geometry.onDisc (part, p + gesture.offset);
    const auto r0 = from.getDistanceFromOrigin(), r1 = to.getDistanceFromOrigin();
    double change = 0.0;
    if (part == Part::pickup)
    {
        // The first part of a drag from the cradle crosses the space outside the lead-in.
        if (gesture.rest > 0.0f)
        {
            const auto remaining = std::max (0.0f, r0 - .92f);
            gesture.rest *= remaining > 0 ? juce::jlimit (0.0f, 1.0f, (r1 - .92f) / remaining) : 0.0f;
            if (gesture.rest > 0.0f) return repaint();
        }
        // Groove radii run from .46 to .275 of the diameter.
        change = (std::min (.92f, r0) - std::min (.92f, r1)) * playbackDuration / .37;
    }
    else
    {
        if (r0 < .08f || r1 < .08f) return;
        const double delta = std::atan2 (from.x * to.y - from.y * to.x, from.x * to.x + from.y * to.y);
        if (part == Part::record) change = delta / recordSpeed * mediaRate / speedRatio();
        else
        {
            // Invert the integral of angular speed as the square of the pack radius changes linearly.
            const auto supply = part == Part::supply;
            const auto r = TapeMachineArtwork::tapeRadius (frame.progress, supply);
            const auto start = TapeMachineArtwork::tapeRadius (0, supply);
            const auto end = TapeMachineArtwork::tapeRadius (1, supply);
            const auto slope = (end * end - start * start) / playbackDuration;
            const auto step = -delta / TapeMachineArtwork::travelPerSecond;
            change = step * (r + .25 * slope * step);
        }
    }
    const auto next = juce::jlimit (0.0, playbackDuration, frame.positionSeconds + change);
    if (part == Part::record)
        gesture.spin = std::fmod (gesture.spin + (next - frame.positionSeconds) * recordSpeed * speedRatio() / mediaRate,
                                  juce::MathConstants<double>::twoPi);
    if (artworkStyle == ArtworkStyle::tapeMachine)
        wind (frame, next, next / playbackDuration);
    else
    {
        frame.positionSeconds = next;
        frame.progress = next / playbackDuration;
    }
    repaint();
}

void AlbumArtworkComponent::release (Point p)
{
    const auto part = scene.panel.pressed;
    if (! available (part)) return cancelGesture();
    const auto hit = scene.geometry.partAt (p);
    const auto held = gesture;
    cancelGesture();
    if (available (hit)) hover (hit);
    if (part == Part::rpm || part == Part::lock || part == Part::lamp)
    {
        if (hit != part) return;
        if (part == Part::rpm)
        {
            if (! held.turning) toggleRecordSpeed();
            return;
        }
        if (part == Part::lock)
        {
            auto next = sourceEffects.vinyl;
            next.locked = ! next.locked;
            return editVinyl (next);
        }
        scene.deck.illuminated = ! scene.deck.illuminated;
        updateRotationTimer();
        repaint();
        return;
    }
    if (part == Part::sleeve)
    {
        if (! held.turning && hit == part && artworkStyle == ArtworkStyle::tapeMachine && onToggleTapeSleeve)
            onToggleTapeSleeve();
        return;
    }
    if (buttonFor (part) != nullptr)
    {
        if (hit == part) activate (part);
        return;
    }
    if (! held.preview || juce::approximatelyEqual (held.preview->positionSeconds, held.startPosition)) return;
    auto frame = *held.preview;
    const auto ratio = transport.seek->getNormalisableRange().snapToLegalValue (frame.progress);
    if (juce::approximatelyEqual (ratio, transport.seek->getValue())) return;
    const auto seconds = ratio * playbackDuration;
    // A ruler click picks a destination. Let the transport's seek drive the
    // wind, including clicks with no time between pointer down and up.
    if (part == Part::ruler && held.last == held.origin)
        return transport.seek->setValue (ratio, juce::sendNotificationSync);
    // Hand the pose back at the drop point so the clock doesn't wind through the same distance twice.
    playbackMove.reset();
    if (artworkStyle == ArtworkStyle::tapeMachine)
    {
        wind (frame, seconds, ratio);
        tapeSupplyAngle = frame.supplyAngle;
        tapeTakeupAngle = frame.takeupAngle;
        tapeTravel = frame.travel;
        tapeEngagement = frame.engagement;
        tapeRate = 0;
    }
    else
    {
        if (part == Part::record) rotation = held.spin;
        parked = 0;
        cueLift = 1;
    }
    tonearmLift = 0;
    tonearmAngle = targetTonearmAngle = tonearmAngleForProgress (ratio);
    visualProgress = trackedProgress = targetProgress = ratio;
    lastPlaybackPosition = visualPosition = trackedPosition = targetPosition = seconds;
    transport.seek->setValue (ratio, juce::sendNotificationSync);
    updateRotationTimer();
}

bool AlbumArtworkComponent::hitTest (int x, int y)
{
    return Component::hitTest (x, y) && scene.geometry.insideClip (juce::Point<int> (x, y).toFloat());
}

void AlbumArtworkComponent::mouseMove (const juce::MouseEvent& e)
{
    const auto part = scene.geometry.partAt (e.position);
    hover (available (part) ? part : Part::none);
}
void AlbumArtworkComponent::mouseExit (const juce::MouseEvent&) { hover (Part::none); }
void AlbumArtworkComponent::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown() || e.mods.isPopupMenu()) return;
    press (e.position, e.mods.isAltDown());
}
void AlbumArtworkComponent::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (scene.geometry.partAt (e.position) == Part::pitch && available (Part::pitch)) setSpeedTrim (0);
}
void AlbumArtworkComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (scene.panel.pressed != Part::none) drag (e.position, e.mods.isShiftDown());
}
void AlbumArtworkComponent::mouseUp (const juce::MouseEvent& e)
{
    if (scene.panel.pressed != Part::none) release (e.position);
}
void AlbumArtworkComponent::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const auto part = scene.geometry.partAt (e.position);
    if (part == Part::pitch && available (part))
    {
        if (! wheel.isInertial && std::abs (wheel.deltaY) > 0)
            setSpeedTrim (scene.deck.vinyl.pitch + std::copysign (e.mods.isShiftDown() ? .01f : .1f, wheel.deltaY));
        return;
    }
    if (part != Part::volume || ! available (part))
        return Component::mouseWheelMove (e, wheel);
    if (wheel.isInertial || juce::approximatelyEqual (wheel.deltaY, 0.0f)) return;
    hover (Part::volume);
    const auto step = e.mods.isShiftDown() ? .01 : .025;
    adjustVolume (transport.volume->getValue() + std::copysign (step, wheel.deltaY));
}

float AlbumArtworkComponent::displayedAngle() const
{
    const auto tracking = gesture.preview ? tonearmAngleForProgress (gesture.preview->progress) : tonearmAngle;
    const auto rest = gesture.preview ? gesture.rest : armEase (parked);
    return tracking * (1.f - rest) * (1.f - (gesture.preview ? 0.f : armEase (2 * std::min (overlap, 1 - overlap))));
}

float AlbumArtworkComponent::displayedLift() const
{
    return armEase (std::max ({ cueLift, tonearmLift, static_cast<float> (4 * overlap * (1 - overlap)) }));
}

float AlbumArtworkComponent::displayedRotation() const
{
    return static_cast<float> (scene.panel.pressed == Part::record ? gesture.spin : rotation);
}

float AlbumArtworkComponent::restTarget() const
{
    return ! hasPlaybackPosition || (! playbackActive && (targetPosition <= 0 || targetProgress >= 1)) ? 1.0f : 0.0f;
}


juce::Image AlbumArtworkComponent::blendedAmbience (juce::Rectangle<float> bounds) const
{
    const bool mixing = alternateAmbience.isValid() && ambience.isValid();
    const auto& from = mixing ? ambience : outgoing;
    const auto& to = mixing ? alternateAmbience : ambience;
    const auto amount = mixing ? alternateWeight : blend;
    if (amount >= 1.0f) return to;
    if (amount <= 0.0f) return from;
    const auto resolution = std::max ({ 1, from.getWidth(), from.getHeight(), to.getWidth(), to.getHeight() });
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
    auto result = fitted (from);
    const auto incoming = fitted (to);
    juce::Image::BitmapData previous (result, juce::Image::BitmapData::readWrite);
    juce::Image::BitmapData next (incoming, juce::Image::BitmapData::readOnly);
    const auto weight = static_cast<juce::uint32> (juce::roundToInt (amount * 256.0f));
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
    if (display != Display::ambience) scene.setSource (title, artwork);
    if (ambience != blur)
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        const int duration = display == Display::ambience && overlap <= 0 && isShowing() && skin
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

    refreshMotionStyle (adapter);
    SkinRenderContext context;
    context.primaryText = title;
    context.secondaryText = stableId;
    context.iconName = stableId.isEmpty() ? "empty" : "track";
    context.bounds = getLocalBounds().toFloat();
    context.contentBounds = context.bounds;
    context.extraLookup = [hasTrack = stableId.isNotEmpty(),
                           hasImage = artwork.isValid() || ambience.isValid() || outgoing.isValid(), ratio = aspectRatio,
                           brightness = alternateAmbience.isValid() && ambience.isValid()
                               ? ambienceBrightness + (alternateBrightness - ambienceBrightness) * alternateWeight
                               : outgoingBrightness + (ambienceBrightness - outgoingBrightness) * blend,
                           physical = display == Display::cover && presentation.threeDimensional,
                           additional = extraContext] (
                              std::string_view path)
        -> std::optional<SkinExpressionValue>
    {
        if (path == "artwork.hasTrack") return SkinExpressionValue (hasTrack);
        if (path == "artwork.hasImage") return SkinExpressionValue (hasImage);
        if (path == "artwork.aspectRatio") return SkinExpressionValue (ratio);
        if (path == "artwork.ambienceBrightness") return SkinExpressionValue (static_cast<double> (brightness));
        if (path == "artwork.physical") return SkinExpressionValue (physical);
        return additional ? additional (path) : std::nullopt;
    };
    static_cast<void> (adapter->drawCustomSlot (
        graphics, *this, SkinRenderTarget::artwork, "frame.background",
        SkinRenderTarget::surface, context));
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
                        .followedBy (juce::AffineTransform::rotation (static_cast<float> (0.035 * motion.ambienceDrift * std::sin (ambienceMotionSeconds * 0.07)), centre.x, centre.y))
                        .translated (style->bounds.getWidth() * static_cast<float> (0.025 * motion.ambienceDrift * std::sin (ambienceMotionSeconds * 0.11)),
                                     style->bounds.getHeight() * static_cast<float> (0.025 * motion.ambienceDrift * std::sin (ambienceMotionSeconds * 0.09)));
                }
                graphics.drawImageTransformed (image, transform, false);
            }
        }
    }
    const bool rendered = display == Display::cover && (artworkStyle != ArtworkStyle::cover || presentation.threeDimensional);
    if (! rendered)
        static_cast<void> (adapter->drawCustomComponent (
            graphics, *this, SkinRenderTarget::artwork, context));

    scene.geometry = {};
    if (rendered || (display == Display::cover && artwork.isValid()))
    {
        const auto placementMode = getProperties().getWithDefault (
            JuceSkinAdapter::presentationProperty, "contain").toString();
        const juce::RectanglePlacement placement (
            placementMode == "cover"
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
            if (rendered) scene.geometry.imageClip = std::move (clipPath);
        }
        if (rendered)
            scene.setMaterials (artworkMaterials (adapter->tokensFor (*this, SkinRenderTarget::artwork)));
        const juce::ScopedValueSetter<ArtworkScene::LayerPainter> paintLayers (scene.paintLayer,
            [this, adapter, &context] (juce::Graphics& g, ArtworkScene::Layer layer,
                                       juce::Rectangle<float> bounds, juce::AffineTransform pose)
        {
            if (! adapter->hasSlotStyle (*this, SkinRenderTarget::artwork, layer.slot)) return false;
            juce::Graphics::ScopedSaveState saved (g);
            g.addTransform (juce::AffineTransform::translation (bounds.getPosition()).followedBy (pose));
            SkinRenderContext local;
            local.bounds = local.contentBounds = bounds.withZeroOrigin();
            const auto isLabel = layer.labelText.isNotEmpty();
            if (isLabel)
            {
                local.primaryText = std::move (layer.labelText);
                local.textAlignment = "center";
            }
            juce::Path clip;
            if (! isLabel && (layer.control == Part::supply || layer.control == Part::takeup || layer.control == Part::record))
                clip.addEllipse (local.bounds);
            else
                clip.addRectangle (local.bounds);
            g.reduceClipRegion (clip);
            local.state.enabled = layer.control == Part::none ? isEnabled() : available (layer.control);
            local.state.hover = layer.control != Part::none && scene.panel.hover == layer.control;
            local.state.pressed = layer.control != Part::none && scene.panel.pressed == layer.control;
            local.state.dragging = local.state.pressed && gesture.last != gesture.origin
                && (gesture.preview.has_value() || gesture.turning || layer.control == Part::pitch || layer.control == Part::volume);
            local.state.selected = layer.selected;
            local.normalisedValue = std::clamp (layer.value, 0., 1.);
            local.extraLookup = [name = layer.name, &context] (std::string_view path)
                -> std::optional<SkinExpressionValue>
            {
                if (path == "artwork.part") return SkinExpressionValue (juce::String (name));
                return context.extraLookup (path);
            };
            return adapter->drawCustomSlot (g, *this, SkinRenderTarget::artwork, layer.slot,
                isLabel ? SkinRenderTarget::label : SkinRenderTarget::surface, std::move (local),
                juce::String (presentation.threeDimensional ? "physical:" : "flat:") + layer.name);
        });
        const auto device = rendered ? scene.compose (graphics, imageBounds, artworkStyle, presentation) : imageBounds;
        scene.panel.progress = gesture.preview ? gesture.preview->progress : visualProgress;
        scene.panel.playing = playbackActive;
        if (artworkStyle == ArtworkStyle::cover && presentation.threeDimensional)
            scene.drawSleeve (graphics, device, artworkStyle, true);
        else if (artworkStyle == ArtworkStyle::vinyl && presentation.threeDimensional)
        {
            scene.panel.duration = playbackDuration;
            scene.drawTurntable (graphics, device, displayedRotation(), displayedAngle(), displayedLift());
        }
        else if (artworkStyle == ArtworkStyle::vinyl)
            drawVinyl (graphics, device, context);
        else if (artworkStyle == ArtworkStyle::tapeMachine)
        {
            auto& panel = scene.panel;
            if (! presentation.threeDimensional)
                panel.surface = adapter->colourTokenFor (*this, SkinRenderTarget::artwork,
                    darkAppearance ? "colors.studio.surface" : "colors.listening.surface",
                    darkAppearance ? juce::Colour (0xff2e2e31) : juce::Colour (0xffe7e6e3));
            panel.duration = playbackDuration;
            panel.systemSource = transport.processing != nullptr;
            panel.processing = panel.systemSource
                && transport.processing->getProperties()[SkinComponentBindings::iconNameProperty].toString() == "stop";
            panel.shuffled = transport.shuffle != nullptr && transport.shuffle->getToggleState();
            panel.repeating = transport.repeat != nullptr && transport.repeat->getToggleState();
            panel.repeatOne = panel.repeating
                && transport.repeat->getProperties()[SkinComponentBindings::iconNameProperty].toString() == "repeatOne";
            panel.queueOpen = transport.queue != nullptr && transport.queue->getToggleState();
            panel.canShuffle = available (Part::shuffle);
            panel.canRepeat = available (Part::repeat);
            panel.canOpen = available (panel.systemSource ? Part::processing : Part::queue);
            panel.canCalibrate = available (Part::reference);
            if (transport.reference != nullptr) panel.reference = juce::roundToInt (transport.reference->getValue());
            scene.drawTape (graphics, device, tapeMachine, tapeFrame(), tapeLevels, presentation.threeDimensional);
        }
        else
            graphics.drawImageTransformed (
                artwork,
                placement.getTransformToFit (artwork.getBounds().toFloat(), device),
                false);
    }

    context.state.focused = open.isEnabled() && JuceSkinAdapter::hasVisibleKeyboardFocus (open);
    if (getWantsKeyboardFocus() && ! scene.geometry.play.isEmpty() && JuceSkinAdapter::hasVisibleKeyboardFocus (*this))
    {
        context.state.focused = true;
        context.bounds = context.contentBounds = scene.geometry.play.expanded (2.f);
    }
    static_cast<void> (adapter->drawCustomSlot (
        graphics, *this, SkinRenderTarget::artwork, "frame.overlay",
        SkinRenderTarget::surface, std::move (context)));
}

void AlbumArtworkComponent::setArtworkStyle (ArtworkStyle style)
{
    setArtworkStyle (style, ArtworkPreferences {}.forStyle (style));
}

void AlbumArtworkComponent::setDarkAppearance (bool dark)
{
    if (darkAppearance == dark) return;
    darkAppearance = dark;
    repaint();
}

void AlbumArtworkComponent::setCredits (const juce::String& album, const juce::String& artist)
{
    if (scene.setCredits (album, artist)) repaint();
}

void AlbumArtworkComponent::setArtworkStyle (ArtworkStyle style, ArtworkPresentation options)
{
    if (artworkStyle == style && presentation == options) return;
    if (display == Display::cover && style == ArtworkStyle::tapeMachine && options.threeDimensional)
        prepareTapeArtwork();
    cancelGesture();
    scene.geometry = {};
    scene.sleevePose = {};
    presentation = options;
    // SkinLayoutHost transitions the page, including its outgoing artwork.
    artworkStyle = style;
    updateDeckFocus();
    updateRotationTimer();
    repaint();
}

void AlbumArtworkComponent::setTapeLevels (float left, float right)
{
    const juce::Point<float> next { left, right };
    if (tapeLevels == next) return;
    tapeLevels = next;
    if (! isTimerRunning()) repaint();
}

void AlbumArtworkComponent::setPlaybackActive (bool active)
{
    if (playbackActive != active)
    {
        tapeRate = 0;
        lastMotionTick = juce::Time::getMillisecondCounterHiRes();
        repaint();
    }
    playbackActive = active;
    updateRotationTimer();
}

float AlbumArtworkComponent::tonearmAngleForProgress (double progress)
{
    const auto radius = static_cast<float> (0.46 - 0.185 * juce::jlimit (0.0, 1.0, progress));
    const auto toCentre = juce::Point<float> (0.5f, 0.5f) - tonearmPivot;
    const auto distance = toCentre.getDistanceFromOrigin();
    const auto along = (armLength * armLength - radius * radius + distance * distance) / (2.0f * distance);
    const auto across = std::sqrt (juce::jmax (0.0f, armLength * armLength - along * along));
    const auto direction = toCentre / distance;
    const auto needle = tonearmPivot + direction * along + juce::Point<float> (direction.y, -direction.x) * across;
    return std::atan2 (tonearmPivot.x - needle.x, needle.y - tonearmPivot.y);
}

juce::Point<float> AlbumArtworkComponent::needlePosition (float angle)
{
    return tonearmPivot + juce::Point<float> (-std::sin (angle), std::cos (angle)) * armLength;
}

bool AlbumArtworkComponent::canAnimateArtwork() const
{
    const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    return display == Display::cover && artworkStyle != ArtworkStyle::cover
        && isShowing() && skin != nullptr && ! skin->reduceMotionFor (*this, SkinRenderTarget::artwork);
}

void AlbumArtworkComponent::setOverlap (double phase, const juce::Image& otherCover,
                                         const juce::Image& otherAmbience, float otherBrightness)
{
    if (phase <= 0 && overlap <= 0) return;
    const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    overlap = skin && skin->reduceMotionFor (*this, SkinRenderTarget::artwork) ? 0 : phase;
    alternateWeight = static_cast<float> (.5 - .5 * std::cos (juce::MathConstants<double>::pi * std::min (overlap, 1 - overlap)));
    if (display == Display::cover)
        scene.setAlternateCover (otherCover, artworkStyle != ArtworkStyle::cover ? alternateWeight : 0.f);
    alternateAmbience = overlap > 0 ? otherAmbience : juce::Image {};
    alternateBrightness = otherBrightness;
    repaint();
}

void AlbumArtworkComponent::setPlaybackPosition (juce::String id, double position, double duration, uint64_t selection)
{
    setPlaybackPositionAt (std::move (id), position, duration, juce::Time::getMillisecondCounterHiRes(), selection);
}

void AlbumArtworkComponent::setPlaybackPositionAt (juce::String id, double position, double duration, double now,
                                                    uint64_t selection)
{
    updatePlaybackMotion (now);
    const bool valid = id.isNotEmpty() && std::isfinite (position) && std::isfinite (duration) && duration > 0.0;
    const bool changedTrack = id != playbackTrackId;
    const bool newSelection = selection != 0 && selection != selectionRevision;
    selectionRevision = selection;
    const bool tape = artworkStyle == ArtworkStyle::tapeMachine;
    if (changedTrack || (gesture.preview && ! valid)) cancelGesture();
    playbackDuration = valid ? duration : 0;
    const auto elapsed = juce::jmax (0.0, now - lastPlaybackUpdate) / 1000.0;
    const bool jumped = valid && hasPlaybackPosition
        && (position < lastPlaybackPosition - 0.65 || position > lastPlaybackPosition + elapsed * mediaRate + 0.65);
    targetTonearmAngle = valid ? tonearmAngleForProgress (position / duration) : 0.f;
    targetProgress = valid ? juce::jlimit (0.0, 1.0, position / duration) : tape && id.isNotEmpty() ? 0. : 0.5;
    targetPosition = valid ? juce::jlimit (0.0, duration, position) : 0.0;
    const auto animate = canAnimateArtwork();
    const auto advancing = tape && valid && playbackActive && hasPlaybackPosition && ! jumped && ! changedTrack;
    // A UI refresh can republish the same audio buffer. Keep the clock anchored
    // to the last distinct position so a duplicate cannot briefly brake the reels.
    const auto repeated = advancing && juce::approximatelyEqual (targetPosition, lastPlaybackPosition);
    if (! advancing)
        tapeRate = tape && playbackActive && valid && changedTrack ? mediaRate : 0;
    else if (! repeated && elapsed > .001)
    {
        const auto sampleRate = std::clamp ((targetPosition - lastPlaybackPosition) / elapsed, 0.0, 4.0);
        const auto weight = tapeRate > 0 ? 1.0 - std::exp (-elapsed / .55) : 1.0;
        tapeRate += (sampleRate - tapeRate) * weight;
    }
    if (animate && (tape || overlap > 0) && (changedTrack || valid != hasPlaybackPosition))
    {
        // The counter follows the new song immediately. A direct selection
        // winds the packs from their previous fill, even while duration loads.
        visualPosition = trackedPosition = targetPosition;
        trackedProgress = targetProgress;
        const bool winding = tape && playbackMove && playbackMove->changingTrack;
        if (tape && changedTrack && newSelection && overlap <= 0 && (hasPlaybackPosition || winding))
            playbackMove = PlaybackMove { now, tonearmAngle, tonearmLift, parked, true, visualProgress - targetProgress, 0 };
        else if (changedTrack || ! winding)
        {
            playbackMove.reset();
            visualProgress = targetProgress;
            tonearmAngle = targetTonearmAngle;
            tonearmLift = 0;
            if (! valid || ! hasPlaybackPosition) tapeEngagement = 0;
        }
    }
    else if (animate && (changedTrack || valid != hasPlaybackPosition || jumped))
    {
        trackedProgress = targetProgress;
        trackedPosition = targetPosition;
        playbackMove = PlaybackMove { now, tonearmAngle, tonearmLift, parked, changedTrack && valid,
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
    lastPlaybackPosition = targetPosition;
    if (! repeated) lastPlaybackUpdate = now;
    updateRotationTimer();
    repaint();
}

void AlbumArtworkComponent::updatePlaybackMotion (double now)
{
    const auto elapsed = juce::jmax (0.0, now - lastMotionTick);
    lastMotionTick = now;
    auto frame = TapeMachineArtwork::Frame { visualProgress, tapeSupplyAngle, tapeTakeupAngle, tapeTravel, visualPosition };
    if (artworkStyle == ArtworkStyle::vinyl)
    {
        const auto approach = [elapsed] (float current, float target, double ms)
        {
            if (ms <= 0) return target;
            const auto step = static_cast<float> (elapsed / ms);
            return juce::jlimit (current - step, current + step, target);
        };
        animateDeck (elapsed, false);
        const auto targetMotor = playbackActive ? static_cast<float> (speedRatio()) : 0.f;
        motorSpeed = approach (static_cast<float> (motorSpeed), targetMotor, playbackActive ? 360 : 240);
        const auto rest = restTarget();
        // Spend elapsed time in order, including ticks that cross a phase boundary.
        if (rest > 0)
        {
            const auto liftTime = (1.0f - cueLift) * static_cast<double> (motion.armLift);
            cueLift = approach (cueLift, 1, motion.armLift);
            if (elapsed >= liftTime)
                parked = motion.armSweep == 0 ? 1.f : std::min (1.0f, parked + static_cast<float> ((elapsed - liftTime) / motion.armSweep));
        }
        else
        {
            const auto swingTime = parked * static_cast<double> (motion.armSweep);
            parked = approach (parked, 0, motion.armSweep);
            if (! playbackActive || gesture.preview) cueLift = approach (cueLift, 1, gesture.preview ? 90 : motion.armLift);
            else if (elapsed >= swingTime)
                cueLift = motion.armLift == 0 ? 0.f : std::max (0.0f, cueLift - static_cast<float> ((elapsed - swingTime) / motion.armLift));
        }
    }
    // Keep the transport clock running during winding. The seek offset fades
    // out onto that same clock, preserving its velocity at the handoff.
    const auto smoothing = 1.0 - std::exp (-elapsed / 120.0);
    // Interpolate between distinct audio positions at display cadence.
    const auto tape = artworkStyle == ArtworkStyle::tapeMachine;
    const auto rewinding = tape && playbackMove && playbackMove->changingTrack;
    double rewindDistance = 0;
    const auto lead = tape && playbackActive && hasPlaybackPosition
        ? std::min (playbackDuration - targetPosition, tapeRate * std::clamp ((now - lastPlaybackUpdate) * .001, 0.0, .25)) : 0.0;
    trackedPosition += (targetPosition + lead - trackedPosition) * smoothing;
    trackedProgress = tape && hasPlaybackPosition ? trackedPosition / playbackDuration
        : trackedProgress + (targetProgress - trackedProgress) * smoothing;
    if (playbackMove)
    {
        const auto move = *playbackMove;
        const auto duration = tape ? tapeWindMilliseconds : motion.armMove;
        const auto phase = duration == 0 ? 1.0 : (now - move.started) / duration;
        const auto interpolate = [&] (double t) { return tape ? ease (t) : armEase (t); };
        tonearmLift = phase < 0.2 ? move.lift + (1.0f - move.lift) * interpolate (phase / 0.2)
                                 : 1.0f - interpolate ((phase - 0.75) / 0.25);
        if (rewinding)
        {
            // Integrate the same eased belt travel at every display rate.
            const auto swept = ease (phase) - ease (phase - elapsed / tapeWindMilliseconds);
            rewindDistance = -windingSpeed * tapeWindMilliseconds * swept;
        }
        else if (move.changingTrack)
        {
            if (artworkStyle == ArtworkStyle::vinyl)
            {
                parked = phase < .5 ? move.rest + (1.0f - move.rest) * armEase ((phase - .2) / .3)
                                    : 1.0f - (1.0f - restTarget()) * armEase ((phase - .5) / .25);
                cueLift = ! playbackActive || parked > 0 ? 1.f : 0.f;
            }
            const auto outerAngle = tonearmAngleForProgress (0.0);
            tonearmAngle = phase < 0.55 ? move.angle + (outerAngle - move.angle) * armEase ((phase - 0.2) / 0.35)
                : outerAngle + (targetTonearmAngle - outerAngle) * armEase ((phase - 0.55) / 0.2);
        }
        else tonearmAngle = move.angle + (targetTonearmAngle - move.angle) * interpolate ((phase - 0.2) / 0.55);
        const auto fraction = tape ? ease (phase) : armEase ((phase - 0.2) / 0.55);
        visualProgress = trackedProgress + move.progressOffset * (1.0 - fraction);
        visualPosition = trackedPosition + move.positionOffset * (1.0 - fraction);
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
    if (tape && canAnimateArtwork() && (hasPlaybackPosition || rewinding))
    {
        const auto playingDistance = (visualPosition - frame.positionSeconds) * TapeMachineArtwork::travelPerSecond;
        turnReels (frame, rewindDistance + std::clamp (playingDistance, -windingSpeed * elapsed, windingSpeed * elapsed),
                   visualProgress);
        const auto factor = speedRatio() / mediaRate;
        tapeSupplyAngle += (frame.supplyAngle - tapeSupplyAngle) * factor;
        tapeTakeupAngle += (frame.takeupAngle - tapeTakeupAngle) * factor;
        tapeTravel += (frame.travel - tapeTravel) * factor;
    }
    const auto engagement = playbackActive && hasPlaybackPosition && ! gesture.preview ? 1.0f - tonearmLift : 0.0f;
    if (motion.tapeEngage == 0) tapeEngagement = engagement;
    else tapeEngagement += (engagement - tapeEngagement) * static_cast<float> (1.0 - std::exp (-elapsed / motion.tapeEngage));
    if (std::abs (tapeEngagement - engagement) < 0.001f) tapeEngagement = engagement;
    if (gesture.preview) gesture.preview->engagement = tapeEngagement;
}

TapeMachineArtwork::Frame AlbumArtworkComponent::tapeFrame() const
{
    if (gesture.preview) return *gesture.preview;
    return { visualProgress, tapeSupplyAngle, tapeTakeupAngle, tapeTravel, visualPosition,
             tapeEngagement * (1.f - ease (2 * std::min (overlap, 1 - overlap))),
             hasPlaybackPosition, playbackActive && hasPlaybackPosition };
}

void AlbumArtworkComponent::visibilityChanged()
{
    if (! isShowing()) cancelGesture();
    if (display == Display::cover && isShowing()) updatePlaybackMotion (juce::Time::getMillisecondCounterHiRes());
    updateRotationTimer();
}
void AlbumArtworkComponent::parentHierarchyChanged()
{
    if (! isShowing()) cancelGesture();
    updateRotationTimer();
}
void AlbumArtworkComponent::lookAndFeelChanged()
{
    updateRotationTimer();
}

float AlbumArtworkComponent::armEase (double t) const
{
    return motion.armEasing ? static_cast<float> (SkinAnimationEngine::applyEasing (*motion.armEasing, t)) : ease (t);
}

void AlbumArtworkComponent::refreshMotionStyle (const JuceSkinAdapter* skin)
{
    motion = {};
    const auto* tokens = skin != nullptr ? skin->tokensFor (*this, SkinRenderTarget::artwork) : nullptr;
    if (tokens == nullptr) return;
    if (display == Display::ambience)
    {
        if (const auto* value = tokens->find<double> ("metrics.artwork.ambienceDrift"))
            motion.ambienceDrift = std::clamp (*value, 0., 1.);
        if (const auto* value = tokens->find<double> ("metrics.artwork.ambienceSpeed"))
            motion.ambienceSpeed = std::clamp (*value, 0., 3.);
        return;
    }
    const auto duration = [&] (const char* key, int& ms)
    {
        if (const auto* value = tokens->find<int64_t> (key)) ms = static_cast<int> (*value);
    };
    duration ("durations.artwork.armLift", motion.armLift);
    duration ("durations.artwork.armSweep", motion.armSweep);
    duration ("durations.artwork.armMove", motion.armMove);
    duration ("durations.artwork.tapeEngage", motion.tapeEngage);
    if (const auto* name = tokens->find<juce::String> ("strings.artwork.armEasing"))
        motion.armEasing = skinAnimationEasingFromName (*name);
}

void AlbumArtworkComponent::updateRotationTimer()
{
    const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    refreshMotionStyle (skin);
    if (display == Display::ambience)
    {
        const bool animate = playbackActive && ambience.isValid() && isShowing() && skin != nullptr
            && motion.ambienceDrift > 0 && motion.ambienceSpeed > 0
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
    if (! animated || artworkStyle != ArtworkStyle::vinyl)
    {
        parked = restTarget();
        cueLift = playbackActive && hasPlaybackPosition ? 0.0f : 1.0f;
        motorSpeed = playbackActive ? speedRatio() : 0;
        animateDeck (0, true);
    }
    const auto cueing = artworkStyle == ArtworkStyle::vinyl
        && (! juce::approximatelyEqual (parked, restTarget())
            || ! juce::approximatelyEqual (cueLift, playbackActive && hasPlaybackPosition ? 0.0f : 1.0f)
            || motorSpeed > 0 || animateDeck (0, false));
    const auto tape = artworkStyle == ArtworkStyle::tapeMachine;
    const auto engagement = playbackActive && hasPlaybackPosition ? 1.0f : 0.0f;
    const auto rotating = animated && ((playbackActive && (! tape || hasPlaybackPosition))
        || cueing || playbackMove.has_value() || (tape && std::abs (tapeEngagement - engagement) > 0.001f));
    if (rotating && ! isTimerRunning())
    {
        lastRotationTick = juce::Time::getMillisecondCounterHiRes();
        if (artworkStyle == ArtworkStyle::vinyl && ! playbackMove) lastMotionTick = lastRotationTick;
        startTimerHz (60);
    }
    else if (! rotating) stopTimer();
}

void AlbumArtworkComponent::updatePlatter (double now)
{
    if (artworkStyle == ArtworkStyle::vinyl && motorSpeed > 0 && scene.panel.pressed != Part::record)
        rotation = std::fmod (rotation + (now - lastRotationTick) * motorSpeed * recordSpeed / 1000.0,
                              juce::MathConstants<double>::twoPi);
    lastRotationTick = now;
}

void AlbumArtworkComponent::timerCallback()
{
    updateRotationTimer();
    if (! isTimerRunning()) return;
    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (display == Display::ambience)
    {
        ambienceMotionSeconds += motion.ambienceSpeed * juce::jlimit (0.0, 0.2, (now - lastRotationTick) / 1000.0);
        lastRotationTick = now;
        repaint();
        return;
    }
    updatePlatter (now);
    updatePlaybackMotion (now);
    repaint();
}

void AlbumArtworkComponent::drawVinyl (juce::Graphics& graphics, juce::Rectangle<float> bounds,
                                     const SkinRenderContext& context)
{
    const auto diameter = std::min (bounds.getWidth(), bounds.getHeight());
    const auto area = bounds.withSizeKeepingCentre (diameter, diameter);
    const auto customRecord = scene.drawLayer (graphics, { "vinyl.record", "record", Part::record, scene.panel.progress },
        area, juce::AffineTransform::rotation (displayedRotation(), area.getCentreX(), area.getCentreY()));
    const auto size = juce::jlimit (1, 2048, juce::roundToInt (diameter * 2.0f));
    if (! customRecord && (vinylScene.isNull() || vinylScene.getWidth() != size))
    {
        vinylScene = juce::Image (juce::Image::ARGB, size, size, true, juce::SoftwareImageType());
        juce::Graphics g (vinylScene);
        const auto side = static_cast<float> (size);
        const auto centre = side * 0.5f;
        const auto disc = vinylScene.getBounds().toFloat().reduced (2.0f);
        g.setColour (juce::Colour (0xff181a1d));
        g.fillEllipse (disc);
        g.setColour (juce::Colour (0xffa6a8a4));
        g.drawEllipse (disc.reduced (side * .003f), side * .002f);
        g.setColour (juce::Colour (0xff44474a));
        g.drawEllipse (disc.reduced (side * .012f), side * .0015f);
        for (int groove = 0; groove < 60; ++groove)
        {
            const bool band = groove % 12 == 0;
            const auto radius = side * (.225f + static_cast<float> (groove) * .0042f);
            g.setColour (juce::Colour (band ? 0xff41444a : 0xff282a2e));
            g.drawEllipse (centre - radius, centre - radius, 2 * radius, 2 * radius, side * (band ? .0022f : .0012f));
        }
    }
    if (! customRecord)
        graphics.drawImageTransformed (vinylScene, juce::RectanglePlacement (juce::RectanglePlacement::centred)
            .getTransformToFit (vinylScene.getBounds().toFloat(), area), false);

    // Concentric grooves keep the same silhouette as the record turns.
    const auto label = area.withSizeKeepingCentre (diameter * .405f, diameter * .405f);
    const auto customRim = scene.drawLayer (graphics, { "vinyl.labelRim", "labelRim", Part::none, scene.panel.progress },
                                            label.expanded (diameter * .01f));
    {
        juce::Graphics::ScopedSaveState saved (graphics);
        juce::Path circle;
        circle.addEllipse (label);
        graphics.reduceClipRegion (circle);
        if (artwork.isValid())
        {
            scene.drawCover (graphics, label, displayedRotation());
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
    if (! customRim)
    {
        graphics.setColour (juce::Colour (0xffeeeae0));
        graphics.drawEllipse (label, diameter * .002f);
        graphics.setColour (juce::Colour (0xff81847e));
        graphics.drawEllipse (label.expanded (diameter * .009f), diameter * .0015f);
    }
    scene.drawRecordSpindle (graphics, area, playbackActive);
    drawTonearm (graphics, area);
}

void AlbumArtworkComponent::drawTonearm (juce::Graphics& g, juce::Rectangle<float> area)
{
    using Rect = juce::Rectangle<float>;
    using Transform = juce::AffineTransform;
    constexpr float diameter = 1000.f;
    const auto placement = Transform::scale (area.getWidth() / diameter).translated (area.getPosition());
    const auto angle = displayedAngle();
    const auto bearing = tonearmPivot * diameter;
    const auto tip = needlePosition (angle) * diameter;
    const auto armPose = Transform::rotation (angle).translated (bearing);
    const auto head = Transform::rotation (angle + VinylArm::offset).translated (tip);

    auto& geometry = scene.geometry;
    geometry.vinyl = true;
    geometry.record = Transform::scale (area.getWidth() * .5f).translated (area.getCentre());
    geometry.stylus = tip.transformedBy (placement);
    VinylArm::pickup (geometry.pickup, armPose.followedBy (placement));

    juce::Graphics::ScopedSaveState saved (g);
    g.addTransform (placement);
    const auto graphite = juce::Colour (0xff202226);
    const auto steel = juce::Colour (0xff9da2a5);
    const auto silver = juce::Colour (0xffdfdfda);
    const auto shadow = juce::Colours::black.withAlpha (.36f);
    const auto hub = [bearing] (float size) { return Rect (size, size).withCentre (bearing); };
    const auto lift = displayedLift();
    if (! scene.drawLayer (g, { "vinyl.armBase", "armBase", Part::none, lift }, hub (180)))
    {
        g.setColour (shadow);
        g.fillEllipse (hub (164).translated (3, 6));
        g.setColour (graphite);
        g.fillEllipse (hub (164));
        g.setColour (steel);
        g.drawEllipse (hub (157), 2);
        g.fillEllipse (hub (122));
        g.setColour (graphite);
        g.fillEllipse (hub (110));
    }
    if (scene.drawLayer (g, { "vinyl.arm", "arm", Part::pickup, lift }, VinylArm::skinBounds, armPose))
        return;
    const auto shade = Transform::translation (4 + 8 * lift, 7 + 10 * lift);
    static const auto pipe = VinylArm::tube();
    const auto stroke = [&] (juce::Colour colour, float width, Transform pose)
    {
        g.setColour (colour);
        g.strokePath (pipe, juce::PathStrokeType (width, juce::PathStrokeType::curved,
                      juce::PathStrokeType::rounded), pose);
    };
    stroke (shadow, 29, armPose.followedBy (shade));
    stroke (graphite, 28, armPose);
    stroke (steel, 23, armPose);
    stroke (silver, 13, armPose.translated (-3, 0));
    {
        juce::Graphics::ScopedSaveState local (g);
        g.addTransform (armPose);
        g.setColour (graphite);
        g.fillRoundedRectangle (-16, -143, 34, 230, 5);
        g.fillRoundedRectangle (-39, -161, 88, 78, 7);
        g.setColour (steel);
        g.fillRoundedRectangle (-37, -159, 84, 54, 6);
        g.fillRect (-33.f, -95.f, 76.f, 4.f);
        g.setColour (silver);
        g.fillRoundedRectangle (-20, -159, 22, 54, 3);
        g.setColour (graphite);
        g.fillRect (-37.f, -136.f, 84.f, 4.f);
        g.setColour (steel);
        g.fillRoundedRectangle (-30, -42, 60, 84, 7);
        for (float x : { -51.f, 51.f })
        {
            g.fillRoundedRectangle (x - 8, -24, 16, 48, 4);
            g.fillRoundedRectangle (x * 1.25f - 7, -13, 14, 26, 3);
        }
        g.setColour (silver);
        g.fillRoundedRectangle (-58, -17, 116, 34, 4);
        g.setColour (graphite);
        g.fillEllipse (-13, -13, 26, 26);
        g.setColour (steel);
        g.fillEllipse (-10, -10, 20, 20);
        g.setColour (graphite);
        g.drawLine (-6, 6, 6, -6, 3);
    }
    g.addTransform (head);
    const Rect shell (-29, -74, 58, 89);
    g.setColour (shadow);
    g.fillRoundedRectangle (shell.translated (10 + 12 * lift, 3), 6);
    g.setColour (graphite);
    g.fillRoundedRectangle (-19, -166, 38, 47, 4);
    g.fillRoundedRectangle (-15, -109, 30, 50, 6);
    g.setColour (steel);
    for (const auto y : { -161.f, -129.f })
        g.fillRect (-18.f, y, 36.f, 3.f);
    g.setColour (graphite);
    g.fillRoundedRectangle (shell, 6);
    g.setColour (steel);
    g.drawRoundedRectangle (shell, 6, 2);
    g.drawLine (23, -64, 54, -64, 6);
    g.drawLine (54, -65, 54, -9, 6);
    for (float x : { -16.f, 16.f })
    {
        g.setColour (juce::Colours::black);
        g.fillRoundedRectangle (x - 6, -52, 12, 43, 6);
        g.setColour (silver);
        g.fillEllipse (x - 5, -24, 10, 10);
    }
    g.setColour (juce::Colour (0xffdf945a));
    g.fillRoundedRectangle (-15, 0, 30, 13, 2);
}
