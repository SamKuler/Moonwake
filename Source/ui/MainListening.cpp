#include "MainComponent.h"
#include "app/ProductPaths.h"

#include <cmath>

void MainComponent::initialiseListeningControls()
{
    lyricsService = std::make_unique<LyricsService> (ProductPaths::applicationDataRoot().getChildFile ("Lyrics"));
    for (auto* component : std::initializer_list<juce::Component*> {
             &lyricsView, &lyricsToggleButton, &lyricsActionsButton, &lyricsFollowButton,
             &fullscreenButton, &miniButton, &restorePlayerButton, &pinPlayerButton, &nowPlayingArtistLabel, &nowPlayingAlbumLabel, &nowPlayingFormatLabel,
             &nowPlayingPositionLabel, &nowPlayingFavourite, &miniExpandButton,
             &effectsBrowserOpenButton, &effectsBrowserCloseButton, &transportArtwork, &transportTitleLabel, &transportArtistLabel })
        addAndMakeVisible (component);
    lyricsToggleButton.setButtonText ("Lyrics");
    lyricsToggleButton.setTooltip ("Show or hide lyrics");
    lyricsActionsButton.setButtonText ("Lyrics options");
    lyricsActionsButton.setTooltip ("Find, import or adjust lyrics");
    lyricsFollowButton.setButtonText ("Follow playback");
    lyricsFollowButton.setTooltip ("Return to the current lyric");
    fullscreenButton.setButtonText ("Full screen");
    fullscreenButton.setTooltip ("Open full-screen player");
    miniButton.setButtonText ("Mini player");
    miniButton.setTooltip ("Open mini player");
    restorePlayerButton.setButtonText ("Restore player");
    restorePlayerButton.setTooltip ("Return to the main player (Escape)");
    pinPlayerButton.setButtonText ("Keep on top");
    pinPlayerButton.setTooltip ("Keep mini player above other windows");
    nowPlayingArtistLabel.setInterceptsMouseClicks (false, false);
    lyricsToggleButton.onClick = [this] { setLyricsOpen (! lyricsOpen); };
    lyricsActionsButton.onClick = [this] { showLyricsActions(); };
    lyricsFollowButton.onClick = [this] { lyricsView.setFollowing (true); };
    fullscreenButton.onClick = [this] { requestPresentation (PlayerPresentation::immersive); };
    miniButton.onClick = [this] { requestPresentation (PlayerPresentation::mini); };
    restorePlayerButton.onClick = [this] { restorePresentation(); };
    for (size_t n = 0; n < listeningViewButtons.size(); ++n)
    {
        auto& button = listeningViewButtons[n];
        addAndMakeVisible (button);
        button.setButtonText (juce::StringArray { "Deck", "Artwork", "Lyrics" }[static_cast<int> (n)]);
        button.setTooltip ("Listening view: " + button.getButtonText());
        button.onClick = [this, n] { setListeningView (static_cast<ListeningView> (n)); };
    }
    for (size_t n = 0; n < settingsSectionButtons.size(); ++n)
    {
        auto& button = settingsSectionButtons[n];
        addAndMakeVisible (button);
        button.setButtonText (juce::StringArray { "Audio", "Calibration", "Loudness", "Music folders", "Plug-ins", "Appearance" }[static_cast<int> (n)]);
        button.onClick = [this, n] { setSettingsSection (static_cast<SettingsSection> (n)); };
    }
    miniExpandButton.onClick = [this]
    {
        miniExpanded = ! miniExpanded;
        miniExpandButton.setToggleState (miniExpanded, juce::dontSendNotification);
        miniExpandButton.setButtonText (miniExpanded ? "Compact player" : "Expand artwork");
        if (onMiniSizeChanged) onMiniSizeChanged();
        resized();
    };
    effectsBrowserOpenButton.setTooltip ("Choose an effect to add to the rack");
    effectsBrowserCloseButton.setTooltip ("Close effect chooser");
    miniExpandButton.setTooltip ("Expand or collapse mini player artwork");
    effectsBrowserOpenButton.onClick = [this] { setEffectsBrowserOpen (true); };
    effectsBrowserCloseButton.onClick = [this] { setEffectsBrowserOpen (false); };
    nowPlayingFavourite.onClick = [this]
    {
        const auto* track = controller.getPlaylist().getSelectedTrack();
        if (track && controller.setTrackFavourites ({ track->libraryId }, nowPlayingFavourite.getToggleState()))
            refreshPlaylist();
        else showStatus (controller.getLastStatusMessage(), true);
        updateTransportState();
    };
    inputScope.onKeyboardActivity = [this] { revealPlayerControls(); };
    addMouseListener (this, true);
    revealPlayerControls();
    pinPlayerButton.onClick = [this]
    {
        if (onPinRequested) onPinRequested (! pinPlayerButton.getToggleState());
    };
    lyricsView.onFollowingChanged = [this] (bool) { updateLyricsControls(); };
    lyricsView.onSeek = [this] (double lyricTime)
    {
        if (! lyricsTrack || ! lyricsDocument || ! lyricsDocument->isSynced()) return;
        if (! controller.seekToSeconds (juce::jmax (0.0, lyricTime - lyricsOffsetSeconds)))
        {
            showStatus (controller.getLastStatusMessage(), true);
            return;
        }
        lyricsView.setFollowing (true);
        updateTransportState();
    };
    lyricsView.setStatus ("Lyrics", "Choose a song to get started.");
    updateLyricsControls();
}

bool MainComponent::supportsPresentation (PlayerPresentation mode) const
{
    if (mode == PlayerPresentation::normal) return true;
    const auto session = skinManager.activeSession();
    return session && session->compiledSkin()->layouts.contains (
        mode == PlayerPresentation::mini ? SkinLayoutEntry::mini : SkinLayoutEntry::immersive);
}

PlayerWindowSizing MainComponent::windowSizing (PlayerPresentation mode) const
{
    PlayerWindowSizing sizing;
    if (mode != PlayerPresentation::mini) return sizing;
    sizing = { 480, 200, 380, 170, 1200, 800 };
    const auto session = skinManager.activeSession();
    if (! session) return sizing;
    const auto& layouts = session->compiledSkin()->layouts;
    const auto found = layouts.find (SkinLayoutEntry::mini);
    if (found == layouts.end()) return sizing;
    const auto& layout = found->second;
    const auto& root = layout.base.common;
    if (root.minWidth > 0) sizing.minimumWidth = juce::roundToInt (root.minWidth);
    if (root.minHeight > 0) sizing.minimumHeight = juce::roundToInt (root.minHeight);
    if (std::isfinite (root.maxWidth)) sizing.maximumWidth = juce::roundToInt (root.maxWidth);
    if (std::isfinite (root.maxHeight)) sizing.maximumHeight = juce::roundToInt (root.maxHeight);
    const auto preferred = miniExpanded && layout.expandedSize ? layout.expandedSize : layout.preferredSize;
    if (preferred)
    {
        sizing.width = juce::roundToInt (preferred->x);
        sizing.height = juce::roundToInt (preferred->y);
        if (miniExpanded && layout.expandedSize)
        {
            sizing.minimumWidth = sizing.width;
            sizing.minimumHeight = sizing.height;
        }
    }
    sizing.maximumWidth = juce::jmax (sizing.minimumWidth, sizing.maximumWidth);
    sizing.maximumHeight = juce::jmax (sizing.minimumHeight, sizing.maximumHeight);
    sizing.width = juce::jlimit (sizing.minimumWidth, sizing.maximumWidth, sizing.width);
    sizing.height = juce::jlimit (sizing.minimumHeight, sizing.maximumHeight, sizing.height);
    return sizing;
}

void MainComponent::requestPresentation (PlayerPresentation mode)
{
    if (! canChangePresentation() || ! supportsPresentation (mode)) return;
    if (onPresentationRequested) onPresentationRequested (mode);
}

bool MainComponent::canChangePresentation() const
{
    return ! (smartPlaylistEditor && smartPlaylistEditor->isVisible())
        && juce::Component::getCurrentlyModalComponent() == nullptr;
}

void MainComponent::setPlayerPresentation (PlayerPresentation mode, juce::Rectangle<int> contentBounds)
{
    if (mode == playerPresentation)
    {
        setBounds (contentBounds);
        return;
    }
    const auto leavingMini = playerPresentation == PlayerPresentation::mini;
    if (mode == PlayerPresentation::mini)
        focusBeforeMini = juce::Component::getCurrentlyFocusedComponent();
    {
        const juce::ScopedValueSetter<bool> guard (changingPresentation, true);
        playerPresentation = mode;
        setBounds (contentBounds);
        controller.stopCalibrationTestSignal();
        controlsVisible = true;
        lastPlayerInteraction = juce::Time::getMillisecondCounterHiRes();
        applyWorkspaceVisuals();
        updateLyricsControls();
    }
    resized();
    if (leavingMini && focusBeforeMini && focusBeforeMini->isShowing() && focusBeforeMini->isEnabled())
        focusBeforeMini->grabKeyboardFocus();
    else if (playPauseButton.isShowing()) playPauseButton.grabKeyboardFocus();
}

void MainComponent::restorePresentation()
{
    if ((presentationIntent ? presentationIntent() : playerPresentation) == PlayerPresentation::mini && onRestoreRequested) onRestoreRequested();
    else requestPresentation (PlayerPresentation::normal);
}

SkinLayoutState MainComponent::layoutState() const
{
    return { queueOpen, lyricsOpen, listeningView, settingsSection, effectsBrowserOpen,
             miniExpanded, playerPresentation == PlayerPresentation::immersive, controlsVisible };
}

void MainComponent::setListeningView (ListeningView view)
{
    listeningView = view;
    revealPlayerControls();
    updateLyricsControls();
    resized();
    if (view != ListeningView::deck && listeningViewButtons[0].isShowing()) listeningViewButtons[0].grabKeyboardFocus();
}

void MainComponent::setSettingsSection (SettingsSection section)
{
    if (settingsSection == section) return;
    controller.stopCalibrationTestSignal();
    settingsSection = section;
    updateLyricsControls();
    resized();
}

void MainComponent::setEffectsBrowserOpen (bool open)
{
    effectsBrowserOpen = open;
    revealPlayerControls();
    resized();
    if (open && pluginFilters.search.isShowing()) pluginFilters.search.grabKeyboardFocus();
    if (! open && effectsBrowserOpenButton.isShowing()) effectsBrowserOpenButton.grabKeyboardFocus();
}

void MainComponent::revealPlayerControls()
{
    lastPlayerInteraction = juce::Time::getMillisecondCounterHiRes();
    if (! controlsVisible) { controlsVisible = true; resized(); }
}

void MainComponent::mouseMove (const juce::MouseEvent&) { revealPlayerControls(); }
void MainComponent::mouseDown (const juce::MouseEvent&) { revealPlayerControls(); }

void MainComponent::setMiniPinned (bool pinned)
{
    pinPlayerButton.setToggleState (pinned, juce::dontSendNotification);
    pinPlayerButton.setTooltip (pinned ? "Stop keeping mini player on top" : "Keep mini player above other windows");
}

void MainComponent::setLyricsOpen (bool open)
{
    lyricsOpen = open;
    updateLyricsControls();
    resized();
    if (! open && lyricsToggleButton.isShowing()) lyricsToggleButton.grabKeyboardFocus();
}

void MainComponent::updateLyricsControls()
{
    const auto ready = restoreStatus != RestoreStatus::loading;
    for (size_t n = 0; n < listeningViewButtons.size(); ++n)
        listeningViewButtons[n].setToggleState (listeningView == static_cast<ListeningView> (n), juce::dontSendNotification);
    for (size_t n = 0; n < settingsSectionButtons.size(); ++n)
        settingsSectionButtons[n].setToggleState (settingsSection == static_cast<SettingsSection> (n), juce::dontSendNotification);
    lyricsToggleButton.setToggleState (lyricsOpen, juce::dontSendNotification);
    lyricsToggleButton.setTooltip (lyricsOpen ? "Hide lyrics" : "Show lyrics");
    lyricsToggleButton.setEnabled (ready);
    lyricsActionsButton.setEnabled (ready && lyricsTrack.has_value());
    lyricsFollowButton.setToggleState (lyricsView.isFollowing(), juce::dontSendNotification);
    lyricsFollowButton.setEnabled (lyricsDocument && lyricsDocument->isSynced() && ! lyricsView.isFollowing());
    fullscreenButton.setEnabled (ready && supportsPresentation (PlayerPresentation::immersive));
    miniButton.setEnabled (ready && supportsPresentation (PlayerPresentation::mini));
    pinPlayerButton.setEnabled (playerPresentation == PlayerPresentation::mini);
}

void MainComponent::refreshLyricsTrack()
{
    if (! lyricsService) return;
    const auto* track = controller.getPlaylist().getSelectedTrack();
    nowPlayingArtistLabel.setText (track ? (track->artistNames().isEmpty() ? juce::String ("Unknown artist") : track->artistNames().joinIntoString (", ")) : juce::String {},
                                   juce::dontSendNotification);
    nowPlayingAlbumLabel.setText (track ? (track->album.isEmpty() ? juce::String ("Unknown album") : track->album) : juce::String {}, juce::dontSendNotification);

    nowPlayingFavourite.setEnabled (track && track->libraryId.isNotEmpty());
    nowPlayingFavourite.setToggleState (track && controller.getLibrary().isFavourite (track->libraryId), juce::dontSendNotification);
    nowPlayingFavourite.setTooltip (nowPlayingFavourite.getToggleState() ? "Remove from favourites" : "Add to favourites");
    const auto signature = track ? LyricsService::trackKey (*track) + "|" + track->file.getFullPathName()
        + "|" + track->title + "|" + track->artist + "|" + track->album
        + "|" + juce::String (track->durationSeconds, 3) + "|" + juce::String (track->fileModifiedAtMs) : juce::String {};
    if (signature == lyricsTrackSignature) return;
    lyricsTrackSignature = signature;
    lyricsService->cancel();
    ++lyricsOffsetRevision;
    lyricsOffsetSeconds = 0;
    lyricsDocument.reset();
    lyricsView.setDocument ({});
    if (track)
    {
        lyricsTrack = *track;
        reloadLyrics();
    }
    else
    {
        lyricsTrack.reset();
        lyricsView.setStatus ("Lyrics", "Choose a song to get started.");
    }
    updateLyricsControls();
}

void MainComponent::reloadLyrics (bool refreshOnline)
{
    if (! lyricsTrack) return;
    lyricsLoading = true;
    lyricsView.setStatus ("Finding lyrics", lyricsTrack->title);
    const auto key = LyricsService::trackKey (*lyricsTrack);
    lyricsService->load (*lyricsTrack,
        [safe = juce::Component::SafePointer<MainComponent> (this), key, revision = lyricsOffsetRevision] (LyricsLoadResult result)
        { if (safe) safe->applyLyricsResult (key, std::move (result), revision); }, refreshOnline);
}

void MainComponent::applyLyricsResult (const juce::String& key, LyricsLoadResult result, uint64_t offsetRevision)
{
    if (! lyricsTrack || key != LyricsService::trackKey (*lyricsTrack)) return;
    lyricsLoading = false;
    if (lyricsOffsetRevision == offsetRevision) lyricsOffsetSeconds = result.offsetSeconds;
    lyricsDocument.reset();
    if (result.state == LyricsLoadResult::State::ready)
    {
        if (result.error.isNotEmpty()) showStatus (result.error, true);
        lyricsDocument = std::make_shared<const LyricsDocument> (std::move (result.document));
        lyricsView.setStatus (lyricsDocument->instrumental ? "Instrumental" : "Lyrics",
            lyricsDocument->instrumental ? "This recording has no vocals." : juce::String {});
        lyricsView.setDocument (lyricsDocument);
        lyricsView.setPlaybackPosition (controller.getCurrentPositionSeconds() + lyricsOffsetSeconds);
    }
    else
    {
        lyricsView.setDocument ({});
        lyricsView.setStatus (result.state == LyricsLoadResult::State::notFound ? "No lyrics found" : "Lyrics unavailable",
            result.error.isNotEmpty() ? result.error : "Use Lyrics options to search online or import an LRC file.");
    }
    updateLyricsControls();
}

LyricsService::LoadCallback MainComponent::lyricsActionCallback (const TrackItem& track)
{
    return [safe = juce::Component::SafePointer<MainComponent> (this), key = LyricsService::trackKey (track),
            revision = lyricsOffsetRevision] (LyricsLoadResult result)
    {
        if (! safe) return;
        const auto current = safe->lyricsTrack && key == LyricsService::trackKey (*safe->lyricsTrack);
        if (current) safe->lyricsLoading = false;
        if (result.error.isNotEmpty())
        {
            safe->showStatus (result.error, true);
            if (result.state != LyricsLoadResult::State::ready || safe->lyricsDocument)
            {
                if (current && ! safe->lyricsDocument)
                    safe->lyricsView.setStatus ("Lyrics unavailable", result.error);
                return;
            }
        }
        safe->applyLyricsResult (key, std::move (result), revision);
    };
}

void MainComponent::chooseLyricsFile (TrackItem track)
{
    lyricsFileChooser = std::make_unique<juce::FileChooser> ("Import lyrics", track.file.getParentDirectory(), "*.lrc;*.txt");
    lyricsFileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<MainComponent> (this), track] (const auto& chooser)
        {
            if (safe && chooser.getResult() != juce::File {})
                safe->lyricsService->importFile (track, chooser.getResult(), safe->lyricsActionCallback (track));
        });
}

void MainComponent::searchLyrics (TrackItem track)
{
    const auto key = LyricsService::trackKey (track);
    if (! lyricsTrack || key != LyricsService::trackKey (*lyricsTrack)) return;
    lyricsLoading = false;
    if (! lyricsDocument) lyricsView.setStatus ("Searching online", track.title);
    lyricsService->search (track, {},
        [safe = juce::Component::SafePointer<MainComponent> (this), track, key] (LyricsSearchResponse response)
        {
            if (! safe || ! safe->lyricsTrack || key != LyricsService::trackKey (*safe->lyricsTrack)) return;
            if (response.error.isNotEmpty())
            {
                safe->showStatus (response.error, true);
                if (! safe->lyricsDocument) safe->lyricsView.setStatus ("Search unavailable", response.error);
                return;
            }
            if (response.results.empty())
            {
                if (! safe->lyricsDocument) safe->lyricsView.setStatus ("No lyrics found", "Import an LRC file from Lyrics options.");
                safe->showStatus ("No matching lyrics found. You can import an LRC file.");
                return;
            }
            if (! safe->lyricsDocument) safe->lyricsView.setStatus ("Choose a recording", "Select a matching result, or import an LRC file.");
            juce::PopupMenu menu;
            menu.setLookAndFeel (&safe->lyricsActionsButton.getLookAndFeel());
            for (size_t index = 0; index < response.results.size(); ++index)
            {
                const auto& candidate = response.results[index];
                const auto seconds = juce::roundToInt (candidate.durationSeconds);
                auto caption = candidate.title + juce::String::fromUTF8 (" — ") + candidate.artist + "  (" + juce::String (seconds / 60)
                    + ":" + juce::String (seconds % 60).paddedLeft ('0', 2) + ")";
                if (candidate.document.instrumental) caption += juce::String::fromUTF8 (" · Instrumental");
                else if (! candidate.document.isSynced()) caption += juce::String::fromUTF8 (" · Plain text");
                menu.addItem (static_cast<int> (index + 1), caption);
            }
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&safe->lyricsActionsButton),
                [safe, track, candidates = std::move (response.results)] (int choice) mutable
                {
                    if (safe && juce::isPositiveAndBelow (choice - 1, static_cast<int> (candidates.size())))
                        safe->lyricsService->chooseResult (track, std::move (candidates[static_cast<size_t> (choice - 1)]),
                                                           safe->lyricsActionCallback (track));
                });
        });
}

void MainComponent::changeLyricsOffset (TrackItem track, double seconds)
{
    const auto key = LyricsService::trackKey (track);
    const auto current = lyricsTrack && key == LyricsService::trackKey (*lyricsTrack);
    const auto previous = lyricsOffsetSeconds;
    const auto revision = current ? ++lyricsOffsetRevision : lyricsOffsetRevision;
    if (current)
    {
        lyricsOffsetSeconds = seconds;
        lyricsView.setPlaybackPosition (controller.getCurrentPositionSeconds() + seconds);
    }
    lyricsService->setTimingOffset (track, seconds,
        [safe = juce::Component::SafePointer<MainComponent> (this), key, previous, revision] (juce::Result result)
        {
            if (! safe || result.wasOk()) return;
            safe->showStatus (result.getErrorMessage(), true);
            if (safe->lyricsOffsetRevision == revision && safe->lyricsTrack && key == LyricsService::trackKey (*safe->lyricsTrack))
                safe->lyricsOffsetSeconds = previous;
        });
}

void MainComponent::showLyricsActions()
{
    if (! lyricsTrack) return;
    const auto track = *lyricsTrack;
    const auto offset = lyricsOffsetSeconds;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&lyricsActionsButton.getLookAndFeel());
    if (lyricsDocument && lyricsDocument->sourceLabel.isNotEmpty())
    {
        menu.addItem (99, lyricsDocument->sourceLabel, false);
        menu.addSeparator();
    }
    menu.addItem (1, "Find lyrics online...");
    menu.addItem (2, "Import LRC or text...");
    menu.addItem (3, "Reload lyrics", ! lyricsLoading);
    menu.addItem (4, "Use automatic lyrics");
    menu.addSeparator();
    menu.addItem (98, "Timing: " + juce::String (offset, 2) + " s", false);
    menu.addItem (5, "Show lyrics earlier (+0.25 s)", lyricsDocument && lyricsDocument->isSynced());
    menu.addItem (6, "Show lyrics later (-0.25 s)", lyricsDocument && lyricsDocument->isSynced());
    menu.addItem (7, "Reset timing", ! juce::exactlyEqual (offset, 0.0));
    menu.addSeparator();
    menu.addItem (8, "Find online automatically", true, lyricsService->isOnlineLookupEnabled());
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&lyricsActionsButton),
        [safe = juce::Component::SafePointer<MainComponent> (this), track, offset] (int action)
        {
            if (! safe) return;
            switch (action)
            {
                case 1: safe->searchLyrics (track); break;
                case 2: safe->chooseLyricsFile (track); break;
                case 3: safe->reloadLyrics (true); break;
                case 4: safe->lyricsService->reset (track, safe->lyricsActionCallback (track)); break;
                case 5: safe->changeLyricsOffset (track, offset + 0.25); break;
                case 6: safe->changeLyricsOffset (track, offset - 0.25); break;
                case 7: safe->changeLyricsOffset (track, 0.0); break;
                case 8:
                {
                    const auto result = safe->lyricsService->setOnlineLookupEnabled (! safe->lyricsService->isOnlineLookupEnabled());
                    if (result.failed()) safe->showStatus (result.getErrorMessage(), true);
                    else safe->reloadLyrics();
                    break;
                }
                default: break;
            }
        });
}
