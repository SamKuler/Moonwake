#pragma once

#include "i18n/TranslationManager.h"
#include "ConsoleKnob.h"
#include "audio/SpatialMotion.h"
#include <optional>

class PlayerController;
class ConsoleMixerComponent;
class JuceSkinAdapter;
namespace SpatialRoom { struct Style; }

class SpatialSpeakerSetup final : public juce::Component
{
public:
    enum class Page { positions, ports };
    SpatialSpeakerSetup (ConsoleMixerComponent&, PlayerController&, const SpatialRoom::Style&);
    void sync (OutputLayout, bool headphones, bool fixedPair, bool panning, Page, bool opening);
    [[nodiscard]] int minimumHeight() const;
    void resized() override;
    void paint (juce::Graphics&) override;
    void applySkin (JuceSkinAdapter&);
    static Spatial::Position referencePosition (juce::AudioChannelSet::ChannelType, std::optional<float> pairAngle);
    [[nodiscard]] juce::StringArray outputPorts() const;
    int selectedChannel() const { return selected; }
    void select (int, bool focus = false);
    std::function<void (Page)> onPageChange;
    std::function<void()> onChange;

private:
    void showPage (Page);
    void applyChannelStyles (JuceSkinAdapter&);
    void update();
    void refreshLabels();
    void publish (Spatial::Settings);
    void turn (bool horizontal, double);
    void chooseRoute();
    void route (int input);
    Spatial::Position direction (const Spatial::Settings&) const;

    ConsoleMixerComponent& mixer;
    const SpatialRoom::Style& style;
    PlayerController& controller;
    OutputLayout layout = OutputLayout::stereo;
    bool ears = false, pair = false, masterFeed = false, physicalPan = false;
    int selected = 0;
    juce::Array<juce::AudioChannelSet::ChannelType> channels;
    std::array<juce::TextButton, maximumOutputChannels> buttons;
    ConsoleKnob azimuth { "studio.azimuth", -180, 180, 0, ConsoleKnob::Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob elevation { "studio.elevation", -90, 90, 0, ConsoleKnob::Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    juce::TextButton ports, angles;
    juce::TextButton routeButton, reset, defaults { I18n::tr ("studio.resetLayout") };
    juce::String error, device;
    uint64_t deviceRevision = 0;
    juce::Rectangle<int> heading, speakerArea, detail, routeHeading, footer;
};
