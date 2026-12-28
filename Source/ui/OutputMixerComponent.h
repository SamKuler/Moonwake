#pragma once

#include "i18n/TranslationManager.h"
#include "OutputCalibrationComponent.h"
#include "audio/OutputChannelMix.h"
#include "audio/OutputLayout.h"
#include "skin/SkinRowLayout.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>

class OutputMixerComponent final : public juce::Component
{
public:
    OutputMixerComponent();
    ~OutputMixerComponent() override;
    void setState (OutputLayout, const std::vector<OutputChannelMix>&,
                   const std::array<float, maximumOutputChannels>& peaks);
    void setPeaks (const std::array<float, maximumOutputChannels>&);
    OutputCalibrationComponent& channelStripEditor() noexcept { return stripEditor; }
    void refreshStripIndicators();
    [[nodiscard]] bool isStripEditorShowing() const noexcept;
    void closeStripEditor();
    void resized() override;
    void paint (juce::Graphics&) override;
    std::function<void (juce::AudioChannelSet::ChannelType, float, bool, bool)> onChange;
    std::function<void (bool opened)> onStripEditorVisibilityChanged;

private:
    void openStripEditor (juce::AudioChannelSet::ChannelType);
    void repaintStripSelection();

    class Row;
    juce::Viewport viewport;
    juce::Component content;
    std::vector<std::unique_ptr<Row>> rows;
    juce::AudioChannelSet channels;
    SkinResolvedRowLayout rowLayout;
    OutputCalibrationComponent stripEditor;
    juce::TextButton closeStrip { I18n::tr ("studio.close") };
    juce::Rectangle<int> stripHeading;
    juce::AudioChannelSet::ChannelType activeSpeaker = juce::AudioChannelSet::unknown;
};
