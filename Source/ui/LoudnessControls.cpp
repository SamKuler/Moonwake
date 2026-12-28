#include "ui/LoudnessControls.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include <cmath>

LoudnessControls::LoudnessControls (PlayerController& player) : controller (player)
{
    for (int lufs : { -23, -18, -16, -14 }) target.addItem (juce::String (lufs) + " LUFS", -lufs);
    mode.onChange = target.onChange = preventClipping.onClick = [this] { applySettings(); };
    analyse.onClick = [this] { controller.startLoudnessScan(); refresh(); };
    cancel.onClick = [this] { controller.cancelLoudnessScan(); refresh(); };
    for (auto* button : { &original, &processed, &match }) button->setClickingTogglesState (true);
    original.onClick = [this] { controller.setAllEffectsBypassed (true); refresh(); };
    processed.onClick = [this] { controller.setAllEffectsBypassed (false); refresh(); };
    match.onClick = [this] { controller.setLoudnessComparisonEnabled (match.getToggleState()); refresh(); };
    remeasure.onClick = [this] { controller.resetLoudnessComparison(); refresh(); };
    I18n::bind (heading, [this]
    {
        preventClipping.setButtonText (I18n::tr ("studio.preventGainClipping"));
        analyse.setButtonText (I18n::tr ("studio.analyzeLibraryShort"));
        analyse.setTitle (I18n::tr ("studio.analyzeLibrary"));
        analyse.setTooltip (analyse.getTitle());
        cancel.setButtonText (I18n::tr ("studio.cancel"));
        original.setButtonText (I18n::tr ("studio.original"));
        processed.setButtonText (I18n::tr ("studio.effects"));
        match.setButtonText (I18n::tr ("studio.matchLevels"));
        remeasure.setButtonText (I18n::tr ("studio.reMeasure"));
        heading.setText (I18n::tr ("studio.loudness"), juce::dontSendNotification);
        modeLabel.setText (I18n::tr ("studio.normalization"), juce::dontSendNotification);
        targetLabel.setText (I18n::tr ("studio.target"), juce::dontSendNotification);
        mode.setTitle (I18n::tr ("studio.loudnessNormalization"));
        const int selectedMode = mode.getSelectedId();
        mode.clear (juce::dontSendNotification);
        mode.addItemList ({ I18n::tr ("studio.off"), I18n::tr ("studio.track"), I18n::tr ("studio.album") }, 1);
        mode.setSelectedId (selectedMode, juce::dontSendNotification);
        mode.setTooltip (I18n::tr ("studio.albumModePreservesLevelDifferencesWithinAn"));
        target.setTitle (I18n::tr ("studio.targetLoudness"));
        preventClipping.setTooltip (I18n::tr ("studio.usesSourcePeaksToLimitNormalizationGain"));
        original.setTitle (I18n::tr ("studio.compareOriginalAudio")); processed.setTitle (I18n::tr ("studio.compareEffectsOutput"));
        original.setTooltip (I18n::format ("studio.listenToTheLatencyAlignedOriginalWhile", {{ "match", match.getButtonText() }}));
        processed.setTooltip (I18n::tr ("studio.listenThroughTheCurrentEffectChain"));
        match.setTooltip (I18n::tr ("studio.measuresOriginalAndEffectsTogetherDuringPlayback"));
        analysisStatus.setTitle (I18n::tr ("studio.loudnessAnalysisStatus")); comparisonStatus.setTitle (I18n::tr ("studio.loudnessComparisonStatus"));
        // A hidden effects panel may be shown before the next transport tick.
        // Redraw its last reading without polling or resetting the audio engine.
        refreshComparisonText (controller.isSystemPlaybackActive());
    });
}

void LoudnessControls::addTo (juce::Component& parent)
{
    for (auto* component : std::initializer_list<juce::Component*> {
        &heading, &modeLabel, &targetLabel, &analysisStatus, &comparisonStatus, &mode, &target,
        &preventClipping, &analyse, &cancel, &original, &processed, &match, &remeasure })
        parent.addAndMakeVisible (*component);
}

void LoudnessControls::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    const std::pair<const char*, juce::Component*> entries[] {
        { "settings.loudness.heading", &heading }, { "settings.loudness.modeLabel", &modeLabel },
        { "settings.loudness.targetLabel", &targetLabel }, { "settings.loudness.mode", &mode },
        { "settings.loudness.target", &target }, { "settings.loudness.preventClipping", &preventClipping },
        { "settings.loudness.analyze", &analyse }, { "settings.loudness.cancel", &cancel },
        { "settings.loudness.status", &analysisStatus }, { "effects.compare.original", &original },
        { "effects.compare.processed", &processed }, { "effects.compare.match", &match },
        { "effects.compare.reset", &remeasure }, { "effects.compare.status", &comparisonStatus }
    };
    for (const auto& [id, component] : entries) bindings.bind (id, *component, report);
}

void LoudnessControls::applySettings()
{
    if (refreshing || mode.getSelectedId() == 0 || target.getSelectedId() == 0) return;
    controller.setLoudnessPreferences ({ static_cast<LoudnessMode> (mode.getSelectedId() - 1),
                                        -static_cast<double> (target.getSelectedId()), preventClipping.getToggleState() });
    refresh();
}

void LoudnessControls::refresh (bool ready)
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    const auto prefs = controller.getLoudnessPreferences();
    mode.setSelectedId (static_cast<int> (prefs.mode) + 1, juce::dontSendNotification);
    const auto targetId = juce::roundToInt (-prefs.targetLufs);
    if (target.indexOfItemId (targetId) < 0) target.addItem (juce::String (-targetId) + " LUFS", targetId);
    target.setSelectedId (targetId, juce::dontSendNotification);
    preventClipping.setToggleState (prefs.preventClipping, juce::dontSendNotification);
    const auto& scan = controller.getLoudnessScanStatus();
    const auto savedTracks = controller.getLibrary().getSavedTrackCount();
    taskButtons.update (scan.running, analyse, ready && ! scan.running && savedTracks > 0,
                        cancel, ready && scan.running);
    const auto systemPlayback = controller.isSystemPlaybackActive();
    const auto processingReady = ready && ! systemPlayback;
    mode.setEnabled (processingReady);
    target.setEnabled (processingReady && prefs.mode != LoudnessMode::off);
    preventClipping.setEnabled (processingReady && prefs.mode != LoudnessMode::off);
    heading.setText ((systemPlayback ? I18n::tr ("studio.loudnessNormalizationBypassed") : I18n::tr ("studio.loudness")), juce::dontSendNotification);
    juce::String text;
    if (scan.running) text = I18n::tr ("studio.analysing") + juce::String (scan.completed) + " / " + juce::String (scan.total) + juce::String::fromUTF8 (" · ") + scan.currentFile;
    else
    {
        text = I18n::format ("studio.tracksReady", {{ "measured", juce::String (controller.getMeasuredTrackCount()) },
                                                    { "total", juce::String (savedTracks) }});
        if (scan.cancelled) text += I18n::tr ("studio.canceledCompletedResultsKept");
        if (scan.failed > 0)
            text += juce::String::fromUTF8 (" · ") + I18n::format ("studio.couldNotBeMeasured", {{ "count", juce::String (scan.failed) }});
    }
    analysisStatus.setText (text, juce::dontSendNotification);
    analysisStatus.setTooltip (scan.error.isNotEmpty()
        ? I18n::format ("library.namedProblem", {{ "name", scan.errorFile }, { "error", I18n::diagnostic (scan.error) }})
        : I18n::tr ("studio.tracksWithoutLoudnessDataKeepTheirOriginal"));
    const auto effects = controller.hasActiveConsoleInserts();
    const auto bypassed = controller.areAllEffectsBypassed();
    original.setToggleState (bypassed, juce::dontSendNotification);
    processed.setToggleState (! bypassed, juce::dontSendNotification);
    original.setEnabled (processingReady && (effects || bypassed));
    processed.setEnabled (processingReady && (effects || bypassed));
    if (! match.isVisible() && ! remeasure.isVisible() && ! comparisonStatus.isVisible()) return;
    comparison = controller.getLoudnessComparisonStatus();
    match.setEnabled (processingReady && (effects || comparison.enabled));
    match.setToggleState (comparison.enabled, juce::dontSendNotification);
    remeasure.setEnabled (processingReady && comparison.enabled);
    refreshComparisonText (systemPlayback);
}

void LoudnessControls::refreshComparisonText (bool systemPlayback)
{
    juce::String text;
    if (systemPlayback) text = I18n::tr ("studio.loudnessComparisonIsBypassedDuringSystemPlayback");
    else if (! comparison.enabled)
    {
        const auto count = controller.getEffectChain().size();
        text = count == 0 ? I18n::tr ("studio.noInserts") : juce::String (count) + (count == 1 ? I18n::tr ("studio.insertUnit") : I18n::tr ("studio.insertsUnit"));
    }
    else if (comparison.interrupted) text = I18n::tr ("studio.measurementInterruptedReMeasure");
    else if (comparison.matched) text = I18n::tr ("studio.matchedPrefix") + juce::String (comparison.dryGainDb < comparison.wetGainDb ? I18n::tr ("studio.originalPrefix") : I18n::tr ("studio.effectsPrefix"))
                                        + I18n::decimal (juce::jmin (comparison.dryGainDb, comparison.wetGainDb), 1) + " dB";
    else if (! comparison.capturing) text = I18n::tr ("studio.finalizingLevelMatch");
    else if (comparison.measuredSeconds >= 3.0) text = I18n::tr ("studio.waitingForMeasurableAudio");
    else text = comparison.measuredSeconds < 0.1 ? I18n::tr ("studio.playAudioToMeasure") : I18n::tr ("studio.measuring") + I18n::decimal (comparison.measuredSeconds, 1) + " s";
    comparisonStatus.setText (text, juce::dontSendNotification);
    comparisonStatus.setTooltip (text);
}
