#include "LyricsAppearancePanel.h"
#include "ui/ConsoleKnob.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "LyricsFontPreview.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinManager.h"

LyricsAppearancePanel::LyricsAppearancePanel (JuceSkinAdapter& skin, Location placement)
    : location (placement), fontPicker (skin)
{
    fontPicker.onFamilyChosen = [this] (const juce::String& selected) { choose (selected); };
    reset.onClick = [this]
    {
        appearance = {};
        updateControls();
        if (onAppearancePreview) onAppearancePreview (appearance);
        commitPendingChanges();
    };
    textSize.setRange (8.0, 96.0, 0.5);
    lineSpacing.setRange (0.0, 80.0, 0.5);
    textSize.setSkewFactorFromMidPoint (32.0);
    lineSpacing.setSkewFactorFromMidPoint (18.0);
    for (auto* slider : { &textSize, &lineSpacing })
    {
        slider->setSliderStyle (juce::Slider::LinearHorizontal);
        slider->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        ConsoleKnob::configureInput (*slider, "pt");
        slider->textFromValueFunction = [] (double points)
        {
            return I18n::decimal (points, juce::exactlyEqual (points, std::floor (points)) ? 0 : 1) + " pt";
        };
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
    preview.addMouseListener (this, false);
    preview.setSeekEnabled (false);
    for (const auto& [id, component] : controls()) component->setComponentID (componentID (id));
    I18n::bind (heading, [this]
    {
        heading.setText (location == Location::desktop ? I18n::tr ("help.lyrics.desktop") : I18n::tr ("help.lyrics.player"), juce::dontSendNotification);
        fontLabel.setText (I18n::tr ("help.lyrics.font"), juce::dontSendNotification);
        fontPicker.setTitle (I18n::tr ("help.lyrics.fontName"));
        fontPicker.setTooltip (I18n::tr ("help.lyrics.fontHint"));
        reset.setTitle (I18n::tr ("help.lyrics.reset"));
        reset.setTooltip (location == Location::desktop ? I18n::tr ("help.lyrics.resetDesktop") : I18n::tr ("help.lyrics.resetPlayer"));
        textSizeLabel.setText (I18n::tr ("help.lyrics.size"), juce::dontSendNotification);
        lineSpacingLabel.setText (I18n::tr ("help.lyrics.spacing"), juce::dontSendNotification);
        textSize.setTitle (I18n::tr ("help.lyrics.sizeTitle"));
        lineSpacing.setTitle (I18n::tr ("help.lyrics.spacingTitle"));
        textSize.setDescription (I18n::tr ("help.lyrics.sizeHint"));
        lineSpacing.setDescription (I18n::tr ("help.lyrics.spacingHint"));
        textSize.setTooltip (I18n::tr ("help.lyrics.sliderHint"));
        lineSpacing.setTooltip (textSize.getTooltip());
        translation.setTitle (I18n::tr ("help.lyrics.translation"));
        romanization.setTitle (I18n::tr ("help.lyrics.pronunciation"));
        auto languages = preferredFontPreviewLanguages();
        languages.insert (0, I18n::tag (I18n::currentLanguage()));
        preview.setDocument (makeLyricsFontPreview (languages));
        preview.setPlaybackPosition (0.999);
        preview.setTitle (I18n::tr ("help.lyrics.preview"));
        preview.setDescription (I18n::tr ("help.lyrics.previewHint"));
        translation.setButtonText (translation.getTitle());
        romanization.setButtonText (romanization.getTitle());
        reset.setButtonText (I18n::tr ("help.lyrics.skin"));
        updateControls();
    });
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
    refresh();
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

std::optional<LyricsComponent::AppearanceMetrics> LyricsAppearancePanel::playerDefaults (
    const LyricsComponent& view, SkinManager& manager, juce::Rectangle<float> bounds,
    WorkspaceMode workspace, SkinLayoutState state, bool supportsSystemPlayback, std::optional<double> playbackTime)
{
    // Settings and playback may independently fall back to Foundation.
    constexpr float layoutScale = 1.0f;
    const auto entry = state.fullscreen ? SkinLayoutEntry::immersive : SkinLayoutEntry::listening;
    state.lyricsOpen = true;
    const auto resolve = [&] { return manager.resolvePage (entry, bounds, workspace, state, supportsSystemPlayback); };
    auto page = resolve();
    const auto& layouts = page.session->compiledSkin()->layouts;
    if (const auto current = layouts.find (entry); current != layouts.end()
        && ! current->second.select (bounds, layoutScale, workspace, page.state).root.visibleComponent ("lyrics.view", page.state))
    {
        state.listeningView = ListeningView::lyrics;
        page = resolve();
    }

    const auto skin = page.session->compiledSkin();
    const auto found = skin->layouts.find (entry);
    if (found == skin->layouts.end()) return std::nullopt;
    SkinValidationReport report;
    const auto layout = SkinLayoutEngine::resolve (found->second, bounds, layoutScale, report, workspace, skin.get(), page.state);
    const auto* node = layout ? layout->component ("lyrics.view") : nullptr;
    if (! node) return std::nullopt;
    SkinRenderer renderer;
    JuceSkinAdapter playback ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
    {
        const auto ancillary = layout->ancillaryStyles.find (skinRenderTargetName (target));
        const auto& name = style == "default" && ancillary != layout->ancillaryStyles.end() ? ancillary->second : style;
        return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, name), nullptr, nullptr, false, page.session.get() };
    }, renderer);
    // The parked view supplies the cue. The playback layout supplies the measured component's geometry and style.
    juce::Component measurement;
    measurement.setBounds (node->bounds.getSmallestIntegerContainer().withZeroOrigin());
    measurement.getProperties().set (JuceSkinAdapter::styleProperty, node->style);
    measurement.getProperties().set (JuceSkinAdapter::presentationProperty, node->presentation);
    measurement.getProperties().set (JuceSkinAdapter::scaleFactorProperty, layoutScale);
    return view.getSkinMetrics (playback, &measurement, playbackTime);
}

void LyricsAppearancePanel::updateControls()
{
    fontPicker.setSelectedFamily (appearance.fontFamily);
    preview.setAppearance (appearance, defaults);
    const auto metrics = preview.getAppearanceMetrics();
    const auto display = [&] (juce::Label& label, juce::Slider& slider, std::optional<float> overrideValue, float resolved)
    {
        if (overrideValue || metrics) slider.setValue (overrideValue.value_or (resolved), juce::dontSendNotification);
        label.setText (overrideValue || metrics ? slider.getTextFromValue (overrideValue.value_or (resolved)) : I18n::tr ("help.lyrics.auto"), juce::dontSendNotification);
        label.setTooltip (overrideValue ? I18n::tr ("help.lyrics.custom") : I18n::tr ("help.lyrics.follows"));
    };
    display (textSizeValue, textSize, appearance.textSizePoints, metrics ? metrics->textSizePoints : 0);
    display (lineSpacingValue, lineSpacing, appearance.lineGapPoints, metrics ? metrics->lineGapPoints : 0);
    reset.setEnabled (appearance != LyricsAppearance {});
}

void LyricsAppearancePanel::refresh()
{
    if (playbackDefaults && (preview.isVisible() || textSize.isVisible() || lineSpacing.isVisible()))
        defaults = playbackDefaults();
    updateControls();
}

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
