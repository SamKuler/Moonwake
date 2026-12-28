#include "DailyListeningSettingsPanel.h"
#include "ui/ConsoleKnob.h"
#include "i18n/TranslationManager.h"
#include "i18n/NumberFormat.h"
#if defined(MOONWAKE_USE_SPARKLE)
 #include "app/MacUpdater.h"
#endif

namespace
{
void prepareSlider (juce::Slider& slider, double low, double high, double interval, const juce::String& suffix)
{
    slider.setSliderStyle (juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    slider.setRange (low, high, interval);
    slider.setTextValueSuffix (suffix);
    ConsoleKnob::configureInput (slider, {});
    slider.textFromValueFunction = [&slider] (double value)
    {
        return I18n::decimal (value, slider.getNumDecimalPlacesToDisplay());
    };
}
}

DailyListeningSettingsPanel::DailyListeningSettingsPanel (PlayerController& c, DesktopIntegration& d,
                                                         DesktopLyricsWindow& l, JuceSkinAdapter& adapter)
    : controller (c), desktop (d), lyrics (l), lyricsAppearance (adapter, LyricsAppearancePanel::Location::desktop)
{
    controls.push_back ({ "settings.playback.heading", &playbackHeading });
    controls.push_back ({ "settings.lyrics.heading", &lyricsHeading });
    controls.push_back ({ "settings.shortcuts.heading", &shortcutsHeading });
    controls.push_back ({ "settings.about.heading", &aboutHeading });
    controls.push_back ({ "settings.playback.modeLabel", &playbackModeLabel });
    controls.push_back ({ "settings.playback.mode", &playbackMode });
    controls.push_back ({ "settings.playback.overlapLabel", &playbackOverlapLabel });
    controls.push_back ({ "settings.playback.overlap", &playbackOverlap });
    controls.push_back ({ "settings.playback.overlapValue", &playbackOverlapValue });
    controls.push_back ({ "settings.playback.tempoLabel", &playbackTempoLabel });
    controls.push_back ({ "settings.playback.tempo", &playbackTempo });
    controls.push_back ({ "settings.playback.tempoValue", &playbackTempoValue });
    controls.push_back ({ "settings.playback.status", &playbackStatus });
    controls.push_back ({ "settings.desktop.visible", &desktopVisible });
    controls.push_back ({ "settings.desktop.pinned", &desktopPinned });
    controls.push_back ({ "settings.desktop.locked", &desktopLocked });
    controls.push_back ({ "settings.desktop.clickThrough", &desktopClickThrough });
    controls.push_back ({ "settings.desktop.opacityLabel", &desktopOpacityLabel });
    controls.push_back ({ "settings.desktop.opacity", &desktopOpacity });
    controls.push_back ({ "settings.desktop.opacityValue", &desktopOpacityValue });
    controls.push_back ({ "settings.desktop.linesLabel", &desktopLinesLabel });
    controls.push_back ({ "settings.desktop.lines", &desktopLines });
    controls.push_back ({ "settings.menuBar.heading", &menuBarHeading });
    controls.push_back ({ "settings.menuBar.enabled", &desktopMenuEnabled });
    controls.push_back ({ "settings.menuBar.captionLabel", &desktopCaptionLabel });
    controls.push_back ({ "settings.menuBar.caption", &desktopCaption });
    controls.push_back ({ "settings.menuBar.widthLabel", &desktopWidthLabel });
    controls.push_back ({ "settings.menuBar.width", &desktopWidth });
    controls.push_back ({ "settings.menuBar.widthValue", &desktopWidthValue });
    controls.push_back ({ "settings.menuBar.status", &desktopStatus });
    controls.push_back ({ "settings.shortcuts.playPauseLabel", &shortcutsPlayPauseLabel });
    controls.push_back ({ "settings.shortcuts.playPause", &shortcutsPlayPause });
    controls.push_back ({ "settings.shortcuts.playPauseValue", &shortcutsPlayPauseValue });
    controls.push_back ({ "settings.shortcuts.playPauseClear", &shortcutsPlayPauseClear });
    controls.push_back ({ "settings.shortcuts.previousLabel", &shortcutsPreviousLabel });
    controls.push_back ({ "settings.shortcuts.previous", &shortcutsPrevious });
    controls.push_back ({ "settings.shortcuts.previousValue", &shortcutsPreviousValue });
    controls.push_back ({ "settings.shortcuts.previousClear", &shortcutsPreviousClear });
    controls.push_back ({ "settings.shortcuts.nextLabel", &shortcutsNextLabel });
    controls.push_back ({ "settings.shortcuts.next", &shortcutsNext });
    controls.push_back ({ "settings.shortcuts.nextValue", &shortcutsNextValue });
    controls.push_back ({ "settings.shortcuts.nextClear", &shortcutsNextClear });
    controls.push_back ({ "settings.shortcuts.mainLabel", &shortcutsMainLabel });
    controls.push_back ({ "settings.shortcuts.main", &shortcutsMain });
    controls.push_back ({ "settings.shortcuts.mainValue", &shortcutsMainValue });
    controls.push_back ({ "settings.shortcuts.mainClear", &shortcutsMainClear });
    controls.push_back ({ "settings.shortcuts.lyricsLabel", &shortcutsLyricsLabel });
    controls.push_back ({ "settings.shortcuts.lyrics", &shortcutsLyrics });
    controls.push_back ({ "settings.shortcuts.lyricsValue", &shortcutsLyricsValue });
    controls.push_back ({ "settings.shortcuts.lyricsClear", &shortcutsLyricsClear });
    controls.push_back ({ "settings.shortcuts.defaults", &shortcutsDefaults });
    controls.push_back ({ "settings.shortcuts.status", &shortcutsStatus });
    controls.push_back ({ "settings.about.version", &aboutVersion });
    controls.push_back ({ "settings.about.weekly", &aboutWeekly });
    controls.push_back ({ "settings.about.check", &aboutCheck });
    controls.push_back ({ "settings.about.status", &aboutStatus });
    controls.push_back ({ "settings.about.notes", &aboutNotes });
    controls.push_back ({ "settings.about.privacy", &aboutPrivacy });
    aboutPrivacy.onClick = [this] { if (onOpenPrivacy) onOpenPrivacy(); };
    controls.push_back ({ "settings.about.licences", &aboutLicences });
    aboutLicences.onClick = [this] { if (onOpenLicences) onOpenLicences(); };
    controls.push_back ({ "settings.about.release", &aboutRelease });
    controls.push_back ({ "settings.about.download", &aboutDownload });
    for (const auto& control : controls)
    {
        control.component->setComponentID (control.id);
        if (auto* label = dynamic_cast<juce::Label*> (control.component))
            label->setJustificationType (juce::Justification::centredLeft);
    }
    const auto commitSlider = [this] (juce::Slider& slider, std::function<void()> commit)
    {
        slider.onDragStart = [this, &slider] { draggedSlider = &slider; };
        slider.onValueChange = [this, &slider, commit]
        {
            refreshSliderValues();
            if (draggedSlider != &slider) commit();
        };
        slider.onDragEnd = [this, commit]
        {
            draggedSlider = nullptr;
            commit();
        };
    };
    prepareSlider (playbackOverlap, 1, 12, 0.5, " s");
    prepareSlider (playbackTempo, 0, 12, 0.5, "%");
    playbackMode.onChange = [this] { changeTransition ([this] (auto& p) { p.mode = static_cast<SongTransitionMode> (playbackMode.getSelectedId() - 1); }); };
    commitSlider (playbackOverlap, [this] { changeTransition ([this] (auto& p) { p.overlapSeconds = playbackOverlap.getValue(); }); });
    commitSlider (playbackTempo, [this] { changeTransition ([this] (auto& p) { p.maximumTempoChangePercent = playbackTempo.getValue(); }); });

    lyricsAppearance.playbackDefaults = [this] { return lyrics.appearanceDefaults(); };
    lyricsAppearance.onAppearanceChanged = [this] (const LyricsAppearance& appearance)
    {
        changeLyrics ([&appearance] (auto& p) { p.appearance = appearance; });
        return juce::Result::ok();
    };
    lyricsAppearance.onTranslationChanged = [this] (bool enabled)
    {
        changeLyrics ([enabled] (auto& p) { p.translation = enabled; });
        return juce::Result::ok();
    };
    lyricsAppearance.onRomanizationChanged = [this] (bool enabled)
    {
        changeLyrics ([enabled] (auto& p) { p.romanization = enabled; });
        return juce::Result::ok();
    };
    prepareSlider (desktopOpacity, 25, 100, 1, "%");
    desktopOpacity.onValueChange = [this] { changeLyrics ([this] (auto& p) { p.opacity = static_cast<float> (desktopOpacity.getValue() / 100.0); }); };
    desktopLines.onChange = [this] { changeLyrics ([this] (auto& p) { p.lines = desktopLines.getSelectedId(); }); };
    desktopVisible.onClick = [this] { changeLyrics ([this] (auto& p) { p.open = desktopVisible.getToggleState(); }); };
    desktopPinned.onClick = [this] { changeLyrics ([this] (auto& p) { p.pinned = desktopPinned.getToggleState(); }); };
    desktopLocked.onClick = [this] { changeLyrics ([this] (auto& p) { p.locked = desktopLocked.getToggleState(); }); };
    desktopClickThrough.onClick = [this] { changeLyrics ([this] (auto& p) { p.clickThrough = desktopClickThrough.getToggleState(); }); };
    prepareSlider (desktopWidth, 80, 360, 1, " pt");
    desktopCaption.onChange = [this] { changeDesktop ([this] (auto& p) { p.caption = static_cast<DesktopPreferences::Caption> (desktopCaption.getSelectedId() - 1); }); };
    commitSlider (desktopWidth, [this]
    {
        if (desktop.preferences().captionWidth != juce::roundToInt (desktopWidth.getValue()))
            changeDesktop ([this] (auto& p) { p.captionWidth = juce::roundToInt (desktopWidth.getValue()); });
    });
    desktopMenuEnabled.onClick = [this] { changeDesktop ([this] (auto& p) { p.menuBar = desktopMenuEnabled.getToggleState(); }); };
    aboutWeekly.setEnabled (! UpdateService::managedByStore);
    if constexpr (! UpdateService::managedByStore)
        aboutWeekly.onClick = [this] { changeDesktop ([this] (auto& p) { p.weekly = aboutWeekly.getToggleState(); }); };

    const std::array<ShortcutRecorder*, 5> record { &shortcutsPlayPause, &shortcutsPrevious,
        &shortcutsNext, &shortcutsMain, &shortcutsLyrics };
    const std::array<juce::TextButton*, 5> clear { &shortcutsPlayPauseClear, &shortcutsPreviousClear,
        &shortcutsNextClear, &shortcutsMainClear, &shortcutsLyricsClear };
    for (size_t index = 0; index < record.size(); ++index)
    {
        record[index]->onFocusLost = [this, index]
        {
            if (desktop.recordingIndex() == static_cast<int> (index))
            {
                desktop.cancelShortcutRecording();
                refreshShortcuts();
            }
        };
        record[index]->onClick = [this, index, button = record[index]]
        {
            button->grabKeyboardFocus();
            if (desktop.recordingIndex() == static_cast<int> (index)) desktop.cancelShortcutRecording();
            else desktop.startShortcutRecording (static_cast<int> (index));
            refreshShortcuts();
        };
        clear[index]->onClick = [this, index]
        {
            desktop.cancelShortcutRecording();
            auto prefs = desktop.preferences();
            prefs.shortcuts[index] = {};
            desktop.change (prefs);
            refresh();
        };
    }
    shortcutsDefaults.onClick = [this]
    {
        desktop.cancelShortcutRecording();
        auto prefs = desktop.preferences();
        prefs.shortcuts = DesktopPreferences::defaults;
        desktop.change (prefs);
        refresh();
    };
    aboutNotes.setMultiLine (true);
    aboutNotes.setReadOnly (true);
    aboutNotes.setScrollbarsShown (true);
    aboutNotes.setCaretVisible (false);
    aboutCheck.onClick = [this] { desktop.checkForUpdates(); refresh(); };
    aboutRelease.onClick = [this]
    {
        if constexpr (UpdateService::managedByStore)
        {
            if (onOpenHelp) onOpenHelp();
            return;
        }
        const auto link = desktop.release().releaseUrl;
        juce::URL (link.isNotEmpty() ? link : "https://github.com/SamKuler/Moonwake/releases").launchInDefaultBrowser();
    };
    aboutDownload.onClick = [this]
    {
        const auto link = desktop.release().assetUrl;
        if (link.isNotEmpty()) juce::URL (link).launchInDefaultBrowser();
    };
    I18n::bind (playbackHeading, [this]
    {
        updateLanguage();
        refresh();
    });
}

void DailyListeningSettingsPanel::updateLanguage()
{
    const auto items = [] (juce::ComboBox& box, const juce::StringArray& labels)
    {
        if (box.getNumItems() == 0) box.addItemList (labels, 1);
        else
        {
            const int selected = box.getSelectedId();
            for (int i = 0; i < labels.size(); ++i) box.changeItemText (i + 1, labels[i]);
            box.setSelectedId (selected, juce::dontSendNotification);
        }
    };
    playbackHeading.setText (I18n::tr ("help.settings.playback"), juce::dontSendNotification);
    playbackHeading.setTitle (playbackHeading.getText());
    lyricsHeading.setText (I18n::tr ("help.settings.lyrics"), juce::dontSendNotification);
    lyricsHeading.setTitle (lyricsHeading.getText());
    shortcutsHeading.setText (I18n::tr ("help.settings.shortcuts"), juce::dontSendNotification);
    shortcutsHeading.setTitle (shortcutsHeading.getText());
    aboutHeading.setText (I18n::tr ("help.settings.about"), juce::dontSendNotification);
    aboutHeading.setTitle (aboutHeading.getText());
    playbackModeLabel.setText (I18n::tr ("help.settings.transition"), juce::dontSendNotification);
    playbackModeLabel.setTitle (playbackModeLabel.getText());
    playbackMode.setTitle (I18n::tr ("help.settings.transition"));
    playbackOverlapLabel.setText (I18n::tr ("help.settings.overlap"), juce::dontSendNotification);
    playbackOverlapLabel.setTitle (playbackOverlapLabel.getText());
    playbackOverlap.setTitle (I18n::tr ("help.settings.overlap"));
    playbackOverlapValue.setTitle (I18n::tr ("help.settings.overlapValue"));
    playbackTempoLabel.setText (I18n::tr ("help.settings.tempo"), juce::dontSendNotification);
    playbackTempoLabel.setTitle (playbackTempoLabel.getText());
    playbackTempo.setTitle (I18n::tr ("help.settings.tempo"));
    playbackTempoValue.setTitle (I18n::tr ("help.settings.tempoValue"));
    desktopVisible.setButtonText (I18n::tr ("help.settings.visible"));
    desktopVisible.setTitle (desktopVisible.getButtonText());
    desktopPinned.setButtonText (I18n::tr ("help.settings.pinned"));
    desktopPinned.setTitle (desktopPinned.getButtonText());
    desktopLocked.setButtonText (I18n::tr ("help.settings.locked"));
    desktopLocked.setTitle (desktopLocked.getButtonText());
    desktopClickThrough.setButtonText (I18n::tr ("help.settings.clickThrough"));
    desktopClickThrough.setTitle (desktopClickThrough.getButtonText());
    desktopOpacityLabel.setText (I18n::tr ("help.settings.opacity"), juce::dontSendNotification);
    desktopOpacityLabel.setTitle (desktopOpacityLabel.getText());
    desktopOpacity.setTitle (I18n::tr ("help.settings.opacity"));
    desktopOpacityValue.setTitle (I18n::tr ("help.settings.opacityValue"));
    desktopLinesLabel.setText (I18n::tr ("help.settings.lines"), juce::dontSendNotification);
    desktopLinesLabel.setTitle (desktopLinesLabel.getText());
    desktopLines.setTitle (I18n::tr ("help.settings.lines"));
    menuBarHeading.setText (I18n::tr ("help.settings.menu"), juce::dontSendNotification);
    menuBarHeading.setTitle (menuBarHeading.getText());
    desktopMenuEnabled.setButtonText (I18n::tr ("help.settings.showMenu"));
    desktopMenuEnabled.setTitle (desktopMenuEnabled.getButtonText());
    desktopCaptionLabel.setText (I18n::tr ("help.settings.caption"), juce::dontSendNotification);
    desktopCaptionLabel.setTitle (desktopCaptionLabel.getText());
    desktopCaption.setTitle (I18n::tr ("help.settings.caption"));
    desktopWidthLabel.setText (I18n::tr ("help.settings.width"), juce::dontSendNotification);
    desktopWidthLabel.setTitle (desktopWidthLabel.getText());
    desktopWidth.setTitle (I18n::tr ("help.settings.width"));
    desktopWidthValue.setTitle (I18n::tr ("help.settings.widthValue"));
    shortcutsPlayPauseLabel.setText (I18n::tr ("help.shortcut.toggle"), juce::dontSendNotification);
    shortcutsPlayPauseLabel.setTitle (shortcutsPlayPauseLabel.getText());
    shortcutsPlayPauseValue.setTitle (I18n::tr ("help.shortcut.toggleValue"));
    shortcutsPlayPause.setButtonText (I18n::tr ("help.settings.record"));
    shortcutsPlayPause.setTitle (I18n::tr ("help.shortcut.toggleRecord"));
    shortcutsPlayPause.setTooltip (shortcutsPlayPause.getTitle());
    shortcutsPlayPauseClear.setButtonText (I18n::tr ("help.settings.clear"));
    shortcutsPlayPauseClear.setTitle (I18n::tr ("help.shortcut.toggleClear"));
    shortcutsPlayPauseClear.setTooltip (shortcutsPlayPauseClear.getTitle());
    shortcutsPreviousLabel.setText (I18n::tr ("help.shortcut.previous"), juce::dontSendNotification);
    shortcutsPreviousLabel.setTitle (shortcutsPreviousLabel.getText());
    shortcutsPreviousValue.setTitle (I18n::tr ("help.shortcut.previousValue"));
    shortcutsPrevious.setButtonText (I18n::tr ("help.settings.record"));
    shortcutsPrevious.setTitle (I18n::tr ("help.shortcut.previousRecord"));
    shortcutsPrevious.setTooltip (shortcutsPrevious.getTitle());
    shortcutsPreviousClear.setButtonText (I18n::tr ("help.settings.clear"));
    shortcutsPreviousClear.setTitle (I18n::tr ("help.shortcut.previousClear"));
    shortcutsPreviousClear.setTooltip (shortcutsPreviousClear.getTitle());
    shortcutsNextLabel.setText (I18n::tr ("help.shortcut.next"), juce::dontSendNotification);
    shortcutsNextLabel.setTitle (shortcutsNextLabel.getText());
    shortcutsNextValue.setTitle (I18n::tr ("help.shortcut.nextValue"));
    shortcutsNext.setButtonText (I18n::tr ("help.settings.record"));
    shortcutsNext.setTitle (I18n::tr ("help.shortcut.nextRecord"));
    shortcutsNext.setTooltip (shortcutsNext.getTitle());
    shortcutsNextClear.setButtonText (I18n::tr ("help.settings.clear"));
    shortcutsNextClear.setTitle (I18n::tr ("help.shortcut.nextClear"));
    shortcutsNextClear.setTooltip (shortcutsNextClear.getTitle());
    shortcutsMainLabel.setText (I18n::tr ("help.shortcut.show"), juce::dontSendNotification);
    shortcutsMainLabel.setTitle (shortcutsMainLabel.getText());
    shortcutsMainValue.setTitle (I18n::tr ("help.shortcut.showValue"));
    shortcutsMain.setButtonText (I18n::tr ("help.settings.record"));
    shortcutsMain.setTitle (I18n::tr ("help.shortcut.showRecord"));
    shortcutsMain.setTooltip (shortcutsMain.getTitle());
    shortcutsMainClear.setButtonText (I18n::tr ("help.settings.clear"));
    shortcutsMainClear.setTitle (I18n::tr ("help.shortcut.showClear"));
    shortcutsMainClear.setTooltip (shortcutsMainClear.getTitle());
    shortcutsLyricsLabel.setText (I18n::tr ("help.shortcut.desktop"), juce::dontSendNotification);
    shortcutsLyricsLabel.setTitle (shortcutsLyricsLabel.getText());
    shortcutsLyricsValue.setTitle (I18n::tr ("help.shortcut.desktopValue"));
    shortcutsLyrics.setButtonText (I18n::tr ("help.settings.record"));
    shortcutsLyrics.setTitle (I18n::tr ("help.shortcut.desktopRecord"));
    shortcutsLyrics.setTooltip (shortcutsLyrics.getTitle());
    shortcutsLyricsClear.setButtonText (I18n::tr ("help.settings.clear"));
    shortcutsLyricsClear.setTitle (I18n::tr ("help.shortcut.desktopClear"));
    shortcutsLyricsClear.setTooltip (shortcutsLyricsClear.getTitle());
    shortcutsDefaults.setButtonText (I18n::tr ("help.settings.defaults"));
    shortcutsDefaults.setTitle (shortcutsDefaults.getButtonText());
    shortcutsDefaults.setTooltip (I18n::tr ("help.settings.defaultsHint"));
    aboutWeekly.setButtonText (I18n::tr ("help.settings.weekly"));
    aboutWeekly.setTitle (aboutWeekly.getButtonText());
    aboutCheck.setButtonText (I18n::tr ("help.settings.check"));
    aboutCheck.setTitle (aboutCheck.getButtonText());
    aboutCheck.setTooltip (I18n::tr ("help.settings.checkHint"));
    aboutNotes.setTitle (I18n::tr ("help.settings.notes"));
    aboutPrivacy.setTitle (I18n::tr ("help.settings.privacy"));
    aboutPrivacy.setTooltip (I18n::tr ("help.settings.privacyHint"));
    aboutLicences.setTitle (I18n::tr ("help.settings.thirdParty"));
    aboutLicences.setTooltip (I18n::tr ("help.settings.licencesHint"));
    aboutRelease.setButtonText (I18n::tr ("help.settings.releases"));
    aboutRelease.setTitle (aboutRelease.getButtonText());
    aboutRelease.setTooltip (I18n::tr ("help.settings.releaseHint"));
    aboutDownload.setButtonText (I18n::tr ("help.settings.download"));
    aboutDownload.setTitle (aboutDownload.getButtonText());
   #if JUCE_MAC
    aboutDownload.setTooltip (I18n::tr ("help.settings.downloadHint"));
   #else
    aboutDownload.setTooltip (I18n::tr ("help.updates.releaseDownloads"));
   #endif
    aboutPrivacy.setButtonText (I18n::tr ("help.settings.privacy"));
    aboutLicences.setButtonText (I18n::tr ("help.settings.licences"));
    items (playbackMode, { I18n::tr ("help.settings.gapless"), I18n::tr ("help.settings.crossfade"), I18n::tr ("help.settings.intelligent") });
    items (desktopLines, { I18n::tr ("help.settings.oneLine"), I18n::tr ("help.settings.twoLines"), I18n::tr ("help.settings.threeLines") });
    items (desktopCaption, { I18n::tr ("help.settings.icon"), I18n::tr ("help.settings.song"), I18n::tr ("help.settings.lyric") });
    desktopClickThrough.setTooltip (I18n::tr ("help.settings.mouseHint"));
    if constexpr (UpdateService::managedByStore)
    {
        aboutWeekly.setButtonText (I18n::tr ("help.settings.store"));
        aboutWeekly.setTitle (aboutWeekly.getButtonText());
        aboutRelease.setButtonText (I18n::tr ("help.settings.help"));
        aboutRelease.setTitle (aboutRelease.getButtonText());
        aboutRelease.setTooltip (I18n::tr ("help.settings.helpHint"));
    }
}

DailyListeningSettingsPanel::~DailyListeningSettingsPanel()
{
    lyricsAppearance.commitPendingChanges();
    stopTimer();
    desktop.cancelShortcutRecording();
}

void DailyListeningSettingsPanel::addTo (juce::Component& parent)
{
    lyricsAppearance.addTo (parent);
    for (const auto& control : controls) parent.addAndMakeVisible (*control.component);
}

void DailyListeningSettingsPanel::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    lyricsAppearance.bind (bindings, report);
    for (const auto& control : controls) static_cast<void> (bindings.bind (control.id, *control.component, report));
}

void DailyListeningSettingsPanel::setActiveSection (std::optional<SettingsSection> section)
{
    if (activeSection == section) return;
    if (activeSection == SettingsSection::lyrics) lyricsAppearance.commitPendingChanges();
    activeSection = section;
    if (section != SettingsSection::shortcuts) desktop.cancelShortcutRecording();
    if (section == SettingsSection::shortcuts || section == SettingsSection::about) startTimer (200);
    else stopTimer();
    refresh();
}

void DailyListeningSettingsPanel::timerCallback()
{
    refresh();
}

void DailyListeningSettingsPanel::changeTransition (const std::function<void (SongTransitionSettings&)>& edit)
{
    if (refreshing) return;
    auto value = controller.getSongTransitionSettings();
    edit (value);
    if (value == controller.getSongTransitionSettings()) return;
    controller.setSongTransitionSettings (value);
    refresh();
}

void DailyListeningSettingsPanel::changeLyrics (const std::function<void (DesktopLyricsPreferences&)>& edit)
{
    if (refreshing) return;
    auto value = lyrics.preferences();
    edit (value);
    if (value == lyrics.preferences()) return;
    lyrics.applyPreferences (value);
    refresh();
}

void DailyListeningSettingsPanel::changeDesktop (const std::function<void (DesktopPreferences&)>& edit)
{
    if (refreshing) return;
    auto value = desktop.preferences();
    edit (value);
    desktop.change (value);
    refresh();
}

void DailyListeningSettingsPanel::refreshShortcuts()
{
    const std::array<ShortcutRecorder*, 5> record { &shortcutsPlayPause, &shortcutsPrevious,
        &shortcutsNext, &shortcutsMain, &shortcutsLyrics };
    const std::array<juce::TextButton*, 5> clear { &shortcutsPlayPauseClear, &shortcutsPreviousClear,
        &shortcutsNextClear, &shortcutsMainClear, &shortcutsLyricsClear };
    const std::array<juce::Label*, 5> values { &shortcutsPlayPauseValue, &shortcutsPreviousValue,
        &shortcutsNextValue, &shortcutsMainValue, &shortcutsLyricsValue };
    const std::array<juce::Label*, 5> actions { &shortcutsPlayPauseLabel, &shortcutsPreviousLabel,
        &shortcutsNextLabel, &shortcutsMainLabel, &shortcutsLyricsLabel };
    const auto supported = desktop.supportsShortcutRecording();
    shortcutsDefaults.setEnabled (supported);
    juce::StringArray conflicts;
    for (size_t index = 0; index < record.size(); ++index)
    {
        const auto assigned = supported && desktop.preferences().shortcuts[index].key >= 0;
        const auto description = desktop.shortcutDescription (static_cast<int> (index));
        const auto recording = supported && desktop.recordingIndex() == static_cast<int> (index);
        values[index]->setText (! supported ? I18n::tr ("studio.unavailableLabel")
            : recording ? I18n::tr ("help.settings.press")
            : assigned ? description : I18n::tr ("help.settings.unassigned"), juce::dontSendNotification);
        record[index]->setToggleState (recording, juce::dontSendNotification);
        record[index]->setEnabled (supported);
        clear[index]->setEnabled (assigned);
        if (assigned && ! desktop.shortcutsActive()[index]) conflicts.add (actions[index]->getText());
    }
    auto status = supported ? desktop.recordingError() : I18n::tr ("help.settings.noShortcuts");
    if (! conflicts.isEmpty()) status += (status.isEmpty() ? "" : "\n")
        + I18n::format ("help.settings.conflicts", {{"actions", conflicts.joinIntoString (", ")}});
    if (desktop.error().isNotEmpty()) status += (status.isEmpty() ? "" : "\n") + desktop.error();
    if (status.isEmpty()) status = I18n::tr ("help.settings.instructions");
    shortcutsStatus.setText (status, juce::dontSendNotification);
    shortcutsStatus.setTooltip (status);
}

void DailyListeningSettingsPanel::refreshSliderValues()
{
    playbackOverlapValue.setText (playbackOverlap.getTextFromValue (playbackOverlap.getValue()), juce::dontSendNotification);
    playbackTempoValue.setText (playbackTempo.getTextFromValue (playbackTempo.getValue()), juce::dontSendNotification);
    desktopOpacityValue.setText (desktopOpacity.getTextFromValue (desktopOpacity.getValue()), juce::dontSendNotification);
    desktopWidthValue.setText (desktopWidth.getTextFromValue (desktopWidth.getValue()), juce::dontSendNotification);
    playbackOverlapValue.setEnabled (playbackOverlap.isEnabled());
    playbackTempoValue.setEnabled (playbackTempo.isEnabled());
    desktopWidthValue.setEnabled (desktopWidth.isEnabled());
}

juce::String DailyListeningSettingsPanel::transitionDescription (const SongTransitionReport& report)
{
    const auto describe = [] (const SongTransitionStatus& state)
    {
        auto decision = state.decision == "Crossfade" ? I18n::tr ("help.settings.crossfade")
                                                     : I18n::diagnostic (state.decision);
        if (state.gapless && ! state.decision.startsWith ("Gapless: "))
            return decision.isEmpty() ? I18n::tr ("help.settings.gapless")
                                     : I18n::format ("help.transition.fallback", {{"reason", decision}});
        if (state.prepared) return I18n::format ("help.transition.ready", {{"decision", decision}});
        if (state.seconds > 0)
            return I18n::format ("help.transition.duration",
                {{"decision", decision}, {"seconds", I18n::decimal (state.seconds, 1)}});
        return decision;
    };
    const auto previous = describe (report.previous);
    const auto next = describe (report.next);
    if (previous.isEmpty()) return next;
    if (next.isEmpty()) return previous;
    return I18n::format ("help.transition.summary", {{"previous", previous}, {"next", next}});
}

void DailyListeningSettingsPanel::refresh()
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    const auto transition = controller.getSongTransitionSettings();
    playbackMode.setSelectedId (static_cast<int> (transition.mode) + 1, juce::dontSendNotification);
    if (draggedSlider != &playbackOverlap) playbackOverlap.setValue (transition.overlapSeconds, juce::dontSendNotification);
    if (draggedSlider != &playbackTempo) playbackTempo.setValue (transition.maximumTempoChangePercent, juce::dontSendNotification);
    playbackOverlap.setEnabled (transition.mode != SongTransitionMode::gapless);
    playbackTempo.setEnabled (transition.mode == SongTransitionMode::intelligent);
    auto status = controller.isLiveInputSelected() || controller.isSystemPlaybackActive()
        ? I18n::tr ("help.settings.queue")
        : I18n::tr ("help.settings.modes");
    if (const auto detail = transitionDescription (controller.getSongTransitionStatus()); detail.isNotEmpty()) status += "\n" + detail;
    playbackStatus.setText (status, juce::dontSendNotification);
    playbackStatus.setTooltip (status);

    const auto& lyric = lyrics.preferences();
    desktopVisible.setToggleState (lyric.open, juce::dontSendNotification);
    desktopPinned.setToggleState (lyric.pinned, juce::dontSendNotification);
    desktopLocked.setToggleState (lyric.locked, juce::dontSendNotification);
    desktopClickThrough.setToggleState (lyric.clickThrough, juce::dontSendNotification);
    lyricsAppearance.refreshAppearance (lyric.appearance);
    lyricsAppearance.setAnnotationsVisible (lyric.translation, lyric.romanization);
    desktopOpacity.setValue (lyric.opacity * 100, juce::dontSendNotification);
    desktopLines.setSelectedId (lyric.lines, juce::dontSendNotification);
    const auto& prefs = desktop.preferences();
    desktopMenuEnabled.setToggleState (prefs.menuBar, juce::dontSendNotification);
    desktopCaption.setSelectedId (static_cast<int> (prefs.caption) + 1, juce::dontSendNotification);
    if (draggedSlider != &desktopWidth) desktopWidth.setValue (prefs.captionWidth, juce::dontSendNotification);
    desktopCaption.setEnabled (prefs.menuBar);
    desktopWidth.setEnabled (prefs.menuBar && prefs.caption != DesktopPreferences::Caption::icon);
    refreshSliderValues();
    desktopStatus.setText (desktop.error(), juce::dontSendNotification);
    desktopStatus.setTooltip (desktop.error());
    refreshShortcuts();

    aboutVersion.setText (I18n::format ("help.settings.version", {{"version", desktop.installedVersion()}}), juce::dontSendNotification);
    aboutWeekly.setToggleState (prefs.weekly, juce::dontSendNotification);
    const auto& release = desktop.release();
   #if defined(MOONWAKE_USE_SPARKLE)
    aboutCheck.setEnabled (MacUpdater::canCheckForUpdates());
   #else
    aboutCheck.setEnabled (! UpdateService::managedByStore && release.status != UpdateService::Status::checking);
   #endif
    auto updateStatus = release.status == UpdateService::Status::idle || release.status == UpdateService::Status::appStore
        ? I18n::tr ("help.settings.software") : release.description();
    if (desktop.error().isNotEmpty()) updateStatus = desktop.error();
    aboutStatus.setText (updateStatus, juce::dontSendNotification);
    aboutStatus.setTooltip (updateStatus);
    const auto notes = release.notes.trim();
    if (aboutNotes.getText() != notes)
    {
        aboutNotes.setText (notes, false);
        aboutNotes.setCaretPosition (0);
        aboutNotes.scrollEditorToPositionCaret (0, 0);
    }
    aboutDownload.setEnabled (release.assetUrl.isNotEmpty());
}
