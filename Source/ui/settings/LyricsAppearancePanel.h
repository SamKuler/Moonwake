#pragma once

#include "skin/SkinComponentBindings.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/LyricsComponent.h"

class LyricsAppearancePanel final : private juce::KeyListener, private juce::Timer, private juce::ComponentListener
{
public:
    explicit LyricsAppearancePanel (JuceSkinAdapter&);
    ~LyricsAppearancePanel();

    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void setAppearance (LyricsAppearance);
    void commitPendingChanges();
    [[nodiscard]] juce::Label& headingControl() noexcept { return heading; }
    std::function<void (const LyricsAppearance&)> onAppearancePreview;
    std::function<juce::Result (const LyricsAppearance&)> onAppearanceChanged;

private:
    class FontList;
    class FontSelector;
    class FontPopup;
    friend class LyricsAppearancePanelTests;
    void choose (const juce::String&);
    void filter();
    void updateControls();
    void sliderChanged();
    void showFontPopup();
    void refreshFontPopup();
    void closeFontPopup();
    void componentVisibilityChanged (juce::Component&) override;
    void timerCallback() override;
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;

    LyricsAppearance appearance, committed;
    juce::StringArray families;
    juce::Label heading, textSizeLabel, textSizeValue, lineSpacingLabel, lineSpacingValue;
    juce::Label fontLabel;
    juce::Slider textSize, lineSpacing;
    bool dragging = false;
    juce::TextEditor search;
    juce::TextButton reset { "Follow skin" };
    std::unique_ptr<FontList> list;
    std::unique_ptr<FontSelector> selector;
    std::unique_ptr<FontPopup> popup;
    JuceSkinAdapter& adapter;
    juce::Component::SafePointer<juce::Component> uiRoot;
    LyricsComponent preview;
};
