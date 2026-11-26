#pragma once

#include "skin/SkinExpression.h"
#include "ui/UiValueAnimation.h"

#include <juce_gui_extra/juce_gui_extra.h>

class AlbumArtworkComponent final : public juce::Component
{
public:
    enum class Display { cover, ambience };
    explicit AlbumArtworkComponent (Display = Display::cover);
    void setImage (juce::String stableId, juce::String title, juce::Image cover, juce::Image blur = {});
    void paint (juce::Graphics&) override;
    std::function<std::optional<SkinExpressionValue> (std::string_view)> extraContext;

private:
    juce::Image blendedAmbience (juce::Rectangle<float>) const;
    Display display;
    juce::String stableId, title;
    juce::Image artwork, ambience, outgoing;
    float blend = 1.0f;
    double aspectRatio = 1.0;
    juce::Rectangle<float> lastAmbienceBounds;
    UiValueAnimation fade;
};
