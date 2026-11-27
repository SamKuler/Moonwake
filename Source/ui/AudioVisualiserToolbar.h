#pragma once
#include "AudioVisualiserDisplay.h"
#include "app/VisualiserWindows.h"
#include "JuceSkinAdapter.h"

class AudioVisualiserToolbar final : public juce::Component, private AudioVisualiserDisplay::Consumer
{
public:
    AudioVisualiserToolbar (AudioVisualiserDisplay&, JuceSkinAdapter&, const juce::Component* styleOwner = nullptr,
                            bool allowTrack = false);
    ~AudioVisualiserToolbar() override;
    void refresh();
    void visibilityChanged() override { if (isShowing()) refresh(); }
    void resized() override;
    void lookAndFeelChanged() override { resized(); }
    void setWindowAction (const juce::String&, const juce::String& tooltip, const juce::String& icon, std::function<void()>);
    void showWindowsMenu (std::function<void (VisualiserPlot)>, std::function<bool (VisualiserPlot)>);

private:
    void displayChanged() override { if (isShowing()) refresh(); }
    AudioVisualiserDisplay& shared;
    JuceSkinAdapter& adapter;
    const juce::Component& owner;
    const bool allowTrack;
    juce::ToggleButton freeze { "Freeze" };
    juce::TextButton clear { "Clear" }, window { "Open window" };
    juce::ComboBox pairs;
    juce::Label trackLabel, pairLabel, status;
    juce::String windowIcon = "openWindow", rateText, fullStatus;
    std::vector<VisualiserChannelPair> choices;
    juce::StringArray labels;
};
