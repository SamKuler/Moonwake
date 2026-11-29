#pragma once

#include "skin/SkinExpression.h"
#include "app/PlayerViewMode.h"
#include "ui/UiValueAnimation.h"

#include <juce_gui_extra/juce_gui_extra.h>

class UiContentTransition;

class AlbumArtworkComponent final : public juce::Component, private juce::Timer
{
public:
    enum class Display { cover, ambience };
    explicit AlbumArtworkComponent (Display = Display::cover);
    ~AlbumArtworkComponent() override;
    void setImage (juce::String stableId, juce::String title, juce::Image cover, juce::Image blur = {});
    void setOpenAction (std::function<void()>);
    void setArtworkStyle (ArtworkStyle);
    void setPlaybackActive (bool);
    void paint (juce::Graphics&) override;
    void resized() override;
    void focusOfChildComponentChanged (FocusChangeType) override { repaint(); }
    void visibilityChanged() override;
    void parentHierarchyChanged() override;
    void lookAndFeelChanged() override;
    std::function<std::optional<SkinExpressionValue> (std::string_view)> extraContext;

private:
    juce::Image blendedAmbience (juce::Rectangle<float>) const;
    void updateRotationTimer();
    void timerCallback() override;
    void drawVinyl (juce::Graphics&, juce::Rectangle<float>);
    Display display;
    juce::DrawableButton open { "Show now playing", juce::DrawableButton::ImageRaw };
    ArtworkStyle artworkStyle = ArtworkStyle::cover;
    bool playbackActive = false;
    double rotation = 0.0, lastRotationTick = 0.0;
    juce::Image vinylScene;
    std::unique_ptr<UiContentTransition> styleTransition;
    juce::String stableId, title;
    juce::Image artwork, ambience, outgoing;
    float blend = 1.0f;
    double aspectRatio = 1.0;
    juce::Rectangle<float> lastAmbienceBounds;
    UiValueAnimation fade;
};
