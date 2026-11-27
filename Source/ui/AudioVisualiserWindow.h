#pragma once

#include "AudioVisualiserComponent.h"
#include "AppTooltipWindow.h"
#include "skin/SkinManager.h"
#include "skin/SkinLayoutEngine.h"

class AudioVisualiserWindow final : public juce::DocumentWindow
{
public:
    AudioVisualiserWindow (AudioVisualiserDisplay&, SkinRenderer&);
    ~AudioVisualiserWindow() override;
    void closeButtonPressed() override;
    void refreshVisibility();
    void applySkin (std::shared_ptr<SkinSession>, SkinLayoutState);
    void resized() override;
    void show();
    void showTrack (const juce::String& caption);
private:
    juce::BorderSize<int> getContentComponentBorder() const override;
    static constexpr int contentInset = 12;
    std::shared_ptr<SkinSession> session;
    std::map<juce::String, juce::String> ancillary;
    SkinLayoutState layoutState;
    float resolvedScale = 1.f;
    void resolveSkin();
    JuceSkinAdapter adapter;
    AudioVisualiserComponent panel;
    AppTooltipWindow tooltip { *this };
};
