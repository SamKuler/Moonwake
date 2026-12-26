#pragma once

#include "skin/SkinRenderDefinition.h"
#include "app/PlayerViewMode.h"
#include "ui/UiValueAnimation.h"
#include "ui/TapeMachineArtwork.h"
#include "ui/ArtworkScene.h"
#include "ui/PointerTooltipClient.h"

#include <juce_gui_extra/juce_gui_extra.h>

struct SkinRenderContext;
class JuceSkinAdapter;

class AlbumArtworkComponent final : public juce::Component, public PointerTooltipClient, private juce::Timer
{
public:
    enum class Display { cover, ambience };
    explicit AlbumArtworkComponent (Display = Display::cover);
    ~AlbumArtworkComponent() override;
    juce::Rectangle<int> tooltipArea() const override { return getLocalBounds(); }
    void setImage (juce::String stableId, juce::String title, juce::Image cover, juce::Image blur = {}, float brightness = 1.0f);
    void setOpenAction (std::function<void()>);
    std::function<void()> onToggleTapeSleeve;
    void setArtworkStyle (ArtworkStyle);
    void setArtworkStyle (ArtworkStyle, ArtworkPresentation);
    void setDarkAppearance (bool);
    void setCredits (const juce::String& album, const juce::String& artist);
    bool displaysTape() const { return artworkStyle == ArtworkStyle::tapeMachine && isShowing(); }
    void setTapeLevels (float left, float right);
    void prepareTapeArtwork() { tapeMachine.prepare(); }
    [[nodiscard]] bool isTapeArtworkReady() const { return tapeMachine.isReady(); }
    // The mechanism and dock share the same commands and ranges.
    struct Transport
    {
        juce::Button *previous = nullptr, *play = nullptr, *next = nullptr;
        juce::Slider *seek = nullptr, *volume = nullptr;
        juce::Button *shuffle = nullptr, *repeat = nullptr, *queue = nullptr, *processing = nullptr;
        juce::Slider* reference = nullptr;
        bool operator== (const Transport&) const = default;
    };
    void setTransport (Transport);
    void setSourceEffects (SourceEffects, bool supported);
    std::function<void (SourceEffects)> onSourceEffectsChange;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    bool hitTest (int x, int y) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void setPlaybackActive (bool);
    void setPlaybackPosition (juce::String trackId, double positionSeconds, double durationSeconds, uint64_t selection = 0);
    void setOverlap (double phase, const juce::Image& otherCover, const juce::Image& otherAmbience, float otherBrightness);
    void paint (juce::Graphics&) override;
    void resized() override;
    void focusOfChildComponentChanged (FocusChangeType) override { repaint(); }
    void visibilityChanged() override;
    void parentHierarchyChanged() override;
    void lookAndFeelChanged() override;
    std::function<std::optional<SkinExpressionValue> (std::string_view)> extraContext;

private:
    friend class AlbumArtworkTestAccess;
    friend class ArtworkAmbienceTestAccess;
    friend class SkinArtworkStyleTests;
    juce::Image blendedAmbience (juce::Rectangle<float>) const;
    void setPlaybackPositionAt (juce::String, double positionSeconds, double durationSeconds, double now, uint64_t selection = 0);
    void updatePlaybackMotion (double now);
    bool canAnimateArtwork() const;
    TapeMachineArtwork::Frame tapeFrame() const;
    static float tonearmAngleForProgress (double progress);
    static juce::Point<float> needlePosition (float angle);
    void updateRotationTimer();
    void refreshMotionStyle (const JuceSkinAdapter*);
    float armEase (double) const;
    void updatePlatter (double now);
    void timerCallback() override;
    void drawVinyl (juce::Graphics&, juce::Rectangle<float>, const SkinRenderContext&);
    void drawTonearm (juce::Graphics&, juce::Rectangle<float>);
    using Part = ArtworkScene::Part;
    using Point = juce::Point<float>;
    void updateDeckFocus();
    void setSpeedTrim (float);
    void toggleRecordSpeed();
    void editVinyl (VinylSource);
    bool animateDeck (double elapsed, bool snap);
    double speedRatio() const;
    bool rateAvailable = false;
    SourceEffects sourceEffects;
    double mediaRate = 1;
    void setTapeReference (Point);
    bool activate (Part);
    juce::Button* buttonFor (Part) const;
    bool available (Part) const;
    void hover (Part);
    void cancelGesture();
    void press (Point, bool resetSleeve = false);
    void drag (Point, bool fine);
    void release (Point);
    void adjustVolume (double);
    float displayedAngle() const;
    float displayedLift() const;
    float displayedRotation() const;
    float restTarget() const;
    Transport transport;
    struct Gesture
    {
        Point last, offset;
        float rest = 0, pitch = 0;
        double gain = 0, startPosition = 0, spin = 0, lastWindMs = 0;
        Point origin, initialPose;
        bool turning = false;
        std::optional<TapeMachineArtwork::Frame> preview;
    } gesture;
    double playbackDuration = 0;
    float parked = 1.0f, cueLift = 0;
    Display display;
    juce::DrawableButton open { "Show now playing", juce::DrawableButton::ImageRaw };
    ArtworkStyle artworkStyle = ArtworkStyle::cover;
    ArtworkPresentation presentation;
    bool darkAppearance = false;
    ArtworkScene scene;
    juce::Point<float> tapeLevels;
    bool playbackActive = false;
    double rotation = 0.0, lastRotationTick = 0.0;
    double motorSpeed = 0.0, tapeRate = 0.0;
    double ambienceMotionSeconds = 0.0;
    struct Motion
    {
        int armLift = 170, armSweep = 480, armMove = 720, tapeEngage = 80;
        double ambienceDrift = 1, ambienceSpeed = 1;
        std::optional<SkinAnimationEasing> armEasing;
    } motion;
    juce::String playbackTrackId;
    uint64_t selectionRevision = 0;
    double lastPlaybackPosition = 0.0, lastPlaybackUpdate = 0.0, lastMotionTick = 0.0;
    bool hasPlaybackPosition = false;
    float tonearmAngle = 0, targetTonearmAngle = 0, tonearmLift = 0;
    double visualProgress = 0.5, targetProgress = 0.5, visualPosition = 0.0, targetPosition = 0.0;
    double trackedProgress = 0.5, trackedPosition = 0.0;
    double tapeSupplyAngle = 0.0, tapeTakeupAngle = 0.0, tapeTravel = 0.0;
    float tapeEngagement = 0.0f;
    double overlap = 0;
    juce::Image alternateAmbience;
    float alternateBrightness = 1.f, alternateWeight = 0;
    struct PlaybackMove
    {
        double started;
        float angle, lift, rest;
        bool changingTrack;
        double progressOffset, positionOffset;
    };
    std::optional<PlaybackMove> playbackMove;
    juce::Image vinylScene;
    TapeMachineArtwork tapeMachine;
    juce::String stableId, title;
    juce::Image artwork, ambience, outgoing;
    float blend = 1.0f;
    float ambienceBrightness = 1.0f, outgoingBrightness = 1.0f;
    double aspectRatio = 1.0;
    juce::Rectangle<float> lastAmbienceBounds;
    UiValueAnimation fade;
};
