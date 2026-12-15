#pragma once

#include "ConsoleKnob.h"
#include "audio/SpatialMotion.h"

class PlayerController;
class ConsoleMixerComponent;
class JuceSkinAdapter;
namespace SpatialRoom { struct Style; }

class SpatialSpeakerSetup final : public juce::Component
{
public:
    SpatialSpeakerSetup (ConsoleMixerComponent&, PlayerController&, const SpatialRoom::Style&);
    void sync (OutputLayout, bool headphones, bool fixedPair, bool opening);
    [[nodiscard]] int minimumHeight() const;
    void resized() override;
    void paint (juce::Graphics&) override;
    void applySkin (JuceSkinAdapter&);
    [[nodiscard]] std::array<juce::String, 2> stereoOutputs() const;
    int selectedChannel() const { return selected; }
    void select (int);
    std::function<void()> onChange;

private:
    void update();
    void publish (Spatial::Settings);
    void turn (bool horizontal, double);
    void chooseRoute();
    void route (int input);
    Spatial::Position direction (const Spatial::Settings&) const;

    ConsoleMixerComponent& mixer;
    const SpatialRoom::Style& style;
    PlayerController& controller;
    OutputLayout layout = OutputLayout::stereo;
    bool ears = false, pair = false;
    int selected = 0;
    juce::Array<juce::AudioChannelSet::ChannelType> channels;
    std::array<juce::TextButton, maximumOutputChannels> buttons;
    ConsoleKnob azimuth { "Azimuth", -180, 180, 0, ConsoleKnob::Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob elevation { "Elevation", -90, 90, 0, ConsoleKnob::Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    juce::TextButton routeButton, reset { "Reset position" }, defaults { "Reset layout" };
    juce::String error, device;
    uint64_t deviceRevision = 0;
    juce::Rectangle<int> heading, speakerArea, detail, routeHeading, footer;
};
