#include "i18n/AudioLabels.h"
#include "i18n/LibraryDiagnostics.h"
#include "PlayerController.h"
#include <set>
#include "audio/ObjectAudioReader.h"
#include "audio/HrtfProfile.h"
#include "state/ConsoleSerialization.h"

#include "app/ProductPaths.h"
#include "library/CueSheet.h"
#include "library/LibraryProjection.h"
#include "plugins/PluginControlScope.h"
#include "plugins/IsolatedPluginInstance.h"

#include <algorithm>
#include <cmath>

namespace
{
const AudioPlaybackItem* playbackItemAt (const AudioPlaybackPlan& plan, uint64_t sequence)
{
    const auto index = plan.indexForSequence (sequence);
    return index < 0 ? nullptr : &plan.items[static_cast<size_t> (index)];
}

juce::String inputDisplayName (const LiveInputDevice& input)
{
    return input.isSystemAudio ? I18n::tr ("studio.systemAudio") : input.name;
}

bool needsPreparedPcm (const TrackItem& track)
{
    if (track.cueRange) return false;
    if (track.source.isRemote() || ObjectAudio::needsPreparation (track.file, track.formatName, track.inspectedPresentation))
        return true;
#if MOONWAKE_OBJECT_AUDIO
    return track.inspectedPresentation && ! track.fileStamp().matches (track.file);
#else
    return false;
#endif
}
PreparedAudioFormat expectedPresentation (const TrackItem& track)
{
    PreparedAudioFormat expected;
    expected.targetSpecific = track.formatName == "E-AC-3 JOC";
    return expected;
}
TrackSource playbackSourceFor (const TrackItem& track)
{
    auto source = track.source;
    if (! source.isRemote()) source.path = track.file.getFullPathName();
    return source;
}

juce::String restoreDiagnostic (const juce::String& pluginName, const juce::String& error)
{
    // Keep the session's slot error canonical and translate only the notification.
    return I18n::format ("status.plugInRestoreFailure", { { "name", pluginName }, { "error", I18n::effectError (error) } });
}
}
bool PlayerController::usesPreparedPlayback (const TrackItem& track) const
{
    return ! isSystemPlaybackEnabled() && needsPreparedPcm (track);
}

PlayerController::PlayerController()
    : artworkStore (ProductPaths::artworkCacheRoot())
{
    sourceActions = std::make_unique<PlayerMusicSources> (*this, MusicSourceStore {});
    presetFile = ProductPaths::applicationDataRoot().getChildFile ("presets.xml");
    audioInitialisationError = audioEngine.initialise();
    rememberAudioDeviceSettings();
    lastStatusMessage = audioInitialisationError.isEmpty()
        ? I18n::tr ("status.ready") : I18n::tr ("status.audioDeviceError") + I18n::diagnostic (audioInitialisationError);
}

PlayerController::PlayerController (std::unique_ptr<IAudioDeviceBackend> backend)
    : PlayerController (std::move (backend), PluginScannerConfiguration {})
{
}

PlayerController::PlayerController (std::unique_ptr<IAudioDeviceBackend> backend,
                                    PluginScannerConfiguration scanner,
                                    juce::File artworkCacheRoot, juce::File remoteCacheRoot, MusicSourceStore sourceStore, MusicSourceRuntime runtime,
                                    std::shared_ptr<SourceCredentials> credentials,
                                    std::function<std::unique_ptr<SystemPlaybackBackend>()> systemPlaybackFactory)
    : remotePlayback (std::move (remoteCacheRoot), sourceStore), audioEngine (std::move (backend), std::move (systemPlaybackFactory)),
      pluginManager (std::move (scanner)),
      artworkStore (artworkCacheRoot == juce::File {} ? ProductPaths::artworkCacheRoot()
                                                    : std::move (artworkCacheRoot))
{
    sourceActions = std::make_unique<PlayerMusicSources> (*this, std::move (sourceStore), std::move (runtime), std::move (credentials));
    presetFile = ProductPaths::applicationDataRoot().getChildFile ("presets.xml");
    audioInitialisationError = audioEngine.initialise();
    rememberAudioDeviceSettings();
    lastStatusMessage = audioInitialisationError.isEmpty()
        ? I18n::tr ("status.ready") : I18n::tr ("status.audioDeviceError") + I18n::diagnostic (audioInitialisationError);
}

PlayerController::~PlayerController()
{
    lifetimeFlag->store (false);
    restoreGuard.finish (false);
    sourceActions.reset();
    cancelRemotePlayback();
    loudnessScan.cancel();
    artworkJobs.removeAllJobs (true, -1);
    audioEngine.shutdown();
    static_cast<void> (audioEngine.clearEffectPlugins());
    static_cast<void> (pluginManager.cancelAndWaitForScan());
}

juce::String PlayerController::addFiles (const juce::Array<juce::File>& files)
{
    std::vector<TrackMetadataResult> prepared;
    juce::StringArray skippedFiles;

    auto expanded = files;
    std::map<int, size_t> libraryRows;
    const auto cues = CueSheet::expand (expanded, libraryRows, skippedFiles);
    std::map<juce::String, TrackMetadataResult> sources;
    for (int index = 0; index < expanded.size(); ++index)
    {
        const auto& file = expanded.getReference (index);
        const auto cue = cues.find (index);
        if (cue == cues.end() && playlist.containsFile (file))
        {
            skippedFiles.add (file.getFileName() + I18n::tr ("status.alreadyInQueue"));
            continue;
        }

        TrackMetadataResult metadata;
        if (cue == cues.end()) metadata = metadataReader.read (file);
        else
        {
            auto [source, inserted] = sources.try_emplace (trackFileIdentity (file));
            auto& album = source->second;
            if (inserted) album = metadataReader.read (file);
            metadata = album;
            if (metadata.ok)
            {
                if (const auto range = cue->second.apply (metadata.track); range.failed())
                {
                    skippedFiles.add (file.getFileName() + " (" + range.getErrorMessage() + ")");
                    continue;
                }
                if (! album.artworkData.isEmpty())
                {
                    juce::String warning;
                    album.track.artworkCacheKey = artworkStore.store (album.track.id, album.artworkData, warning);
                    album.artworkData = {};
                    metadata.artworkData = {};
                    metadata.track.artworkCacheKey = album.track.artworkCacheKey;
                    if (warning.isNotEmpty())
                        skippedFiles.add (I18n::format ("status.artworkWarning", {{ "file", file.getFileName() }, { "warning", warning }}));
                }
            }
        }
        if (! metadata.ok)
        {
            skippedFiles.add (file.getFileName() + " (" + metadata.error + ")");
            continue;
        }

        prepared.push_back (std::move (metadata));
    }

    auto message = addPreparedTracks (std::move (prepared));

    if (! skippedFiles.isEmpty())
        message += I18n::tr ("status.skipped") + skippedFiles.joinIntoString (", ");
    lastStatusMessage = message;
    return lastStatusMessage;
}

juce::String PlayerController::selectAudioInput (const juce::String& id)
{
    if (id == selectedAudioInput.id) return {};
    if (id.isEmpty())
    {
        returnToMusicLibrary (true);
        if (isLiveInputSelected()) return lastStatusMessage;
        if (const auto input = audioEngine.getLiveInputStatus(); input.cleanupErrorPending)
            return lastStatusMessage = input.error;
        lastStatusMessage = I18n::tr ("status.musicLibrarySelected");
        return {};
    }
    const auto inputs = getAudioInputDevices();
    const auto found = std::find_if (inputs.begin(), inputs.end(),
                                    [&id] (const auto& input) { return input.id == id; });
    if (found == inputs.end())
    {
        lastStatusMessage = I18n::tr ("status.theSelectedAudioInputIsUnavailableRefreshAudio");
        return lastStatusMessage;
    }
    if (! isLiveInputSelected())
    {
        audioEngine.pause();
        const AudioEngine::ScopedPlaybackEdit edit (audioEngine);
        synchronizePlayback (audioEngine.getPlaybackProgress(), false, nullptr);
        heldFileTrackId = playbackCoordinator.getLoadedTrackId();
        heldFileSystemPlayback = isSystemPlaybackActive();
        heldFileIntent = playbackCoordinator.getIntent();
        if (heldFileTrackId.isNotEmpty())
            playbackCoordinator.trackStarted (heldFileTrackId, TransportIntent::paused);
        heldRemotePosition = getCurrentPositionSeconds();
        if (const auto* current = playlist.getTrack (playlist.indexOfId (heldFileTrackId)))
            heldPresentation = observedPresentation (*current, audioEngine.getPlaybackProgress());
        playbackCheckpoint.reset (heldFileTrackId, heldRemotePosition);
        heldRemote = std::move (pendingRemote);
        if (heldRemote) heldRemote->lease.reset();
        cancelRemotePlayback();
        if (const auto* track = playlist.getTrack (playlist.indexOfId (heldFileTrackId)); track && (heldFileSystemPlayback || usesPreparedPlayback (*track)))
            audioEngine.unload();
        upcomingPlaybackDirty = true;
    }
    stopCalibrationTestSignal();
    audioEngine.stopLiveInput();
    if (const auto error = audioEngine.selectLiveInput (id); error.isNotEmpty())
    {
        const auto idToRestore = heldFileTrackId;
        const auto positionToRestore = heldRemotePosition;
        const auto intentToRestore = heldFileIntent;
        if (idToRestore.isNotEmpty() && loadTrackById (idToRestore, false))
        {
            seekToSeconds (positionToRestore);
            if (intentToRestore == TransportIntent::playing) setPlaying (true);
        }
        lastStatusMessage = error;
        return error;
    }
    selectedAudioInput = *found;
    liveInputCaptureAttempted = false;
    reportedLiveInputError.clear();
    pendingLiveInputError.clear();
    lastStatusMessage = inputDisplayName (selectedAudioInput) + I18n::tr ("status.selectedPressPlayToStartListening");
    ++stateRevision;
    return {};
}

void PlayerController::returnToMusicLibrary (bool restoreIntent)
{
    if (! isLiveInputSelected()) return;
    if (const auto error = audioEngine.selectLiveInput ({}); error.isNotEmpty())
    {
        lastStatusMessage = error;
        return;
    }
    selectedAudioInput = {};
    liveInputCaptureAttempted = false;
    reportedLiveInputError.clear();
    pendingLiveInputError.clear();
    const auto sameTrack = heldFileTrackId.isNotEmpty()
        && heldFileTrackId == playbackCoordinator.getLoadedTrackId()
        && playlist.indexOfId (heldFileTrackId) >= 0;
    if (restoreIntent && sameTrack)
        playbackCoordinator.trackStarted (heldFileTrackId, heldFileIntent);
    if (restoreIntent && sameTrack && (heldFileSystemPlayback || isSystemPlaybackEnabled()))
    {
        const auto id = std::exchange (heldFileTrackId, {});
        const auto position = heldRemote ? heldRemote->target : heldRemotePosition;
        const auto ratio = heldRemote && heldRemote->ratio;
        const auto intent = std::exchange (heldFileIntent, TransportIntent::stopped);
        heldRemote.reset();
        heldFileSystemPlayback = false;
        if (loadTrackById (id, false))
        {
            if (ratio) seekToRatio (position); else seekToSeconds (position);
            if (intent == TransportIntent::playing) setPlaying (true);
        }
        ++stateRevision;
        return;
    }
    if (const auto* track = playlist.getTrack (playlist.indexOfId (heldFileTrackId));
        restoreIntent && sameTrack && track && usesPreparedPlayback (*track))
    {
        const auto position = heldRemotePosition;
        heldFileTrackId.clear();
        heldFileIntent = TransportIntent::stopped;
        pendingRemote = std::exchange (heldRemote, {});
        if (! pendingRemote)
        {
            pendingRemote.emplace();
            pendingRemote->id = track->id;
            pendingRemote->target = position;
            pendingRemote->expected = std::exchange (heldPresentation, {});
        }
        prepareRemote (*track, pendingRemote ? pendingRemote->target : position, pendingRemote && pendingRemote->ratio);
        return;
    }
    if (heldRemote) playlist.cancelPreview();
    heldRemote.reset();
    heldFileTrackId.clear();
    heldFileIntent = TransportIntent::stopped;
    if (restoreIntent && upcomingPlaybackDirty) refreshUpcomingPlayback();
    if (restoreIntent && sameTrack && playbackCoordinator.getIntent() == TransportIntent::playing)
        audioEngine.play();
    ++stateRevision;
}

bool PlayerController::selectTrack (int index, bool forcePlay)
{
    synchronizePlayback();
    const auto* track = playlist.getTrack (index);
    if (track == nullptr) return false;
    const auto id = track->id;
    if (id == playbackCoordinator.getLoadedTrackId() && ! audioEngine.hasReadError())
    {
        returnToMusicLibrary (true);
        return ! forcePlay || setPlaying (true);
    }
    const auto shouldPlay = forcePlay || (isLiveInputSelected() ? heldFileIntent : playbackCoordinator.getIntent())
        == TransportIntent::playing;
    return startPlaybackAt (id, shouldPlay, selectionTail (id));
}

std::optional<PlaylistPlaybackPlan> PlayerController::selectionTail (const juce::String& id) const
{
    if (! playlist.isShuffleEnabled() || playlist.getRepeatMode() == RepeatMode::one
        || id == getSelectedTrackId()) return {};
    // Capture the displayed order before opening a new reader retires the current plan.
    if (playbackCoordinator.getLoadedTrackId().isNotEmpty() && ! playbackPlan.items.empty())
    {
        const auto queue = publishedQueueFrom (playbackSequence);
        const auto found = std::ranges::find (queue.navigation.trackIds, id);
        if (found == queue.navigation.trackIds.end()) return {};
        const auto index = static_cast<size_t> (found - queue.navigation.trackIds.begin());
        return publishedQueueFrom (queue.sequences[index]).navigation;
    }
    auto plan = playlist.continuousPlaybackPlan();
    const auto found = std::ranges::find (plan.trackIds, id);
    if (found == plan.trackIds.end()) return {};
    const auto first = static_cast<int> (found - plan.trackIds.begin());
    if (plan.repeatFrom >= 0 && first >= plan.repeatFrom)
    {
        std::rotate (plan.trackIds.begin() + plan.repeatFrom, found, plan.trackIds.end());
        plan.trackIds.erase (plan.trackIds.begin(), plan.trackIds.begin() + plan.repeatFrom);
        plan.repeatFrom = 0;
    }
    else
    {
        plan.trackIds.erase (plan.trackIds.begin(), found);
        if (plan.repeatFrom >= 0) plan.repeatFrom -= first;
    }
    return plan;
}

bool PlayerController::startPlaybackAt (const juce::String& id, bool shouldPlay,
                                        std::optional<PlaylistPlaybackPlan> tail)
{
    if (loadTrackById (id, shouldPlay, {}, tail ? &*tail : nullptr)) return true;
    if (! shouldPlay || ! playlist.playbackFailed (id)) return false;

    // A failed selection does not consume history. Only its successors may start.
    const auto* track = playlist.getTrack (playlist.indexOfId (id));
    std::unordered_set<juce::String> unavailable;
    if (track && ! track->available && track->libraryId.isNotEmpty()) unavailable.insert (track->libraryId);
    const auto next = PlaylistNavigation::manualNext;
    if (tail) return playCandidates (next, true, std::move (*tail), true, std::move (unavailable));
    playlist.previewTrack (playlist.indexOfId (id));
    auto candidates = playlist.navigationCandidates (next);
    playlist.cancelPreview();
    return playCandidates (next, true, { std::move (candidates) }, false, std::move (unavailable));
}

bool PlayerController::playOrPause()
{
    synchronizePlayback();
    return setPlaying (isLiveInputSelected() ? ! isPlaying()
                                           : playbackCoordinator.getIntent() != TransportIntent::playing);
}

bool PlayerController::setPlaying (bool shouldPlay)
{
    if (isLiveInputSelected())
    {
        if (shouldPlay == isPlaying()) return true;
        if (shouldPlay)
        {
            stopCalibrationTestSignal();
            liveInputCaptureAttempted = true;
            const auto error = audioEngine.startLiveInput();
            reportedLiveInputError = error;
            pendingLiveInputError = audioEngine.getLiveInputStatus().cleanupErrorPending ? juce::String {} : error;
            lastStatusMessage = error.isNotEmpty() ? error : (audioEngine.getLiveInputStatus().waitingForInput
                ? I18n::tr ("status.starting") : I18n::tr ("status.listeningTo")) + inputDisplayName (selectedAudioInput);
            ++stateRevision;
            return error.isEmpty();
        }
        audioEngine.stopLiveInput();
        if (const auto error = audioEngine.getLiveInputStatus().error; error.isNotEmpty())
        {
            lastStatusMessage = reportedLiveInputError = error;
            ++stateRevision;
            return false;
        }
        lastStatusMessage = I18n::tr ("status.liveInputStopped");
        ++stateRevision;
        return true;
    }
    if (pendingRemote)
    {
        playbackCoordinator.trackStarted (pendingRemote->id, shouldPlay ? TransportIntent::playing : TransportIntent::paused);
        ++stateRevision;
        return true;
    }
    if (shouldPlay) stopCalibrationTestSignal();
    if (! shouldPlay) audioEngine.pause();
    const AudioEngine::ScopedPlaybackEdit edit (audioEngine);
    if (shouldPlay) synchronizePlayback();
    else synchronizePlayback (audioEngine.getPlaybackProgress(), true, nullptr);
    if (! shouldPlay && playbackCoordinator.getIntent() != TransportIntent::playing)
        return true;
    if (playlist.getSelectedTrack() == nullptr)
    {
        lastStatusMessage = I18n::tr ("status.addAndSelectAnAudioFileFirst");
        return false;
    }
    if (shouldPlay && playbackCoordinator.getLoadedTrackId() != getSelectedTrackId())
        return startPlaybackAt (getSelectedTrackId(), true);
    if ((playbackCoordinator.getIntent() == TransportIntent::playing) == shouldPlay)
        return true;
    if (! execute (playbackCoordinator.togglePlay (getSelectedTrackId()))) return false;
    playbackCheckpoint.reset (getSelectedTrackId(), audioEngine.getCurrentPositionSeconds());
    ++stateRevision;
    lastStatusMessage = playbackCoordinator.getIntent() == TransportIntent::playing
        ? I18n::tr ("status.playing") + playlist.getSelectedTrack()->title : I18n::tr ("status.paused");
    return true;
}

bool PlayerController::nextTrack()
{
    if (isLiveInputSelected()) return false;
    synchronizePlayback();
    if (radioCandidate && isSystemPlaybackActive())
        return refreshUpcomingPlayback (nullptr, *radioCandidate);
    if (radioCandidate)
        return loadTrackById (commitRadioTrack(), playbackCoordinator.getIntent() == TransportIntent::playing,
                              PlaylistNavigation::manualNext);
    return navigatePlayback (PlaylistNavigation::manualNext,
                             playbackCoordinator.getIntent() == TransportIntent::playing);
}

bool PlayerController::previousTrack()
{
    if (isLiveInputSelected()) return false;
    synchronizePlayback();
    const auto previous = playlist.navigationCandidates (PlaylistNavigation::previous);
    if (playbackCoordinator.getLoadedTrackId().isNotEmpty()
        && (getCurrentPositionSeconds() >= 3.0 || previous.empty()))
    {
        if (! execute ({ PlaybackActionType::seekToStart,
                         playbackCoordinator.getLoadedTrackId() })) return false;
        playbackCheckpoint.reset (getSelectedTrackId(), 0.0);
        ++stateRevision;
        lastStatusMessage = I18n::tr ("status.restartedCurrentTrack");
        return true;
    }
    return navigatePlayback (PlaylistNavigation::previous,
                             playbackCoordinator.getIntent() == TransportIntent::playing);
}

bool PlayerController::handlePlaybackFinished()
{
    return synchronizePlayback();
}

juce::String PlayerController::takeAudioOutputError()
{
    auto error = audioEngine.takeOutputError();
    if (error.isNotEmpty() && error == pendingLiveInputError) pendingLiveInputError.clear();
    if (error.isEmpty()) std::swap (error, pendingDefaultOutputError);
    if (error.isEmpty()) std::swap (error, pendingLiveInputError);
    if (error.isEmpty()) std::swap (error, pendingPluginHostError);
    if (error.isNotEmpty()) lastStatusMessage = error;
    return error;
}

bool PlayerController::handlePlaybackReadError()
{
    if (isLiveInputSelected()) return false;
    if (! audioEngine.hasReadError()) return false;
    audioEngine.pause();
    const auto progress = audioEngine.getPlaybackProgress();
    synchronizePlayback (progress, false, nullptr);
    const auto id = playbackCoordinator.getLoadedTrackId();
    const auto shouldPlay = playbackCoordinator.getIntent() == TransportIntent::playing;
    const auto* failedTrack = playlist.getTrack (playlist.indexOfId (id));
    const bool systemFailure = isSystemPlaybackActive();
    const auto playbackFailure = systemFailure ? audioEngine.getPlaybackReadError()
        : failedTrack && usesPreparedPlayback (*failedTrack) ? remoteError.text() : juce::String();
    const auto failed = playbackTracks.find (progress.token);
    const bool failedRadio = radioCandidate && failed != playbackTracks.end() && failed->second.id == radioCandidate->id;
    if (systemFailure && failedRadio && radioEnabled && shouldPlay)
    {
        radioExclusions.insert (radioCandidate->libraryId.toStdString());
        radioCandidate.reset();
        if (prepareRadio (progress))
        {
            lastStatusMessage = playbackFailure;
            ++stateRevision;
            return true;
        }
    }
    radioCandidate.reset();
    // Native output and format errors must leave the selection available for processed playback.
    const bool skip = ! systemFailure || (! failedRadio && progress.errorSource == AudioPlaybackProgress::ErrorSource::mediaPreparation);
    if (skip)
    {
        auto detail = remoteError.describe;
        if (systemFailure) detail = [playbackFailure] { return I18n::mediaError (playbackFailure); };
        recordQueueSkip (id, std::move (detail));
        setLibraryTrackAvailable (id, false);
    }
    playbackCheckpoint.reset (id, audioEngine.getCurrentPositionSeconds());
    audioEngine.unload();
    upcomingPlaybackDirty = false;
    playbackCoordinator.loadFailed();
    ++stateRevision;
    if (skip && shouldPlay)
    {
        playlist.cancelPreview();
        const auto next = PlaylistNavigation::manualNext;
        const auto published = ! playbackPlan.items.empty() && playlist.getRepeatMode() != RepeatMode::one;
        auto candidates = published ? publishedQueueFrom (playbackSequence + 1).navigation
                                    : PlaylistPlaybackPlan { playlist.navigationCandidates (next) };
        if (playCandidates (next, true, std::move (candidates), published))
        {
            if (playbackFailure.isNotEmpty()) lastStatusMessage = playbackFailure + " " + lastStatusMessage;
            return true;
        }
    }
    lastStatusMessage = playbackFailure.isNotEmpty() ? playbackFailure : I18n::tr ("status.couldNotReadTheAudioFileNoPlayable");
    if (systemFailure) reportPlaybackFailure (id, lastStatusMessage);
    return true;
}

bool PlayerController::navigatePlayback (PlaylistNavigation kind, bool shouldPlay)
{
    const auto usePublished = kind == PlaylistNavigation::manualNext && playlist.getRepeatMode() != RepeatMode::one
        && playbackCoordinator.getLoadedTrackId().isNotEmpty() && ! playbackPlan.items.empty();
    auto candidates = usePublished ? publishedQueueFrom (playbackSequence + 1).navigation
                                   : PlaylistPlaybackPlan { playlist.navigationCandidates (kind) };
    if (pendingRemote && kind == PlaylistNavigation::manualNext && playlist.getRepeatMode() != RepeatMode::one)
        std::erase (candidates.trackIds, pendingRemote->id);
    if (candidates.trackIds.empty())
    {
        lastStatusMessage = kind == PlaylistNavigation::previous ? I18n::tr ("status.noPreviousTrack")
            : I18n::tr (usePublished ? "status.noNextPlayableTrack" : "status.noNextTrack");
        return false;
    }
    return playCandidates (kind, shouldPlay, std::move (candidates), usePublished);
}

bool PlayerController::playCandidates (PlaylistNavigation kind, bool shouldPlay, PlaylistPlaybackPlan candidates,
                                       bool published, std::unordered_set<juce::String> unavailableSources)
{
    for (auto it = candidates.trackIds.begin(); it != candidates.trackIds.end(); ++it)
    {
        const auto* track = playlist.getTrack (playlist.indexOfId (*it));
        if (! track || ! playlist.canAdvanceTo (*track)) continue;
        // Limit duplicate suppression to the rows actually crossed before a successful start.
        if (! track->available && unavailableSources.contains (track->libraryId))
        {
            playlist.setPlaybackState (*it, PlaylistModel::PlaybackState::skipped);
            ++playbackQueueRevision;
            continue;
        }
        PlaylistPlaybackPlan tail;
        if (published)
        {
            tail.trackIds.reserve (static_cast<size_t> (candidates.trackIds.end() - it));
            for (auto row = it; row != candidates.trackIds.end(); ++row)
            {
                if (playlist.playbackState (*row) != PlaylistModel::PlaybackState::ready) continue;
                if (candidates.repeatFrom >= 0 && row - candidates.trackIds.begin() >= candidates.repeatFrom
                    && tail.repeatFrom < 0)
                    tail.repeatFrom = static_cast<int> (tail.trackIds.size());
                tail.trackIds.push_back (*row);
            }
        }
        if (! loadTrackById (*it, shouldPlay, kind, published ? &tail : nullptr))
        {
            if (! playlist.playbackFailed (*it)) return false;
            if (! track->available && track->libraryId.isNotEmpty()) unavailableSources.insert (track->libraryId);
            continue;
        }
        if (pendingRemote)
        {
            if (! published) pendingRemote->remaining.assign (std::next (it), candidates.trackIds.end());
            pendingRemote->unavailableSources = std::move (unavailableSources);
        }
        return true;
    }
    // Keep the concrete error from the last open attempt for the terminal notification.
    return false;
}

PlayerController::PublishedQueue PlayerController::publishedQueueFrom (uint64_t sequence) const
{
    PublishedQueue result;
    const auto size = static_cast<uint64_t> (playbackPlan.items.size());
    if (size == 0) return result;
    const auto repeats = playbackPlan.repeatFrom >= 0;
    const auto loopStart = repeats ? static_cast<uint64_t> (playbackPlan.repeatFrom) : size;
    const auto end = repeats && sequence >= loopStart ? sequence + size - loopStart : size;
    for (auto cursor = sequence; cursor < end; ++cursor)
    {
        const auto token = playbackItemAt (playbackPlan, cursor)->token;
        if (const auto failed = failedPlaybackItems.find (token);
            failed != failedPlaybackItems.end() && cursor >= failed->second.firstUnplayed)
        {
            // A new tail that reopens a buffered pass must also let that recording repeat on success.
            const auto buffered = failed->second.lastBufferedPass;
            if (sequence <= playbackSequence || ! buffered || sequence > *buffered) continue;
        }
        const auto found = playbackTracks.find (token);
        if (found == playbackTracks.end() || playlist.indexOfId (found->second.id) < 0) continue;
        if (sequence > playbackSequence && playlist.playbackState (found->second.id) != PlaylistModel::PlaybackState::ready)
            continue;
        if (repeats && cursor >= loopStart && result.navigation.repeatFrom < 0)
            result.navigation.repeatFrom = static_cast<int> (result.navigation.trackIds.size());
        result.navigation.trackIds.push_back (found->second.id);
        result.sequences.push_back (cursor);
    }
    return result;
}

PlayerController::DisplayPlayback PlayerController::displayPlayback() const
{
    if (isLiveInputSelected()) return {};
    const auto* selected = playlist.getSelectedTrack();
    if (pendingRemote || ! selected)
        return { selected, nullptr, getCurrentPositionSeconds(), getLengthInSeconds(), 0, 0, selectionRevision };
    const auto clock = audioEngine.displayClock();
    DisplayPlayback display { selected, nullptr, clock.current.positionSeconds, clock.current.lengthSeconds };
    display.selectionRevision = selectionRevision;
    if (clock.current.generation != playbackGeneration) return display;
    display.sequence = clock.current.sequence;
    const auto lookup = [&] (uint64_t token) -> const TrackItem*
    {
        const auto found = playbackTracks.find (token);
        if (found == playbackTracks.end()) return nullptr;
        if (found->second.id == selected->id) return selected;
        if (radioCandidate && found->second.id == radioCandidate->id) return &*radioCandidate;
        return playlist.getTrack (playlist.indexOfId (found->second.id));
    };
    if (const auto* playing = lookup (clock.current.token)) display.outgoing = playing;
    if (clock.incomingToken != 0)
        if (const auto* incoming = lookup (clock.incomingToken))
        {
            display.incoming = incoming;
            display.overlap = clock.overlap;
            if (display.track() == incoming)
            {
                display.position = clock.incomingPosition;
                display.duration = clock.incomingLength;
            }
        }
    return display;
}

bool PlayerController::seekDisplayedTrack (double seconds, const juce::String& id)
{
    const auto display = displayPlayback();
    if (! display.track() || display.track()->id != id || ! std::isfinite (seconds)) return false;
    if (display.track() != display.incoming) return seekToSeconds (seconds, id);
    // A seek into the incoming recording commits the same queue occurrence as
    // the natural handoff, without applying its position to the outgoing song.
    if (radioCandidate && id == radioCandidate->id)
        return loadTrackById (commitRadioTrack(), playbackCoordinator.getIntent() == TransportIntent::playing,
                              PlaylistNavigation::naturalCompletion, nullptr, juce::jlimit (0., display.duration, seconds));
    const auto tail = publishedQueueFrom (display.sequence + 1);
    if (tail.navigation.trackIds.empty() || tail.navigation.trackIds.front() != id) return false;
    return loadTrackById (id, playbackCoordinator.getIntent() == TransportIntent::playing, {},
                          &tail.navigation, juce::jlimit (0., display.duration, seconds));
}

void PlayerController::recordQueueSkip (const juce::String& id, RemotePlaybackService::ErrorText detail,
                                        bool afterPlayback)
{
    if (playlist.setPlaybackState (id, PlaylistModel::PlaybackState::failed)) ++playbackQueueRevision;
    auto& skip = pendingQueueSkips[id];
    // A read error can reach both the preparation and transport paths in one tick.
    if (detail) skip.describeError = std::move (detail);
    skip.afterPlayback = afterPlayback;
}

void PlayerController::clearQueueFailure (const juce::String& id)
{
    if (playlist.setPlaybackState (id, PlaylistModel::PlaybackState::ready)) ++playbackQueueRevision;
    pendingQueueSkips.erase (id);
}

void PlayerController::reportPlaybackFailure (const juce::String& id, juce::String error,
                                               RemotePlaybackService::ErrorText describe)
{
    // Terminal failures have one notification, including files tried after an asynchronous error.
    std::vector<RemotePlaybackService::ErrorText> additional;
    for (const auto& [other, skip] : pendingQueueSkips)
        if (other != id && ! skip.afterPlayback && skip.describeError && playlist.playbackFailed (other))
            additional.push_back (skip.describeError);
    if (! additional.empty())
    {
        describe = [error, first = std::move (describe), causes = std::move (additional)]
        {
            juce::StringArray lines { first ? first() : I18n::mediaError (error) };
            for (const auto& cause : causes) lines.addIfNotAlreadyThere (cause());
            return lines.joinIntoString ("\n");
        };
        error = describe();
    }
    lastStatusMessage = error;
    setRemoteError (std::move (error), std::move (describe));
}

std::function<juce::String()> PlayerController::takeQueueSkipNotice()
{
    const auto& current = playbackCoordinator.getLoadedTrackId();
    int count = 0;
    juce::String first;
    std::vector<RemotePlaybackService::ErrorText> details;
    for (auto it = pendingQueueSkips.begin(); it != pendingQueueSkips.end();)
    {
        auto& [id, skip] = *it;
        if (skip.afterPlayback && current == id)
        {
            ++it;
            continue;
        }
        // Terminal load errors have their own notice. A failed repeat can end the queue.
        if ((current.isNotEmpty() || skip.afterPlayback) && playlist.playbackFailed (id))
        {
            if (++count == 1) first = id;
            if (skip.describeError) details.push_back (std::move (skip.describeError));
        }
        it = pendingQueueSkips.erase (it);
    }
    if (count == 0) return {};
    const auto title = count == 1 ? playlist.getTrack (playlist.indexOfId (first))->title : juce::String {};
    return [count, title, causes = std::move (details)]
    {
        juce::StringArray lines;
        lines.add (count == 1
            ? I18n::format ("player.queueSkippedOne", {{ "title", title.isEmpty() ? I18n::tr ("library.unknownTrack") : title }})
            : I18n::format ("player.queueSkippedMany", {{ "count", juce::String (count) }}));
        for (const auto& describe : causes)
            lines.addIfNotAlreadyThere (describe());
        return lines.joinIntoString ("\n");
    };
}

std::vector<PlaybackQueueEntry> PlayerController::getPlaybackQueue() const
{
    const auto skipped = [this] (const TrackItem& track)
    {
        const auto state = playlist.playbackState (track.id);
        return state == PlaylistModel::PlaybackState::skipped || state == PlaylistModel::PlaybackState::failed;
    };
    // The decoder only needs the remaining tracks. In playlist order, earlier
    // occurrences still belong in the queue and can be selected again.
    if (! playlist.isShuffleEnabled())
    {
        const auto currentId = playbackCoordinator.getLoadedTrackId();
        std::vector<PlaybackQueueEntry> rows;
        rows.reserve (playlist.getTracks().size());
        for (const auto& track : playlist.getTracks())
        {
            const bool current = track.id == currentId;
            const bool failed = ! current && skipped (track);
            if (current || playlist.canAdvanceTo (track) || failed)
                rows.push_back ({ track, track.id, current, failed });
        }
        return rows;
    }

    const bool pending = playbackCoordinator.getLoadedTrackId().isEmpty() || playbackPlan.items.empty();
    const auto published = pending ? PublishedQueue {} : publishedQueueFrom (playbackSequence);
    const auto navigation = pendingRemote && pendingRemote->tail ? *pendingRemote->tail
        : pending ? playlist.continuousPlaybackPlan() : published.navigation;
    std::unordered_set<juce::String> visibleOccurrences;
    std::vector<PlaybackQueueEntry> result;
    for (size_t i = 0; i < navigation.trackIds.size(); ++i)
    {
        const auto& id = navigation.trackIds[i];
        const auto* track = playlist.getTrack (playlist.indexOfId (id));
        if (! track) continue;
        const bool alreadyVisible = ! visibleOccurrences.insert (id).second;
        // The engine includes a full repeat cycle after the current tail; the queue shows each occurrence once.
        if (navigation.repeatFrom >= 0 && i >= static_cast<size_t> (navigation.repeatFrom) && alreadyVisible) continue;
        const bool current = ! pending && published.sequences[i] == playbackSequence;
        result.push_back ({ *track,
            pending ? "pending:" + juce::String (i) + ":" + id
                    : juce::String (playbackGeneration) + ":" + juce::String (published.sequences[i]),
            current, ! current && skipped (*track) });
    }
    // Keep retries below the playable shuffle order even after a handoff or a queue edit.
    for (const auto& track : playlist.getTracks())
        if (skipped (track) && ! visibleOccurrences.contains (track.id))
            result.push_back ({ track, track.id, false, true });
    return result;
}

bool PlayerController::refreshUpcomingPlayback (const PlaylistPlaybackPlan* publishedTail,
                                                 std::optional<TrackItem> radio)
{
    if (pendingRemote)
    {
        // Queue edits during preparation precede the decoder's next generation.
        ++playbackQueueRevision;
        pendingRemote->queueEdited = true;
        pendingRemote->tail.reset();
        return true;
    }
    if (isLiveInputSelected())
    {
        ++playbackQueueRevision;
        if (heldRemote) { heldRemote->tail.reset(); heldRemote->queueEdited = true; }
        upcomingPlaybackDirty = true;
        return true;
    }
    upcomingPlaybackDirty = false;
    const auto expected = audioEngine.getPlaybackProgress();
    // An ended or failed native session cannot consume an appended item. Explicit
    // Next also opens the staged item immediately, retaining it until ready.
    const bool openNative = radio && isSystemPlaybackActive()
        && (expected.finished || expected.readError || radioCandidate);
    if (! openNative) synchronizePlayback (expected, ! radio, nullptr);
    const auto currentId = playbackCoordinator.getLoadedTrackId();
    const auto* current = playlist.getTrack (playlist.indexOfId (currentId));
    if (current == nullptr)
        return true;
    const auto currentToken = expected.token;
    AudioPlaybackPlan nextPlan;
    std::unordered_map<uint64_t, PublishedTrack> ids;
    const auto prior = playbackTracks.find (currentToken);
    if (! openNative)
    {
        if (radioCandidate && isSystemPlaybackActive() && prior != playbackTracks.end()
            && prior->second.id == radioCandidate->id)
        {
            // The previous native song has ended while the recommendation opens.
            const auto next = playlist.navigationCandidates (PlaylistNavigation::naturalCompletion);
            if (! next.empty())
                return loadTrackById (next.front(), playbackCoordinator.getIntent() == TransportIntent::playing,
                                      PlaylistNavigation::naturalCompletion);
            if (radioEnabled) return true;
            radioCandidate.reset();
            audioEngine.unload();
            playbackCoordinator.loadFailed();
            return true;
        }
        // The engine keeps the current reader. Repeats of this occurrence must reopen its selected soundtrack.
        const auto format = prior != playbackTracks.end() && prior->second.id == currentId && prior->second.observed
            ? prior->second.observed() : std::nullopt;
        PublishedTrack published { currentId, {} };
        nextPlan.items.push_back (playbackItem (*current, currentToken, &published.observed, format));
        ids.emplace (currentToken, std::move (published));
    }
    uint64_t token = 1;
    const auto append = [&] (const TrackItem& item)
    {
        if (token == currentToken) ++token;
        PublishedTrack published { item.id, {} };
        nextPlan.items.push_back (playbackItem (item, token, &published.observed));
        ids.emplace (token++, std::move (published));
    };
    if (radio) append (*radio);
    else
    {
        const auto navigation = publishedTail != nullptr ? *publishedTail : playlist.continuousPlaybackPlan();
        nextPlan.repeatFrom = navigation.repeatFrom;
        if (navigation.trackIds.size() > 1)
        {
            // A repeated occurrence keeps its token. Separate queue entries for one recording stay independent.
            std::unordered_map<juce::String, size_t> firstSlot { { currentId, 0 } };
            for (size_t index = 1; index < navigation.trackIds.size(); ++index)
            {
                const auto& id = navigation.trackIds[index];
                const auto* track = playlist.getTrack (playlist.indexOfId (id));
                if (! track) continue;
                const auto [slot, inserted] = firstSlot.try_emplace (id, nextPlan.items.size());
                if (inserted) append (*track);
                else nextPlan.items.push_back (nextPlan.items[slot->second]);
            }
        }
    }
    const auto publishedPlan = openNative ? audioEngine.loadPlaybackPlan (nextPlan)
        : audioEngine.setUpcomingPlayback ({ nextPlan.items.begin() + 1, nextPlan.items.end() }, nextPlan.repeatFrom, expected);
    if (! publishedPlan)
    {
        const auto latest = audioEngine.getPlaybackProgress();
        if (latest.generation != expected.generation || latest.sequence != expected.sequence
            || latest.token != expected.token)
        {
            synchronizePlayback (latest, false, nullptr);
            upcomingPlaybackDirty = playbackCoordinator.getLoadedTrackId().isNotEmpty();
            return true;
        }
        lastStatusMessage = I18n::tr ("status.couldNotPrepareContinuousPlayback");
        return false;
    }
    playbackPlan = std::move (nextPlan);
    radioCandidate = std::move (radio);
    radioExhausted = false;
    playbackTracks = std::move (ids);
    const auto progress = audioEngine.getPlaybackProgress();
    playbackGeneration = progress.generation;
    playbackSequence = 0;
    failedPlaybackItems.clear();
    preloadPlanKey.clear();
    refreshRemotePreloads();
    // A new tail can extend an exhausted queue. Fresh loads start only after
    // the caller has committed its selection and stopped calibration.
    if ((openNative || expected.finished) && playbackCoordinator.getIntent() == TransportIntent::playing)
        audioEngine.play();
    return true;
}

bool PlayerController::synchronizePlayback (bool finishQueue, bool* preparationFailed)
{
    audioEngine.pollPlayback();
    if (auto result = audioEngine.takeSystemPlaybackDeviceChangeResult())
    {
        if (result->wasOk()) rememberAudioDeviceSettings();
        else pendingDefaultOutputError = result->getErrorMessage();
        lastStatusMessage = result->failed() ? result->getErrorMessage()
            : I18n::tr ("status.outputDeviceSetTo") + audioEngine.getCurrentAudioDeviceName() + ".";
        ++stateRevision;
        ++outputConfigurationRevision;
    }
    pollLoudnessScan();
    synchronizeNativeEffectBypass();
    const auto changedDefault = restoringEffects ? std::nullopt : audioEngine.takeSystemDefaultOutputChange();
    const bool outputChanged = changedDefault.has_value();
    if (changedDefault)
    {
        pendingDefaultTarget = changedDefault;
        if (preparingDefaultTarget && preparingDefaultTarget != changedDefault)
        {
            preparingDefaultTarget.reset();
            retireOutputPreparation (I18n::tr ("status.theSystemDefaultChangedDuringOutputPreparation"));
        }
    }
    if (pendingDefaultTarget && ! pendingRemote && ! restoringEffects
        && ! layoutPreparation)
    {
        const auto nextDefault = std::exchange (pendingDefaultTarget, {});
        if (nextDefault->isEmpty())
        {
            lastStatusMessage = pendingDefaultOutputError = I18n::tr ("status.theSystemDefaultAudioOutputIsUnavailable");
            ++stateRevision;
            ++outputConfigurationRevision;
        }
        else
        {
            rememberDeviceVolume();
            if (const auto result = selectDeviceProfile (*nextDefault, true))
            {
                if (result->isNotEmpty()) pendingDefaultOutputError = *result;
                return true;
            }
            preparingDefaultTarget = nextDefault;
            prepareOutputChange (audioEngine.getOutputLayout(), [this] (auto reader)
            {
                preparingDefaultTarget.reset();
                return applyDefaultOutput (std::move (reader), true);
            }, [this, nextDefault] (juce::String error)
            {
                if (preparingDefaultTarget != nextDefault) return;
                preparingDefaultTarget.reset();
                pendingDefaultOutputError = std::move (error);
            });
        }
    }
    audioEngine.pollLiveInput();
    if (isLiveInputSelected())
    {
        refreshRemotePreloads();
        if (preparationFailed != nullptr) *preparationFailed = false;
        const auto status = getLiveInputStatus();
        if (status.error != reportedLiveInputError)
        {
            reportedLiveInputError = status.error;
            if (status.error.isNotEmpty())
            {
                lastStatusMessage = status.error;
                // Cleanup errors already have a one-shot channel that survives input changes.
                if (! status.cleanupErrorPending) pendingLiveInputError = status.error;
            }
            ++stateRevision;
            return true;
        }
        return outputChanged;
    }
    const auto changed = synchronizePlayback (audioEngine.getPlaybackProgress(), finishQueue, preparationFailed, true);
    const auto rateChanged = matchSourceRate();
    synchronizeListeningProfile();
    if (changed || preloadPlanKey.isEmpty()) refreshRemotePreloads();
    if (sourceActions && ! pendingRemote) sourceActions->continuePlaybackQueue();
    if (upcomingPlaybackDirty) return refreshUpcomingPlayback() || changed || outputChanged || rateChanged;
    return changed || outputChanged || rateChanged;
}

bool PlayerController::synchronizePlayback (const AudioPlaybackProgress& progress, bool finishQueue,
                                             bool* preparationFailed, bool planRadio)
{
    if (preparationFailed != nullptr) *preparationFailed = false;
    if (isLiveInputSelected() || pendingRemote) return false;
    // Retire the one-time approach before a later seek or another song crosses the same timestamp.
    if (auto spatial = getSpatialSettings(); Spatial::retirePathEntries (spatial, progress.positionSeconds))
        audioEngine.setSpatialSettings (std::move (spatial));
    bool changed = false;
    if (progress.generation == playbackGeneration)
    {
        const auto found = playbackTracks.find (progress.token);
        if (found != playbackTracks.end() && radioCandidate && found->second.id == radioCandidate->id)
        {
            if (isSystemPlaybackActive() && (progress.buffering || progress.readError)) return false;
            const auto id = commitRadioTrack();
            if (progress.sequence == 0)
            {
                playlist.recordPlayback (id);
                playbackCoordinator.trackStarted (id, playbackCoordinator.getIntent());
                changed = true;
            }
        }
        if (found != playbackTracks.end() && playlist.indexOfId (found->second.id) < 0)
        {
            radioCandidate.reset();
            audioEngine.unload();
            playbackCoordinator.loadFailed();
            playbackCheckpoint.reset ({}, 0.0);
            playbackPlan = {};
            playbackTracks.clear();
            failedPlaybackItems.clear();
            playbackGeneration = playbackSequence = 0;
            upcomingPlaybackDirty = false;
            ++stateRevision;
            return true;
        }
    }
    juce::StringArray failures;
    const auto markFailedRepeat = [this] (const juce::String& id, PlaybackFailure& failure)
    {
        setLibraryTrackAvailable (id, false);
        recordQueueSkip (id, std::move (failure.describeError), true);
    };
    for (const auto& failure : audioEngine.drainPreparationFailures())
    {
        if (failure.generation != playbackGeneration) continue;
        changed = true;
        const auto firstUnplayed = failure.firstUnplayedSequence();
        const auto [position, inserted] = failedPlaybackItems.try_emplace (failure.token);
        auto& failed = position->second;
        if (! inserted && failed.firstUnplayed <= firstUnplayed) continue;
        failed = { firstUnplayed, {}, failure.describeError };
        if (! failed.describeError && failure.error.isNotEmpty())
            failed.describeError = [reason = failure.error] { return I18n::mediaError (reason); };
        ++playbackQueueRevision;
        if (const auto found = playbackTracks.find (failure.token); found != playbackTracks.end())
        {
            // A token is shared across cycles. Keep the earlier passes selectable until the last
            // buffered one starts, even if read-ahead has already failed in a later cycle.
            if (failure.generation == progress.generation && failure.sequence > progress.sequence)
            {
                for (auto cursor = failure.sequence - 1; cursor > progress.sequence; --cursor)
                    if (playbackItemAt (playbackPlan, cursor)->token == failure.token)
                    {
                        failed.lastBufferedPass = cursor;
                        break;
                    }
                if (failed.lastBufferedPass) continue;
                if (failure.token == progress.token)
                {
                    markFailedRepeat (found->second.id, failed);
                    continue;
                }
            }
            setLibraryTrackAvailable (found->second.id, false);
            recordQueueSkip (found->second.id, std::move (failed.describeError));
            if (radioCandidate && radioCandidate->id == found->second.id && ! failure.hadBufferedAudio)
            {
                radioExclusions.insert (radioCandidate->libraryId.toStdString());
                radioCandidate.reset();
            }
            // Only a failure of the active occurrence belongs to the transport's read error.
            if (failure.generation == progress.generation && failure.sequence == progress.sequence)
                if (const auto* track = playlist.getTrack (playlist.indexOfId (found->second.id)); track && usesPreparedPlayback (*track))
                    setRemoteError (failure.error, failure.describeError);
            failures.addIfNotAlreadyThere (failure.error);
        }
        if (preparationFailed != nullptr) *preparationFailed = true;
    }
    if (progress.generation == playbackGeneration && ! playbackPlan.items.empty())
    {
        while (playbackSequence < progress.sequence)
        {
            const auto sequence = ++playbackSequence;
            const auto* item = playbackItemAt (playbackPlan, sequence);
            if (! item) break;
            const auto found = playbackTracks.find (item->token);
            if (found == playbackTracks.end()) continue;
            if (const auto failure = failedPlaybackItems.find (item->token); failure != failedPlaybackItems.end())
            {
                if (sequence >= failure->second.firstUnplayed) continue;
                if (sequence == failure->second.lastBufferedPass)
                    markFailedRepeat (found->second.id, failure->second);
            }
            const auto index = playlist.indexOfId (found->second.id);
            const auto* queued = playlist.getTrack (index);
            if (! queued) continue;
            if (isSystemPlaybackActive() && queued->source.isRemote() && (progress.buffering || progress.readError))
                playlist.previewTrack (index, PlaylistNavigation::manualNext);
            else if (! playlist.isShuffleEnabled() || ! playlist.commitPlayback (found->second.id))
                playlist.recordPlayback (found->second.id);
            playbackCoordinator.trackStarted (found->second.id, playbackCoordinator.getIntent());
            // Only a copy opened after the failure proves the source is readable again.
            const auto& started = *playlist.getSelectedTrack();
            if (! started.available && playlist.canAdvanceTo (started)
                && std::ranges::none_of (failedPlaybackItems, [&] (const auto& entry)
                {
                    if (entry.second.firstUnplayed < sequence) return false;
                    const auto failed = playbackTracks.find (entry.first);
                    if (failed == playbackTracks.end()) return false;
                    const auto* other = playlist.getTrack (playlist.indexOfId (failed->second.id));
                    return other && other->libraryId == started.libraryId;
                }))
                setLibraryTrackAvailable (started.id, true);
            lastPlayedOccurrence.clear();
            if (! isSystemPlaybackActive()) recordStartedOccurrence();
            if (found->second.observed)
                if (auto observed = found->second.observed()) recordRemotePresentation (found->second.id, *observed);
            audioEngine.resetLoudnessComparison();
            ++stateRevision;
            changed = true;
        }
        if (isSystemPlaybackActive() && ! progress.buffering && ! progress.readError)
        {
            playlist.commitPreview();
            if (audioEngine.isPlaying()) recordStartedOccurrence();
        }
        if (changed)
        {
            playbackCheckpoint.reset (playbackCoordinator.getLoadedTrackId(), progress.positionSeconds);
            if (const auto* track = playlist.getSelectedTrack())
                lastStatusMessage = (playbackCoordinator.getIntent() == TransportIntent::playing
                                         ? I18n::tr ("status.playing") : I18n::tr ("status.loaded")) + track->title;
        }
        if (finishQueue && (progress.finished || (planRadio && radioEnabled)) && ! progress.readError
            && playbackCoordinator.getIntent() == TransportIntent::playing
            && ! (sourceActions && sourceActions->hasPlaybackContinuation()))
        {
            if (planRadio && radioEnabled && ! upcomingPlaybackDirty
                && playlist.getRepeatMode() == RepeatMode::off && prepareRadio (progress))
                changed = true;
            else if (progress.finished)
            {
                execute (playbackCoordinator.playbackFinished ({}));
                ++stateRevision;
                changed = true;
                lastStatusMessage = I18n::tr ("status.endOfQueue");
            }
        }
    }
    if (! failures.isEmpty())
    {
        ++stateRevision;
        lastStatusMessage = I18n::tr ("status.skippedUnavailableAudio") + failures.joinIntoString (" ");
    }
    return changed;
}

bool PlayerController::removeTrack (int index)
{
    const auto* track = playlist.getTrack (index);
    return track != nullptr && removeCollectionEntries ("queue", { track->id });
}

bool PlayerController::moveTrack (int fromIndex, int toIndex)
{
    const auto* track = playlist.getTrack (fromIndex);
    if (track == nullptr || toIndex < 0 || toIndex >= playlist.size() || fromIndex == toIndex)
        return false;
    return moveCollectionEntries ("queue", { track->id }, toIndex + (toIndex > fromIndex ? 1 : 0));
}

void PlayerController::clearPlaylist()
{
    if (playlist.isEmpty()) return;
    // The decoder can cross into a new occurrence before the UI sees the handoff.
    if (! isLiveInputSelected() && playbackCoordinator.getIntent() == TransportIntent::playing)
        setPlaying (false);
    std::vector<juce::String> ids;
    for (const auto& track : playlist.getTracks()) ids.push_back (track.id);
    removeCollectionEntries ("queue", ids);
    lastStatusMessage = I18n::tr ("status.queueCleared");
}

bool PlayerController::seekToRatio (double ratio)
{
    if (! std::isfinite (ratio)) return false;
    ratio = juce::jlimit (0.0, 1.0, ratio);
    if (pendingRemote)
        if (const auto* track = playlist.getTrack (playlist.indexOfId (pendingRemote->id)))
        {
            prepareRemote (*track, ratio, true);
            return true;
        }
    return seekToSeconds (ratio * getLengthInSeconds());
}

bool PlayerController::seekToSeconds (double seconds, const juce::String& expectedTrackId)
{
    if (isLiveInputSelected()) return false;
    std::optional<AudioEngine::ScopedPlaybackEdit> edit;
    edit.emplace (audioEngine);
    synchronizePlayback();
    if (expectedTrackId.isNotEmpty() && playbackCoordinator.getLoadedTrackId() != expectedTrackId)
    {
        lastStatusMessage = I18n::tr ("status.thePlayingSongChangedBeforeSeeking");
        return false;
    }
    if (const auto* track = playlist.getTrack (playlist.indexOfId (playbackCoordinator.getLoadedTrackId()));
        track != nullptr && usesPreparedPlayback (*track) && std::isfinite (seconds)
        && (pendingRemote || ! track->source.isRemote() || observedPresentation (*track, audioEngine.getPlaybackProgress()).targetSpecific))
    {
        const auto target = *track;
        edit.reset();
        prepareRemote (target, juce::jmax (0.0, seconds), false);
        return true;
    }
    if (isSystemPlaybackActive())
    {
        if (! std::isfinite (seconds) || seconds < 0.0 || ! audioEngine.seekToSeconds (seconds)) return false;
        playbackCheckpoint.reset (playbackCoordinator.getLoadedTrackId(), seconds);
        ++stateRevision;
        return true;
    }
    const auto length = audioEngine.getLengthInSeconds();
    if (! std::isfinite (seconds) || length <= 0.0)
    {
        lastStatusMessage = length <= 0.0 ? I18n::tr ("status.noSeekableAudioIsLoaded")
                                         : I18n::tr ("status.theRequestedPlaybackPositionIsInvalid");
        return false;
    }

    const auto position = juce::jlimit (0.0, length, seconds);
    if (std::abs (position - audioEngine.getCurrentPositionSeconds()) < 0.01)
        return true;

    if (! audioEngine.seekToSeconds (position))
    {
        handlePlaybackReadError();
        return false;
    }
    if (audioEngine.getPlaybackProgress().buffering)
        if (const auto* track = playlist.getTrack (playlist.indexOfId (playbackCoordinator.getLoadedTrackId()));
            track && track->source.isRemote())
        {
            const auto target = *track;
            edit.reset();
            prepareRemote (target, position, false);
            return true;
        }
    playbackCheckpoint.reset (playbackCoordinator.getLoadedTrackId(), position);
    ++stateRevision;
    return true;
}

void PlayerController::checkpointPlaybackPosition()
{
    if (isLiveInputSelected() || pendingRemote) return;
    if (playbackCheckpoint.observe (
            playbackCoordinator.getLoadedTrackId(),
            audioEngine.getCurrentPositionSeconds(), audioEngine.isPlaying()))
        ++stateRevision;
}

void PlayerController::setShuffleEnabled (bool shouldShuffle)
{
    synchronizePlayback();
    if (playlist.isShuffleEnabled() == shouldShuffle)
        return;
    playlist.setShuffleEnabled (shouldShuffle);
    refreshUpcomingPlayback();
    ++stateRevision;
}

void PlayerController::setRepeatMode (RepeatMode mode)
{
    synchronizePlayback();
    if (playlist.getRepeatMode() == mode)
        return;
    playlist.setRepeatMode (mode);
    refreshUpcomingPlayback();
    ++stateRevision;
}

void PlayerController::setRadioEnabled (bool enabled)
{
    if (enabled == radioEnabled) return;
    radioEnabled = enabled;
    radioExhausted = false;
    radioExclusions.clear();
    synchronizePlayback();
    if (! enabled && radioCandidate) refreshUpcomingPlayback();
    ++stateRevision;
}

juce::String PlayerController::commitRadioTrack()
{
    playlist.addTrack (std::move (*radioCandidate));
    radioCandidate.reset();
    invalidateCollectionUndo ("queue");
    ++stateRevision;
    return playlist.getTracks().back().id;
}

bool PlayerController::prepareRadio (const AudioPlaybackProgress& progress)
{
    if (radioCandidate && ! isSystemPlaybackActive())
    {
        // The final callback of the old plan can stop transport as its replacement is published.
        if (progress.finished || audioEngine.isPlaying()) return false;
        audioEngine.play();
        return true;
    }
    if (radioExhausted) return false;
    for (auto next = progress.sequence + 1; next < playbackPlan.items.size(); ++next)
        if (! failedPlaybackItems.contains (playbackPlan.items[static_cast<size_t> (next)].token)) return false;

    // Scan once per exhausted tail. The candidate stays outside the editable queue
    // until audio reaches it, so manual additions and repeat always take priority.
    radioExhausted = true;
    const auto* pick = libraryRadioTrack (library, playlist, sourceActions->view().configuration,
                                          radioExclusions, isSystemPlaybackEnabled());
    if (! pick) return false;
    std::vector<TrackItem> occurrences;
    if (! makeQueueOccurrences ({ pick->id }, occurrences, {})) return false;
    return refreshUpcomingPlayback (nullptr, std::move (occurrences.front()));
}

bool PlayerController::setSystemPlaybackEnabled (bool enabled)
{
    if (enabled == isSystemPlaybackEnabled()) return true;
    synchronizePlayback();
    const bool live = isLiveInputSelected();
    const auto id = playbackCoordinator.getLoadedTrackId();
    const auto position = getCurrentPositionSeconds();
    const auto intent = playbackCoordinator.getIntent();
    if (! live)
    {
        audioEngine.pause();
        cancelRemotePlayback();
    }
    const auto error = audioEngine.setSystemPlaybackEnabled (enabled);
    if (error.isNotEmpty())
    {
        if (! live && id.isNotEmpty() && loadTrackById (id, false, {}, nullptr, position))
        {
            if (intent == TransportIntent::playing) setPlaying (true);
        }
        lastStatusMessage = error;
        ++stateRevision;
        return false;
    }
    ++stateRevision;
    sourceActions->refreshSearchPlaybackMode();
    if (! live && id.isNotEmpty() && playlist.indexOfId (id) >= 0)
    {
        if (! loadTrackById (id, false, {}, nullptr, position)) return false;
        if (intent == TransportIntent::playing) setPlaying (true);
    }
    lastStatusMessage = enabled ? I18n::tr ("status.systemPlaybackEnabledMoonwakeAudioProcessingIsBypassed")
                                : I18n::tr ("status.processedPlaybackEnabled");
    return true;
}

void PlayerController::setVolume (double volume)
{
    if (juce::approximatelyEqual (audioEngine.getGain(), volume))
        return;
    audioEngine.setGain (volume);
    ++stateRevision;
}

void PlayerController::setSpatialSettings (Spatial::Settings value)
{
    if (value == getSpatialSettings()) return;
    audioEngine.setSpatialSettings (value);
    ++outputConfigurationRevision;
    ++stateRevision;
}

void PlayerController::setSkinPersistenceState (SkinPersistenceState state)
{
    if (state.activeSkinId.isEmpty())
        state.activeSkinId = "builtin.default";

    if (skinPersistenceState.activeSkinId == state.activeSkinId
        && skinPersistenceState.activeSkinVersion == state.activeSkinVersion
        && skinPersistenceState.developerDirectory == state.developerDirectory)
        return;
    skinPersistenceState = std::move (state);
    ++stateRevision;
}

bool PlayerController::hasSmallConsoleBank() const
{
    const auto buses = std::count_if (console.channels.begin(), console.channels.end(), [] (const auto& channel)
    {
        return channel.kind == ConsoleChannelKind::virtualBus;
    });
    return getChannelCount (audioEngine.getOutputLayout()) + buses <= 3;
}

bool PlayerController::hasActiveConsoleInserts() const
{
    const auto layout = audioEngine.getOutputLayout();
    return std::any_of (console.channels.begin(), console.channels.end(), [layout] (const auto& channel)
    {
        const auto& slots = channel.inserts.getSlots();
        return ! slots.empty() && channelActive (channel, layout)
            && std::any_of (slots.begin(), slots.end(), [] (const auto& slot) { return slot.available; });
    });
}

bool PlayerController::channelActive (const ConsoleChannelState& channel, OutputLayout layout)
{
    return channel.kind != ConsoleChannelKind::speaker
        || toAudioChannelSet (layout).getChannelIndexForType (channel.speaker) >= 0;
}

juce::Result PlayerController::consoleFailure (juce::String message)
{
    lastStatusMessage = std::move (message);
    return juce::Result::fail (lastStatusMessage);
}

juce::Result PlayerController::commitConsole (ConsoleState candidate, bool mixChanged)
{
    if (restoringEffects || publishingInserts) return consoleFailure (I18n::tr ("status.waitForTheEffectChainOperationToFinish"));
    anchorConsoleRoutes (candidate, audioEngine.getOutputLayout());
    const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
    const auto result = audioEngine.setConsoleState (candidate);
    if (result.failed()) return consoleFailure (result.getErrorMessage());
    console = std::move (candidate);
    if (mixChanged) audioEngine.resetLoudnessComparison();
    ++outputConfigurationRevision;
    ++stateRevision;
    return result;
}

juce::Result PlayerController::editChannel (const ConsoleChannelId& id,
    const std::function<void (ConsoleChannelState&)>& edit, bool virtualOnly, bool mixChanged)
{
    auto candidate = console;
    auto* channel = candidate.findChannel (id);
    if (channel == nullptr || (virtualOnly && channel->kind != ConsoleChannelKind::virtualBus))
        return consoleFailure (I18n::tr (virtualOnly ? "status.selectVirtualChannel" : "status.selectConsoleChannel"));
    edit (*channel);
    return commitConsole (std::move (candidate), mixChanged);
}

bool PlayerController::selectConsoleChannel (const ConsoleChannelId& id)
{
    const auto* channel = console.findChannel (id);
    if (channel == nullptr || ! channelActive (*channel, audioEngine.getOutputLayout())) return false;
    if (console.selectedChannelId != id)
    {
        console.selectedChannelId = id;
        activeEffectPresetId.clear();
        ++selectedChannelRevision;
        ++outputConfigurationRevision;
        ++stateRevision;
    }
    return true;
}

void PlayerController::setConsoleInspectorExpanded (bool expanded)
{
    if (console.inspectorExpanded == expanded) return;
    console.inspectorExpanded = expanded;
    ++outputConfigurationRevision;
    ++stateRevision;
}

void PlayerController::setConsoleRackVisibility (bool pre, bool eq, bool inserts, bool sends, bool routing)
{
    auto racks = std::tie (console.showPreRack, console.showEqMiniRack, console.showInsertsRack,
                           console.showSendsRack, console.showRoutingRack);
    const auto values = std::tie (pre, eq, inserts, sends, routing);
    if (racks == values) return;
    racks = values;
    ++outputConfigurationRevision;
    ++stateRevision;
}

ConsoleChannelId PlayerController::createVirtualChannel (ConsoleBusRole role, ConsoleBusFormat format, juce::String name,
                                                          const ConsoleChannelId& sendFrom)
{
    auto candidate = console;
    ConsoleChannelState channel;
    channel.id = juce::Uuid().toString();
    channel.role = role;
    channel.busFormat = format;
    channel.soloSafe = role == ConsoleBusRole::aux;
    channel.colour = juce::Colour (channel.soloSafe ? 0xff9474bd : 0xff439578);
    channel.name = name.trim();
    if (channel.name.isEmpty())
    {
        for (int number = 1;; ++number)
        {
            channel.name = juce::String (channel.soloSafe ? "Aux " : "Bus ") + juce::String (number);
            if (std::none_of (candidate.channels.begin(), candidate.channels.end(),
                    [&] (const auto& entry) { return entry.name == channel.name; })) break;
        }
    }
    const auto id = channel.id;
    if (sendFrom.isNotEmpty())
    {
        auto* source = candidate.findChannel (sendFrom);
        if (! source) return {};
        source->sends.push_back ({ juce::Uuid().toString(), id, 0.0f });
    }
    candidate.channels.insert (std::find_if (candidate.channels.begin(), candidate.channels.end(),
        [] (const auto& entry) { return entry.kind == ConsoleChannelKind::master; }), std::move (channel));
    return commitConsole (std::move (candidate)).wasOk() ? id : ConsoleChannelId {};
}

ConsoleChannelId PlayerController::duplicateVirtualChannel (const ConsoleChannelId& id)
{
    const auto* source = console.findChannel (id);
    if (source == nullptr || source->kind != ConsoleChannelKind::virtualBus || restoringEffects) return {};
    ConsoleState candidate;
    juce::String error;
    if (! captureConsoleSnapshot (candidate, error, true)) { consoleFailure (error); return {}; }
    auto position = std::find_if (candidate.channels.begin(), candidate.channels.end(), [&] (auto& c) { return c.id == id; });
    auto copy = *position;
    copy.id = juce::Uuid().toString();
    copy.name += " Copy";
    for (auto& send : copy.sends) send.id = juce::Uuid().toString();
    const auto newId = copy.id;
    std::vector<RestoreSlot> pending;
    for (const auto& slot : copy.inserts.getSlots())
    {
        pending.push_back ({ newId, slot });
        copy.inserts.setAvailability (slot.id, false, "Restoring plug-in...");
    }
    candidate.channels.insert (std::next (position), std::move (copy));
    if (commitConsole (std::move (candidate)).failed()) return {};
    startChannelRestore (std::move (pending));
    return newId;
}

juce::Result PlayerController::removeVirtualChannel (const ConsoleChannelId& id)
{
    auto candidate = console;
    const auto removed = std::erase_if (candidate.channels, [&] (const auto& c)
        { return c.id == id && c.kind == ConsoleChannelKind::virtualBus; });
    if (removed == 0) return consoleFailure (I18n::tr ("status.selectAVirtualChannelToRemove"));
    for (auto& channel : candidate.channels)
    {
        if (channel.outputRoute.targetChannelId == id) channel.outputRoute = {};
        std::erase_if (channel.sends, [&] (const auto& send) { return send.targetChannelId == id; });
    }
    const bool selected = candidate.selectedChannelId == id;
    if (selected) candidate.selectedChannelId = "master";
    const auto result = commitConsole (std::move (candidate));
    if (result.wasOk())
    {
        if (selected) activeEffectPresetId.clear();
        ++effectChainRevision;
    }
    return result;
}

juce::Result PlayerController::renameVirtualChannel (const ConsoleChannelId& id, juce::String name)
{
    name = name.trim();
    if (name.isEmpty()) return consoleFailure (I18n::tr ("status.enterAChannelName"));
    return editChannel (id, [&] (auto& c) { c.name = name; }, true, false);
}

juce::Result PlayerController::setVirtualChannelColour (const ConsoleChannelId& id, juce::Colour colour)
{
    return editChannel (id, [&] (auto& c) { c.colour = colour; }, true, false);
}

juce::Result PlayerController::setVirtualChannelBusFormat (const ConsoleChannelId& id, ConsoleBusFormat format)
{
    return editChannel (id, [&] (auto& c) { c.busFormat = format; }, true);
}

juce::Result PlayerController::reorderVirtualChannel (const ConsoleChannelId& id, int index)
{
    auto candidate = console;
    std::vector<ConsoleChannelState*> buses;
    for (auto& channel : candidate.channels)
        if (channel.kind == ConsoleChannelKind::virtualBus) buses.push_back (&channel);
    const auto found = std::find_if (buses.begin(), buses.end(), [&] (auto* c) { return c->id == id; });
    if (found == buses.end() || ! juce::isPositiveAndBelow (index, static_cast<int> (buses.size())))
        return consoleFailure (I18n::tr ("status.selectAValidVirtualChannelPosition"));
    int old = static_cast<int> (found - buses.begin());
    for (int step = old < index ? 1 : -1; old != index; old += step)
        std::swap (*buses[static_cast<size_t> (old)], *buses[static_cast<size_t> (old + step)]);
    return commitConsole (std::move (candidate), false);
}

juce::Result PlayerController::setChannelPre (const ConsoleChannelId& id, float trim, bool invert)
{
    return editChannel (id, [&] (auto& c) { c.trimDb = trim; c.polarityInverted = invert; });
}

juce::Result PlayerController::setChannelEqualizer (const ConsoleChannelId& id, OutputEqualizer eq)
{
    return editChannel (id, [&] (auto& c) { c.equalizer = eq; });
}

juce::Result PlayerController::setChannelMix (const ConsoleChannelId& id, float fader, bool muted, bool solo, bool safe)
{
    if (! (fader >= -60.f && fader <= 6.f))
    {
        // Legacy linear gains can sit outside the travel of the console fader.
        const auto* current = console.findChannel (id);
        if (current == nullptr || ! juce::exactlyEqual (current->faderDb, fader))
            return consoleFailure (I18n::tr ("status.chooseAFaderLevelBetween60And6"));
    }
    return editChannel (id, [&] (auto& c)
        { c.faderDb = fader; c.muted = muted; c.solo = solo; c.soloSafe = safe; });
}

juce::Result PlayerController::setChannelOutputRoute (const ConsoleChannelId& id, ConsoleOutputRouteState route)
{
    return editChannel (id, [&] (auto& c) { c.outputRoute = route; });
}

bool PlayerController::canResetChannel (const ConsoleChannelId& id, ChannelReset part) const
{
    const auto* c = console.findChannel (id);
    if (! c || ! channelActive (*c, audioEngine.getOutputLayout())) return false;
    switch (part)
    {
        case ChannelReset::strip:
            return ! juce::exactlyEqual (c->trimDb, 0.f) || c->polarityInverted || c->equalizer != OutputEqualizer {}
                || ! juce::exactlyEqual (c->faderDb, 0.f) || c->muted || c->solo
                || c->soloSafe != (c->kind == ConsoleChannelKind::virtualBus && c->role == ConsoleBusRole::aux);
        case ChannelReset::equalizer: return c->equalizer != OutputEqualizer {};
        case ChannelReset::routing:
            return c->kind != ConsoleChannelKind::master && (! c->sends.empty()
                || c->outputRoute.targetChannelId != "master" || c->outputRoute.targetSlot != -1
                || c->outputRoute.targetRightSlot != -1 || ! juce::exactlyEqual (c->outputRoute.pan, 0.f));
        case ChannelReset::inserts: return ! c->inserts.isEmpty();
    }
    return false;
}

juce::Result PlayerController::resetChannel (const ConsoleChannelId& id, ChannelReset part)
{
    if (restoringEffects || publishingInserts || layoutPreparation)
        return consoleFailure (I18n::tr ("status.waitForTheCurrentOutputOrPlugIn"));
    auto* channel = console.findChannel (id);
    if (! channel || ! channelActive (*channel, audioEngine.getOutputLayout()))
        return consoleFailure (I18n::tr ("status.chooseAnActiveConsoleChannel"));
    if (! canResetChannel (id, part)) return juce::Result::ok();

    if (part == ChannelReset::inserts)
    {
        const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
        AudioEngine::ScopedPlaybackEdit edit (audioEngine);
        const auto error = audioEngine.replaceChannelEffectPlugins (id, {});
        if (error.isNotEmpty()) return consoleFailure (error);
        channel->inserts.clearSlots();
        if (id == console.selectedChannelId) activeEffectPresetId.clear();
        ++effectChainRevision;
        ++stateRevision;
        return juce::Result::ok();
    }
    if (part == ChannelReset::equalizer) return setChannelEqualizer (id, {});
    if (part == ChannelReset::routing)
        return editChannel (id, [] (auto& c) { c.outputRoute = {}; c.sends.clear(); });

    return editChannel (id, [] (auto& c)
    {
        c.trimDb = c.faderDb = 0.f;
        c.polarityInverted = c.muted = c.solo = false;
        c.soloSafe = c.kind == ConsoleChannelKind::virtualBus && c.role == ConsoleBusRole::aux;
        c.equalizer = {};
    });
}

bool PlayerController::canResetStage (StageReset stage)
{
    if (singleTrackDop().progress().carrierRate > 0) return false;
    if (stage == StageReset::volume) return ! juce::approximatelyEqual (audioEngine.getGain(), PlayerViewState {}.volume);
    if (isSystemPlaybackActive()) return false;
    switch (stage)
    {
        case StageReset::speed:
        {
            const auto fx = getSourceEffects();
            return supportsSourceEffects() && (fx.enabled || (fx.selected == SourceDeck::vinyl
                ? fx.vinyl != VinylSource {} : fx.tape != TapeSource {}));
        }
        case StageReset::normalization:
        {
            const LoudnessPreferences defaults;
            return ! isLiveInputSelected() && (loudnessPreferences.mode != defaults.mode
                || ! juce::exactlyEqual (loudnessPreferences.targetLufs, defaults.targetLufs)
                || loudnessPreferences.preventClipping != defaults.preventClipping);
        }
        case StageReset::spatial:
        {
            if (isLiveInputSelected() && ! selectedAudioInput.isSystemAudio) return false;
            const auto& spatial = getSpatialSettings();
            return getObjectMix().active() || static_cast<const Spatial::Parameters&> (spatial) != Spatial::Parameters {}
                || spatial.sourcePositions != decltype (spatial.sourcePositions) {};
        }
        case StageReset::transitions: return ! isLiveInputSelected() && songTransitionSettings != SongTransitionSettings {};
        case StageReset::levelMatch: return getLoudnessComparisonStatus().enabled;
        case StageReset::monitor: return isMasterDim() || isMasterMonoCheck();
        case StageReset::calibration:
        {
            if (getMonitorMode() != MonitorMode::speakers) return getHeadphoneEqualizer() != OutputEqualizer {};
            const auto calibration = getOutputCalibration();
            return std::any_of (calibration.begin(), calibration.end(), [] (const auto& c)
                { return c != OutputChannelCalibration { c.channel }; });
        }
        case StageReset::outputPorts:
        {
            const auto device = getAudioDeviceSettings();
            return device.availableOutputChannels >= getChannelCount (getDeviceOutputLayout())
                && device.outputRouting != audioEngine.defaultOutputRouting();
        }
        case StageReset::ratePolicy: return getOutputPolicy().mode != SampleRateMode::system;
        case StageReset::resampling: return getOutputPolicy().highQuality;
        case StageReset::exclusive: return getOutputPolicy().exclusive;
        case StageReset::volume: break;
    }
    return false;
}

juce::Result PlayerController::resetStage (StageReset stage)
{
    if (restoringEffects || publishingInserts || layoutPreparation)
        return consoleFailure (I18n::tr ("status.waitForTheCurrentOutputOrPlugIn"));
    if (! canResetStage (stage)) return juce::Result::ok();
    switch (stage)
    {
        case StageReset::speed:
        {
            auto fx = getSourceEffects();
            fx.reset (fx.selected);
            fx.enabled = false;
            setSourceEffects (fx);
            break;
        }
        case StageReset::normalization: setLoudnessPreferences ({}); break;
        case StageReset::spatial:
        {
            auto mix = getObjectMix();
            if (mix.active())
            {
                mix.edits = {};
                if (! setObjectMix (mix)) return juce::Result::fail (I18n::tr ("status.theObjectSceneChanged"));
            }
            auto settings = getSpatialSettings();
            static_cast<Spatial::Parameters&> (settings) = {};
            settings.sourcePositions = {};
            setSpatialSettings (std::move (settings));
            break;
        }
        case StageReset::transitions: setSongTransitionSettings ({}); break;
        case StageReset::levelMatch: setLoudnessComparisonEnabled (false); break;
        case StageReset::monitor: setMasterDim (false); setMasterMonoCheck (false); break;
        case StageReset::volume: setVolume (PlayerViewState {}.volume); break;
        case StageReset::calibration:
            if (getMonitorMode() != MonitorMode::speakers) return setHeadphoneEqualizer ({});
            stopCalibrationTestSignal();
            resetOutputCalibration();
            break;
        case StageReset::outputPorts:
            if (const auto error = setOutputRouting (audioEngine.defaultOutputRouting()); error.isNotEmpty())
                return consoleFailure (error);
            break;
        case StageReset::ratePolicy:
        case StageReset::resampling:
        case StageReset::exclusive:
        {
            auto policy = getOutputPolicy();
            if (stage == StageReset::ratePolicy) policy.mode = SampleRateMode::system;
            if (stage == StageReset::resampling) policy.highQuality = false;
            if (stage == StageReset::exclusive) policy.exclusive = false;
            if (const auto error = setOutputPolicy (policy); error.isNotEmpty()) return consoleFailure (error);
            break;
        }
    }
    return juce::Result::ok();
}

juce::Result PlayerController::addChannelSend (const ConsoleChannelId& id, ConsoleSendState send)
{
    if (send.id.isEmpty()) send.id = juce::Uuid().toString();
    return editChannel (id, [&] (auto& c) { c.sends.push_back (send); });
}

juce::Result PlayerController::updateChannelSend (const ConsoleChannelId& id, ConsoleSendState send)
{
    auto candidate = console;
    if (auto* c = candidate.findChannel (id))
        for (auto& entry : c->sends)
            if (entry.id == send.id) { entry = std::move (send); return commitConsole (std::move (candidate)); }
    return consoleFailure (I18n::tr ("status.theSendIsNoLongerAvailable"));
}

juce::Result PlayerController::removeChannelSend (const ConsoleChannelId& id, const juce::String& sendId)
{
    auto candidate = console;
    if (auto* c = candidate.findChannel (id))
        if (std::erase_if (c->sends, [&] (const auto& s) { return s.id == sendId; }) != 0)
            return commitConsole (std::move (candidate));
    return consoleFailure (I18n::tr ("status.theSendIsNoLongerAvailable"));
}

bool PlayerController::setOutputChannelMix (juce::AudioChannelSet::ChannelType speaker, float gain, bool muted, bool solo)
{
    if (audioEngine.isSystemPlaybackActive() || ! isValidOutputChannelMix ({ speaker, gain, muted, solo }))
    {
        lastStatusMessage = I18n::tr ("status.chooseASupportedOutputChannelAndAFinite");
        return false;
    }
    const auto previous = getOutputChannelMix();
    if (std::find (previous.begin(), previous.end(), OutputChannelMix { speaker, gain, muted, solo }) != previous.end()) return true;
    const auto id = consoleSpeakerId (speaker);
    auto candidate = console;
    if (candidate.findChannel (id) == nullptr)
        for (const auto& layout : outputLayouts())
            if (layout.channels.getChannelIndexForType (speaker) >= 0)
            { ensureConsoleSpeakersForLayout (candidate, layout.layout); break; }
    auto& channel = *candidate.findChannel (id);
    channel.faderDb = juce::exactlyEqual (gain, 0.f) ? -60.f : 20.f * std::log10 (gain);
    if (gain > 0.f && juce::exactlyEqual (channel.faderDb, -60.f)) channel.faderDb = std::nextafter (-60.f, -std::numeric_limits<float>::infinity());
    channel.muted = muted;
    channel.solo = solo;
    return commitConsole (std::move (candidate)).wasOk();
}

void PlayerController::resetOutputChannelMix()
{
    const bool needsReset = std::any_of (console.channels.begin(), console.channels.end(), [] (const auto& c)
    {
        return c.kind == ConsoleChannelKind::speaker
            && (! juce::exactlyEqual (c.faderDb, 0.f) || c.muted || c.solo);
    });
    if (! needsReset) return;
    auto candidate = console;
    for (auto& c : candidate.channels)
        if (c.kind == ConsoleChannelKind::speaker)
        { c.faderDb = 0.f; c.muted = false; c.solo = false; }
    commitConsole (std::move (candidate));
}

juce::Result PlayerController::setHeadphoneEqualizer (const OutputEqualizer& eq)
{
    if (restoringEffects || publishingInserts || layoutPreparation)
        return juce::Result::fail (I18n::tr ("status.waitForTheCurrentOutputOrPlugIn"));
    if (eq == getHeadphoneEqualizer()) return juce::Result::ok();
    auto result = audioEngine.setHeadphoneEqualizer (eq);
    if (result.wasOk()) ++stateRevision;
    return result;
}

OutputLayout PlayerController::mixForMonitor (MonitorMode mode) const noexcept
{
    if (mode == MonitorMode::before) return OutputLayout::stereo;
    if (getMonitorMode() == MonitorMode::before && isPostMonitor (mode)) return beforeMixReturnLayout;
    return getOutputLayout();
}

juce::String PlayerController::setMonitorMode (MonitorMode mode)
{
    if (mode == getMonitorMode()) return {};
    return setMixAndMonitor (mixForMonitor (mode), mode);
}

juce::String PlayerController::setOutputLayout (OutputLayout layout)
{
    return setMixAndMonitor (layout, getMonitorMode());
}

juce::String PlayerController::setMixAndMonitor (OutputLayout layout, MonitorMode mode)
{
    if (restoringEffects || publishingInserts)
        return lastStatusMessage = I18n::tr ("status.waitForTheEffectChainOperationToFinish");
    if (! supportsMonitorLayout (layout, mode))
        return lastStatusMessage = I18n::tr ("status.chooseAMixFirstHeadphoneModeForA");
    if (mode == MonitorMode::before && isLiveInputSelected() && ! isSpatialSourceAvailable())
        return lastStatusMessage = I18n::tr ("status.forHardwareInputsUseHeadphoneMonitoringAfterThe");

    auto candidate = console;
    anchorConsoleRoutes (candidate, audioEngine.getOutputLayout());
    ensureConsoleSpeakersForLayout (candidate, layout);
    if (const auto check = validateConsoleState (candidate, layout); check.failed())
        return lastStatusMessage = check.getErrorMessage();
    for (const auto& slot : console.findChannel ("master")->inserts.getSlots())
    {
        juce::String error;
        if (! validateEffectScope (slot.scope, toAudioChannelSet (layout), error))
        {
            lastStatusMessage = restoreDiagnostic (slot.pluginName, error);
            return lastStatusMessage;
        }
    }
    if (layout == audioEngine.getOutputLayout())
    {
        retireOutputPreparation (I18n::tr ("status.theOutputPreparationWasSuperseded"));
        return applyOutputLayout (layout, mode, {});
    }
    return prepareOutputChange (layout, [this, layout, mode] (auto reader)
    {
        return applyOutputLayout (layout, mode, std::move (reader));
    });
}

juce::String PlayerController::prepareOutputChange (OutputLayout layout, PreparedOutputChange apply, std::function<void (juce::String)> onFailure, bool prefillCurrent)
{
    retireOutputPreparation (I18n::tr ("status.theOutputPreparationWasSuperseded"));
    const auto request = layoutRequest;
    const auto progress = audioEngine.getPlaybackProgress();
    const auto published = playbackTracks.find (progress.token);
    const auto* current = progress.generation == playbackGeneration && published != playbackTracks.end()
        ? playlist.getTrack (playlist.indexOfId (published->second.id)) : nullptr;
    if (current && (progress.targetSpecific || (prefillCurrent && usesPreparedPlayback (*current)))
        && progress.lengthSeconds > 0.0)
    {
        const auto target = toAudioChannelSet (layout);
        const auto restoreGeneration = effectRestoreGeneration;
        outputPreparationFailed = std::move (onFailure);
        layoutPreparation = remotePlayback.prepare (playbackSourceFor (*current), progress.positionSeconds, false,
            [this, alive = lifetimeFlag, request, restoreGeneration, progress, layout, apply] (RemotePlaybackService::Update update)
            {
                if (! *alive || request != layoutRequest || ! update.finished) return;
                finishPreparedOutput (request, restoreGeneration, progress, layout, apply, std::move (update.error));
            }, target, observedPresentation (*current, progress));
        lastStatusMessage = I18n::format ("status.preparingPlayback", {{ "layout", localisedOutputLayoutName (layout) }});
        return {};
    }
    AudioEngine::ScopedPlaybackEdit edit (audioEngine);
    const auto atCommit = audioEngine.getPlaybackProgress();
    if (atCommit.generation != progress.generation || atCommit.token != progress.token || atCommit.sequence != progress.sequence)
    {
        edit.release();
        return prepareOutputChange (layout, std::move (apply), std::move (onFailure));
    }
    edit.releaseWhenDeviceDetaches();
    return apply ({});
}

void PlayerController::retireOutputPreparation (juce::String reason)
{
    ++layoutRequest;
    layoutPreparation.reset();
    auto failed = std::exchange (outputPreparationFailed, {});
    if (failed && lifetimeFlag->load()) failed (std::move (reason));
}

void PlayerController::finishPreparedOutput (uint64_t request, uint64_t restoreGeneration, AudioPlaybackProgress expected,
                                             OutputLayout layout, PreparedOutputChange apply, juce::String error)
{
    if (request != layoutRequest || ! layoutPreparation) return;
    const auto retry = [&]
    {
        auto complete = [this, alive = lifetimeFlag, request, restoreGeneration, expected, layout, apply, error] () mutable
        { if (*alive) finishPreparedOutput (request, restoreGeneration, expected, layout, apply, std::move (error)); };
        // Device setup can dispatch messages. Let the one-shot timer return before running it.
        juce::Timer::callAfterDelay (10, [completion = std::move (complete)] () mutable
        {
            juce::MessageManager::callAsync (std::move (completion));
        });
    };
    // A retry after a playback change must keep the old request out of the active preset.
    if (restoringEffects && restoreGeneration != effectRestoreGeneration)
    {
        retry();
        return;
    }
    const auto progress = audioEngine.getPlaybackProgress();
    const auto matches = [&] (const AudioPlaybackProgress& p)
    { return p.generation == expected.generation && p.sequence == expected.sequence && p.token == expected.token; };
    const auto restart = [&]
    {
        auto failure = std::exchange (outputPreparationFailed, {});
        prepareOutputChange (layout, apply, std::move (failure), true);
    };
    if (! matches (progress)) { restart(); return; }
    // Direct menu changes have already returned to the UI. Presets and
    // automatic output changes supply their own completion handlers.
    const bool notifyPlayer = ! outputPreparationFailed;
    const auto fail = [&] (juce::String message)
    {
        lastStatusMessage = message;
        if (notifyPlayer) pendingDefaultOutputError = message;
        retireOutputPreparation (std::move (message));
        ++stateRevision;
    };
    if (error.isNotEmpty()) return fail (std::move (error));
    const auto f = layoutPreparation->format();
    const auto pos = juce::jlimit (juce::int64 {}, f.frames - 1, static_cast<juce::int64> (std::llround (progress.positionSeconds * f.sampleRate)));
    const auto count = static_cast<int> (juce::jmin (juce::int64 (4096), f.frames - pos));
    juce::AudioBuffer<float> block (f.layout.size(), count);
    const auto status = layoutPreparation->read (block, pos, count);
    if (status == PreparedRead::pending)
    {
        retry();
        return;
    }
    if (status == PreparedRead::failed) return fail (layoutPreparation->error());
    AudioEngine::ScopedPlaybackEdit edit (audioEngine);
    if (! matches (audioEngine.getPlaybackProgress())) { edit.release(); restart(); return; }
    edit.releaseWhenDeviceDetaches();
    outputPreparationFailed = {};
    const auto result = apply (std::move (layoutPreparation));
    if (notifyPlayer && result.isNotEmpty()) pendingDefaultOutputError = result;
}

juce::String PlayerController::applyOutputLayout (OutputLayout layout, MonitorMode mode,
                                                  std::shared_ptr<PreparedAudioReader> replacement)
{
    const auto previousMode = getMonitorMode();
    const auto previous = audioEngine.getOutputLayout();
    const bool hasDepartingPlugins = std::any_of (console.channels.begin(), console.channels.end(), [&] (const auto& c)
        { return ! c.inserts.isEmpty() && channelActive (c, previous) && ! channelActive (c, layout); });
    if (hasDepartingPlugins)
    {
        ConsoleState snapshot;
        if (! captureConsoleSnapshot (snapshot, lastStatusMessage, true)) return lastStatusMessage;
    }
    juce::String routingWarning;
    const auto error = audioEngine.setOutputLayout (layout, audioDevicePreferences.outputRoutes, &routingWarning,
                                                     std::move (replacement), mode);
    lastStatusMessage = error.isNotEmpty()
                            ? error
                            : routingWarning.isNotEmpty() ? routingWarning
                            : mode != previousMode ? I18n::format ("status.monitoringThrough", {{ "mode", monitoringChoiceName (mode) }})
                            : I18n::format ("status.outputLayoutSetTo", {{ "layout", localisedOutputLayoutName (audioEngine.getOutputLayout()) }});
    if (error.isEmpty())
    {
        if (isLiveInputSelected()) audioEngine.pollLiveInput();
        if (mode == MonitorMode::before && previousMode != mode)
        {
            beforeMixReturnLayout = previous;
            beforeMixReturnMonitor = isPostMonitor (previousMode) ? previousMode : MonitorMode::binaural;
        }
        ensureConsoleSpeakersForLayout (console, layout);
        if (previous != layout)
        {
            std::vector<RestoreSlot> pending;
            for (auto& channel : console.channels)
            {
                if (channel.kind != ConsoleChannelKind::speaker) continue;
                const bool active = channelActive (channel, layout);
                if (channelActive (channel, previous) == active) continue;
                for (const auto& slot : channel.inserts.getSlots())
                {
                    if (active) pending.push_back ({ channel.id, slot });
                    channel.inserts.setAvailability (slot.id, false, active ? "Restoring plug-in..." : "Speaker is dormant.");
                }
            }
            if (! channelActive (*console.findChannel (console.selectedChannelId), layout))
                selectConsoleChannel ("master");
            startChannelRestore (std::move (pending));
        }
        preferredOutputLayout = layout;
        if (routingWarning.isEmpty()) rememberOutputRouting();
        ++stateRevision;
        ++outputConfigurationRevision;
    }
    return error.isNotEmpty() ? error : routingWarning;
}

juce::String PlayerController::selectOutputDevice (
    const juce::String& deviceName)
{
    if (restoringEffects)
    {
        lastStatusMessage = I18n::tr ("status.waitForTheEffectChainOperationToFinish");
        return lastStatusMessage;
    }

    pendingDefaultTarget.reset();
    preparingDefaultTarget.reset();
    rememberDeviceVolume();
    if (const auto profile = selectDeviceProfile (deviceName, false)) return *profile;
    return prepareOutputChange (audioEngine.getOutputLayout(), [this, deviceName] (auto reader)
    {
        juce::String routingWarning;
        const auto error = audioEngine.selectOutputDevice (deviceName, audioDevicePreferences.outputRoutes, &routingWarning, std::move (reader));
        lastStatusMessage = error.isNotEmpty()
                                ? error
                                : routingWarning.isNotEmpty() ? routingWarning
                                : audioEngine.isSystemPlaybackDeviceChangePending() ? I18n::tr ("status.changingOutputDevice")
                                : I18n::tr ("status.outputDeviceSetTo") + audioEngine.getCurrentAudioDeviceName() + ".";
        if (error.isEmpty())
        {
            rememberAudioDeviceSettings();
            ++stateRevision;
            ++outputConfigurationRevision;
        }
        return error.isNotEmpty() ? error : routingWarning;
    });
}

juce::String PlayerController::selectSystemDefaultOutput()
{
    if (restoringEffects) return lastStatusMessage = I18n::tr ("status.waitForTheEffectChainOperationToFinish");
    rememberDeviceVolume();
    if (const auto profile = selectDeviceProfile (audioEngine.systemDefaultDeviceName(), true)) return *profile;
    return prepareOutputChange (audioEngine.getOutputLayout(), [this] (auto reader)
    { return applyDefaultOutput (std::move (reader), false); });
}

juce::String PlayerController::applyDefaultOutput (std::shared_ptr<PreparedAudioReader> reader, bool automatic)
{
    juce::String warning;
    const auto error = audioEngine.selectSystemDefaultOutput (audioDevicePreferences.outputRoutes, &warning, std::move (reader));
    if (error.isEmpty()) rememberAudioDeviceSettings();
    if (error.isEmpty() || automatic) { ++stateRevision; ++outputConfigurationRevision; }
    const auto result = error.isNotEmpty() ? error : warning;
    if (automatic && result.isNotEmpty()) pendingDefaultOutputError = result;
    lastStatusMessage = result.isNotEmpty() ? result : audioEngine.isSystemPlaybackDeviceChangePending()
        ? I18n::tr ("status.changingOutputDevice") : I18n::tr ("status.followingSystemDefaultOutput") + audioEngine.getCurrentAudioDeviceName() + ".";
    return result;
}

juce::String PlayerController::setOutputRouting (const std::vector<int>& routing)
{
    if (restoringEffects)
    {
        lastStatusMessage = I18n::tr ("status.waitForTheEffectChainOperationToFinish");
        return lastStatusMessage;
    }

    const auto error = audioEngine.setOutputRouting (routing);
    if (error.isNotEmpty()) return lastStatusMessage = error;
    rememberOutputRouting();
    ++stateRevision;
    ++outputConfigurationRevision;
    lastStatusMessage = I18n::tr ("status.outputRoutingUpdated");
    return {};
}

juce::String PlayerController::openAudioDeviceConfiguration()
{
    const auto error = audioEngine.openDeviceConfiguration();
    if (error.isNotEmpty()) lastStatusMessage = error;
    return error;
}

juce::String PlayerController::setAudioSampleRate (double sampleRate)
{
    if (restoringEffects)
    {
        lastStatusMessage = I18n::tr ("status.waitForTheEffectChainOperationToFinish");
        return lastStatusMessage;
    }

    return prepareOutputChange (audioEngine.getOutputLayout(), [this, sampleRate] (auto reader)
    {
        const auto error = applySampleRate (sampleRate, std::move (reader));
        if (error.isEmpty())
        {
            audioDevicePreferences.policy.mode = SampleRateMode::fixed;
            resetRateAttempt();
        }
        return error;
    });
}

juce::String PlayerController::applySampleRate (double sampleRate, std::shared_ptr<PreparedAudioReader> reader)
{
    const auto error = audioEngine.setSampleRate (sampleRate, std::move (reader));
    lastStatusMessage = error.isNotEmpty()
                            ? error
                            : I18n::tr ("status.sampleRateSetTo")
                                + juce::String (sampleRate, 0) + I18n::tr ("status.hz");
    if (error.isEmpty())
    {
        rememberAudioDeviceSettings();
        ++stateRevision;
        ++outputConfigurationRevision;
    }
    return error;
}

juce::String PlayerController::setAudioBufferSize (int bufferSize)
{
    if (restoringEffects)
    {
        lastStatusMessage = I18n::tr ("status.waitForTheEffectChainOperationToFinish");
        return lastStatusMessage;
    }

    const auto error = audioEngine.setBufferSize (bufferSize);
    lastStatusMessage = error.isNotEmpty()
                            ? error
                            : I18n::tr ("status.bufferSizeSetTo")
                                + juce::String (bufferSize) + I18n::tr ("status.samples");
    if (error.isEmpty())
    {
        rememberAudioDeviceSettings();
        ++stateRevision;
        ++outputConfigurationRevision;
    }
    return error;
}

void PlayerController::rememberOutputRouting()
{
    if (isSystemPlaybackActive()) return;
    const auto device = audioEngine.getDeviceSettings();
    audioDevicePreferences.rememberOutputRoute ({ device.currentDeviceIdentifier, getDeviceOutputLayout(), device.outputRouting });
}

void PlayerController::rememberAudioDeviceSettings()
{
    if (audioDevicePreferences.outputDeviceName != audioEngine.getCurrentAudioDeviceName()) resetRateAttempt();
    audioDevicePreferences.followsSystemDefault = audioEngine.followsSystemDefaultOutput();
    audioDevicePreferences.outputDeviceName = audioEngine.getCurrentAudioDeviceName();
    if (isSystemPlaybackActive()) return;
    audioDevicePreferences.sampleRate = audioEngine.getCurrentAudioSampleRate();
    audioDevicePreferences.bufferSize = audioEngine.getCurrentAudioBufferSize();
}

juce::String PlayerController::restoreAudioDeviceSettings (const PlayerAppState& state)
{
    const auto& preferences = state.audioDevice;
    audioDevicePreferences = preferences;
    installPolicy (preferences.policy);
    audioEngine.restoreOutputDevicePreference (preferences.followsSystemDefault || preferences.outputDeviceName.isEmpty());
    if (preferences.outputDeviceName.isEmpty()
        && preferences.sampleRate <= 0.0 && preferences.bufferSize <= 0)
        return {};
    juce::StringArray errors;
    if (preferences.followsSystemDefault || preferences.outputDeviceName.isEmpty())
    {
        if (const auto error = audioEngine.selectSystemDefaultOutput(); error.isNotEmpty()) errors.add (error);
    }
    else
    {
        const auto error = audioEngine.selectOutputDevice (preferences.outputDeviceName);
        if (error.isNotEmpty())
            return I18n::format ("status.outputRestoreFailed",
                {{ "requested", preferences.outputDeviceName }, { "current", audioEngine.getCurrentAudioDeviceName() }, { "error", error }});
    }
    if (preferences.policy.mode == SampleRateMode::fixed && preferences.sampleRate > 0.0)
    {
        const auto error = audioEngine.setSampleRate (preferences.sampleRate);
        if (error.isNotEmpty()) errors.add (error);
    }
    if (preferences.bufferSize > 0)
    {
        const auto error = audioEngine.setBufferSize (preferences.bufferSize);
        if (error.isNotEmpty()) errors.add (error);
    }
    return errors.joinIntoString (" ");
}

void PlayerController::setDarkAppearance (bool value)
{
    setAppearanceMode (value ? AppearanceMode::dark : AppearanceMode::light);
}

void PlayerController::setAppearanceMode (AppearanceMode mode)
{
    const auto dark = mode == AppearanceMode::system ? systemDarkAppearance : mode == AppearanceMode::dark;
    if (appearanceMode == mode && darkAppearance == dark) return;
    appearanceMode = mode;
    darkAppearance = dark;
    ++stateRevision;
}

void PlayerController::setCompactCollection (bool compact)
{
    if (compactCollection == compact) return;
    compactCollection = compact;
    ++stateRevision;
}

void PlayerController::setSystemDarkAppearance (bool dark)
{
    systemDarkAppearance = dark;
    if (appearanceMode == AppearanceMode::system) setAppearanceMode (appearanceMode);
}

void PlayerController::setSourceEffects (SourceEffects settings)
{
    settings.setTrim (SourceDeck::vinyl, settings.vinyl.pitch);
    settings.setTrim (SourceDeck::tape, settings.tape.speed);
    if (settings == getSourceEffects()) return;
    sourceEffectsUsed |= settings.enabled;
    audioEngine.setSourceEffects (settings);
    ++outputConfigurationRevision;
    ++stateRevision;
}

void PlayerController::setArtworkStyle (ArtworkStyle style)
{
    if (artworkStyle == style) return;
    artworkStyle = style;
    ++stateRevision;
}

void PlayerController::setArtworkPresentation (ArtworkStyle style, ArtworkPresentation presentation)
{
    const auto previous = artworkPreferences;
    artworkPreferences.set (style, presentation);
    if (previous != artworkPreferences) ++stateRevision;
}

void PlayerController::setConsoleVuTap (ConsoleVuTap tap)
{
    if (getConsoleVuTap() == tap) return;
    audioEngine.setConsoleVuTap (tap);
    ++stateRevision;
}

void PlayerController::setVuReferenceDb (int reference)
{
    reference = normaliseVuReferenceDb (reference);
    if (vuReferenceDb == reference) return;
    vuReferenceDb = reference;
    ++stateRevision;
}

void PlayerController::setThemeAccentColour (juce::Colour colour)
{
    colour = colour.withAlpha (1.0f);
    if (themeAccentColour == colour) return;
    themeAccentColour = colour;
    ++stateRevision;
}

void PlayerController::rememberListeningView (ListeningView view)
{
    if (view == ListeningView::deck || preferredListeningView == view) return;
    preferredListeningView = view;
    ++stateRevision;
}

void PlayerController::setWorkspaceMode (WorkspaceMode mode)
{
    if (workspaceMode == mode)
        return;
    workspaceMode = mode;
    ++stateRevision;
}

bool PlayerController::startPluginScan (const juce::File& customVst3Directory, PluginScanScope scope)
{
    const auto started = pluginManager.startScan (customVst3Directory, scope);
    lastStatusMessage = started ? I18n::tr ("status.plugInScanStarted") : I18n::tr ("status.couldNotStartPlugInScan");
    return started;
}

juce::StringArray PlayerController::getPluginCustomVst3Directories() const
{
    return pluginManager.getCustomVst3Directories();
}

juce::StringArray PlayerController::getDefaultVst3Directories() const
{
    return pluginManager.getDefaultVst3Directories();
}

bool PlayerController::setPluginCustomVst3Directories (juce::StringArray directories)
{
    const auto previous = pluginManager.getCustomVst3Directories();
    if (! pluginManager.setCustomVst3Directories (std::move (directories)))
    {
        lastStatusMessage = I18n::tr ("status.finishOrCancelTheCurrentScanBeforeChanging");
        return false;
    }
    if (previous != pluginManager.getCustomVst3Directories()) ++stateRevision;
    return true;
}

void PlayerController::cancelPluginScan()
{
    pluginManager.cancelScan();
}

PluginScanStatus PlayerController::getPluginScanStatus() const
{
    return pluginManager.getScanStatus();
}

void PlayerController::addPluginByIdentifierAsync (const juce::String& identifier, PluginInsertionCallback callback,
                                             EffectScope scope)
{
    addPluginToChannelAsync (console.selectedChannelId, identifier, std::move (callback), std::move (scope));
}

void PlayerController::addPluginToChannelAsync (const ConsoleChannelId& id, const juce::String& identifier,
                                              PluginInsertionCallback callback, EffectScope scope)
{
    prepareChannelInsert (id, identifier, 0, std::move (scope), std::move (callback));
}

void PlayerController::replacePluginInChannelAsync (const ConsoleChannelId& id, int slotId,
                                                  const juce::String& identifier, PluginInsertionCallback callback)
{
    if (slotId <= 0)
    {
        callback (false, I18n::tr ("status.chooseAnExistingInsertToReplace"));
        return;
    }
    prepareChannelInsert (id, identifier, slotId, {}, std::move (callback));
}

void PlayerController::prepareChannelInsert (const ConsoleChannelId& id, const juce::String& identifier,
                                           int replaceSlot, EffectScope scope, PluginInsertionCallback callback)
{
    synchronizeNativeEffectBypass();
    const auto* target = console.findChannel (id);
    if (target == nullptr || ! channelActive (*target, audioEngine.getOutputLayout()))
    {
        callback (false, I18n::tr ("status.chooseAnActiveConsoleChannel"));
        return;
    }
    const auto* original = target->inserts.getSlotById (replaceSlot);
    if (replaceSlot > 0 && ! original)
    {
        callback (false, I18n::tr ("status.theInsertToReplaceIsNoLongerAvailable"));
        return;
    }
    if (original) scope = original->scope;
    const auto originalNode = original ? retainChannelPluginForEditor (id, replaceSlot) : nullptr;
    const juce::String originalIdentifier = original ? original->pluginIdentifier : juce::String {};
    const bool originalBypass = original && original->bypassed;
    if (target->kind != ConsoleChannelKind::master && ! scope.empty())
    {
        callback (false, I18n::tr ("status.scopedInsertsBelongOnTheMasterBus"));
        return;
    }
    const auto plugins = getInsertEffectPlugins();
    const auto selected = std::find_if (plugins.begin(), plugins.end(), [&] (const auto& plugin)
        { return plugin.createIdentifierString() == identifier; });
    if (selected == plugins.end())
    {
        callback (false, identifier.isEmpty() ? I18n::tr ("status.noPlugInSelected")
            : I18n::tr ("status.theSelectedPlugInIsNoLongerAvailable"));
        return;
    }

    if (restoringEffects || publishingInserts)
    {
        callback (false, I18n::tr ("status.waitForTheSavedEffectChainToFinish"));
        return;
    }

    juce::String scopeError;
    if (! validateEffectScope (scope, toAudioChannelSet (audioEngine.getOutputLayout()), scopeError))
    {
        callback (false, I18n::diagnostic (scopeError));
        return;
    }
    const auto description = *selected;
    const auto alive = lifetimeFlag;
    const auto generation = effectRestoreGeneration;
    const auto clearGeneration = target->inserts.getClearGeneration();
    pluginManager.createPluginInstanceAsync (
        description,
        audioEngine.getCurrentAudioSampleRate() > 0.0 ? audioEngine.getCurrentAudioSampleRate() : 44100.0,
        audioEngine.getCurrentAudioBufferSize() > 0 ? audioEngine.getCurrentAudioBufferSize() : 512,
        [this, alive, generation, clearGeneration, description, id, replaceSlot, originalNode, originalIdentifier, originalBypass,
         requestedScope = std::move (scope), completion = std::move (callback)]
        (std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String& creationError) mutable
        {
            if (! alive->load())
                return;

            if (generation != effectRestoreGeneration)
            {
                completion (false, I18n::tr ("status.theSessionChangedBeforeThePlugInWas"));
                return;
            }
            if (restoringEffects || publishingInserts)
            {
                completion (false, I18n::tr ("status.waitForTheSavedEffectChainToFinish"));
                return;
            }
            if (! pluginManager.getFormatPreferences().allows (description.pluginFormatName))
            {
                completion (false, I18n::tr ("status.thisPlugInFormatWasDisabledBeforeThe"));
                return;
            }
            if (plugin == nullptr)
            {
                completion (false,
                            creationError.isNotEmpty() ? creationError
                                                       : I18n::tr ("status.theSelectedPlugInCouldNotBeInstantiated"));
                return;
            }

            auto* channel = console.findChannel (id);
            if (channel == nullptr || ! channelActive (*channel, audioEngine.getOutputLayout()))
            {
                completion (false, I18n::tr ("status.theSelectedChannelIsNoLongerActive"));
                return;
            }
            if (channel->inserts.getClearGeneration() != clearGeneration)
            {
                completion (false, I18n::tr ("status.theInsertChainWasClearedBeforeThePlug"));
                return;
            }
            synchronizeNativeEffectBypass();
            auto updatedChain = channel->inserts;
            auto* targetSlot = updatedChain.getSlotById (replaceSlot);
            if (replaceSlot > 0 && (! targetSlot || targetSlot->pluginIdentifier != originalIdentifier
                    || targetSlot->scope != requestedScope || targetSlot->bypassed != originalBypass
                    || retainChannelPluginForEditor (id, replaceSlot) != originalNode))
            {
                completion (false, I18n::tr ("status.theSelectedInsertChangedBeforeTheReplacementWas"));
                return;
            }
            const auto identifierString = description.createIdentifierString();
            const int slotId = replaceSlot > 0 ? replaceSlot
                : updatedChain.addSlot (description.name, identifierString, description.pluginFormatName, requestedScope);
            if (targetSlot)
            {
                *targetSlot = { slotId, description.name, identifierString, description.pluginFormatName, requestedScope };
                targetSlot->bypassed = originalBypass;
            }
            juce::String graphError;
            bool installed;
            {
                const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
                if (originalNode != nullptr)
                    installed = audioEngine.replaceChannelEffectPlugin (id, slotId, std::move (plugin), graphError);
                else
                {
                    std::optional<AudioEngine::ScopedPlaybackEdit> edit;
                    if (targetSlot) edit.emplace (audioEngine);
                    installed = audioEngine.addChannelEffectPlugin (id, slotId, std::move (plugin), graphError, requestedScope);
                    if (installed && targetSlot)
                    {
                        std::vector<int> order;
                        for (const auto& slot : updatedChain.getSlots())
                            if (slot.available) order.push_back (slot.id);
                        installed = audioEngine.setChannelEffectBypassed (id, slotId, originalBypass)
                            && audioEngine.setChannelEffectOrder (id, order);
                        if (! installed)
                        {
                            const bool removed = audioEngine.removeChannelEffectPlugin (id, slotId);
                            graphError = removed ? I18n::tr ("status.couldNotRestoreTheInsertSBypassOr")
                                                 : I18n::tr ("status.couldNotRollBackTheReplacementPlugIn");
                        }
                    }
                }
            }
            if (! installed)
            {
                lastStatusMessage = I18n::diagnostic (graphError);
                completion (false, lastStatusMessage);
                return;
            }

            console.findChannel (id)->inserts = std::move (updatedChain);
            ++effectChainRevision;
            ++stateRevision;
            pluginStateRevision.fetch_add (1, std::memory_order_relaxed);
            synchronizeNativeEffectBypass();
            lastStatusMessage = I18n::format (replaceSlot ? "status.replacedInsertWith" : "status.inserted",
                                              {{ "plugin", description.name }});
            completion (true, lastStatusMessage);
        });
}

void PlayerController::movePluginBetweenChannels (const ConsoleChannelId& from, int fromIndex,
    const ConsoleChannelId& to, int toIndex, PluginInsertionCallback completion, InsertTransfer transfer)
{
    const bool move = transfer == InsertTransfer::move;
    if (move && from == to)
    {
        const bool success = movePluginInChannel (from, fromIndex, toIndex);
        completion (success, success ? I18n::tr ("status.effectReordered") : I18n::tr ("status.chooseAValidInsertPosition"));
        return;
    }
    const auto* target = console.findChannel (to);
    const auto* source = console.findChannel (from);
    if (restoringEffects || publishingInserts || source == nullptr || target == nullptr
        || ! channelActive (*target, audioEngine.getOutputLayout()) || source->inserts.getSlot (fromIndex) == nullptr
        || toIndex < 0 || toIndex > target->inserts.size())
    {
        completion (false, I18n::tr ("status.chooseAnActiveDestinationAndAnAvailableInsert"));
        return;
    }
    ConsoleState snapshot;
    juce::String failure;
    if (! captureConsoleSnapshot (snapshot, failure, true)) { completion (false, failure); return; }
    const auto saved = *snapshot.findChannel (from)->inserts.getSlot (fromIndex);
    auto description = pluginManager.findPluginByIdentifier (saved.pluginIdentifier);
    if (! description || ! pluginManager.getFormatPreferences().allows (description->pluginFormatName))
    {
        completion (false, I18n::tr ("status.insert.enableAndRescan"));
        return;
    }
    const auto revision = effectChainRevision, generation = effectRestoreGeneration;
    const auto parameters = pluginStateRevision.load();
    const auto alive = lifetimeFlag;
    pluginManager.createPluginInstanceAsync (*description, audioEngine.getCurrentAudioSampleRate(), audioEngine.getCurrentAudioBufferSize(),
        [this, alive, from, to, saved, toIndex, move, revision, generation, parameters, finished = std::move (completion)]
        (std::unique_ptr<juce::AudioPluginInstance> instance, juce::String error)
        {
            if (! alive->load()) return;
            const PluginControlScope control;
            const auto reject = [&] (juce::String reason) { lastStatusMessage = reason; finished (false, reason); };
            if (! instance) return reject (error.isEmpty() ? I18n::tr ("status.couldNotCreateTheDestinationPlugIn") : error);
            try
            {
                if (saved.serializedState.getSize() > 0)
                    instance->setStateInformation (saved.serializedState.getData(), static_cast<int> (saved.serializedState.getSize()));
            }
            catch (...) { return reject (I18n::tr ("status.theDestinationPlugInRejectedTheSavedState")); }
            auto* dest = console.findChannel (to);
            auto* origin = console.findChannel (from);
            if (generation != effectRestoreGeneration || revision != effectChainRevision
                || parameters != pluginStateRevision.load() || restoringEffects || publishingInserts || ! dest || ! origin
                || ! channelActive (*dest, audioEngine.getOutputLayout()))
                return reject (I18n::tr ("status.insert.changedDuringTransfer"));
            const auto publish = [&]() -> juce::String
            {
                const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
                auto inserts = dest->inserts;
                const auto scope = to == "master" ? saved.scope : EffectScope {};
                const int newId = inserts.addSlot (saved.pluginName, saved.pluginIdentifier, saved.pluginFormat, scope);
                auto& newSlot = *inserts.getSlotById (newId);
                newSlot.serializedState = saved.serializedState;
                newSlot.bypassed = saved.bypassed;
                inserts.moveSlot (inserts.size() - 1, toIndex);
                AudioEngine::ScopedPlaybackEdit edit (audioEngine);
                if (! audioEngine.addChannelEffectPlugin (to, newId, std::move (instance), error, scope)) return error;
                std::vector<int> order;
                for (const auto& slot : inserts.getSlots())
                    if (slot.available) order.push_back (slot.id);
                if (! audioEngine.setChannelEffectBypassed (to, newId, saved.bypassed)
                    || ! audioEngine.setChannelEffectOrder (to, order)
                    || (move && saved.available && ! audioEngine.removeChannelEffectPlugin (from, saved.id)))
                {
                    audioEngine.removeChannelEffectPlugin (to, newId);
                    return I18n::tr ("status.insert.transferFailed");
                }
                if (move) origin->inserts.removeSlot (saved.id);
                dest->inserts = std::move (inserts);
                ++effectChainRevision;
                ++stateRevision;
                pluginStateRevision.fetch_add (1);
                lastStatusMessage = I18n::format (move ? "status.insert.moved" : "status.insert.copied",
                                                  {{ "destination", dest->name }});
                return {};
            };
            if (auto reason = publish(); reason.isNotEmpty()) return reject (std::move (reason));
            finished (true, lastStatusMessage);
        });
}

bool PlayerController::removeEffectAtIndex (int effectIndex)
{
    return removePluginFromChannel (console.selectedChannelId, effectIndex);
}

bool PlayerController::removePluginFromChannel (const ConsoleChannelId& id, int effectIndex)
{
    auto* channel = console.findChannel (id);
    if (channel == nullptr || publishingInserts) return false;
    const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
    auto& effectChain = channel->inserts;
    const auto* slot = effectChain.getSlot (effectIndex);
    if (slot == nullptr)
        return false;

    const auto slotId = slot->id;
    if (slot->available)
    {
        if (! audioEngine.beginEffectStateCapture())
        {
            lastStatusMessage =
                I18n::tr ("status.timedOutWhilePreparingTheEffectForRemoval");
            return false;
        }

        struct CaptureScope
        {
            AudioEngine& engine;
            ~CaptureScope() { engine.endEffectStateCapture(); }
        } captureScope { audioEngine };

        if (! audioEngine.removeChannelEffectPlugin (id, slotId))
        {
            lastStatusMessage = I18n::tr ("status.couldNotRemoveTheEffectFromTheAudio");
            return false;
        }
    }

    if (! effectChain.removeSlot (slotId))
        return false;

    ++effectChainRevision;
    ++stateRevision;
    return true;
}

bool PlayerController::moveEffect (int fromIndex, int toIndex)
{
    return movePluginInChannel (console.selectedChannelId, fromIndex, toIndex);
}

bool PlayerController::movePluginInChannel (const ConsoleChannelId& id, int fromIndex, int toIndex)
{
    auto* channel = console.findChannel (id);
    if (channel == nullptr || publishingInserts) return false;
    const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
    auto& effectChain = channel->inserts;
    if (effectChain.getSlot (fromIndex) == nullptr || effectChain.getSlot (toIndex) == nullptr)
        return false;

    if (! effectChain.moveSlot (fromIndex, toIndex))
        return false;

    if (! audioEngine.setChannelEffectOrder (id, getAvailableEffectSlotIds (id)))
    {
        static_cast<void> (effectChain.moveSlot (toIndex, fromIndex));
        lastStatusMessage = I18n::tr ("status.couldNotReorderTheEffectsInTheAudio");
        return false;
    }

    ++effectChainRevision;
    ++stateRevision;
    return true;
}

bool PlayerController::setEffectBypassedAtIndex (int effectIndex, bool shouldBypass)
{
    return setPluginBypassedInChannel (console.selectedChannelId, effectIndex, shouldBypass);
}

bool PlayerController::toggleInsertBypass (const ConsoleChannelId& id, int index)
{
    const auto* channel = console.findChannel (id);
    const auto* slot = channel ? channel->inserts.getSlot (index) : nullptr;
    if (! slot) return false;
    if (! areAllEffectsBypassed()) return setPluginBypassedInChannel (id, index, ! slot->bypassed);
    if (slot->bypassed && ! setPluginBypassedInChannel (id, index, false)) return false;
    setAllEffectsBypassed (false);
    return true;
}

bool PlayerController::setPluginBypassedInChannel (const ConsoleChannelId& id, int effectIndex, bool shouldBypass)
{
    auto* channel = console.findChannel (id);
    if (channel == nullptr || publishingInserts) return false;
    const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
    auto& effectChain = channel->inserts;
    const auto* slot = effectChain.getSlot (effectIndex);
    if (slot == nullptr)
        return false;

    if (slot->available && ! audioEngine.setChannelEffectBypassed (id, slot->id, shouldBypass))
        return false;

    if (! effectChain.setBypassed (slot->id, shouldBypass))
        return false;

    ++effectChainRevision;
    ++stateRevision;
    return true;
}

bool PlayerController::clearEffectTails()
{
    if (! audioEngine.clearEffectTails (lastStatusMessage)) return false;
    lastStatusMessage = I18n::tr ("status.effectTailsCleared");
    return true;
}

bool PlayerController::setEffectScopeAtIndex (int effectIndex, const EffectScope& scope)
{
    if (restoringEffects || publishingInserts)
    {
        lastStatusMessage = I18n::tr ("status.waitForTheSavedEffectChainToFinish");
        return false;
    }
    const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
    const auto id = console.selectedChannelId;
    auto& effectChain = console.findChannel (id)->inserts;
    if (id != "master" && ! scope.empty())
    {
        lastStatusMessage = I18n::tr ("status.scopedInsertsBelongOnTheMasterBus");
        return false;
    }
    const auto* slot = effectChain.getSlot (effectIndex);
    if (slot == nullptr)
    {
        lastStatusMessage = I18n::tr ("status.noEffectSelected");
        return false;
    }
    if (! validateEffectScope (scope, toAudioChannelSet (audioEngine.getOutputLayout()), lastStatusMessage))
    {
        lastStatusMessage = I18n::diagnostic (lastStatusMessage);
        return false;
    }
    if (scope == slot->scope)
        return true;
    if (slot->available && ! audioEngine.setChannelEffectScope (id, slot->id, scope, lastStatusMessage))
    {
        lastStatusMessage = I18n::diagnostic (lastStatusMessage);
        return false;
    }
    effectChain.getSlotById (slot->id)->scope = scope;
    ++effectChainRevision;
    ++stateRevision;
    lastStatusMessage = I18n::tr ("status.effectChannelScopeUpdated");
    return true;
}

bool PlayerController::saveState (const juce::File& stateFile, const juce::File& pluginListFile)
{
    if (! pluginManager.cancelAndWaitForScan())
    {
        lastStatusMessage = I18n::tr ("status.timedOutWhileStoppingThePlugInScan");
        return false;
    }

    // Explicit saves include the latest plug-in state, including during shutdown.
    if (isPlaying())
        static_cast<void> (setPlaying (false));
    juce::String stateError;
    PlayerAppState snapshot;
    const auto stateCaptured = captureStateSnapshot (snapshot, stateError, true);
    const auto artworkReferences = stateCaptured ? retainArtworkForStateSave (snapshot) : juce::StringArray {};
    const auto stateSaved = stateCaptured
                         && AppStateStore::writeAtomically (
                                snapshot, stateFile, stateError);
    if (stateSaved) acknowledgeSavedArtwork (artworkReferences);
    juce::String pluginError;
    const auto pluginCacheSaved = pluginManager.writeKnownPluginCacheAtomically (pluginListFile, pluginError);

    juce::StringArray failures;
    if (! stateSaved)
        failures.add (I18n::tr ("status.applicationState") + I18n::sessionDiagnostic (stateError));
    if (! pluginCacheSaved)
        failures.add (I18n::tr ("status.plugInCache") + I18n::diagnostic (pluginError));

    if (! failures.isEmpty())
    {
        lastStatusMessage = I18n::tr ("status.couldNotSaveMoonwakeDataN")
                          + failures.joinIntoString ("\n");
        return false;
    }

    lastStatusMessage = I18n::tr ("status.applicationStateAndPlugInCacheSaved");
    return true;
}

bool PlayerController::loadState (const juce::File& stateFile, const juce::File& pluginListFile)
{
    return applyPreparedState (StateRestoreService::prepare (
        stateFile, pluginListFile, artworkStore.root()));
}

bool PlayerController::applyPreparedState (StateRestoreResult result, bool skipPlugins)
{
    if (publishingInserts) { lastStatusMessage = I18n::tr ("status.anInsertIsBeingConfigured"); return false; }
    if (result.cancelled)
    {
        lastStatusMessage = I18n::tr ("status.sessionRestoreCancelled");
        return false;
    }

    if (result.presetFile != juce::File {}) presetFile = result.presetFile;
    if (result.presets) presetLibrary = std::move (*result.presets);

    const auto failed = result.errorMessage.isNotEmpty();
    artworkReferencesKnown = ! failed && result.backupArtworkKnown;
    restoreDiagnostics = std::move (result.warnings);
    if (failed)
        restoreDiagnostics.add (std::move (result.errorMessage));
    for (int i = 0; i < restoreDiagnostics.size(); ++i)
        restoreDiagnostics.set (i, I18n::sessionDiagnostic (restoreDiagnostics[i]));
    if (result.pluginCache != nullptr)
        pluginManager.restoreKnownPluginsFromXml (*result.pluginCache);
    if (! result.state || failed)
    {
        if (! restoringEffects && result.pluginRecoveryDirectory != juce::File {})
            restoreGuard.reset (result.pluginRecoveryDirectory, skipPlugins);
        if (! restoreDiagnostics.isEmpty())
            lastStatusMessage = restoreDiagnostics.joinIntoString (" ");
        return ! failed;
    }

    auto artworkCandidates = result.savedArtworkReferences;
    for (const auto& track : library.getTracks()) artworkCandidates.add (track.artworkCacheKey);
    for (const auto& track : playlist.getTracks()) artworkCandidates.add (track.artworkCacheKey);
    for (const auto& saved : library.getPlaylists()) artworkCandidates.add (saved.artworkCacheKey);
    if (! restoreStateSnapshot (std::move (*result.state), result.pluginRecoveryDirectory, skipPlugins))
    {
        if (! restoreDiagnostics.isEmpty())
            lastStatusMessage += " " + restoreDiagnostics.joinIntoString (" ");
        return false;
    }
    if (result.preparedArtwork != nullptr) result.preparedArtwork->keys.clear();
    durableArtworkReferences.clear();
    for (const auto& key : result.savedArtworkReferences)
    {
        durableArtworkReferences.insert (key.toStdString());
        savedArtworkReferences.insert (key.toStdString());
    }
    for (const auto& key : result.backupArtworkReferences)
        savedArtworkReferences.insert (key.toStdString());
    discardUnreferencedArtwork (artworkCandidates);
    return true;
}

const PlaylistModel& PlayerController::getPlaylist() const
{
    return playlist;
}

const EffectChainState& PlayerController::getEffectChain() const
{
    return console.findChannel (console.selectedChannelId)->inserts;
}

juce::Array<juce::PluginDescription> PlayerController::getKnownPlugins() const
{
    return pluginManager.getKnownPlugins();
}

juce::Array<juce::PluginDescription> PlayerController::getInsertEffectPlugins() const
{
    auto plugins = PluginManager::filterInsertEffects (pluginManager.getKnownPlugins());
    const auto preferences = pluginManager.getFormatPreferences();
    plugins.removeIf ([&] (const auto& plugin) { return ! preferences.allows (plugin.pluginFormatName); });
    return plugins;
}

PluginFormatPreferences PlayerController::getPluginFormatPreferences() const
{
    return pluginManager.getFormatPreferences();
}

bool PlayerController::isPluginIsolationEnabled() const noexcept
{
    return pluginManager.isPluginIsolationEnabled();
}

void PlayerController::setPluginIsolationEnabled (bool enabled)
{
    const auto previous = pluginManager.isPluginIsolationEnabled();
    pluginManager.setPluginIsolationEnabled (enabled);
    if (previous != pluginManager.isPluginIsolationEnabled())
        ++stateRevision;
}

PluginReconfigurationMode PlayerController::getPluginReconfigurationMode() const noexcept
{
    return audioEngine.getPluginReconfigurationMode();
}

void PlayerController::setPluginReconfigurationMode (PluginReconfigurationMode mode)
{
    if (mode == audioEngine.getPluginReconfigurationMode()) return;
    audioEngine.setPluginReconfigurationMode (mode);
    ++stateRevision;
}

bool PlayerController::setPluginFormatPreferences (PluginFormatPreferences preferences)
{
    if (preferences == pluginManager.getFormatPreferences()) return true;
    if (! pluginManager.setFormatPreferences (preferences))
    {
        lastStatusMessage = I18n::tr ("status.finishOrCancelTheCurrentScanBeforeChangingMessage");
        return false;
    }
    ++stateRevision;
    return true;
}

juce::StringArray PlayerController::getRegisteredPluginFormats() const
{
    return pluginManager.getRegisteredFormatNames();
}

juce::AudioPluginInstance* PlayerController::getEffectPluginForEditor (int effectIndex) const
{
    return getChannelPluginForEditor (console.selectedChannelId, effectIndex);
}

juce::AudioPluginInstance* PlayerController::getChannelPluginForEditor (const ConsoleChannelId& id, int index) const
{
    const auto* channel = console.findChannel (id);
    const auto* slot = channel != nullptr ? channel->inserts.getSlot (index) : nullptr;
    return slot != nullptr && slot->available ? audioEngine.getChannelEffectPlugin (id, slot->id) : nullptr;
}

juce::AudioProcessorGraph::Node::Ptr PlayerController::retainChannelPluginForEditor (const ConsoleChannelId& id, int slotId) const
{
    return audioEngine.getChannelEffectNode (id, slotId);
}

uint64_t PlayerController::getEffectChainRevision() const
{
    return effectChainRevision + selectedChannelRevision;
}

double PlayerController::getPlaybackRatio() const
{
    if (isLiveInputSelected()) return 0.0;
    const auto length = getLengthInSeconds();
    if (length <= 0.0)
        return 0.0;

    return juce::jlimit (0.0, 1.0, getCurrentPositionSeconds() / length);
}

PlaybackTimeText PlayerController::getPlaybackTimeParts() const
{
    const auto formatTime = [] (double seconds)
    {
        const auto totalSeconds = juce::jmax (0, static_cast<int> (std::round (seconds)));
        return juce::String (totalSeconds / 60) + ":" + juce::String (totalSeconds % 60).paddedLeft ('0', 2);
    };

    return { formatTime (getCurrentPositionSeconds()), formatTime (getLengthInSeconds()) };
}

double PlayerController::getCurrentPositionSeconds() const
{
    if (pendingRemote)
        return pendingRemote->ratio ? pendingRemote->target * getLengthInSeconds() : pendingRemote->target;
    return isLiveInputSelected() ? 0.0 : audioEngine.getCurrentPositionSeconds();
}

ObjectAudio::Scene PlayerController::getObjectScene() const
{
    if (pendingRemote || isLiveInputSelected()) return {};
    return audioEngine.getObjectScene();
}

bool PlayerController::hasObjectPresentation() const
{
    if (isLiveInputSelected() || isSystemPlaybackActive()) return false;
    return pendingRemote ? pendingRemote->expected.targetSpecific : audioEngine.getPlaybackProgress().targetSpecific;
}

ObjectAudio::Presentation PlayerController::getAudioPresentation() const
{
    if (isLiveInputSelected() || isSystemPlaybackActive()) return {};
    if (pendingRemote)
        return pendingRemote->expected.presentation ? *pendingRemote->expected.presentation : ObjectAudio::Presentation {};
    const auto progress = audioEngine.getPlaybackProgress();
    const auto it = playbackTracks.find (progress.token);
    if (progress.generation == playbackGeneration && it != playbackTracks.end() && it->second.observed)
        if (const auto format = it->second.observed(); format && format->presentation)
            return *format->presentation;
    return {};
}

juce::Result PlayerController::setAudioPresentation (ObjectAudio::Selection requested)
{
    using Mode = ObjectAudio::DecodeMode;
    if (pendingRemote || layoutPreparation || isLiveInputSelected() || isSystemPlaybackActive())
        return juce::Result::fail (I18n::tr ("status.waitForMusicPlaybackToBeReady"));
    synchronizePlayback();
    const auto* track = playlist.getTrack (playlist.indexOfId (getLoadedTrackId()));
    if (! track || ! usesPreparedPlayback (*track))
        return juce::Result::fail (I18n::tr ("status.noSelectableAudioTrackIsLoaded"));
    const auto progress = audioEngine.getPlaybackProgress();
    const auto previous = observedPresentation (*track, progress);
    if (! previous.presentation)
        return juce::Result::fail (I18n::tr ("status.thisSourceHasNoSelectableAudioPresentation"));
    auto choice = *previous.presentation;
    if (requested == choice.selection) return juce::Result::ok();
    if (requested.stream != -1 && std::ranges::none_of (choice.tracks, [requested] (const auto& audio)
        { return audio.index == requested.stream; }))
        return juce::Result::fail (I18n::tr ("status.thatAudioTrackIsUnavailable"));
    const bool sameStream = requested.stream == choice.selectedStream || requested.stream == choice.selection.stream;
    if (sameStream && requested.mode == Mode::objects && ! choice.hasObjects)
        return juce::Result::fail (I18n::tr ("status.thisAudioTrackHasNoJOCObjectScene"));

    // A different stream can change sample rate, timeline and channel layout.
    // Start with a fresh format and keep the last validated one for recovery.
    PreparedAudioFormat next;
    choice.selection = requested;
    next.targetSpecific = requested.mode == Mode::objects
                       || (requested.mode == Mode::automatic && sameStream && choice.hasObjects);
    next.presentation = std::make_shared<ObjectAudio::Presentation> (std::move (choice));
    const auto edits = audioEngine.getObjectMix();
    const auto monitor = audioEngine.spatialMonitor();
    prepareRemote (*track, progress.positionSeconds, false, nullptr, next);
    pendingRemote->previousPresentation = previous;
    pendingRemote->objectMix = edits;
    if (sameStream && previous.targetSpecific == next.targetSpecific)
    {
        pendingRemote->monitor = monitor;
        pendingRemote->monitor.peaks.fill (0);
    }
    return juce::Result::ok();
}

double PlayerController::getLengthInSeconds() const
{
    if (pendingRemote)
    {
        if (pendingRemote->lease)
        {
            const auto meta = pendingRemote->lease->format();
            if (meta.sampleRate > 0) return static_cast<double> (meta.frames) / meta.sampleRate;
        }
        if (const auto* track = playlist.getTrack (playlist.indexOfId (pendingRemote->id))) return track->durationSeconds;
    }
    return isLiveInputSelected() ? 0.0 : audioEngine.getLengthInSeconds();
}

juce::String PlayerController::getPlaybackTimeText() const
{
    const auto time = getPlaybackTimeParts();
    return time.elapsed + " / " + time.total;
}

juce::String PlayerController::getLastStatusMessage() const
{
    return remoteError.describe && lastStatusMessage == remoteError.original ? remoteError.text() : lastStatusMessage;
}

juce::String PlayerController::remotePlaybackErrorText() const
{
    return I18n::mediaError (remoteError.text());
}

void PlayerController::setRemoteError (juce::String message, RemotePlaybackService::ErrorText render)
{
    if (message.isEmpty() && ! render)
    {
        remoteError = {};
        return;
    }
    remoteError = { std::move (message), std::move (render), ++remoteErrorSequence };
}

AudioDeviceSettingsView PlayerController::getAudioDeviceSettings() const
{
    return audioEngine.getDeviceSettings();
}

LiveInputStatus PlayerController::getLiveInputStatus() const
{
    if (! isLiveInputSelected() || ! liveInputCaptureAttempted) return {};
    auto status = audioEngine.getLiveInputStatus();
    if (selectedAudioInput.isSystemAudio) status.name = inputDisplayName (selectedAudioInput);
    return status;
}

bool PlayerController::isPlaying() const
{
    return isLiveInputSelected() ? getLiveInputStatus().active : audioEngine.isPlaying();
}

PlayerViewState PlayerController::getViewState() const
{
    PlayerViewState state;
    state.selectedIndex = playlist.getSelectedIndex();
    state.playlistSize = playlist.size();

    state.liveInputSelected = isLiveInputSelected();
    if (state.liveInputSelected)
    {
        const auto status = getLiveInputStatus();
        state.selectedIndex = -1;
        state.selectedTrackTitle = inputDisplayName (selectedAudioInput);
        state.selectedTrackArtist = I18n::tr ("status.liveInput");
        state.selectedTrackChannelCount = status.active ? status.channels : selectedAudioInput.channels;
        state.selectedTrackSampleRate = status.active ? status.sampleRate : 0.0;
        state.selectedTrackAvailable = true;
    }
    else if (const auto* track = playlist.getSelectedTrack())
    {
        state.selectedTrackId = track->id;
        state.selectedTrackTitle = track->title;
        state.selectedTrackArtist = track->artist;
        state.selectedTrackAlbum = track->album;
        state.selectedTrackAlbumArtist = track->albumArtist;
        state.selectedTrackGenre = track->genre;
        state.selectedTrackYear = track->year;
        state.selectedTrackNumber = track->trackNumber;
        state.selectedTrackDiscNumber = track->discNumber;
        state.selectedTrackBitDepth = track->bitDepth;
        state.selectedTrackChannelCount = track->channelCount;
        state.selectedTrackSampleRate = track->sampleRate;
        state.selectedTrackDurationSeconds = track->durationSeconds;
        state.selectedTrackFormat = track->formatName;
        if (track->id == getLoadedTrackId() && ! isSystemPlaybackActive())
        {
            const auto format = pendingRemote ? pendingRemote->expected
                                              : observedPresentation (*track, audioEngine.getPlaybackProgress());
            state.selectedTrackEstimatedKbps = format.estimatedKbps;
            if (format.presentation && format.frames > 0 && format.sampleRate > 0)
            {
                state.selectedTrackChannelCount = format.sourceChannels;
                state.selectedTrackSampleRate = format.sampleRate;
                state.selectedTrackDurationSeconds = static_cast<double> (format.frames) / format.sampleRate;
                state.selectedTrackFormat = format.sourceFormatName;
            }
        }
        state.selectedTrackArtworkPath = artworkStore.resolve (
            track->artworkCacheKey).getFullPathName();
        state.selectedTrackPath = track->file.getFullPathName();
        state.selectedTrackAvailable = track->available || (track->id == getLoadedTrackId() && ! audioEngine.hasReadError());
    }

    const bool buffering = ! isLiveInputSelected() && audioEngine.getPlaybackProgress().buffering;
    const bool waitingForPage = ! state.liveInputSelected && sourceActions && sourceActions->hasPlaybackContinuation()
        && playbackCoordinator.getIntent() == TransportIntent::playing && audioEngine.hasStreamFinished();
    state.loading = pendingRemote.has_value() || buffering || waitingForPage;
    state.loadingProgress = pendingRemote ? pendingRemote->fraction : -1;
    state.remotePlaybackError = remoteError.text();
    state.remotePlaybackErrorId = remoteError.id;
    state.isPlaying = isPlaying();
    state.transportIntent = state.liveInputSelected
        ? (state.isPlaying ? TransportIntent::playing : TransportIntent::paused)
        : playbackCoordinator.getIntent();
    state.canPlay = state.liveInputSelected || state.selectedIndex >= 0;
    state.canGoNext = ! state.liveInputSelected
        && (radioCandidate || playlist.hasNavigationCandidate (PlaylistNavigation::manualNext));
    state.canGoPrevious = ! state.liveInputSelected && (playbackCoordinator.getLoadedTrackId().isNotEmpty()
        || playlist.hasNavigationCandidate (PlaylistNavigation::previous));
    state.systemPlaybackEnabled = isSystemPlaybackEnabled();
    state.systemPlaybackActive = isSystemPlaybackActive();
    state.allEffectsBypassed = audioEngine.areAllEffectsBypassed();
    state.playbackFinished = ! state.liveInputSelected && ! state.isPlaying && ! waitingForPage && audioEngine.hasStreamFinished();
    state.positionSeconds = getCurrentPositionSeconds();
    state.lengthSeconds = getLengthInSeconds();
    state.seekRatio = state.lengthSeconds > 0.0
                          ? juce::jlimit (0.0, 1.0, state.positionSeconds / state.lengthSeconds)
                          : 0.0;
    state.playbackRate = getPlaybackRate();
    state.volume = audioEngine.getGain();
    state.shuffleEnabled = playlist.isShuffleEnabled();
    state.radioEnabled = radioEnabled;
    state.repeatMode = playlist.getRepeatMode();
    state.outputLayout = audioEngine.getOutputLayout();
    state.monitorMode = getMonitorMode();
    state.deviceOutputLayout = getDeviceOutputLayout();
    state.availableOutputChannels = audioEngine.getAvailableOutputChannelCount();
    state.audioDeviceName = audioEngine.getCurrentAudioDeviceName();
    state.audioSampleRate = audioEngine.getCurrentAudioSampleRate();
    const auto policy = getOutputPolicy();
    state.sampleRatePolicyStatus = policy.mode == SampleRateMode::matchSource ? I18n::tr ("status.matchSource")
        : policy.mode == SampleRateMode::fixed ? I18n::tr ("status.fixed") : I18n::tr ("status.system");
    if (rateFallback.isNotEmpty()) state.sampleRatePolicyStatus += juce::String::fromUTF8 (" · ") + rateFallback;
    state.highQualityResampling = audioEngine.getHighQualityResampling();
    state.audioBufferSize = audioEngine.getCurrentAudioBufferSize();
    state.outputPeakLevels = audioEngine.getOutputPeakLevels();
    state.workspaceMode = workspaceMode;
    state.darkAppearance = darkAppearance;
    state.appearanceMode = appearanceMode;
    state.statusMessage = waitingForPage ? I18n::tr ("status.loadingMoreTracks")
        : buffering && ! pendingRemote ? I18n::tr ("status.bufferingAudio")
        : remoteError.describe && lastStatusMessage == remoteError.original ? state.remotePlaybackError : lastStatusMessage;
    return state;
}

SkinPersistenceState PlayerController::getSkinPersistenceState() const
{
    return skinPersistenceState;
}

uint64_t PlayerController::getStateRevision() const noexcept
{
    return stateRevision
         + pluginStateRevision.load (std::memory_order_relaxed);
}

void PlayerController::recordStartedOccurrence()
{
    const auto* track = playlist.getSelectedTrack();
    if (track != nullptr && track->id != lastPlayedOccurrence)
    {
        library.recordPlay (track->libraryId, track->sourcePlaylistId);
        lastPlayedOccurrence = track->id;
        ++stateRevision;
    }
}

bool PlayerController::execute (const PlaybackAction& action)
{
    switch (action.type)
    {
        case PlaybackActionType::load:
            return loadTrackById (action.trackId, false);
        case PlaybackActionType::loadAndPlay:
            return loadTrackById (action.trackId, true);
        case PlaybackActionType::play:
            stopCalibrationTestSignal();
            audioEngine.play();
            if (! isSystemPlaybackActive()) recordStartedOccurrence();
            return true;
        case PlaybackActionType::pause:
            audioEngine.pause();
            return true;
        case PlaybackActionType::seekToStart:
            if (const auto* track = playlist.getSelectedTrack(); track && usesPreparedPlayback (*track))
                return seekToSeconds (0.0, track->id);
            if (! audioEngine.seekToSeconds (0.0))
            {
                handlePlaybackReadError();
                return false;
            }
            return true;
        case PlaybackActionType::stop:
            audioEngine.stop();
            lastPlayedOccurrence.clear();
            return true;
        case PlaybackActionType::none:
            return true;
    }

    return false;
}

bool PlayerController::loadTrackById (const juce::String& trackId, bool shouldPlay,
                                      std::optional<PlaylistNavigation> navigation,
                                      const PlaylistPlaybackPlan* publishedTail, double startSeconds)
{
    const auto index = playlist.indexOfId (trackId);
    const auto* track = playlist.getTrack (index);
    if (track == nullptr || (navigation && ! playlist.canAdvanceTo (*track))) return false;
    if (trackId != playbackCoordinator.getLoadedTrackId()) lastPlayedOccurrence.clear();
    const auto title = track->title;
    const auto path = track->file.getFullPathName();
    returnToMusicLibrary (false);
    upcomingPlaybackDirty = false;
    // Direct loads start a selection. Automatic handoffs advance within the
    // same selection even if a queue edit republishes the playback plan.
    const auto startSelection = [&]
    {
        ++selectionRevision;
        playbackCoordinator.trackStarted (trackId, shouldPlay ? TransportIntent::playing : TransportIntent::paused);
    };
    const auto prepareSelection = [&]
    {
        const auto previousSelection = getSelectedTrackId();
        playlist.previewTrack (index, publishedTail ? std::optional (PlaylistNavigation::manualNext) : navigation);
        startSelection();
        prepareRemote (*track, startSeconds, false, publishedTail, expectedPresentation (*track));
        pendingRemote->selectionOrigin = previousSelection;
        pendingRemote->retryNavigation = navigation;
        return true;
    };
    const bool missing = ! track->source.isRemote() && ! track->file.existsAsFile();
    if (! missing && usesPreparedPlayback (*track)) return prepareSelection();
    playlist.cancelPreview();
    cancelRemotePlayback();
    PublishedTrack published { trackId, {} };
    if (missing || ! audioEngine.loadPlaybackPlan ({ { playbackItem (*track, 1, &published.observed) }, -1 }, startSeconds))
    {
        const auto describe = [path] { return I18n::tr ("status.couldNotLoadAudioFile") + path; };
        recordQueueSkip (trackId, describe);
        setLibraryTrackAvailable (trackId, false);
        lastStatusMessage = describe();
        audioEngine.unload();
        playbackCoordinator.loadFailed();
        ++stateRevision;
        return false;
    }
    if (! isSystemPlaybackActive() && audioEngine.getPlaybackProgress().buffering) return prepareSelection();
    playbackTracks.insert_or_assign (1, std::move (published));
    clearQueueFailure (trackId);
    setLibraryTrackAvailable (trackId, true);
    if (isSystemPlaybackActive() && track->source.isRemote())
        playlist.previewTrack (index, publishedTail ? std::optional (PlaylistNavigation::manualNext) : navigation);
    else if (publishedTail || navigation)
    {
        const auto direction = navigation.value_or (PlaylistNavigation::manualNext);
        if (! playlist.commitPlayback (trackId, direction)) playlist.recordPlayback (trackId);
    }
    else playlist.selectTrack (index);
    startSelection();
    if (! refreshUpcomingPlayback (publishedTail))
    {
        audioEngine.unload();
        playbackCoordinator.loadFailed();
        return false;
    }
    if (shouldPlay)
    {
        stopCalibrationTestSignal();
        matchSourceRate();
        audioEngine.play();
        if (! isSystemPlaybackActive()) recordStartedOccurrence();
    }
    playbackCheckpoint.reset (trackId, audioEngine.getCurrentPositionSeconds());
    ++stateRevision;
    lastStatusMessage = (shouldPlay ? I18n::tr ("status.playing") : I18n::tr ("status.loaded")) + title;
    return true;
}

juce::String PlayerController::getSelectedTrackId() const
{
    if (const auto* track = playlist.getSelectedTrack())
        return track->id;

    return {};
}

bool PlayerController::captureConsoleSnapshot (ConsoleState& snapshot,
                                                    juce::String& errorMessage, bool force)
{
    const PluginControlScope controlScope;
    errorMessage.clear();
    if (! juce::MessageManager::getInstance()->isThisTheMessageThread())
    {
        errorMessage = I18n::tr ("status.plugInStateMustBeCapturedOnThe");
        return false;
    }
    synchronizeNativeEffectBypass();
    const auto chainRevision = effectChainRevision;
    const auto pluginRevision = pluginStateRevision.load (std::memory_order_acquire);
    // Pausing or finishing advances the session revision and retries any deferred plug-in edits.
    if (! force && (pluginRevision == capturedPluginStateRevision || isPlaying()))
    {
        snapshot = console;
        return true;
    }

    auto candidate = console;
    const auto chainChanged = [&]
    {
        if (effectChainRevision == chainRevision) return false;
        errorMessage = I18n::tr ("status.theEffectChainChangedWhileCapturingPlugIn");
        return true;
    };
    {
        std::optional<AudioEngine::ScopedPlaybackEdit> playbackEdit;
        if (force) playbackEdit.emplace (audioEngine);
        if (! audioEngine.beginEffectStateCapture())
        {
            errorMessage = I18n::tr ("status.timedOutWhilePreparingPlugInsForState");
            return false;
        }
        juce::ScopeGuard release { [this] { audioEngine.endEffectStateCapture(); } };

        try
        {
            if (chainChanged()) return false;
            for (auto& channel : candidate.channels)
            for (const auto& slot : channel.inserts.getSlots())
            {
                // Keep this instance and its callback lock alive if a native message removes the slot.
                const auto node = audioEngine.getCapturedChannelEffectNode (channel.id, slot.id);
                if (node == nullptr) continue;
                auto* plugin = node->getProcessor();
                auto& saved = *channel.inserts.getSlotById (slot.id);
                saved.serializedState.reset();
                const auto suppressNotifications = audioEngine.effectStateChanges().suppressSynchronousNotifications();
                const juce::ScopedLock callbackLock (plugin->getCallbackLock());
                plugin->getStateInformation (saved.serializedState);
                if (chainChanged()) return false;
                if (auto* bypass = plugin->getBypassParameter())
                    saved.bypassed = ! juce::approximatelyEqual (bypass->getValue(), 0.0f);
            }
        }
        catch (...)
        {
            errorMessage = I18n::tr ("status.aPlugInFailedWhileSerializingItsState");
            return false;
        }
    }
    if (chainChanged()) return false;
    for (const auto& channel : candidate.channels)
        for (const auto& slot : channel.inserts.getSlots())
            console.findChannel (channel.id)->inserts.getSlotById (slot.id)->serializedState = slot.serializedState;
    capturedPluginStateRevision = pluginRevision;
    snapshot = std::move (candidate);

    return true;
}

bool PlayerController::captureStateSnapshot (PlayerAppState& state,
                                             juce::String& errorMessage, bool forcePluginState)
{
    const PluginControlScope controlScope;
    synchronizePlayback();
    errorMessage.clear();
    ConsoleState captured;
    if (! captureConsoleSnapshot (captured, errorMessage, forcePluginState)) return false;

    std::unordered_set<std::string> retained;
    for (const auto& track : playlist.getTracks()) retained.insert (track.libraryId.toStdString());
    for (const auto& edit : collectionUndo)
        for (const auto& track : edit.queue) retained.insert (track.libraryId.toStdString());
    const auto retiredArtwork = library.discardUnusedTracks (std::move (retained));
    if (! retiredArtwork.isEmpty()) discardUnreferencedArtwork (retiredArtwork);
    state = {};
    state.effectChain = captured.findChannel ("master")->inserts;
    state.console = std::move (captured);
    state.playlist = playlist;
    state.radioEnabled = radioEnabled;
    // The saved target will start a new preparation; its copy has no outstanding request.
    state.playlist.commitPreview();
    state.library = library;
    state.musicDirectories = musicDirectories;
    state.libraryCollectionId = libraryCollectionId;
    state.librarySearchQuery = librarySearchQuery;
    state.pluginFormats = pluginManager.getFormatPreferences();
    state.pluginIsolationEnabled = pluginManager.isPluginIsolationEnabled();
    state.pluginReconfigurationMode = audioEngine.getPluginReconfigurationMode();
    state.systemPlaybackEnabled = isSystemPlaybackEnabled();
    state.customVst3Directories = pluginManager.getCustomVst3Directories();

    state.loudness = loudnessPreferences;
    state.volume = audioEngine.getGain();
    state.spatial = getSpatialSettings();
    state.spatialPathPresets = spatialPathPresets;
    state.outputLayout = preferredOutputLayout;
    state.monitorMode = getMonitorMode();
    state.beforeMixReturnLayout = beforeMixReturnLayout;
    state.beforeMixReturnMonitor = beforeMixReturnMonitor;
    state.outputChannelMix = getOutputChannelMix();
    state.outputCalibration = audioEngine.getOutputCalibration();
    state.headphoneEqualizers = audioEngine.getHeadphoneEqualizers();
    rememberDeviceVolume();
    state.audioDevice = audioDevicePreferences;
    state.listeningProfiles = listeningProfiles;
    state.workspaceMode = workspaceMode;
    state.darkAppearance = darkAppearance;
    state.appearanceMode = appearanceMode;
    state.compactCollection = compactCollection;
    state.themeAccent = themeAccentColour;
    state.artworkStyle = artworkStyle;
    state.artworkPreferences = artworkPreferences;
    state.sourceEffects = getSourceEffects();
    state.sourceEffectsUsed = sourceEffectsUsed;
    state.vuReferenceDb = vuReferenceDb;
    state.consoleVuTap = getConsoleVuTap();
    state.preferredListeningView = preferredListeningView;
    state.visualiserWorkspace = visualiserWorkspace;
    state.desktopLyrics = desktopLyricsPreferences;
    state.songTransition = songTransitionSettings;
    state.activeSkinId = skinPersistenceState.activeSkinId;
    state.activeSkinVersion = skinPersistenceState.activeSkinVersion;
    state.developerSkinDirectory =
        skinPersistenceState.developerDirectory.getFullPathName();
    const auto selectedTrackId = getSelectedTrackId();
    if (pendingRemote) state.playbackPositionSeconds = getCurrentPositionSeconds();
    else if (! isLiveInputSelected() && playbackCoordinator.getLoadedTrackId() == selectedTrackId)
    {
        const auto length = audioEngine.getLengthInSeconds();
        const auto requested = juce::jmax (0.0, audioEngine.getCurrentPositionSeconds());
        const auto position = length > 0.0 ? juce::jmin (length, requested) : requested;
        state.playbackPositionSeconds = position;
        playbackCheckpoint.reset (selectedTrackId, position);
    }
    else if (const auto checkpoint =
                 playbackCheckpoint.positionForTrack (selectedTrackId))
    {
        state.playbackPositionSeconds = *checkpoint;
    }
    return true;
}

bool PlayerController::restoreStateSnapshot (PlayerAppState state, juce::File recoveryDirectory, bool skipPlugins)
{
    const auto previousFormats = pluginManager.getFormatPreferences();
    if (! pluginManager.setFormatPreferences (state.pluginFormats))
    {
        lastStatusMessage = I18n::tr ("status.finishOrCancelTheCurrentScanBeforeRestoring");
        return false;
    }
    const bool hasLiveInserts = std::any_of (console.channels.begin(), console.channels.end(), [&] (const auto& channel)
    {
        return std::any_of (channel.inserts.getSlots().begin(), channel.inserts.getSlots().end(), [&] (const auto& slot)
            { return audioEngine.getChannelEffectPlugin (channel.id, slot.id) != nullptr; });
    });
    if (hasLiveInserts)
    {
        if (! audioEngine.beginEffectStateCapture())
        {
            lastStatusMessage =
                I18n::tr ("status.timedOutWhilePreparingTheExistingEffectChain");
            static_cast<void> (pluginManager.setFormatPreferences (previousFormats));
            return false;
        }

        struct CaptureScope
        {
            AudioEngine& engine;
            ~CaptureScope() { engine.endEffectStateCapture(); }
        } captureScope { audioEngine };

        if (! audioEngine.clearEffectPlugins())
        {
            lastStatusMessage =
                I18n::tr ("status.couldNotClearTheExistingEffectChainDuring");
            static_cast<void> (pluginManager.setFormatPreferences (previousFormats));
            return false;
        }
    }

    static_cast<void> (pluginManager.setCustomVst3Directories (state.customVst3Directories));
    if (const auto error = audioEngine.setSystemPlaybackEnabled (false); error.isNotEmpty())
    { lastStatusMessage = error; return false; }
    pluginManager.setPluginIsolationEnabled (state.pluginIsolationEnabled);
    audioEngine.setPluginReconfigurationMode (state.pluginReconfigurationMode);
    ++effectRestoreGeneration;
    restoreGuard.reset (std::move (recoveryDirectory), skipPlugins);
    restoringEffects = false;
    activeEffectPresetId.clear();
    activeListeningPresetId.clear();
    lastProfileOccurrence.clear();
    listeningProfiles = std::move (state.listeningProfiles);
    stopCalibrationTestSignal();
    returnToMusicLibrary (false);
    console = makeDefaultConsoleState();
    ensureConsoleSpeakersForLayout (console, audioEngine.getOutputLayout());
    if (const auto cleared = audioEngine.setConsoleState (console); cleared.failed())
    {
        lastStatusMessage = cleared.getErrorMessage();
        return false;
    }
    cancelRemotePlayback();
    audioEngine.unload();
    playbackCoordinator.loadFailed();
    playbackCheckpoint.reset ({}, 0.0);
    audioEngine.setAllEffectsBypassed (false);
    setMasterDim (false);
    setMasterMonoCheck (false);
    retainArtworkForStateSave (state);
    playlist = std::move (state.playlist);
    pendingQueueSkips.clear();
    radioEnabled = state.radioEnabled;
    radioExclusions.clear();
    radioExhausted = false;
    library = std::move (state.library);
    lastPlayedOccurrence.clear();
    musicDirectories = std::move (state.musicDirectories);
    auto restoredTracks = playlist.getTracks();
    bool linkedTracks = false;
    for (auto& track : restoredTracks)
        if (library.getTrack (track.libraryId) == nullptr)
        {
            track.libraryId = library.upsertTrack (track);
            linkedTracks = true;
        }
    if (linkedTracks) playlist.replaceTracks (std::move (restoredTracks));
    libraryCollectionId = std::move (state.libraryCollectionId);
    librarySearchQuery = std::move (state.librarySearchQuery);
    collectionUndo.clear();
    playbackPlan = {};
    playbackTracks.clear();
    failedPlaybackItems.clear();
    playbackGeneration = 0;
    playbackSequence = 0;
    upcomingPlaybackDirty = false;

    resolveStartupProfile (state);
    audioEngine.restoreHeadphoneEqualizers (std::move (state.headphoneEqualizers));
    preferredOutputLayout = state.outputLayout;
    beforeMixReturnLayout = state.beforeMixReturnLayout;
    beforeMixReturnMonitor = state.beforeMixReturnMonitor;
    if (const auto deviceWarning = restoreAudioDeviceSettings (state);
        deviceWarning.isNotEmpty())
        restoreDiagnostics.add (I18n::diagnostic (deviceWarning));
    loudnessScan.cancel();
    loudnessPreferences = state.loudness;
    refreshNormalizationGains();
    audioEngine.setLoudnessComparisonEnabled (false);
    setVolume (state.volume);
    // Headphones need only the stereo ports even when restoring a large mix.
    if (state.monitorMode != MonitorMode::speakers)
    {
        auto error = audioEngine.setMonitorMode (state.monitorMode, audioDevicePreferences.outputRoutes);
        if (error.isNotEmpty() && state.monitorMode == MonitorMode::apple)
        {
            restoreDiagnostics.add (I18n::diagnostic (error) + I18n::tr ("status.tryingMoonwakeHRTF"));
            error = audioEngine.setMonitorMode (MonitorMode::binaural, audioDevicePreferences.outputRoutes);
        }
        if (error.isNotEmpty()) restoreDiagnostics.add (I18n::diagnostic (error));
    }
    if (const auto layoutWarning = setOutputLayout (state.outputLayout);
        layoutWarning.isNotEmpty())
        restoreDiagnostics.add (I18n::diagnostic (layoutWarning));
    if (state.monitorMode == MonitorMode::speakers)
        if (auto error = audioEngine.setMonitorMode (state.monitorMode, audioDevicePreferences.outputRoutes); error.isNotEmpty())
            restoreDiagnostics.add (I18n::diagnostic (error));
    if (state.spatial.hrtfId.isNotEmpty() && ! state.spatial.hrtf)
        if (auto result = Spatial::HrtfProfile::restore (ProductPaths::applicationDataRoot(), state.spatial); result.failed())
            restoreDiagnostics.add (I18n::diagnostic (result.getErrorMessage()));
    spatialPathPresets = std::move (state.spatialPathPresets);
    lastSpatialPathId.clear();
    audioEngine.setSpatialSettings (state.spatial);
    const auto output = audioEngine.getDeviceSettings();
    const auto& profiles = audioDevicePreferences.profiles;
    if (! state.systemPlaybackEnabled && std::any_of (profiles.begin(), profiles.end(), [&] (const auto& profile)
        { return profile.identifier == output.currentDeviceIdentifier && profile.trackHead; }))
        setHeadTrackingEnabled (true);
    audioEngine.resetOutputCalibration();
    for (const auto& calibration : state.outputCalibration)
        if (const auto error = audioEngine.setOutputCalibration (calibration);
            error.isNotEmpty()) restoreDiagnostics.add (I18n::diagnostic (error));
    if (state.systemPlaybackEnabled)
        if (const auto error = audioEngine.setSystemPlaybackEnabled (true); error.isNotEmpty())
            restoreDiagnostics.add (I18n::diagnostic (error));
    ++outputConfigurationRevision;
    if (const auto* selectedTrack = playlist.getSelectedTrack();
        selectedTrack != nullptr)
        playbackCheckpoint.reset (selectedTrack->id,
                                  state.playbackPositionSeconds);

    if (const auto* selectedTrack = playlist.getSelectedTrack();
        selectedTrack != nullptr && selectedTrack->available)
    {
        const auto action = playbackCoordinator.preparePausedTrack (
            selectedTrack->id);
        if (usesPreparedPlayback (*selectedTrack))
        {
            playbackCoordinator.trackStarted (selectedTrack->id, TransportIntent::paused);
            prepareRemote (*selectedTrack, state.playbackPositionSeconds, false);
            pendingRemote->restoringSession = true;
        }
        else if (execute (action))
        {
            const auto length = audioEngine.getLengthInSeconds();
            const auto requested = juce::jmax (0.0, state.playbackPositionSeconds);
            const auto position = length > 0.0 ? juce::jmin (length, requested) : requested;
            if (audioEngine.seekToSeconds (position))
                playbackCheckpoint.reset (selectedTrack->id, position);
            else
            {
                handlePlaybackReadError();
                restoreDiagnostics.add (lastStatusMessage);
            }
        }
        else
            restoreDiagnostics.add (lastStatusMessage);
    }
    workspaceMode = state.workspaceMode;
    appearanceMode = state.appearanceMode;
    compactCollection = state.compactCollection;
    themeAccentColour = state.themeAccent.withAlpha (1.0f);
    artworkStyle = state.artworkStyle;
    artworkPreferences = state.artworkPreferences;
    sourceEffectsUsed = state.sourceEffectsUsed || state.sourceEffects.enabled;
    setSourceEffects (state.sourceEffects);
    vuReferenceDb = normaliseVuReferenceDb (state.vuReferenceDb);
    audioEngine.setConsoleVuTap (state.consoleVuTap);
    preferredListeningView = state.preferredListeningView;
    darkAppearance = appearanceMode == AppearanceMode::system ? systemDarkAppearance : state.darkAppearance;
    visualiserWorkspace = std::move (state.visualiserWorkspace);
    desktopLyricsPreferences = state.desktopLyrics;
    setSongTransitionSettings (state.songTransition);
    setSkinPersistenceState ({ state.activeSkinId, state.activeSkinVersion,
                               juce::File (state.developerSkinDirectory) });

    auto candidate = state.console.channels.empty()
        ? ConsoleSerialization::migrateLegacy (state.outputChannelMix, state.effectChain, state.outputLayout)
        : std::move (state.console);
    anchorConsoleRoutes (candidate, state.outputLayout);
    ensureConsoleSpeakersForLayout (candidate, audioEngine.getOutputLayout());
    if (const auto* selected = candidate.findChannel (candidate.selectedChannelId);
        selected && ! channelActive (*selected, audioEngine.getOutputLayout())) candidate.selectedChannelId = "master";
    if (const auto changed = audioEngine.setConsoleState (candidate); changed.failed())
    {
        lastStatusMessage = changed.getErrorMessage();
        return false;
    }
    console = std::move (candidate);
    std::vector<RestoreSlot> slots;
    for (auto& channel : console.channels)
        for (const auto& saved : channel.inserts.getSlots())
        {
            const bool active = channelActive (channel, audioEngine.getOutputLayout());
            if (active) slots.push_back ({ channel.id, saved });
            channel.inserts.setAvailability (saved.id, false, active ? "Restoring plug-in..." : "Speaker is dormant.");
        }
    ++effectChainRevision;
    lastStatusMessage = I18n::tr ("status.savedSessionRestored");
    startChannelRestore (std::move (slots));
    if (! restoreDiagnostics.isEmpty())
        lastStatusMessage += " " + restoreDiagnostics.joinIntoString (" ");
    ++stateRevision;
    return true;
}

juce::Result PlayerController::retryPluginInChannel (const ConsoleChannelId& id, int slotId)
{
    if (restoringEffects || publishingInserts)
        return juce::Result::fail (I18n::tr ("status.waitForTheEffectChainOperationToFinish"));
    auto* channel = console.findChannel (id);
    auto* slot = channel ? channel->inserts.getSlotById (slotId) : nullptr;
    if (! slot || slot->available || ! channelActive (*channel, audioEngine.getOutputLayout()))
        return juce::Result::fail (I18n::tr ("status.insert.retryUnavailable"));
    if (! pluginManager.findPluginByIdentifier (slot->pluginIdentifier))
        return juce::Result::fail (I18n::tr ("status.insert.pluginNotFound"));
    channel->inserts.setAvailability (slotId, false, "Restoring plug-in...");
    ++effectChainRevision;
    startChannelRestore ({ { id, *slot } }, true);
    return juce::Result::ok();
}

void PlayerController::startChannelRestore (std::vector<RestoreSlot> slots, bool retry)
{
    if (! retry)
    {
        juce::StringArray interrupted;
        std::erase_if (slots, [&] (const RestoreSlot& request)
        {
            const auto& saved = request.slot;
            if (! restoreGuard.safeMode() && ! restoreGuard.interrupted (saved.pluginIdentifier)) return false;
            if (! restoreGuard.safeMode()) interrupted.addIfNotAlreadyThere (saved.pluginName);
            auto& chain = console.findChannel (request.channelId)->inserts;
            // Keep saved slot errors language-independent. I18n::effectError translates them for display.
            chain.setAvailability (saved.id, false, restoreGuard.safeMode()
                ? "Safe mode. Choose Retry from the insert menu to load this plug-in."
                : "Previous load interrupted. Choose Retry from the insert menu after checking the plug-in.");
            return true;
        });
        if (restoreGuard.safeMode())
            restoreDiagnostics.addIfNotAlreadyThere (I18n::tr ("status.insert.skippedInSafeMode"));
        else if (! interrupted.isEmpty())
            restoreDiagnostics.add (I18n::format ("status.insert.skippedAfterInterruption",
                                                  {{ "plugins", interrupted.joinIntoString (", ") }}));
    }
    if (slots.empty()) return;
    restoringEffects = true;
    restoreNextEffect (std::make_shared<std::vector<RestoreSlot>> (std::move (slots)), 0, ++effectRestoreGeneration);
}

void PlayerController::restoreNextEffect (std::shared_ptr<std::vector<RestoreSlot>> slots, size_t index,
                                          uint64_t generation)
{
    if (generation != effectRestoreGeneration)
        return;
    while (index < slots->size())
    {
        const auto& request = (*slots)[index];
        if (const auto* channel = console.findChannel (request.channelId))
            if (channel->inserts.getSlotById (request.slot.id) != nullptr) break;
        ++index;
    }
    if (index >= slots->size())
    {
        restoringEffects = false;
        lastStatusMessage = I18n::tr ("status.savedEffectChainRestored");
        if (! restoreDiagnostics.isEmpty())
            lastStatusMessage += " " + restoreDiagnostics.joinIntoString (" ");
        ++effectChainRevision;
        return;
    }

    const auto [id, savedSlot] = (*slots)[index];
    auto& chain = console.findChannel (id)->inserts;
    auto description = pluginManager.findPluginByIdentifier (savedSlot.pluginIdentifier);
    if (description == nullptr || ! restoreGuard.begin (savedSlot.pluginIdentifier))
    {
        const juce::String error = description == nullptr
            ? "Plug-in is not installed or the cache needs to be rescanned."
            : "Could not save plug-in recovery information. Check the application data folder.";
        chain.setAvailability (savedSlot.id, false, error);
        restoreDiagnostics.add (restoreDiagnostic (savedSlot.pluginName, error));
        ++effectChainRevision;
        const auto alive = lifetimeFlag;
        juce::MessageManager::callAsync ([this, alive, restoreSlots = std::move (slots), index, generation]
        {
            if (alive->load())
                restoreNextEffect (restoreSlots, index + 1, generation);
        });
        return;
    }

    const auto alive = lifetimeFlag;
    pluginManager.createPluginInstanceAsync (
        *description,
        audioEngine.getCurrentAudioSampleRate() > 0.0 ? audioEngine.getCurrentAudioSampleRate() : 44100.0,
        audioEngine.getCurrentAudioBufferSize() > 0 ? audioEngine.getCurrentAudioBufferSize() : 512,
        [this, alive, restoreSlots = std::move (slots), index, savedSlot, id, generation]
        (std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String& creationError) mutable
        {
            const PluginControlScope controlScope;
            if (! alive->load() || generation != effectRestoreGeneration)
                return;

            auto* channel = console.findChannel (id);
            if (channel == nullptr || channel->inserts.getSlotById (savedSlot.id) == nullptr)
            {
                restoreGuard.finish (false);
                restoreNextEffect (std::move (restoreSlots), index + 1, generation);
                return;
            }
            juce::String error = creationError;
            bool installed = false;
            try
            {
                if (plugin != nullptr)
                {
                    if (savedSlot.serializedState.getSize() > 0)
                        plugin->setStateInformation (savedSlot.serializedState.getData(),
                                                     static_cast<int> (savedSlot.serializedState.getSize()));
                    if (generation != effectRestoreGeneration) return;
                    channel = console.findChannel (id);
                    if (! channel || ! channel->inserts.getSlotById (savedSlot.id))
                    {
                        restoreGuard.finish (false);
                        restoreNextEffect (std::move (restoreSlots), index + 1, generation);
                        return;
                    }
                    const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
                    installed = audioEngine.addChannelEffectPlugin (id, savedSlot.id, std::move (plugin), error, savedSlot.scope);
                    if (installed)
                    {
                        installed = audioEngine.setChannelEffectBypassed (id, savedSlot.id, savedSlot.bypassed);
                        if (installed)
                        {
                            channel->inserts.setAvailability (savedSlot.id, true);
                            installed = audioEngine.setChannelEffectOrder (id, getAvailableEffectSlotIds (id));
                        }
                        if (! installed) error = "Could not restore the plug-in's bypass state or position.";
                    }
                }
            }
            catch (const std::exception& exception)
            {
                error = "The plug-in failed while restoring its state: " + juce::String (exception.what());
                installed = false;
            }
            catch (...)
            {
                error = "The plug-in failed while restoring its state.";
                installed = false;
            }
            if (installed)
            {
                pluginStateRevision.fetch_add (1, std::memory_order_relaxed);
            }
            else
            {
                if (audioEngine.getChannelEffectPlugin (id, savedSlot.id) != nullptr)
                    static_cast<void> (audioEngine.removeChannelEffectPlugin (id, savedSlot.id));
                if (error.isEmpty()) error = "Plug-in could not be restored.";
                channel->inserts.setAvailability (savedSlot.id, false, error);
                restoreDiagnostics.add (restoreDiagnostic (savedSlot.pluginName, error));
            }

            if (! restoreGuard.finish (installed))
                restoreDiagnostics.add (I18n::format ("status.insert.recoveryCleanupFailed", {{ "plugin", savedSlot.pluginName }}));
            ++effectChainRevision;
            restoreNextEffect (std::move (restoreSlots), index + 1, generation);
        });
}

void PlayerController::synchronizeNativeEffectBypass()
{
    const auto revision = pluginStateRevision.load (std::memory_order_acquire);
    if (revision == synchronizedPluginStateRevision) return;
    synchronizedPluginStateRevision = revision;
    bool changed = false;
    for (auto& channel : console.channels)
    for (const auto& slot : channel.inserts.getSlots())
        if (slot.available)
            if (auto* plugin = audioEngine.getChannelEffectPlugin (channel.id, slot.id))
            {
               #if JUCE_MAC
                if (auto* isolated = dynamic_cast<IsolatedPluginInstance*> (plugin))
                {
                    const auto failure = isolated->getFailure();
                    if (failure.isNotEmpty())
                    {
                        if (! audioEngine.removeChannelEffectPlugin (channel.id, slot.id))
                        {
                            pluginStateRevision.fetch_add (1, std::memory_order_relaxed);
                            continue;
                        }
                        pendingPluginHostError = slot.pluginName + ": " + I18n::diagnostic (failure)
                            + I18n::tr ("status.insertBypassed");
                        channel.inserts.setAvailability (slot.id, false, pendingPluginHostError);
                        changed = true;
                        continue;
                    }
                }
               #endif
                if (auto* bypass = plugin->getBypassParameter())
                {
                    const auto bypassed = ! juce::approximatelyEqual (bypass->getValue(), 0.0f);
                    if (bypassed != slot.bypassed)
                    {
                        channel.inserts.setBypassed (slot.id, bypassed);
                        changed = true;
                    }
                }
            }
    if (changed)
    {
        ++effectChainRevision;
        ++stateRevision;
    }
}

std::vector<int> PlayerController::getAvailableEffectSlotIds (const ConsoleChannelId& id) const
{
    const auto& effectChain = console.findChannel (id)->inserts;
    std::vector<int> result;
    result.reserve (static_cast<size_t> (effectChain.size()));
    for (const auto& slot : effectChain.getSlots())
        if (slot.available && audioEngine.getChannelEffectPlugin (id, slot.id) != nullptr)
            result.push_back (slot.id);

    return result;
}

PreparedAudioFormat PlayerController::observedPresentation (const TrackItem& track, const AudioPlaybackProgress& position) const
{
    const auto found = playbackTracks.find (position.token);
    if (position.generation == playbackGeneration && found != playbackTracks.end()
        && found->second.id == track.id && found->second.observed)
        if (auto observed = found->second.observed()) return *observed;
    return expectedPresentation (track);
}

void PlayerController::recordRemotePresentation (const juce::String& occurrenceId, const PreparedAudioFormat& format)
{
    const auto index = playlist.indexOfId (occurrenceId);
    const auto* occurrence = playlist.getTrack (index);
    if (! occurrence || ! occurrence->source.isRemote() || format.frames <= 0 || format.sampleRate <= 0) return;
    // An alternate soundtrack belongs to this playback occurrence only.
    if (format.presentation && format.presentation->selection.stream >= 0) return;
    const auto* canonical = library.getTrack (occurrence->libraryId);
    const auto& previous = canonical ? *canonical : *occurrence;
    // WebDAV identifies a complete file. Catalogue streams can be shorter previews.
    const auto duration = previous.source.kind == TrackSource::Kind::webdav
        ? static_cast<double> (format.frames) / format.sampleRate : previous.durationSeconds;
    const auto recordFormat = [&] (TrackItem& track)
    {
        track.formatName = format.sourceFormatName;
        track.sampleRate = format.sampleRate;
        track.durationSeconds = duration;
        track.channelCount = format.sourceChannels;
        track.inspectedPresentation = true;
    };
    if (previous.inspectedPresentation && previous.formatName == format.sourceFormatName
        && juce::exactlyEqual (previous.durationSeconds, duration)
        && previous.channelCount == format.sourceChannels && juce::exactlyEqual (previous.sampleRate, format.sampleRate)) return;
    if (canonical)
    {
        auto updated = *canonical;
        recordFormat (updated);
        library.replaceTrack (canonical->id, updated);
        refreshQueueMetadata();
    }
    else
    {
        auto tracks = playlist.getTracks();
        recordFormat (tracks[static_cast<size_t> (index)]);
        playlist.replaceTracks (std::move (tracks));
    }
}

AudioPlaybackItem PlayerController::playbackItem (const TrackItem& track, uint64_t token,
                                                  std::function<std::optional<PreparedAudioFormat>()>* observed,
                                                  std::optional<PreparedAudioFormat> preparedFormat)
{
    AudioPlaybackItem item { track.file, token };
    item.knownDurationSeconds = track.durationSeconds;
    item.cueRange = track.cueRange;
    if (track.source.isRemote())
    {
        const auto identity = track.source.identity();
        item.trackIdentity = identity;
        const auto revision = transitionSourceRevisions.find (identity);
        item.representationIdentity = identity + "\n" + track.source.etag + "\n"
            + juce::String(track.source.sizeBytes) + ":" + juce::String(track.source.modifiedAtMs)
            + ":" + juce::String(revision == transitionSourceRevisions.end() ? uint64_t{} : revision->second);
    }
    else
        item.trackIdentity = localTrackKey (track.fileIdentity.isNotEmpty() ? track.fileIdentity : track.file.getFullPathName(),
                                            track.cueRange);
    if (track.album.trim().isNotEmpty())
        item.albumIdentity = (track.albumArtist.isNotEmpty() ? track.albumArtist : track.artist).trim().toLowerCase()
                             + "\n" + track.album.trim().toLowerCase();
    item.trackNumber = track.trackNumber;
    item.discNumber = track.discNumber;
    if (isSystemPlaybackEnabled())
    {
        if (track.source.isRemote()) item.openSystemMedia = remotePlayback.systemReference (playbackSourceFor (track));
        return item;
    }
    item.normalizationGain = normalizationGainFor (track);
    const bool prepared = track.source.isRemote()
        || ObjectAudio::needsPreparation (track.file, track.formatName, track.inspectedPresentation);
#if MOONWAKE_OBJECT_AUDIO
    if (! prepared && ! preparedFormat && track.inspectedPresentation) item.ordinaryVersion = track.fileStamp();
#endif
    if (! item.cueRange && (preparedFormat || prepared || item.ordinaryVersion))
        item.openRemote = remotePlayback.reference (playbackSourceFor (track),
            preparedFormat ? std::move (*preparedFormat) : expectedPresentation (track), observed);
    return item;
}

void PlayerController::cancelRemotePlayback (const TrackSource* preserveAddress)
{
    radioCandidate.reset();
    ++remoteRequest;
    if (preparingDefaultTarget && ! pendingDefaultTarget) pendingDefaultTarget = preparingDefaultTarget;
    preparingDefaultTarget.reset();
    retireOutputPreparation (I18n::tr ("status.playbackChangedDuringOutputPreparation"));
    remotePlayback.cancelAll (preserveAddress);
    if (sourceActions && ! preserveAddress)
    {
        sourceActions->preloadArtwork ({}, {});
        preloadPlanKey.clear();
    }
    pendingRemote.reset();
    remoteError = {};
}

void PlayerController::setRemotePlaybackResolver (RemotePlaybackService::Resolver resolver,
                                                  const std::function<bool (const TrackSource&)>& affected)
{
    remotePlayback.setResolver (std::move (resolver));
    refreshRemoteSources (affected, true);
}

void PlayerController::refreshRemoteSources (const std::function<bool (const TrackSource&)>& affected, bool representationChanged)
{
    radioExhausted = false;
    preloadPlanKey.clear();
    remotePlayback.clearPreloads (affected);
    const auto changedSource = [&] (const TrackItem& track)
    {
        return track.source.isRemote() && affected (track.source);
    };
    if (representationChanged)
    {
        std::set<juce::String> changedSources;
        for (const auto& track : playlist.getTracks())
            if (changedSource (track)) changedSources.insert (track.source.identity());
        for (const auto& identity : changedSources) ++transitionSourceRevisions[identity];
        // A provider/quality selection changes the requested representation even for dormant rows.
        // An authored format declaration remains until the provider supplies a new declaration.
        const auto reset = [] (TrackItem& record)
        {
            record.inspectedPresentation = false;
            record.formatName.clear();
            if (record.source.kind == TrackSource::Kind::webdav) record.durationSeconds = 0;
            record.sampleRate = 0;
            record.channelCount = 0;
        };
        const auto observed = [&] (const TrackItem& record)
        { return record.inspectedPresentation && changedSource (record); };
        std::vector<TrackItem> changed;
        for (const auto& record : library.getTracks())
            if (observed (record)) { changed.push_back (record); reset (changed.back()); }
        for (const auto& record : changed) library.replaceTrack (record.id, record);
        const auto& tracks = playlist.getTracks();
        if (std::any_of (tracks.begin(), tracks.end(), observed))
        {
            auto refreshed = tracks;
            for (auto& record : refreshed) if (observed (record)) reset (record);
            playlist.replaceTracks (std::move (refreshed));
            ++stateRevision;
        }
        else if (! changed.empty()) ++stateRevision;
    }

    if (isLiveInputSelected())
    {
        if (representationChanged)
        {
            const auto updateHeld = [&] (const juce::String& id, PreparedAudioFormat& expected)
            {
                if (const auto* track = playlist.getTrack (playlist.indexOfId (id)); track && affected (track->source))
                    expected = expectedPresentation (*track);
            };
            updateHeld (heldFileTrackId, heldPresentation);
            if (heldRemote) updateHeld (heldRemote->id, heldRemote->expected);
        }
        if (recoverQueueSources (changedSource)) refreshUpcomingPlayback();
        return;
    }

    std::optional<AudioEngine::ScopedPlaybackEdit> edit;
    edit.emplace (audioEngine);
    const auto progress = audioEngine.getPlaybackProgress();
    synchronizePlayback (progress, false, nullptr);
    const bool recovered = recoverQueueSources (changedSource);
    if (recovered && pendingRemote) refreshUpcomingPlayback();
    if (radioCandidate && isSystemPlaybackActive())
    {
        const auto opening = playbackTracks.find (progress.token);
        if (opening != playbackTracks.end() && opening->second.id == radioCandidate->id)
        {
            // The selected song has already ended. Replace only the pending native request.
            if (! affected (radioCandidate->source)) return;
            edit.reset();
            if (! prepareRadio (progress))
            {
                radioCandidate.reset();
                audioEngine.unload();
                playbackCoordinator.loadFailed();
                lastStatusMessage = I18n::tr ("status.endOfQueue");
            }
            ++stateRevision;
            return;
        }
    }
    const auto* current = playlist.getTrack (playlist.indexOfId (playbackCoordinator.getLoadedTrackId()));
    if (current && affected (current->source))
    {
        const auto target = *current;
        const auto position = pendingRemote ? pendingRemote->target : progress.positionSeconds;
        const auto ratio = pendingRemote && pendingRemote->ratio;
        // JUCE acknowledges stop from an audio callback. Let the callback run before stopping this occurrence.
        edit.reset();
        if (isSystemPlaybackActive())
        {
            const auto intent = playbackCoordinator.getIntent();
            if (loadTrackById (target.id, false))
            {
                if (ratio) seekToRatio (position); else seekToSeconds (position);
                if (intent == TransportIntent::playing) setPlaying (true);
            }
        }
        else prepareRemote (target, position, ratio, nullptr, representationChanged ? std::optional (expectedPresentation (target)) : std::nullopt);
        return;
    }
    if (pendingRemote) return;
    // Discard each affected factory’s captured representation when the selection changes.
    if (recovered || (radioCandidate && affected (radioCandidate->source)))
    {
        refreshUpcomingPlayback();
        return;
    }
    for (size_t index = 0; index < playbackPlan.items.size(); ++index)
    {
        if (index <= playbackSequence && (playbackPlan.repeatFrom < 0
            || index < static_cast<size_t> (playbackPlan.repeatFrom))) continue;
        const auto published = playbackTracks.find (playbackPlan.items[index].token);
        if (published != playbackTracks.end())
        {
            const auto* queued = playlist.getTrack (playlist.indexOfId (published->second.id));
            if (queued && affected (queued->source) && published->second.observed && published->second.observed())
            { refreshUpcomingPlayback(); break; }
        }
    }
}

void PlayerController::prepareRemote (TrackItem track, double target, bool ratio, const PlaylistPlaybackPlan* tail,
                                      std::optional<PreparedAudioFormat> initial)
{
    PendingRemote next;
    if (pendingRemote && pendingRemote->id == track.id) next = std::move (*pendingRemote);
    else next.expected = observedPresentation (track, audioEngine.getPlaybackProgress());
    if (initial)
    {
        next.expected = std::move (*initial);
        next.previousPresentation.reset();
        next.presentationError = {};
        next.objectMix = {};
        next.monitor = {};
    }
    else if (! pendingRemote && track.id == playbackCoordinator.getLoadedTrackId())
    {
        // Reopening the same presentation changes the reader, not the scene.
        // Keep its layout and edits through consecutive seeks, but clear levels.
        next.monitor = audioEngine.spatialMonitor();
        next.monitor.peaks.fill (0);
        if (next.expected.targetSpecific) next.objectMix = audioEngine.getObjectMix();
    }
    next.lease.reset();
    if (tail) next.tail = *tail;
    audioEngine.pause();
    preloadPlanKey.clear();
    cancelRemotePlayback (&track.source);
    audioEngine.unload();
    playbackPlan = {};
    playbackTracks.clear();
    failedPlaybackItems.clear();
    playbackGeneration = playbackSequence = 0;
    upcomingPlaybackDirty = false;
    pendingRemote = std::move (next);
    pendingRemote->id = track.id;
    pendingRemote->target = target;
    pendingRemote->ratio = ratio;
    pendingRemote->fraction = -1;
    lastStatusMessage = I18n::tr ("status.loading") + track.title;
    playbackCheckpoint.reset (track.id, getCurrentPositionSeconds());
    ++stateRevision;
    pendingRemote->lease = remotePlayback.prepare (playbackSourceFor (track), target, ratio,
        [this, alive = lifetimeFlag, request = remoteRequest, id = track.id] (RemotePlaybackService::Update update)
    {
        if (! *alive || request != remoteRequest || ! pendingRemote || isLiveInputSelected()) return;
        const auto* current = playlist.getTrack (playlist.indexOfId (id));
        if (! current) return;
        const auto title = current->title;
        const bool local = ! current->source.isRemote();
        if (! update.finished)
        {
            pendingRemote->fraction = update.fraction;
            lastStatusMessage = I18n::tr ("status.loading") + current->title + " (" + juce::String (juce::roundToInt (update.fraction * 100)) + "%)";
            return;
        }
        auto pending = std::move (*pendingRemote);
        pendingRemote.reset();
        const auto shouldPlay = playbackCoordinator.getIntent() == TransportIntent::playing;
        if (update.error.isEmpty())
        {
            const auto observed = pending.lease->format();
            if (pending.previousPresentation && pending.previousPresentation->presentation && observed.presentation
                && pending.previousPresentation->presentation->selectedStream != observed.presentation->selectedStream)
                pending.objectMix = {};
            recordRemotePresentation (id, observed);
            current = playlist.getTrack (playlist.indexOfId (id));
            auto item = playbackItem (*current, 1, nullptr, observed);
            item.openRemote = [initialReader = std::make_shared<std::shared_ptr<PreparedAudioReader>> (pending.lease),
                replay = std::move (item.openRemote)]
                (juce::AudioChannelSet layout)
            {
                if (*initialReader && (! (*initialReader)->format().targetSpecific || (*initialReader)->format().layout == layout))
                    return std::exchange (*initialReader, {});
                return replay (std::move (layout));
            };
            if (! audioEngine.loadPlaybackPlan ({ { std::move (item) }, -1 }, update.seconds))
                update.describeError = [] { return I18n::tr ("status.couldNotPrepareTheRemoteAudioOutput"); };
            else
            {
                clearQueueFailure (id);
                if (local) setLibraryTrackAvailable (id, true);
                playbackGeneration = audioEngine.getPlaybackProgress().generation;
                playbackTracks.emplace (1, PublishedTrack { id, [observed] { return observed; } });
                if (pending.selectionOrigin)
                {
                    if (pending.queueEdited || pending.tail) playlist.commitPreview();
                    else
                    {
                        playlist.previewTrack (playlist.indexOfId (*pending.selectionOrigin));
                        if (pending.retryNavigation)
                        {
                            if (! playlist.commitPlayback (id, *pending.retryNavigation)) playlist.recordPlayback (id);
                        }
                        else playlist.selectTrack (playlist.indexOfId (id));
                    }
                }
                if (! refreshUpcomingPlayback (pending.tail ? &*pending.tail : nullptr))
                    update.describeError = [] { return I18n::tr ("status.couldNotPrepareContinuousPlayback"); };
                else if (pending.objectMix.active() && observed.targetSpecific)
                {
                    // The new queue owns a fresh generation and may renumber its first item.
                    auto mix = audioEngine.getObjectMix();
                    mix.edits = pending.objectMix.edits;
                    if (! audioEngine.setObjectMix (mix))
                        update.describeError = [] { return I18n::tr ("status.couldNotRestoreTheObjectMixAtThe"); };
                }
            }
            if (update.describeError) update.error = update.describeError();
        }
        if (update.error.isNotEmpty())
        {
            if (pending.previousPresentation)
            {
                prepareRemote (*current, pending.target, pending.ratio, nullptr, *pending.previousPresentation);
                pendingRemote->objectMix = pending.objectMix;
                pendingRemote->presentationError = [reason = std::move (update.error), describe = std::move (update.describeError)]
                {
                    return I18n::tr ("status.couldNotSwitchAudioTracks") + (describe ? describe() : I18n::mediaError (reason));
                };
                return;
            }
            audioEngine.unload();
            playbackCoordinator.loadFailed();
            if (pending.selectionOrigin || (pending.restoringSession && shouldPlay))
            {
                recordQueueSkip (id, update.describeError);
                if (shouldPlay && ! pending.retryNavigation)
                {
                    pending.retryNavigation = PlaylistNavigation::manualNext;
                    if (! pending.tail && ! pending.queueEdited)
                        pending.remaining = playlist.navigationCandidates (*pending.retryNavigation);
                }
            }
            if (pending.retryNavigation)
            {
                const auto kind = *pending.retryNavigation;
                auto candidates = pending.tail ? std::move (*pending.tail)
                    : PlaylistPlaybackPlan { pending.queueEdited ? playlist.navigationCandidates (kind)
                                                                 : std::move (pending.remaining) };
                playlist.cancelPreview();
                playCandidates (kind, shouldPlay, std::move (candidates), pending.tail.has_value(),
                                std::move (pending.unavailableSources));
            }
            else playlist.cancelPreview();
            // A fallback load clears the previous transport error, even when it fails synchronously.
            if (getLoadedTrackId().isEmpty())
                reportPlaybackFailure (id, update.error, std::move (update.describeError));
        }
        else
        {
            if (shouldPlay)
            {
                stopCalibrationTestSignal();
                matchSourceRate();
                audioEngine.play();
                recordStartedOccurrence();
            }
            playbackCheckpoint.reset (id, update.seconds);
            lastStatusMessage = (shouldPlay ? I18n::tr ("status.playing") : I18n::tr ("status.loaded")) + title;
            if (pending.presentationError)
            {
                lastStatusMessage = pending.presentationError();
                setRemoteError (lastStatusMessage, std::move (pending.presentationError));
            }
        }
        ++stateRevision;
    }, toAudioChannelSet (audioEngine.getOutputLayout()), pendingRemote->expected);
}

void PlayerController::refreshRemotePreloads()
{
    if (! sourceActions || pendingRemote) return;
    const auto& config = sourceActions->view().configuration;
    std::vector<TrackSource> targets;
    std::vector<TrackItem> covers;
    if (! isLiveInputSelected() && playbackCoordinator.getLoadedTrackId().isNotEmpty())
    {
        const auto queue = publishedQueueFrom (playbackSequence);
        const auto count = juce::jmin (queue.navigation.trackIds.size(), static_cast<size_t> (config.preloadTracks + 1));
        for (size_t i = 0; i < count; ++i)
        {
            if (i == 0 && ! config.cacheCurrentTrack) continue;
            if (const auto* track = playlist.getTrack (playlist.indexOfId (queue.navigation.trackIds[i])))
            {
                if (track->source.isRemote()) targets.push_back (playbackSourceFor (*track));
                if (i > 0) covers.push_back (*track);
            }
        }
        if (radioCandidate && config.preloadTracks > 0)
        {
            if (radioCandidate->source.isRemote()) targets.push_back (playbackSourceFor (*radioCandidate));
            covers.push_back (*radioCandidate);
        }
    }
    juce::String key = juce::String (config.cacheCurrentTrack ? 1 : 0) + ":" + juce::String (config.preloadTracks);
    for (const auto& source : targets) key += "\n" + source.identity() + "\n" + source.etag + "\n" + juce::String (source.sizeBytes);
    for (const auto& track : covers) key += "\n" + track.id + "\n" + track.artworkCacheKey + "\n" + track.artworkUrl;
    if (key == preloadPlanKey) return;
    preloadPlanKey = key;
    remotePlayback.setPreloadTargets (std::move (targets));
    sourceActions->preloadArtwork (covers, getLoadedTrackId());
}
