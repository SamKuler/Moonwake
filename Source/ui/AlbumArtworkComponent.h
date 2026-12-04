#pragma once

#include "skin/SkinExpression.h"
#include "app/PlayerViewMode.h"
#include "ui/UiValueAnimation.h"
#include "ui/TapeMachineArtwork.h"

#include <juce_gui_extra/juce_gui_extra.h>

struct SkinRenderContext;

class AlbumArtworkComponent final : public juce::Component, private juce::Timer
{
public:
    enum class Display { cover, ambience };
    explicit AlbumArtworkComponent (Display = Display::cover);
    ~AlbumArtworkComponent() override;
    void setImage (juce::String stableId, juce::String title, juce::Image cover, juce::Image blur = {}, float brightness = 1.0f);
    void setOpenAction (std::function<void()>);
    void setArtworkStyle (ArtworkStyle);
    void prepareTapeArtwork() { tapeMachine.prepare(); }
    [[nodiscard]] bool isTapeArtworkReady() const { return tapeMachine.isReady(); }
    void setPlaybackActive (bool);
    void setPlaybackPosition (juce::String trackId, double positionSeconds, double durationSeconds);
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
    juce::Image blendedAmbience (juce::Rectangle<float>) const;
    void setPlaybackPositionAt (juce::String, double positionSeconds, double durationSeconds, double now);
    void updatePlaybackMotion (double now);
    bool canAnimateArtwork() const;
    TapeMachineArtwork::Frame tapeFrame() const;
    static float tonearmAngleForProgress (double progress);
    static juce::Point<float> needlePosition (float angle, float lift = 0.0f);
    void updateRotationTimer();
    void timerCallback() override;
    void drawVinyl (juce::Graphics&, juce::Rectangle<float>, const SkinRenderContext&);
    void drawTonearm (juce::Graphics&, juce::Rectangle<float>);
    Display display;
    juce::DrawableButton open { "Show now playing", juce::DrawableButton::ImageRaw };
    ArtworkStyle artworkStyle = ArtworkStyle::cover;
    bool playbackActive = false;
    double rotation = 0.0, lastRotationTick = 0.0;
    double ambienceMotionSeconds = 0.0;
    juce::String playbackTrackId;
    double lastPlaybackPosition = 0.0, lastPlaybackUpdate = 0.0, lastMotionTick = 0.0;
    bool hasPlaybackPosition = false;
    float tonearmAngle = -0.48f, targetTonearmAngle = -0.48f, tonearmLift = 0.0f;
    double visualProgress = 0.5, targetProgress = 0.5, visualPosition = 0.0, targetPosition = 0.0;
    double trackedProgress = 0.5, trackedPosition = 0.0;
    double tapeSupplyAngle = 0.0, tapeTakeupAngle = 0.0, tapeTravel = 0.0;
    float tapeEngagement = 0.0f;
    struct PlaybackMove { double started; float angle, lift; bool changingTrack; double progressOffset, positionOffset; };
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
