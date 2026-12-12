#include "LyricsAppearancePanel.h"
#include "LyricsFontPreview.h"

LyricsAppearancePanel::LyricsAppearancePanel (JuceSkinAdapter& skin, Location placement)
    : location (placement), fontPicker (skin)
{
    heading.setText (location == Location::desktop ? "Desktop Lyrics" : "Player Lyrics", juce::dontSendNotification);
    fontLabel.setText ("Font", juce::dontSendNotification);
    fontPicker.setTitle ("Lyrics font");
    fontPicker.setTooltip ("Option-click or Command-click: Follow Skin");
    fontPicker.onFamilyChosen = [this] (const juce::String& selected) { choose (selected); };
    reset.setTitle ("Reset lyrics appearance to the skin");
    reset.setTooltip (location == Location::desktop ? "Reset font, size and spacing" : "Reset font, size, spacing and blur");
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
    textSize.setSkewFactorFromMidPoint (32.0);
    lineSpacing.setSkewFactorFromMidPoint (18.0);
    textSize.setTitle ("Lyrics text size");
    lineSpacing.setTitle ("Lyrics line spacing");
    textSize.setDescription ("Original lyric text size in points. Double-click to follow the skin.");
    lineSpacing.setDescription ("Space between lyric lines in points. Double-click to follow the skin.");
    for (auto* slider : { &textSize, &lineSpacing })
    {
        slider->setSliderStyle (juce::Slider::LinearHorizontal);
        slider->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        slider->textFromValueFunction = [] (double points)
        {
            return juce::String (points, juce::exactlyEqual (points, std::floor (points)) ? 0 : 1) + " pt";
        };
        slider->setTooltip ("Double-click to follow the skin");
        slider->onFollowSkin = [this, slider] { followSkin (*slider); };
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
    romanization.setTitle ("Show pronunciation");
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
    preview.setDescription ("Move across the preview to scrub the first line. Scroll to see more.");
    preview.addMouseListener (this, false);
    preview.setDocument (makeLyricsFontPreview (preferredFontPreviewLanguages()));
    preview.setPlaybackPosition (0.999);
    preview.setSeekEnabled (false);
    for (const auto& [id, component] : controls()) component->setComponentID (componentID (id));
    setAppearance ({});
}

LyricsAppearancePanel::~LyricsAppearancePanel()
{
    preview.removeMouseListener (this);
    stopTimer();
}

std::array<std::pair<const char*, juce::Component*>, 13> LyricsAppearancePanel::controls()
{
    return {{ { "heading", &heading }, { "reset", &reset }, { "preview", &preview },
              { "textSizeLabel", &textSizeLabel }, { "textSizeValue", &textSizeValue }, { "textSize", &textSize },
              { "fontLabel", &fontLabel }, { "font", &fontPicker },
              { "translation", &translation }, { "romanization", &romanization },
              { "lineSpacingLabel", &lineSpacingLabel }, { "lineSpacingValue", &lineSpacingValue }, { "lineSpacing", &lineSpacing } }};
}

juce::String LyricsAppearancePanel::componentID (const char* name) const
{
    juce::String suffix (name);
    if (location == Location::appearance) return "settings.appearance.lyrics." + suffix;
    if (suffix == "heading") suffix = "lyricsHeading";
    else if (suffix.startsWith ("textSize")) suffix = "size" + suffix.substring (8);
    return "settings.desktop." + suffix;
}

void LyricsAppearancePanel::addTo (juce::Component& parent)
{
    fontPicker.setPopupBoundsRoot (parent);
    for (const auto& [id, component] : controls()) parent.addAndMakeVisible (component);
}

void LyricsAppearancePanel::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    for (const auto& [id, component] : controls()) bindings.bind (componentID (id), *component, report);
}

void LyricsAppearancePanel::setAppearance (LyricsAppearance next)
{
    stopTimer();
    next = next.normalised();
    appearance = committed = std::move (next);
    updateControls();
}

void LyricsAppearancePanel::setBlur (LyricsAppearance::Blur next)
{
    if (appearance.blur == next) return;
    appearance.blur = next;
    updateControls();
    if (onAppearancePreview) onAppearancePreview (appearance);
    commitPendingChanges();
}

void LyricsAppearancePanel::mouseMove (const juce::MouseEvent& event)
{
    if (preview.isFollowing())
        preview.setPlaybackPosition (juce::jlimit (0.0, 0.999, static_cast<double> (event.x) / juce::jmax (1, preview.getWidth())));
}

void LyricsAppearancePanel::mouseExit (const juce::MouseEvent&)
{
    preview.setPlaybackPosition (0.999);
}

void LyricsAppearancePanel::updateControls()
{
    fontPicker.setSelectedFamily (appearance.fontFamily);
    std::optional<LyricsComponent::AppearanceMetrics> defaults;
    if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&preview.getLookAndFeel()))
    {
        // The preview uses its own colours and padding but inherits the playback surface's typography.
        juce::Component surface;
        surface.getProperties().set (JuceSkinAdapter::styleProperty,
            location == Location::desktop ? "lyrics.desktop" : "lyrics.document");
        SkinRenderContext context;
        context.bounds = context.contentBounds = preview.getLocalBounds().toFloat();
        context.state.selected = true;
        const auto style = skin->slotTextStyleFor (surface, SkinRenderTarget::lyrics, "line.text", context);
        const auto controls = skin->controlStyleFor (surface, SkinRenderTarget::lyrics, context);
        if (style && controls && controls->lineGap)
            defaults = LyricsComponent::AppearanceMetrics { style->font.getHeight(), *controls->lineGap };
    }
    preview.setAppearance (appearance, defaults);
    const auto metrics = preview.getAppearanceMetrics();
    const auto display = [&] (juce::Label& label, juce::Slider& slider, std::optional<float> overrideValue, float resolved)
    {
        if (overrideValue || metrics) slider.setValue (overrideValue.value_or (resolved), juce::dontSendNotification);
        label.setText (overrideValue || metrics ? slider.getTextFromValue (slider.getValue()) : "Auto", juce::dontSendNotification);
        label.setTooltip (overrideValue ? "Custom value" : "Follows skin");
    };
    display (textSizeValue, textSize, appearance.textSizePoints, metrics ? metrics->textSizePoints : 0);
    display (lineSpacingValue, lineSpacing, appearance.lineGapPoints, metrics ? metrics->lineGapPoints : 0);
    reset.setEnabled (appearance != LyricsAppearance {});
}

void LyricsAppearancePanel::refresh() { updateControls(); }

void LyricsAppearancePanel::refreshAppearance (LyricsAppearance next)
{
    if (dragging || appearance != committed || next.normalised() == committed) refresh();
    else setAppearance (std::move (next));
}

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

void LyricsAppearancePanel::followSkin (juce::Slider& slider)
{
    auto next = appearance;
    if (&slider == &textSize) { next.textSizePoints.reset(); next.textScale = 1.0f; }
    else { next.lineGapPoints.reset(); next.lineSpacingScale = 1.0f; }
    if (next == appearance) return;
    appearance = next;
    dragging = false;
    updateControls();
    if (onAppearancePreview) onAppearancePreview (appearance);
    commitPendingChanges();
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
