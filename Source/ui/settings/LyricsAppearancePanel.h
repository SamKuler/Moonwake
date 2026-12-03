#pragma once

#include "skin/SkinComponentBindings.h"
#include "LyricsFontPicker.h"
#include "ui/LyricsComponent.h"

class LyricsAppearancePanel final : private juce::Timer
{
public:
    explicit LyricsAppearancePanel (JuceSkinAdapter&);
    ~LyricsAppearancePanel() override;

    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void setAppearance (LyricsAppearance);
    void commitPendingChanges();
    [[nodiscard]] juce::Label& headingControl() noexcept { return heading; }
    std::function<void (const LyricsAppearance&)> onAppearancePreview;
    std::function<juce::Result (const LyricsAppearance&)> onAppearanceChanged;

private:
    friend class LyricsAppearancePanelTests;
    void choose (const juce::String&);
    void updateControls();
    void sliderChanged();
    void timerCallback() override;

    LyricsAppearance appearance, committed;
    juce::Label heading, textSizeLabel, textSizeValue, lineSpacingLabel, lineSpacingValue;
    juce::Label fontLabel;
    juce::Slider textSize, lineSpacing;
    bool dragging = false;
    juce::TextButton reset { "Follow Skin" };
    LyricsFontPicker fontPicker;
    LyricsComponent preview;
};
