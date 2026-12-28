#include "i18n/TranslationManager.h"
#include "i18n/NumberFormat.h"
#include "MainComponent.h"
#include "ui/SkinMenu.h"
#include "app/ProductIdentity.h"
#include "app/ProductPaths.h"
#include "audio/LiveAudioCapture.h"
#if JUCE_MAC
 #include "app/MenuBarCaption_mac.h"
 #if ! MOONWAKE_DISTRIBUTION_APPSTORE
  #include "PlaylistWebsite_mac.h"
 #endif
#endif

void MainComponent::initialiseDailyListening()
{
    desktopLyrics = std::make_unique<DesktopLyricsWindow> (skinAdapter);
    desktopLyrics->onPreferencesChanged = [this]
    {
        controller.setDesktopLyricsPreferences (desktopLyrics->preferences());
    };
    desktopLyrics->onOpenSettings = [this] { showLyricsSettings(); };
    auto version = juce::String (MoonwakeIdentity::version);
   #if ! MOONWAKE_RELEASE_BUILD
    version += "-dev";
   #endif
    desktopIntegration = std::make_unique<DesktopIntegration> (
        ProductPaths::applicationDataRoot().getChildFile ("DesktopPreferences.xml"), version,
        [this] (DesktopAction action) { performDesktopAction (action); });
    refreshDesktopSkin();
    dailySettings = std::make_unique<DailyListeningSettingsPanel> (controller, *desktopIntegration, *desktopLyrics, skinAdapter);
    dailySettings->onOpenHelp = [this] { showHelp(); };
    dailySettings->onOpenPrivacy = [this] { showHelp (HelpTopics::Id::privacy); };
    dailySettings->onOpenLicences = [this] { showHelp (HelpTopics::Id::licences); };
    dailySettings->addTo (*this);
    videoAssociations = std::make_unique<VideoAssociations> (
        ProductPaths::applicationDataRoot().getChildFile ("video-associations.json"));
    const auto loaded = videoAssociations->load();
    if (loaded.failed()) showStatus (loaded.getErrorMessage(), true);
   #if JUCE_MAC
    consoleMixer.sourceVideo = [this]() -> ConsoleMixerComponent::SourceVideo
    {
        const auto key = currentVideoKey();
        const auto video = currentVideoAssociation (key);
        if (! video) return {};
        const bool visible = associatedVideo && associatedVideo->isVisible();
        return { key, video->file.getFileName(), video->offsetSeconds, video->embedded,
                 visible, visible && associatedVideo->isFullScreen() };
    };
    consoleMixer.onVideoAction = [this] (const auto& key, auto action) { performVideoAction (key, action); };
   #endif
}

void MainComponent::refreshDesktopSkin()
{
    if (desktopLyrics) desktopLyrics->refreshSkin();
   #if JUCE_MAC
    const auto* tokens = appliedSkinSession ? &appliedSkinSession->compiledSkin()->tokens : nullptr;
    if (desktopIntegration) desktopIntegration->setMenuBarAppearance (resolveMenuBarAppearance (tokens));
    if (associatedVideo) associatedVideo->applySkin (tokens, controller.isDarkAppearance());
    #if ! MOONWAKE_DISTRIBUTION_APPSTORE
    PlaylistWebsite::refreshSkin (*this, tokens, controller.isDarkAppearance());
    #endif
   #endif
}

void MainComponent::chooseSystemPlayer (const juce::String& player)
{
    const auto request = ++playerRequest;
    if (player.isEmpty())
    {
        systemNowPlayingService.selectPlayer ({});
        return;
    }
    SystemPlayers::requestAccess (player, [safe = juce::Component::SafePointer<MainComponent> (this),
                                           player, request] (juce::Result permission)
    {
        if (! safe || safe->playerRequest != request) return;
        if (permission.failed()) safe->showStatus (permission.getErrorMessage(), true);
        else safe->systemNowPlayingService.selectPlayer (player);
    });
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

void MainComponent::copyAudioDiagnostics()
{
    auto report = juce::String ("Moonwake ") + MoonwakeIdentity::version + " | "
        + juce::SystemStats::getOperatingSystemName() + "\n" + controller.audioDiagnostics();
   #if JUCE_MAC
    if (controller.isLiveInputSelected() && controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID)
    {
        const auto media = systemNowPlayingService.snapshot();
        const auto& provider = media->diagnostics;
        report << "\nSystem player " << (! media->availabilityResolved ? "pending" : ! media->hasMedia() ? "none"
                                       : provider.sessionSelected ? "media session" : "Apple Events")
               << " | Clock " << (media->hasPosition ? "available" : "unavailable")
               << " | Apple Events " << SystemPlayers::statusName (provider.publicPlayer);
       #if MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
        if (provider.session != SystemPlayerStatus::skipped)
            report << "\nMedia session " << SystemPlayers::statusName (provider.session)
                   << " | Player path " << int (provider.pathBased)
                   << " | Item " << int (provider.hasSessionItem)
                   << " | Metadata " << int (provider.hasSessionInfo)
                   << " | Transport state " << int (provider.stateReported);
       #endif
    }
   #endif
    copyStatusText (report);
    showStatus (I18n::tr ("player.audioDiagnosticsCopied"), false);
}

void MainComponent::checkForUpdates()
{
    if (desktopIntegration)
    {
       #if ! defined(MOONWAKE_USE_SPARKLE)
        showSettings (SettingsSection::about);
       #endif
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
        const auto command = action == DesktopAction::playPause ? SystemMediaCommand::togglePlayback
            : action == DesktopAction::previous ? SystemMediaCommand::previous : SystemMediaCommand::next;
        if (! media->supports (command)) return;
        if (! systemNowPlayingService.sendCommand (command))
            showStatus (I18n::tr ("player.theSourcePlayerCouldNotAcceptThis"), true);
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
    desktopLyrics->project (document, playback.trackId, playback.displaySeconds(), playback.endSeconds,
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
        snapshot.canPlayPause = available && media->canPlayPause;
        snapshot.canPrevious = snapshot.canNext = available && media->canSkip;
    }
    if (restoreStatus == RestoreStatus::loading)
        snapshot.canPlayPause = snapshot.canPrevious = snapshot.canNext = false;
    snapshot.lyricsVisible = desktopLyrics->preferences().open;
    snapshot.lyricsLocked = desktopLyrics->preferences().locked || desktopLyrics->preferences().clickThrough;
    desktopIntegration->update (std::move (snapshot), lyricProgress);
   #if JUCE_MAC
    updateVideo();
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

#if JUCE_MAC
namespace
{
const TrackItem* selectedMovie (const PlayerController& player)
{
    const auto* track = player.isLiveInputSelected() ? nullptr : player.getPlaylist().getSelectedTrack();
    return track && track->hasVideo && ! track->source.isRemote() ? track : nullptr;
}
}

std::optional<VideoAssociation> MainComponent::currentVideoAssociation (const juce::String& key) const
{
    if (! videoAssociations || key.isEmpty()) return {};
    const auto* movie = selectedMovie (controller);
    auto association = videoAssociations->resolve (key, movie ? movie->file : juce::File {});
   #if MOONWAKE_DISTRIBUTION_APPSTORE
    if (association && ! association->embedded)
        association->file = libraryFileAccess.resolvedPath (association->file);
   #endif
    return association;
}

void MainComponent::updateVideo (bool reveal)
{
    if (! videoAssociations) return;
    const auto* track = selectedMovie (controller);
    if (! track || track->id != automaticVideoOccurrence) automaticVideoOccurrence.clear();
    const bool automatic = track && automaticVideoOccurrence.isEmpty() && controller.isPlaying()
                        && controller.getLoadedTrackId() == track->id;
    if (automatic) automaticVideoOccurrence = track->id;
    if (! associatedVideo && ! reveal && ! automatic) return;

    const auto key = currentVideoKey();
    const auto association = currentVideoAssociation (key);
    if (! association)
    {
        if (associatedVideo && associatedVideo->isVisible()) associatedVideo->hide();
        return;
    }
    if (! associatedVideo)
    {
        associatedVideo = std::make_unique<AssociatedVideoWindow>();
        associatedVideo->applySkin (appliedSkinSession ? &appliedSkinSession->compiledSkin()->tokens : nullptr,
                                    controller.isDarkAppearance());
        associatedVideo->onError = [this] (juce::String error) { showStatus (error, true); };
    }
    associatedVideo->update (key, association, controller.videoPositionSeconds(), controller.isPlaying(),
                             controller.getLengthInSeconds(), controller.getPlaybackRate(),
                             association->embedded && track && controller.getLoadedTrackId() == track->id
                                 ? controller.getAudioPresentation().selectedStream : -1);
    if (reveal || automatic) associatedVideo->show (reveal);
}

void MainComponent::performVideoAction (const juce::String& key, ConsoleMixerComponent::VideoAction action)
{
    using Action = ConsoleMixerComponent::VideoAction;
    if (! videoAssociations || key != currentVideoKey()) return;
    if (action == Action::associate)
    {
        videoChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.associateAVideo"), juce::File {}, "*.mp4;*.m4v;*.mov");
        videoChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe = juce::Component::SafePointer<MainComponent> (this), key] (const juce::FileChooser& chooser)
            {
                if (! safe || chooser.getResult() == juce::File {}) return;
                const auto result = safe->videoAssociations->set (key, chooser.getResult(), 0.0);
                if (result.failed()) safe->showStatus (result.getErrorMessage(), true);
                else
                {
                   #if MOONWAKE_DISTRIBUTION_APPSTORE
                    safe->rememberFileAccess (chooser.getResult());
                   #endif
                    if (key == safe->currentVideoKey()) safe->updateVideo (true);
                }
            });
        return;
    }
    if (action == Action::hide)
    {
        if (associatedVideo) associatedVideo->hide();
    }
    else if (action == Action::show || action == Action::fullScreen)
    {
        const bool exitFullScreen = associatedVideo && associatedVideo->isVisible() && associatedVideo->isFullScreen();
        updateVideo (true);
        if (action == Action::fullScreen && associatedVideo && (exitFullScreen || ! associatedVideo->isFullScreen()))
            associatedVideo->toggleFullScreen();
    }
    else if (const auto video = currentVideoAssociation (key))
    {
        const auto offset = action == Action::reset ? 0.0 : video->offsetSeconds + (action == Action::earlier ? 0.25 : -0.25);
        const auto result = action == Action::remove || (action == Action::reset && video->embedded)
            ? videoAssociations->clear (key) : videoAssociations->set (key, video->file, offset);
        if (result.failed()) showStatus (result.getErrorMessage(), true);
        else updateVideo();
    }
    consoleMixer.refreshSourceEffects();
}
#endif

void MainComponent::showVideoOptions()
{
   #if JUCE_MAC
    using Action = ConsoleMixerComponent::VideoAction;
    if (! videoAssociations) return;
    const auto key = currentVideoKey();
    const auto association = currentVideoAssociation (key);
    const bool visible = associatedVideo && associatedVideo->isVisible();
    juce::PopupMenu menu;
    const auto add = [&] (Action action, juce::StringRef glyph, const juce::String& text, bool enabled = true)
    {
        SkinMenu::add (menu, glyph, text, enabled, false, [safe = juce::Component::SafePointer<MainComponent> (this), key, action]
        {
            if (safe) safe->performVideoAction (key, action);
        });
    };
    add (Action::associate, "folderOpen", I18n::tr ("player.associateALocalVideo"), key.isNotEmpty());
    add (Action::show, "video", I18n::tr ("player.showVideo"), association.has_value());
    add (Action::hide, "close", I18n::tr ("player.hideVideo"), visible);
    add (Action::fullScreen, "fullscreen", visible && associatedVideo->isFullScreen() ? I18n::tr ("player.exitFullScreen") : I18n::tr ("player.fullScreen"),
         association.has_value());
    menu.addSeparator();
    menu.addItem (90, I18n::tr ("player.videoAudioIsMutedMusicUsesThe"), false);
    if (association)
    {
        menu.addItem (91, I18n::tr ("player.videoOffset") + I18n::decimal (association->offsetSeconds, 2) + I18n::tr ("player.s"), false);
        add (Action::earlier, "back", I18n::tr ("player.videoEarlier025S"));
        add (Action::later, "forward", I18n::tr ("player.videoLater025S"));
        add (Action::reset, "reset", I18n::tr ("player.resetVideoTiming"));
        if (! association->embedded) add (Action::remove, "unlink", I18n::tr ("player.removeAssociation"));
    }
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (this));
   #endif
}

void MainComponent::showTransitionOptions() { showSettings (SettingsSection::playback); }
