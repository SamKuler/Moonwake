#pragma once

#include "ui/JuceSkinAdapter.h"

class LyricsFontPicker final : public juce::ComboBox, private juce::KeyListener
{
public:
    explicit LyricsFontPicker (JuceSkinAdapter&);
    ~LyricsFontPicker() override;

    void setPopupBoundsRoot (juce::Component&);
    void setSelectedFamily (juce::String);
    using juce::ComboBox::keyPressed;
    void showPopup() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    std::function<void (const juce::String&)> onFamilyChosen;

private:
    class FontList;
    class FontPopup;
    friend class LyricsAppearancePanelTests;
    void resized() override;
    void visibilityChanged() override;
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void filter();
    int popupMetric (const char* name, int fallback, int minimum, int maximum) const;
    void refreshPopup();
    void dismissPopup();

    JuceSkinAdapter& adapter;
    juce::Component::SafePointer<juce::Component> uiRoot;
    juce::String selectedFamily;
    bool resetting = false;
    juce::StringArray families;
    juce::TextEditor search;
    std::unique_ptr<FontList> list;
    std::unique_ptr<FontPopup> popup;
};
