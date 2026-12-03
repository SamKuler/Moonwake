#include "LyricsAppearancePanel.h"
#include "LyricsFontPreview.h"

LyricsAppearancePanel::LyricsAppearancePanel (JuceSkinAdapter& skin)
    : fontPicker (skin)
{
    heading.setText ("Lyrics", juce::dontSendNotification);
    fontLabel.setText ("Font", juce::dontSendNotification);
    fontPicker.setTitle ("Lyrics font");
    fontPicker.onFamilyChosen = [this] (const juce::String& selected) { choose (selected); };
    reset.setTitle ("Reset lyrics appearance to the skin");
    reset.setTooltip ("Reset font, text size and line spacing to the current skin");
    reset.onClick = [this]
    {
        appearance = {};
        updateControls();
        if (onAppearancePreview) onAppearancePreview (appearance);
        commitPendingChanges();
    };
    textSizeLabel.setText ("Text size", juce::dontSendNotification);
    lineSpacingLabel.setText ("Line spacing", juce::dontSendNotification);
    textSize.setRange (80.0, 160.0, 1.0);
    lineSpacing.setRange (50.0, 200.0, 1.0);
    textSize.setTitle ("Lyrics text size");
    lineSpacing.setTitle ("Lyrics line spacing");
    textSize.setDescription ("Percentage of the skin's text size. Arrow keys adjust; double-click resets to 100 percent.");
    lineSpacing.setDescription ("Percentage of the skin's line spacing. Arrow keys adjust; double-click resets to 100 percent.");
    for (auto* slider : { &textSize, &lineSpacing })
    {
        slider->setSliderStyle (juce::Slider::LinearHorizontal);
        slider->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        slider->setTextValueSuffix ("%");
        slider->setDoubleClickReturnValue (true, 100.0);
        slider->onValueChange = [this] { sliderChanged(); };
        slider->onDragStart = [this, slider] { dragging = slider->isMouseButtonDown(); if (dragging) stopTimer(); };
        slider->onDragEnd = [this]
        {
            if (dragging)
            {
                sliderChanged();
                dragging = false;
                commitPendingChanges();
            }
            else if (appearance != committed) startTimer (250);
        };
    }
    preview.setTitle ("Lyrics font preview");
    preview.setDescription ("Lyrics in your preferred languages. Scroll to view more samples.");
    preview.setDocument (makeLyricsFontPreview (preferredFontPreviewLanguages()));
    preview.setPlaybackPosition (0.0);
    preview.setSeekEnabled (false);
    setAppearance ({});
}

LyricsAppearancePanel::~LyricsAppearancePanel()
{
    stopTimer();
}

void LyricsAppearancePanel::addTo (juce::Component& parent)
{
    fontPicker.setPopupBoundsRoot (parent);
    for (auto* component : std::initializer_list<juce::Component*> {
             &heading, &reset, &preview,
             &textSizeLabel, &textSizeValue, &textSize, &lineSpacingLabel, &lineSpacingValue, &lineSpacing,
             &fontLabel, &fontPicker })
        parent.addAndMakeVisible (component);
}

void LyricsAppearancePanel::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    for (const auto& [id, component] : std::initializer_list<std::pair<const char*, juce::Component*>> {
             { "heading", &heading }, { "reset", &reset }, { "preview", &preview },
             { "textSizeLabel", &textSizeLabel }, { "textSizeValue", &textSizeValue }, { "textSize", &textSize },
             { "fontLabel", &fontLabel }, { "font", &fontPicker },
             { "lineSpacingLabel", &lineSpacingLabel }, { "lineSpacingValue", &lineSpacingValue }, { "lineSpacing", &lineSpacing } })
        bindings.bind ("settings.appearance.lyrics." + juce::String (id), *component, report);
}

void LyricsAppearancePanel::setAppearance (LyricsAppearance next)
{
    stopTimer();
    next = next.normalised();
    appearance = committed = std::move (next);
    updateControls();
}

void LyricsAppearancePanel::updateControls()
{
    preview.setAppearance (appearance);
    fontPicker.setSelectedFamily (appearance.fontFamily);
    textSize.setValue (juce::roundToInt (appearance.textScale * 100), juce::dontSendNotification);
    lineSpacing.setValue (juce::roundToInt (appearance.lineSpacingScale * 100), juce::dontSendNotification);
    textSizeValue.setText (juce::String (juce::roundToInt (appearance.textScale * 100)) + "%", juce::dontSendNotification);
    lineSpacingValue.setText (juce::String (juce::roundToInt (appearance.lineSpacingScale * 100)) + "%", juce::dontSendNotification);
    reset.setEnabled (appearance != LyricsAppearance {});
}

void LyricsAppearancePanel::sliderChanged()
{
    const LyricsAppearance next { appearance.fontFamily, static_cast<float> (textSize.getValue() / 100.0),
                                  static_cast<float> (lineSpacing.getValue() / 100.0) };
    if (next == appearance) return;
    appearance = next;
    updateControls();
    if (onAppearancePreview) onAppearancePreview (appearance);
    if (! dragging) startTimer (250);
}

void LyricsAppearancePanel::timerCallback() { commitPendingChanges(); }

void LyricsAppearancePanel::commitPendingChanges()
{
    stopTimer();
    if (appearance == committed) return;
    if (onAppearanceChanged && onAppearanceChanged (appearance).failed())
    {
        appearance = committed;
        updateControls();
        if (onAppearancePreview) onAppearancePreview (appearance);
        return;
    }
    committed = appearance;
}

void LyricsAppearancePanel::choose (const juce::String& next)
{
    if (next == appearance.fontFamily) return;
    appearance.fontFamily = next;
    updateControls();
    if (onAppearancePreview) onAppearancePreview (appearance);
    commitPendingChanges();
}
