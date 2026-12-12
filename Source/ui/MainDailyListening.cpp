#include "MainComponent.h"
#include "app/ProductIdentity.h"
#include "app/ProductPaths.h"
#include "audio/LiveAudioCapture.h"

void MainComponent::initialiseDailyListening()
{
    desktopLyrics = std::make_unique<DesktopLyricsWindow> (skinAdapter);
    desktopLyrics->onPreferencesChanged = [this]
    {
        controller.setDesktopLyricsPreferences (desktopLyrics->preferences());
    };
    desktopLyrics->onOpenSettings = [this] { showLyricsSettings(); };
    refreshDesktopSkin();
    auto version = juce::String (MoonwakeIdentity::version);
   #if ! MOONWAKE_RELEASE_BUILD
    version += "-dev";
   #endif
    desktopIntegration = std::make_unique<DesktopIntegration> (
        ProductPaths::applicationDataRoot().getChildFile ("DesktopPreferences.xml"), version,
        [this] (DesktopAction action) { performDesktopAction (action); });
    dailySettings = std::make_unique<DailyListeningSettingsPanel> (controller, *desktopIntegration, *desktopLyrics, skinAdapter);
    dailySettings->addTo (*this);
    videoAssociations = std::make_unique<VideoAssociations> (
        ProductPaths::applicationDataRoot().getChildFile ("video-associations.json"));
    const auto loaded = videoAssociations->load();
    if (loaded.failed()) showStatus (loaded.getErrorMessage(), true);
}

void MainComponent::refreshDesktopSkin()
{
    if (desktopLyrics) desktopLyrics->refreshSkin();
}

void MainComponent::toggleDesktopLyrics()
{
    if (! desktopLyrics || restoreStatus == RestoreStatus::loading) return;
    desktopLyrics->setOpen (! desktopLyrics->preferences().open);
    refreshDesktopSkin();
    updateDailyListening();
}

void MainComponent::unlockDesktopLyrics()
{
    if (! desktopLyrics) return;
    desktopLyrics->setLocked (false);
    desktopLyrics->setOpen (true);
    refreshDesktopSkin();
}

void MainComponent::showSettings (SettingsSection section)
{
    if (restoreStatus == RestoreStatus::loading) { pendingSettingsPage = section; return; }
    if (playerPresentation == PlayerPresentation::mini) restorePresentation();
    if (auto* window = getTopLevelComponent()) { window->setVisible (true); window->toFront (true); }
    controller.stopCalibrationTestSignal();
    effectsDrawerOpen = false;
    settingsDrawerOpen = true;
    settingsSection = section;
    if (dailySettings) dailySettings->refresh();
    applyWorkspaceVisuals();
    resized();
}

void MainComponent::showLyricsSettings()
{
    showSettings (SettingsSection::lyrics);
    if (auto* control = skinBindings.find ("settings.desktop.visible")) skinLayoutHost.revealComponent (*control);
}

void MainComponent::checkForUpdates()
{
    if (desktopIntegration)
    {
        showSettings (SettingsSection::about);
        desktopIntegration->checkForUpdates();
    }
}

bool MainComponent::isPlaybackActionEnabled (DesktopAction action) const
{
    if (! desktopIntegration || restoreStatus == RestoreStatus::loading) return false;
    const auto& state = desktopIntegration->snapshot();
    if (action == DesktopAction::playPause) return state.canPlayPause;
    if (action == DesktopAction::previous) return state.canPrevious;
    if (action == DesktopAction::next) return state.canNext;
    return false;
}

void MainComponent::performDesktopAction (DesktopAction action)
{
    if (action == DesktopAction::settings) { showSettings (SettingsSection::menuBar); return; }
    if (action == DesktopAction::about) { showSettings (SettingsSection::about); return; }
    if (action == DesktopAction::showMain)
    {
        if (playerPresentation == PlayerPresentation::mini) restorePresentation();
        if (auto* top = getTopLevelComponent())
        {
            top->setVisible (true);
            top->toFront (true);
        }
        return;
    }
    if (action == DesktopAction::toggleLyrics) { toggleDesktopLyrics(); return; }
    if (action == DesktopAction::unlockLyrics) { unlockDesktopLyrics(); return; }
    if (restoreStatus == RestoreStatus::loading) return;
    if (controller.isLiveInputSelected())
    {
        const auto media = systemNowPlayingService.snapshot();
        if (controller.getSelectedAudioInputId() != moonwake::live::systemAudioDeviceID
            || ! media->availabilityResolved || ! media->hasMedia()) return;
        if (action != DesktopAction::playPause && ! media->canSkip) return;
        const auto command = action == DesktopAction::playPause ? SystemMediaCommand::togglePlayback
            : action == DesktopAction::previous ? SystemMediaCommand::previous : SystemMediaCommand::next;
        if (! systemNowPlayingService.sendCommand (command))
            showStatus ("The source player could not accept this command.", true);
        return;
    }
    handleRemoteTransportCommand ({ action == DesktopAction::playPause ? RemoteTransportCommandType::togglePlayPause
        : action == DesktopAction::previous ? RemoteTransportCommandType::previous : RemoteTransportCommandType::next });
}

void MainComponent::updateDailyListening()
{
    if (! desktopIntegration || ! desktopLyrics) return;
    setStatusError (StatusFeedback::ErrorSource::desktopPreferences, desktopIntegration->error());
    if (dailySettings) dailySettings->setActiveSection (settingsDrawerOpen
        ? std::optional<SettingsSection> (settingsSection) : std::nullopt);
    const auto playback = lyricsPlaybackPosition (lyricsOffsetSeconds);
    if (playback.trackId != (lyricsTrack ? lyricsTrack->id : juce::String {})) refreshLyricsTrack();
    const auto sameTrack = lyricsTrack && lyricsTrack->id == playback.trackId;
    const auto document = sameTrack ? lyricsDocument : nullptr;
    desktopLyrics->project (document, playback.trackId, playback.seconds.value_or (0.0), playback.endSeconds,
                           lyricsView.getStatusTitle(), lyricsView.getStatusDetail());
    const auto& state = dailyListeningState;
    DesktopSnapshot snapshot;
    snapshot.song = sameTrack ? lyricsTrack->title : juce::String {};
    if (sameTrack && lyricsTrack->artist.isNotEmpty()) snapshot.song += juce::String::fromUTF8 (" — ") + lyricsTrack->artist;
    std::optional<double> lyricProgress;
    if (document && playback.seconds)
    {
        const auto cue = document->originalCueAt (*playback.seconds, playback.endSeconds);
        if (cue.line)
        {
            snapshot.lyric = cue.line->text;
            lyricProgress = cue.progress;
        }
    }
    snapshot.playing = state.isPlaying;
    snapshot.canPlayPause = state.canPlay;
    snapshot.canPrevious = state.canGoPrevious;
    snapshot.canNext = state.canGoNext;
    if (controller.isLiveInputSelected())
    {
        const auto media = systemNowPlayingService.snapshot();
        const auto available = controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID
            && media->availabilityResolved && media->hasMedia();
        snapshot.playing = available && media->playing;
        snapshot.canPlayPause = available;
        snapshot.canPrevious = snapshot.canNext = available && media->canSkip;
    }
    if (restoreStatus == RestoreStatus::loading)
        snapshot.canPlayPause = snapshot.canPrevious = snapshot.canNext = false;
    snapshot.lyricsVisible = desktopLyrics->preferences().open;
    snapshot.lyricsLocked = desktopLyrics->preferences().locked || desktopLyrics->preferences().clickThrough;
    desktopIntegration->update (std::move (snapshot), lyricProgress);
   #if JUCE_MAC
    if (associatedVideo && videoAssociations)
    {
        const auto key = currentVideoKey();
        associatedVideo->update (key, videoAssociations->find (key), controller.getCurrentPositionSeconds(),
                                ! state.liveInputSelected && controller.isPlaying() && ! state.loading,
                                state.lengthSeconds, state.playbackRate);
    }
   #endif
}

juce::String MainComponent::currentVideoKey() const
{
    if (controller.isLiveInputSelected()) return {};
    if (const auto* track = controller.getPlaylist().getSelectedTrack())
        return track->source.isRemote() ? track->source.identity()
            : "local:" + (track->fileIdentity.isNotEmpty() ? track->fileIdentity : track->file.getFullPathName());
    return {};
}

void MainComponent::showVideoOptions()
{
   #if JUCE_MAC
    if (! videoAssociations) return;
    const auto key = currentVideoKey();
    const auto association = videoAssociations->find (key);
    juce::PopupMenu menu;
    menu.setLookAndFeel (&lyricsActionsButton.getLookAndFeel());
    menu.addItem (1, "Associate a local video...", key.isNotEmpty());
    menu.addItem (2, "Show video", association.has_value());
    menu.addItem (3, "Hide video", associatedVideo != nullptr);
    menu.addItem (4, "Full screen", association.has_value());
    menu.addSeparator();
    menu.addItem (90, "Video audio is muted. Music uses the Moonwake audio chain.", false);
    if (association)
    {
        menu.addItem (91, "Video offset: " + juce::String (association->offsetSeconds, 2) + " s", false);
        menu.addItem (5, "Video earlier (+0.25 s)");
        menu.addItem (6, "Video later (-0.25 s)");
        menu.addItem (7, "Reset video timing");
        menu.addItem (8, "Remove association");
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
        [safe = juce::Component::SafePointer<MainComponent> (this), key, association] (int choice)
        {
            if (! safe || choice <= 0) return;
            const auto reveal = [safe]
            {
                if (! safe->associatedVideo)
                {
                    safe->associatedVideo = std::make_unique<AssociatedVideoWindow>();
                    safe->associatedVideo->onError = [safe] (juce::String error)
                    { if (safe) safe->showStatus (error, true); };
                }
                safe->updateDailyListening();
                safe->associatedVideo->show();
            };
            if (choice == 1)
            {
                safe->videoChooser = std::make_unique<juce::FileChooser> (
                    "Associate a video", juce::File {}, "*.mp4;*.m4v;*.mov");
                safe->videoChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe, key, reveal] (const juce::FileChooser& chooser)
                    {
                        if (! safe || chooser.getResult() == juce::File {}) return;
                        const auto result = safe->videoAssociations->set (key, chooser.getResult(), 0.0);
                        if (result.failed()) safe->showStatus (result.getErrorMessage(), true);
                        else if (key == safe->currentVideoKey()) reveal();
                    });
            }
            else if (choice == 2 || choice == 4)
            {
                reveal();
                if (choice == 4) safe->associatedVideo->toggleFullScreen();
            }
            else if (choice == 3 && safe->associatedVideo) safe->associatedVideo->hide();
            else if (association && choice >= 5 && choice <= 8)
            {
                const auto offset = choice == 7 ? 0.0 : association->offsetSeconds + (choice == 5 ? 0.25 : -0.25);
                const auto result = choice == 8 ? safe->videoAssociations->clear (key)
                    : safe->videoAssociations->set (key, association->file, offset);
                if (result.failed()) safe->showStatus (result.getErrorMessage(), true);
                safe->updateDailyListening();
            }
        });
   #endif
}

void MainComponent::showTransitionOptions() { showSettings (SettingsSection::playback); }
