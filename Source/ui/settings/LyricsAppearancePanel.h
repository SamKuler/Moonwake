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
    void refresh();
    void setAnnotationsVisible (bool translation, bool romanization);
    std::function<juce::Result (bool)> onTranslationChanged, onRomanizationChanged;
    [[nodiscard]] juce::Label& headingControl() noexcept { return heading; }
    std::function<void (const LyricsAppearance&)> onAppearancePreview;
    std::function<juce::Result (const LyricsAppearance&)> onAppearanceChanged;

private:
    friend class LyricsAppearancePanelTests;
    void choose (const juce::String&);
    void updateControls();
    void sliderChanged (juce::Slider&);
    void timerCallback() override;

    LyricsAppearance appearance, committed;
    juce::Label heading, textSizeLabel, textSizeValue, lineSpacingLabel, lineSpacingValue;
    juce::Label fontLabel;
    juce::Slider textSize, lineSpacing;
    bool dragging = false;
    juce::ToggleButton translation { "Show translation" }, romanization { "Show romanization" };
    juce::TextButton reset { "Follow Skin" };
    LyricsFontPicker fontPicker;
    LyricsComponent preview;
};
