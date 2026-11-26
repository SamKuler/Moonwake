#pragma once

#include "AudioVisualiserComponent.h"
#include "skin/SkinManager.h"
#include "skin/SkinLayoutEngine.h"

class AudioVisualiserWindow final : public juce::DocumentWindow
{
public:
    AudioVisualiserWindow (AudioVisualiserDisplay&, SkinRenderer&);
    ~AudioVisualiserWindow() override;
    void closeButtonPressed() override;
    void refreshVisibility() { panel.refreshVisibility(); }
    void applySkin (std::shared_ptr<SkinSession>, SkinLayoutState, juce::Colour background);
    void show();
    void showTrack (const juce::String& caption);
private:
    juce::BorderSize<int> getContentComponentBorder() const override;
    static constexpr int contentInset = 12;
    std::shared_ptr<SkinSession> session;
    std::map<juce::String, juce::String> ancillary;
    bool dark = false;
    JuceSkinAdapter adapter;
    AudioVisualiserComponent panel;
};
