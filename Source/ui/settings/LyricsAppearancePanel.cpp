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
    textSize.setRange (8.0, 96.0, 0.5);
    lineSpacing.setRange (0.0, 80.0, 0.5);
    textSize.setTitle ("Lyrics text size");
    lineSpacing.setTitle ("Lyrics line spacing");
    textSize.setDescription ("Original lyric text size in points.");
    lineSpacing.setDescription ("Space between lyric lines in points.");
    for (auto* slider : { &textSize, &lineSpacing })
    {
        slider->setSliderStyle (juce::Slider::LinearHorizontal);
        slider->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        slider->setTextValueSuffix (" pt");
        slider->onValueChange = [this, slider] { sliderChanged (*slider); };
        slider->onDragStart = [this, slider] { dragging = slider->isMouseButtonDown(); if (dragging) stopTimer(); };
        slider->onDragEnd = [this, slider]
        {
            if (dragging)
            {
                sliderChanged (*slider);
                dragging = false;
                commitPendingChanges();
            }
            else if (appearance != committed) startTimer (250);
        };
    }
    translation.setTitle ("Show translation");
    romanization.setTitle ("Show romanization");
    translation.onClick = [this]
    {
        const auto enabled = translation.getToggleState();
        if (onTranslationChanged && onTranslationChanged (enabled).failed()) translation.setToggleState (! enabled, juce::dontSendNotification);
        preview.setAnnotationsVisible (translation.getToggleState(), romanization.getToggleState());
    };
    romanization.onClick = [this]
    {
        const auto enabled = romanization.getToggleState();
        if (onRomanizationChanged && onRomanizationChanged (enabled).failed()) romanization.setToggleState (! enabled, juce::dontSendNotification);
        preview.setAnnotationsVisible (translation.getToggleState(), romanization.getToggleState());
    };
    setAnnotationsVisible (true, true);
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
             &fontLabel, &fontPicker, &translation, &romanization })
        parent.addAndMakeVisible (component);
}

void LyricsAppearancePanel::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    for (const auto& [id, component] : std::initializer_list<std::pair<const char*, juce::Component*>> {
             { "heading", &heading }, { "reset", &reset }, { "preview", &preview },
             { "textSizeLabel", &textSizeLabel }, { "textSizeValue", &textSizeValue }, { "textSize", &textSize },
             { "fontLabel", &fontLabel }, { "font", &fontPicker },
             { "translation", &translation }, { "romanization", &romanization },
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
    const auto metrics = preview.getAppearanceMetrics();
    if (appearance.textSizePoints || metrics)
        textSize.setValue (appearance.textSizePoints.value_or (metrics ? metrics->textSizePoints : 0.0f), juce::dontSendNotification);
    if (appearance.lineGapPoints || metrics)
        lineSpacing.setValue (appearance.lineGapPoints.value_or (metrics ? metrics->lineGapPoints : 0.0f), juce::dontSendNotification);
    textSizeValue.setText (appearance.textSizePoints ? textSize.getTextFromValue (*appearance.textSizePoints) : "Follow Skin", juce::dontSendNotification);
    lineSpacingValue.setText (appearance.lineGapPoints ? lineSpacing.getTextFromValue (*appearance.lineGapPoints) : "Follow Skin", juce::dontSendNotification);
    reset.setEnabled (appearance != LyricsAppearance {});
}

void LyricsAppearancePanel::refresh() { updateControls(); }

void LyricsAppearancePanel::setAnnotationsVisible (bool showTranslation, bool showRomanization)
{
    translation.setToggleState (showTranslation, juce::dontSendNotification);
    romanization.setToggleState (showRomanization, juce::dontSendNotification);
    preview.setAnnotationsVisible (showTranslation, showRomanization);
}

void LyricsAppearancePanel::sliderChanged (juce::Slider& slider)
{
    auto next = appearance;
    if (&slider == &textSize) next.textSizePoints = static_cast<float> (slider.getValue());
    else next.lineGapPoints = static_cast<float> (slider.getValue());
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
