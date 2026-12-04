#include "DailyListeningSettingsPanel.h"
#include "LyricsFontPreview.h"

namespace
{
void prepareSlider (juce::Slider& slider, double low, double high, double interval, const juce::String& suffix)
{
    slider.setSliderStyle (juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    slider.setRange (low, high, interval);
    slider.setTextValueSuffix (suffix);
}
}

DailyListeningSettingsPanel::DailyListeningSettingsPanel (PlayerController& c, DesktopIntegration& d,
                                                         DesktopLyricsWindow& l, JuceSkinAdapter& adapter)
    : controller (c), desktop (d), lyrics (l), desktopFont (adapter)
{
    controls.push_back ({ "settings.playback.heading", &playbackHeading });
    playbackHeading.setText ("Playback", juce::dontSendNotification);
    playbackHeading.setTitle ("Playback");
    controls.push_back ({ "settings.desktop.heading", &desktopHeading });
    desktopHeading.setText ("Desktop & Menu Bar", juce::dontSendNotification);
    desktopHeading.setTitle ("Desktop & Menu Bar");
    controls.push_back ({ "settings.shortcuts.heading", &shortcutsHeading });
    shortcutsHeading.setText ("Shortcuts", juce::dontSendNotification);
    shortcutsHeading.setTitle ("Shortcuts");
    controls.push_back ({ "settings.about.heading", &aboutHeading });
    aboutHeading.setText ("About Moonwake", juce::dontSendNotification);
    aboutHeading.setTitle ("About Moonwake");
    controls.push_back ({ "settings.playback.modeLabel", &playbackModeLabel });
    playbackModeLabel.setText ("Song transition", juce::dontSendNotification);
    playbackModeLabel.setTitle ("Song transition");
    controls.push_back ({ "settings.playback.mode", &playbackMode });
    playbackMode.setTitle ("Song transition");
    controls.push_back ({ "settings.playback.overlapLabel", &playbackOverlapLabel });
    playbackOverlapLabel.setText ("Overlap", juce::dontSendNotification);
    playbackOverlapLabel.setTitle ("Overlap");
    controls.push_back ({ "settings.playback.overlap", &playbackOverlap });
    controls.push_back ({ "settings.playback.overlapValue", &playbackOverlapValue });
    playbackOverlap.setTitle ("Overlap");
    playbackOverlapValue.setTitle ("Overlap value");
    controls.push_back ({ "settings.playback.tempoLabel", &playbackTempoLabel });
    playbackTempoLabel.setText ("Maximum tempo adjustment", juce::dontSendNotification);
    playbackTempoLabel.setTitle ("Maximum tempo adjustment");
    controls.push_back ({ "settings.playback.tempo", &playbackTempo });
    controls.push_back ({ "settings.playback.tempoValue", &playbackTempoValue });
    playbackTempo.setTitle ("Maximum tempo adjustment");
    playbackTempoValue.setTitle ("Maximum tempo adjustment value");
    controls.push_back ({ "settings.playback.status", &playbackStatus });
    controls.push_back ({ "settings.desktop.lyricsHeading", &desktopLyricsHeading });
    desktopLyricsHeading.setText ("Desktop Lyrics", juce::dontSendNotification);
    desktopLyricsHeading.setTitle ("Desktop Lyrics");
    controls.push_back ({ "settings.desktop.visible", &desktopVisible });
    desktopVisible.setButtonText ("Show desktop lyrics");
    desktopVisible.setTitle ("Show desktop lyrics");
    controls.push_back ({ "settings.desktop.pinned", &desktopPinned });
    desktopPinned.setButtonText ("Keep above other windows");
    desktopPinned.setTitle ("Keep above other windows");
    controls.push_back ({ "settings.desktop.locked", &desktopLocked });
    desktopLocked.setButtonText ("Lock position and size");
    desktopLocked.setTitle ("Lock position and size");
    controls.push_back ({ "settings.desktop.clickThrough", &desktopClickThrough });
    desktopClickThrough.setButtonText ("Pass clicks through to other windows");
    desktopClickThrough.setTitle ("Pass clicks through to other windows");
    controls.push_back ({ "settings.desktop.fontLabel", &desktopFontLabel });
    desktopFontLabel.setText ("Font", juce::dontSendNotification);
    desktopFontLabel.setTitle ("Font");
    controls.push_back ({ "settings.desktop.font", &desktopFont });
    desktopFont.setTitle ("Desktop lyrics font");
    controls.push_back ({ "settings.desktop.sizeLabel", &desktopSizeLabel });
    desktopSizeLabel.setText ("Text size", juce::dontSendNotification);
    desktopSizeLabel.setTitle ("Text size");
    controls.push_back ({ "settings.desktop.size", &desktopSize });
    controls.push_back ({ "settings.desktop.sizeValue", &desktopSizeValue });
    desktopSize.setTitle ("Text size");
    desktopSizeValue.setTitle ("Text size value");
    controls.push_back ({ "settings.desktop.lineSpacingLabel", &desktopLineSpacingLabel });
    controls.push_back ({ "settings.desktop.lineSpacing", &desktopLineSpacing });
    controls.push_back ({ "settings.desktop.lineSpacingValue", &desktopLineSpacingValue });
    desktopLineSpacingLabel.setText ("Line spacing", juce::dontSendNotification);
    desktopLineSpacing.setTitle ("Desktop lyrics line spacing");
    controls.push_back ({ "settings.desktop.reset", &desktopReset });
    desktopReset.setTitle ("Reset desktop lyrics appearance to the skin");
    desktopReset.setTooltip ("Reset font, text size and line spacing to the current skin");
    desktopReset.onClick = [this] { changeLyrics ([] (auto& p) { p.appearance = {}; }); };
    controls.push_back ({ "settings.desktop.opacityLabel", &desktopOpacityLabel });
    desktopOpacityLabel.setText ("Opacity", juce::dontSendNotification);
    desktopOpacityLabel.setTitle ("Opacity");
    controls.push_back ({ "settings.desktop.opacity", &desktopOpacity });
    controls.push_back ({ "settings.desktop.opacityValue", &desktopOpacityValue });
    desktopOpacity.setTitle ("Opacity");
    desktopOpacityValue.setTitle ("Opacity value");
    controls.push_back ({ "settings.desktop.linesLabel", &desktopLinesLabel });
    desktopLinesLabel.setText ("Visible lines", juce::dontSendNotification);
    desktopLinesLabel.setTitle ("Visible lines");
    controls.push_back ({ "settings.desktop.lines", &desktopLines });
    desktopLines.setTitle ("Visible lines");
    controls.push_back ({ "settings.desktop.translation", &desktopTranslation });
    desktopTranslation.setButtonText ("Show translation");
    desktopTranslation.setTitle ("Show translation");
    controls.push_back ({ "settings.desktop.romanization", &desktopRomanization });
    desktopRomanization.setButtonText ("Show romanization");
    desktopRomanization.setTitle ("Show romanization");
    controls.push_back ({ "settings.desktop.preview", &desktopPreview });
    desktopPreview.setTitle ("Desktop lyrics preview");
    desktopPreview.setDescription ("Sample lyrics using the current desktop lyrics appearance.");
    desktopPreview.setSeekEnabled (false);
    desktopPreview.setWantsKeyboardFocus (false);
    desktopPreview.setInterceptsMouseClicks (false, false);
    desktopPreview.setDisplayedCueCount (DesktopLyricsPreferences {}.lines);
    desktopPreview.setDocument (makeDesktopLyricsFontPreview (preferredFontPreviewLanguages()), {}, 0.0);
    controls.push_back ({ "settings.desktop.menuHeading", &desktopMenuHeading });
    desktopMenuHeading.setText ("Menu Bar", juce::dontSendNotification);
    desktopMenuHeading.setTitle ("Menu Bar");
    controls.push_back ({ "settings.desktop.menuEnabled", &desktopMenuEnabled });
    desktopMenuEnabled.setButtonText ("Show Moonwake in the menu bar");
    desktopMenuEnabled.setTitle ("Show Moonwake in the menu bar");
    controls.push_back ({ "settings.desktop.captionLabel", &desktopCaptionLabel });
    desktopCaptionLabel.setText ("Caption", juce::dontSendNotification);
    desktopCaptionLabel.setTitle ("Caption");
    controls.push_back ({ "settings.desktop.caption", &desktopCaption });
    desktopCaption.setTitle ("Caption");
    controls.push_back ({ "settings.desktop.widthLabel", &desktopWidthLabel });
    desktopWidthLabel.setText ("Maximum caption width", juce::dontSendNotification);
    desktopWidthLabel.setTitle ("Maximum caption width");
    controls.push_back ({ "settings.desktop.width", &desktopWidth });
    controls.push_back ({ "settings.desktop.widthValue", &desktopWidthValue });
    desktopWidth.setTitle ("Maximum caption width");
    desktopWidthValue.setTitle ("Maximum caption width value");
    controls.push_back ({ "settings.desktop.status", &desktopStatus });
    controls.push_back ({ "settings.shortcuts.playPauseLabel", &shortcutsPlayPauseLabel });
    shortcutsPlayPauseLabel.setText ("Play / pause", juce::dontSendNotification);
    shortcutsPlayPauseLabel.setTitle ("Play / pause");
    controls.push_back ({ "settings.shortcuts.playPause", &shortcutsPlayPause });
    controls.push_back ({ "settings.shortcuts.playPauseValue", &shortcutsPlayPauseValue });
    shortcutsPlayPauseValue.setTitle ("Play / pause shortcut");
    shortcutsPlayPause.setButtonText ("Record shortcut");
    shortcutsPlayPause.setTitle ("Record shortcut for Play / pause");
    shortcutsPlayPause.setTooltip (shortcutsPlayPause.getTitle());
    controls.push_back ({ "settings.shortcuts.playPauseClear", &shortcutsPlayPauseClear });
    shortcutsPlayPauseClear.setButtonText ("Clear");
    shortcutsPlayPauseClear.setTitle ("Clear Play / pause shortcut");
    shortcutsPlayPauseClear.setTooltip (shortcutsPlayPauseClear.getTitle());
    controls.push_back ({ "settings.shortcuts.previousLabel", &shortcutsPreviousLabel });
    shortcutsPreviousLabel.setText ("Previous track", juce::dontSendNotification);
    shortcutsPreviousLabel.setTitle ("Previous track");
    controls.push_back ({ "settings.shortcuts.previous", &shortcutsPrevious });
    controls.push_back ({ "settings.shortcuts.previousValue", &shortcutsPreviousValue });
    shortcutsPreviousValue.setTitle ("Previous track shortcut");
    shortcutsPrevious.setButtonText ("Record shortcut");
    shortcutsPrevious.setTitle ("Record shortcut for Previous track");
    shortcutsPrevious.setTooltip (shortcutsPrevious.getTitle());
    controls.push_back ({ "settings.shortcuts.previousClear", &shortcutsPreviousClear });
    shortcutsPreviousClear.setButtonText ("Clear");
    shortcutsPreviousClear.setTitle ("Clear Previous track shortcut");
    shortcutsPreviousClear.setTooltip (shortcutsPreviousClear.getTitle());
    controls.push_back ({ "settings.shortcuts.nextLabel", &shortcutsNextLabel });
    shortcutsNextLabel.setText ("Next track", juce::dontSendNotification);
    shortcutsNextLabel.setTitle ("Next track");
    controls.push_back ({ "settings.shortcuts.next", &shortcutsNext });
    controls.push_back ({ "settings.shortcuts.nextValue", &shortcutsNextValue });
    shortcutsNextValue.setTitle ("Next track shortcut");
    shortcutsNext.setButtonText ("Record shortcut");
    shortcutsNext.setTitle ("Record shortcut for Next track");
    shortcutsNext.setTooltip (shortcutsNext.getTitle());
    controls.push_back ({ "settings.shortcuts.nextClear", &shortcutsNextClear });
    shortcutsNextClear.setButtonText ("Clear");
    shortcutsNextClear.setTitle ("Clear Next track shortcut");
    shortcutsNextClear.setTooltip (shortcutsNextClear.getTitle());
    controls.push_back ({ "settings.shortcuts.mainLabel", &shortcutsMainLabel });
    shortcutsMainLabel.setText ("Show Moonwake", juce::dontSendNotification);
    shortcutsMainLabel.setTitle ("Show Moonwake");
    controls.push_back ({ "settings.shortcuts.main", &shortcutsMain });
    controls.push_back ({ "settings.shortcuts.mainValue", &shortcutsMainValue });
    shortcutsMainValue.setTitle ("Show Moonwake shortcut");
    shortcutsMain.setButtonText ("Record shortcut");
    shortcutsMain.setTitle ("Record shortcut for Show Moonwake");
    shortcutsMain.setTooltip (shortcutsMain.getTitle());
    controls.push_back ({ "settings.shortcuts.mainClear", &shortcutsMainClear });
    shortcutsMainClear.setButtonText ("Clear");
    shortcutsMainClear.setTitle ("Clear Show Moonwake shortcut");
    shortcutsMainClear.setTooltip (shortcutsMainClear.getTitle());
    controls.push_back ({ "settings.shortcuts.lyricsLabel", &shortcutsLyricsLabel });
    shortcutsLyricsLabel.setText ("Show / hide desktop lyrics", juce::dontSendNotification);
    shortcutsLyricsLabel.setTitle ("Show / hide desktop lyrics");
    controls.push_back ({ "settings.shortcuts.lyrics", &shortcutsLyrics });
    controls.push_back ({ "settings.shortcuts.lyricsValue", &shortcutsLyricsValue });
    shortcutsLyricsValue.setTitle ("Show / hide desktop lyrics shortcut");
    shortcutsLyrics.setButtonText ("Record shortcut");
    shortcutsLyrics.setTitle ("Record shortcut for Show / hide desktop lyrics");
    shortcutsLyrics.setTooltip (shortcutsLyrics.getTitle());
    controls.push_back ({ "settings.shortcuts.lyricsClear", &shortcutsLyricsClear });
    shortcutsLyricsClear.setButtonText ("Clear");
    shortcutsLyricsClear.setTitle ("Clear Show / hide desktop lyrics shortcut");
    shortcutsLyricsClear.setTooltip (shortcutsLyricsClear.getTitle());
    controls.push_back ({ "settings.shortcuts.defaults", &shortcutsDefaults });
    shortcutsDefaults.setButtonText ("Restore defaults");
    shortcutsDefaults.setTitle ("Restore defaults");
    shortcutsDefaults.setTooltip ("Restore default global shortcuts");
    controls.push_back ({ "settings.shortcuts.status", &shortcutsStatus });
    controls.push_back ({ "settings.about.version", &aboutVersion });
    controls.push_back ({ "settings.about.weekly", &aboutWeekly });
    aboutWeekly.setButtonText ("Check for updates weekly");
    aboutWeekly.setTitle ("Check for updates weekly");
    controls.push_back ({ "settings.about.check", &aboutCheck });
    aboutCheck.setButtonText ("Check now");
    aboutCheck.setTitle ("Check now");
    aboutCheck.setTooltip ("Check for Moonwake updates now");
    controls.push_back ({ "settings.about.status", &aboutStatus });
    controls.push_back ({ "settings.about.notes", &aboutNotes });
    aboutNotes.setTitle ("Release notes");
    controls.push_back ({ "settings.about.release", &aboutRelease });
    aboutRelease.setButtonText ("Official releases");
    aboutRelease.setTitle ("Official releases");
    aboutRelease.setTooltip ("Open official Moonwake releases");
    controls.push_back ({ "settings.about.download", &aboutDownload });
    aboutDownload.setButtonText ("Download update");
    aboutDownload.setTitle ("Download update");
    aboutDownload.setTooltip ("Download the available macOS update");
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
    playbackMode.addItemList ({ "Gapless", "Crossfade", "Intelligent transition" }, 1);
    prepareSlider (playbackOverlap, 1, 12, 0.5, " s");
    prepareSlider (playbackTempo, 0, 12, 0.5, "%");
    playbackMode.onChange = [this] { changeTransition ([this] (auto& p) { p.mode = static_cast<SongTransitionMode> (playbackMode.getSelectedId() - 1); }); };
    commitSlider (playbackOverlap, [this] { changeTransition ([this] (auto& p) { p.overlapSeconds = playbackOverlap.getValue(); }); });
    commitSlider (playbackTempo, [this] { changeTransition ([this] (auto& p) { p.maximumTempoChangePercent = playbackTempo.getValue(); }); });

    desktopFont.onFamilyChosen = [this] (const juce::String& family)
    {
        changeLyrics ([&family] (auto& p) { p.appearance.fontFamily = family; });
    };
    prepareSlider (desktopSize, 8, 96, 0.5, " pt");
    prepareSlider (desktopLineSpacing, 0, 80, 0.5, " pt");
    prepareSlider (desktopOpacity, 25, 100, 1, "%");
    desktopSize.onValueChange = [this] { changeLyrics ([this] (auto& p) { p.appearance.textSizePoints = static_cast<float> (desktopSize.getValue()); }); };
    desktopLineSpacing.onValueChange = [this] { changeLyrics ([this] (auto& p) { p.appearance.lineGapPoints = static_cast<float> (desktopLineSpacing.getValue()); }); };
    desktopOpacity.onValueChange = [this] { changeLyrics ([this] (auto& p) { p.opacity = static_cast<float> (desktopOpacity.getValue() / 100.0); }); };
    desktopLines.addItemList ({ "1 line", "2 lines", "3 lines" }, 1);
    desktopLines.onChange = [this] { changeLyrics ([this] (auto& p) { p.lines = desktopLines.getSelectedId(); }); };
    desktopVisible.onClick = [this] { changeLyrics ([this] (auto& p) { p.open = desktopVisible.getToggleState(); }); };
    desktopPinned.onClick = [this] { changeLyrics ([this] (auto& p) { p.pinned = desktopPinned.getToggleState(); }); };
    desktopLocked.onClick = [this] { changeLyrics ([this] (auto& p) { p.locked = desktopLocked.getToggleState(); }); };
    desktopClickThrough.onClick = [this] { changeLyrics ([this] (auto& p) { p.clickThrough = desktopClickThrough.getToggleState(); }); };
    desktopTranslation.onClick = [this] { changeLyrics ([this] (auto& p) { p.translation = desktopTranslation.getToggleState(); }); };
    desktopRomanization.onClick = [this] { changeLyrics ([this] (auto& p) { p.romanization = desktopRomanization.getToggleState(); }); };
    desktopClickThrough.setTooltip ("Use Settings or the menu bar to restore mouse interaction.");
    desktopCaption.addItemList ({ "Icon only", "Current song", "Current lyric" }, 1);
    prepareSlider (desktopWidth, 80, 360, 1, " pt");
    desktopCaption.onChange = [this] { changeDesktop ([this] (auto& p) { p.caption = static_cast<DesktopPreferences::Caption> (desktopCaption.getSelectedId() - 1); }); };
    commitSlider (desktopWidth, [this]
    {
        if (desktop.preferences().captionWidth != juce::roundToInt (desktopWidth.getValue()))
            changeDesktop ([this] (auto& p) { p.captionWidth = juce::roundToInt (desktopWidth.getValue()); });
    });
    desktopMenuEnabled.onClick = [this] { changeDesktop ([this] (auto& p) { p.menuBar = desktopMenuEnabled.getToggleState(); }); };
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
        const auto link = desktop.release().releaseUrl;
        juce::URL (link.isNotEmpty() ? link : "https://github.com/SamKuler/Moonwake/releases").launchInDefaultBrowser();
    };
    aboutDownload.onClick = [this]
    {
        const auto link = desktop.release().assetUrl;
        if (link.isNotEmpty()) juce::URL (link).launchInDefaultBrowser();
    };
    refresh();
}

DailyListeningSettingsPanel::~DailyListeningSettingsPanel()
{
    stopTimer();
    desktop.cancelShortcutRecording();
}

void DailyListeningSettingsPanel::addTo (juce::Component& parent)
{
    desktopFont.setPopupBoundsRoot (parent);
    for (const auto& control : controls) parent.addAndMakeVisible (*control.component);
}

void DailyListeningSettingsPanel::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    for (const auto& control : controls) static_cast<void> (bindings.bind (control.id, *control.component, report));
}

void DailyListeningSettingsPanel::setActiveSection (std::optional<SettingsSection> section)
{
    if (activeSection == section) return;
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
    juce::StringArray conflicts;
    for (size_t index = 0; index < record.size(); ++index)
    {
        const auto assigned = desktop.preferences().shortcuts[index].key >= 0;
        const auto description = desktop.shortcutDescription (static_cast<int> (index));
        const auto recording = desktop.recordingIndex() == static_cast<int> (index);
        values[index]->setText (recording ? juce::String ("Press keys...")
            : assigned ? description : juce::String ("Not set"), juce::dontSendNotification);
        record[index]->setToggleState (recording, juce::dontSendNotification);
        record[index]->setEnabled (desktop.supportsShortcutRecording());
        clear[index]->setEnabled (assigned);
        if (assigned && ! desktop.shortcutsActive()[index]) conflicts.add (actions[index]->getText());
    }
    auto status = desktop.recordingError();
    if (! conflicts.isEmpty()) status += (status.isEmpty() ? "" : "\n")
        + juce::String ("Unavailable shortcuts: ") + conflicts.joinIntoString (", ");
    if (desktop.error().isNotEmpty()) status += (status.isEmpty() ? "" : "\n") + desktop.error();
    if (status.isEmpty()) status = desktop.supportsShortcutRecording()
        ? "Select the pencil beside an action, then press a shortcut with Command, Option or Control. Escape cancels."
        : "Global shortcuts are unavailable on this platform.";
    shortcutsStatus.setText (status, juce::dontSendNotification);
    shortcutsStatus.setTooltip (status);
}

void DailyListeningSettingsPanel::refreshSliderValues()
{
    playbackOverlapValue.setText (playbackOverlap.getTextFromValue (playbackOverlap.getValue()), juce::dontSendNotification);
    playbackTempoValue.setText (playbackTempo.getTextFromValue (playbackTempo.getValue()), juce::dontSendNotification);
    const auto& appearance = lyrics.preferences().appearance;
    desktopSizeValue.setText (appearance.textSizePoints ? desktopSize.getTextFromValue (*appearance.textSizePoints) : "Follow Skin", juce::dontSendNotification);
    desktopLineSpacingValue.setText (appearance.lineGapPoints ? desktopLineSpacing.getTextFromValue (*appearance.lineGapPoints) : "Follow Skin", juce::dontSendNotification);
    desktopOpacityValue.setText (desktopOpacity.getTextFromValue (desktopOpacity.getValue()), juce::dontSendNotification);
    desktopWidthValue.setText (desktopWidth.getTextFromValue (desktopWidth.getValue()), juce::dontSendNotification);
    playbackOverlapValue.setEnabled (playbackOverlap.isEnabled());
    playbackTempoValue.setEnabled (playbackTempo.isEnabled());
    desktopWidthValue.setEnabled (desktopWidth.isEnabled());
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
        ? juce::String ("Transitions apply when playing the Moonwake audio queue.")
        : juce::String ("Gapless joins adjacent tracks. Crossfade blends tracks. Intelligent transition adapts the blend to each pair.");
    if (const auto detail = controller.getSongTransitionStatus(); detail.isNotEmpty()) status += "\n" + detail;
    playbackStatus.setText (status, juce::dontSendNotification);
    playbackStatus.setTooltip (status);

    const auto& lyric = lyrics.preferences();
    desktopVisible.setToggleState (lyric.open, juce::dontSendNotification);
    desktopPinned.setToggleState (lyric.pinned, juce::dontSendNotification);
    desktopLocked.setToggleState (lyric.locked, juce::dontSendNotification);
    desktopClickThrough.setToggleState (lyric.clickThrough, juce::dontSendNotification);
    desktopTranslation.setToggleState (lyric.translation, juce::dontSendNotification);
    desktopRomanization.setToggleState (lyric.romanization, juce::dontSendNotification);
    desktopFont.setSelectedFamily (lyric.appearance.fontFamily);
    if (previewAppearance != lyric.appearance)
    {
        previewAppearance = lyric.appearance;
        desktopPreview.setAppearance (previewAppearance);
    }
    desktopPreview.setDisplayedCueCount (lyric.lines);
    desktopPreview.setAnnotationsVisible (lyric.translation, lyric.romanization);
    desktopPreview.setContentOpacity (lyric.opacity);
    const auto metrics = desktopPreview.getAppearanceMetrics();
    if (lyric.appearance.textSizePoints || metrics)
        desktopSize.setValue (lyric.appearance.textSizePoints.value_or (metrics ? metrics->textSizePoints : 0.0f), juce::dontSendNotification);
    if (lyric.appearance.lineGapPoints || metrics)
        desktopLineSpacing.setValue (lyric.appearance.lineGapPoints.value_or (metrics ? metrics->lineGapPoints : 0.0f), juce::dontSendNotification);
    desktopReset.setEnabled (lyric.appearance != LyricsAppearance {});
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

    aboutVersion.setText ("Moonwake " + desktop.installedVersion() + "  |  by Sam Kuler", juce::dontSendNotification);
    aboutWeekly.setToggleState (prefs.weekly, juce::dontSendNotification);
    const auto& release = desktop.release();
    aboutCheck.setEnabled (release.status != UpdateService::Status::checking);
    aboutStatus.setText (release.description() + (desktop.error().isEmpty() ? "" : "\n" + desktop.error()), juce::dontSendNotification);
    const auto notes = release.notes.trim();
    if (aboutNotes.getText() != notes) aboutNotes.setText (notes, false);
    aboutDownload.setEnabled (release.assetUrl.isNotEmpty());
}
