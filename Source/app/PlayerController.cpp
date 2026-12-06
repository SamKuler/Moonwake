#include "PlayerController.h"
#include <set>
#include "audio/ObjectAudioReader.h"

#include "app/ProductPaths.h"
#include "plugins/PluginControlScope.h"

#include <algorithm>
#include <cmath>

namespace
{
thread_local const PlayerController* synchronousPluginStateCaptureOwner =
    nullptr;

class ScopedSynchronousPluginStateCapture final
{
public:
    explicit ScopedSynchronousPluginStateCapture (
        const PlayerController* owner)
        : previousOwner (synchronousPluginStateCaptureOwner)
    {
        synchronousPluginStateCaptureOwner = owner;
    }

    ~ScopedSynchronousPluginStateCapture()
    {
        synchronousPluginStateCaptureOwner = previousOwner;
    }

private:
    const PlayerController* previousOwner = nullptr;
};
} // namespace

namespace
{
bool needsPreparedPcm (const TrackItem& track)
{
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
        ? "Ready" : "Audio device error: " + audioInitialisationError;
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
        ? "Ready" : "Audio device error: " + audioInitialisationError;
}

PlayerController::~PlayerController()
{
    lifetimeFlag->store (false);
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

    for (const auto& file : files)
    {
        if (playlist.containsFile (file))
        {
            skippedFiles.add (file.getFileName() + " (already in queue)");
            continue;
        }

        auto metadata = metadataReader.read (file);
        if (! metadata.ok)
        {
            skippedFiles.add (file.getFileName() + " (" + metadata.error + ")");
            continue;
        }

        prepared.push_back (std::move (metadata));
    }

    auto message = addPreparedTracks (std::move (prepared));

    if (! skippedFiles.isEmpty())
        message += " Skipped: " + skippedFiles.joinIntoString (", ");
    lastStatusMessage = message;
    return lastStatusMessage;
}

juce::String PlayerController::selectAudioInput (const juce::String& id)
{
    if (id == selectedAudioInput.id) return {};
    if (id.isEmpty())
    {
        returnToMusicLibrary (true);
        lastStatusMessage = "Music library selected.";
        return {};
    }
    const auto inputs = getAudioInputDevices();
    const auto found = std::find_if (inputs.begin(), inputs.end(),
                                    [&id] (const auto& input) { return input.id == id; });
    if (found == inputs.end())
    {
        lastStatusMessage = "The selected audio input is unavailable. Refresh Audio settings and choose an input.";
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
    if (const auto error = audioEngine.selectLiveInput (true); error.isNotEmpty())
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
    lastStatusMessage = selectedAudioInput.name + " selected. Press Play to start listening.";
    ++stateRevision;
    return {};
}

void PlayerController::returnToMusicLibrary (bool restoreIntent)
{
    if (! isLiveInputSelected()) return;
    if (const auto error = audioEngine.selectLiveInput (false); error.isNotEmpty())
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

bool PlayerController::selectTrack (int index)
{
    synchronizePlayback();
    const auto* track = playlist.getTrack (index);
    if (track == nullptr) return false;
    const auto id = track->id;
    if (id == playbackCoordinator.getLoadedTrackId())
    {
        returnToMusicLibrary (true);
        return true;
    }
    const auto shouldPlay = (isLiveInputSelected() ? heldFileIntent : playbackCoordinator.getIntent())
        == TransportIntent::playing;
    return loadTrackById (id, shouldPlay);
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
            const auto error = audioEngine.startLiveInput (selectedAudioInput.id);
            reportedLiveInputError = error;
            pendingLiveInputError = error;
            lastStatusMessage = error.isNotEmpty() ? error : (audioEngine.getLiveInputStatus().waitingForInput
                ? "Starting " : "Listening to ") + selectedAudioInput.name;
            ++stateRevision;
            return error.isEmpty();
        }
        audioEngine.stopLiveInput();
        lastStatusMessage = "Live input stopped.";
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
        lastStatusMessage = "Add and select an audio file first.";
        return false;
    }
    if (shouldPlay && playbackCoordinator.getLoadedTrackId() != getSelectedTrackId())
    {
        if (loadTrackById (getSelectedTrackId(), true)) return true;
        return navigatePlayback (PlaylistNavigation::manualNext, true);
    }
    if ((playbackCoordinator.getIntent() == TransportIntent::playing) == shouldPlay)
        return true;
    if (! execute (playbackCoordinator.togglePlay (getSelectedTrackId()))) return false;
    playbackCheckpoint.reset (getSelectedTrackId(), audioEngine.getCurrentPositionSeconds());
    ++stateRevision;
    lastStatusMessage = playbackCoordinator.getIntent() == TransportIntent::playing
        ? "Playing " + playlist.getSelectedTrack()->title : "Paused.";
    return true;
}

bool PlayerController::nextTrack()
{
    if (isLiveInputSelected()) return false;
    synchronizePlayback();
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
        lastStatusMessage = "Restarted current track.";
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
    if (error.isEmpty()) std::swap (error, pendingDefaultOutputError);
    if (error.isEmpty()) std::swap (error, pendingLiveInputError);
    if (error.isNotEmpty()) lastStatusMessage = error;
    return error;
}

bool PlayerController::handlePlaybackReadError()
{
    if (isLiveInputSelected()) return false;
    if (! audioEngine.hasReadError()) return false;
    audioEngine.pause();
    synchronizePlayback (audioEngine.getPlaybackProgress(), false, nullptr);
    const auto id = playbackCoordinator.getLoadedTrackId();
    const auto shouldPlay = playbackCoordinator.getIntent() == TransportIntent::playing;
    const auto* failedTrack = playlist.getTrack (playlist.indexOfId (id));
    const bool systemFailure = isSystemPlaybackActive();
    const auto playbackFailure = systemFailure ? audioEngine.getPlaybackReadError()
        : failedTrack && usesPreparedPlayback (*failedTrack) ? remoteError : juce::String();
    if (systemFailure)
    {
        playbackCheckpoint.reset (id, audioEngine.getCurrentPositionSeconds());
        audioEngine.unload();
        playbackCoordinator.loadFailed();
        upcomingPlaybackDirty = false;
        remoteError = lastStatusMessage = playbackFailure;
        ++stateRevision;
        return true;
    }
    setLibraryTrackAvailable (id, false);
    playbackCheckpoint.reset (id, audioEngine.getCurrentPositionSeconds());
    audioEngine.unload();
    upcomingPlaybackDirty = false;
    playbackCoordinator.loadFailed();
    ++stateRevision;
    if (shouldPlay && navigatePlayback (PlaylistNavigation::manualNext, true))
    {
        if (playbackFailure.isNotEmpty()) lastStatusMessage = playbackFailure + " " + lastStatusMessage;
        return true;
    }
    lastStatusMessage = playbackFailure.isNotEmpty() ? playbackFailure : "Could not read the audio file. No playable track remains.";
    return true;
}

bool PlayerController::navigatePlayback (PlaylistNavigation kind, bool shouldPlay)
{
    if (kind == PlaylistNavigation::manualNext && playlist.getRepeatMode() != RepeatMode::one
        && playbackCoordinator.getLoadedTrackId().isNotEmpty() && ! playbackPlan.items.empty())
    {
        const auto upcoming = publishedQueueFrom (playbackSequence + 1);
        for (size_t i = 0; i < upcoming.navigation.trackIds.size(); ++i)
        {
            const auto tail = publishedQueueFrom (upcoming.sequences[i]);
            if (loadTrackById (upcoming.navigation.trackIds[i], shouldPlay, {}, &tail.navigation))
            {
                if (pendingRemote)
                {
                    pendingRemote->retryNavigation = kind;
                    pendingRemote->remaining.assign (std::next (upcoming.navigation.trackIds.begin(), static_cast<ptrdiff_t> (i + 1)),
                                                     upcoming.navigation.trackIds.end());
                }
                return true;
            }
        }
        lastStatusMessage = "No next playable track.";
        return false;
    }
    auto candidates = playlist.navigationCandidates (kind);
    if (pendingRemote && kind == PlaylistNavigation::manualNext && playlist.getRepeatMode() != RepeatMode::one)
        std::erase (candidates, pendingRemote->id);
    int skipped = 0;
    for (auto it = candidates.begin(); it != candidates.end(); ++it)
    {
        if (loadTrackById (*it, shouldPlay, kind))
        {
            if (pendingRemote)
            {
                pendingRemote->retryNavigation = kind;
                pendingRemote->remaining.assign (std::next (it), candidates.end());
            }
            if (skipped > 0)
                lastStatusMessage += " Skipped " + juce::String (skipped) + " unavailable tracks.";
            return true;
        }
        ++skipped;
    }
    lastStatusMessage = skipped > 0
        ? "Skipped " + juce::String (skipped) + " unavailable tracks. No playable track remains."
        : (kind == PlaylistNavigation::previous ? "No previous track." : "No next track.");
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
    std::unordered_set<std::string> queuedIds;
    for (const auto& track : playlist.getTracks()) queuedIds.insert (track.id.toStdString());
    for (auto cursor = sequence; cursor < end; ++cursor)
    {
        const auto index = cursor < size ? cursor : loopStart + (cursor - size) % (size - loopStart);
        const auto token = playbackPlan.items[static_cast<size_t> (index)].token;
        if (const auto failed = failedPlaybackItems.find (token);
            failed != failedPlaybackItems.end() && cursor >= failed->second) continue;
        const auto found = playbackTracks.find (token);
        if (found == playbackTracks.end() || ! queuedIds.contains (found->second.id.toStdString())) continue;
        if (repeats && cursor >= loopStart && result.navigation.repeatFrom < 0)
            result.navigation.repeatFrom = static_cast<int> (result.navigation.trackIds.size());
        result.navigation.trackIds.push_back (found->second.id);
        result.sequences.push_back (cursor);
    }
    return result;
}

std::vector<PlaybackQueueEntry> PlayerController::getPlaybackQueue() const
{
    const bool pending = playbackCoordinator.getLoadedTrackId().isEmpty() || playbackPlan.items.empty();
    const auto published = pending ? PublishedQueue {} : publishedQueueFrom (playbackSequence);
    const auto navigation = pending ? playlist.continuousPlaybackPlan() : published.navigation;
    std::unordered_map<std::string, const TrackItem*> tracks;
    for (const auto& track : playlist.getTracks()) tracks.emplace (track.id.toStdString(), &track);
    std::unordered_set<std::string> visibleOccurrences;
    std::vector<PlaybackQueueEntry> result;
    for (size_t i = 0; i < navigation.trackIds.size(); ++i)
    {
        const auto id = navigation.trackIds[i].toStdString();
        const auto track = tracks.find (id);
        if (track == tracks.end()) continue;
        const bool alreadyVisible = ! visibleOccurrences.insert (id).second;
        // The engine includes a full repeat cycle after the current tail; the queue shows each occurrence once.
        if (navigation.repeatFrom >= 0 && i >= static_cast<size_t> (navigation.repeatFrom) && alreadyVisible) continue;
        result.push_back ({ *track->second,
            pending ? "pending:" + juce::String (i) + ":" + track->second->id
                    : juce::String (playbackGeneration) + ":" + juce::String (published.sequences[i]),
            ! pending && published.sequences[i] == playbackSequence });
    }
    return result;
}

bool PlayerController::refreshUpcomingPlayback (const PlaylistPlaybackPlan* publishedTail)
{
    if (pendingRemote)
    {
        pendingRemote->queueEdited = true;
        pendingRemote->tail.reset();
        return true;
    }
    if (isLiveInputSelected())
    {
        if (heldRemote) { heldRemote->tail.reset(); heldRemote->queueEdited = true; }
        upcomingPlaybackDirty = true;
        return true;
    }
    upcomingPlaybackDirty = false;
    const auto expected = audioEngine.getPlaybackProgress();
    synchronizePlayback (expected, true, nullptr);
    const auto currentId = playbackCoordinator.getLoadedTrackId();
    const auto* current = playlist.getTrack (playlist.indexOfId (currentId));
    if (current == nullptr)
        return true;
    const auto currentToken = expected.token;
    AudioPlaybackPlan nextPlan;
    std::unordered_map<uint64_t, PublishedTrack> ids;
    nextPlan.items.push_back (playbackItem (*current, currentToken));
    const auto prior = playbackTracks.find (currentToken);
    ids.emplace (currentToken, PublishedTrack { currentId,
        prior != playbackTracks.end() && prior->second.id == currentId ? prior->second.observed : nullptr });
    const auto navigation = publishedTail != nullptr ? *publishedTail : playlist.continuousPlaybackPlan();
    if (navigation.trackIds.size() > 1)
    {
        std::unordered_map<std::string, const TrackItem*> tracks;
        for (const auto& track : playlist.getTracks()) tracks.emplace (track.id.toStdString(), &track);
        uint64_t token = 1;
        for (size_t index = 1; index < navigation.trackIds.size(); ++index)
        {
            const auto& id = navigation.trackIds[index];
            const auto found = tracks.find (id.toStdString());
            if (found == tracks.end()) continue;
            if (token == currentToken) ++token;
            PublishedTrack published { id, {} };
            nextPlan.items.push_back (playbackItem (*found->second, token, &published.observed));
            ids.emplace (token++, std::move (published));
        }
    }
    nextPlan.repeatFrom = navigation.repeatFrom;
    std::vector<AudioPlaybackItem> upcoming (nextPlan.items.begin() + 1, nextPlan.items.end());
    if (! audioEngine.setUpcomingPlayback (std::move (upcoming), nextPlan.repeatFrom, expected))
    {
        const auto latest = audioEngine.getPlaybackProgress();
        if (latest.generation != expected.generation || latest.sequence != expected.sequence
            || latest.token != expected.token)
        {
            synchronizePlayback (latest, false, nullptr);
            upcomingPlaybackDirty = playbackCoordinator.getLoadedTrackId().isNotEmpty();
            return true;
        }
        lastStatusMessage = "Could not prepare continuous playback.";
        return false;
    }
    playbackPlan = std::move (nextPlan);
    playbackTracks = std::move (ids);
    const auto progress = audioEngine.getPlaybackProgress();
    playbackGeneration = progress.generation;
    playbackSequence = 0;
    failedPlaybackItems.clear();
    preloadPlanKey.clear();
    refreshRemotePreloads();
    // A new tail can extend an exhausted queue. Fresh loads start only after
    // the caller has committed its selection and stopped calibration.
    if (expected.finished && playbackCoordinator.getIntent() == TransportIntent::playing)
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
            : "Output device set to " + audioEngine.getCurrentAudioDeviceName() + ".";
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
            retireOutputPreparation ("The system default changed during output preparation.");
        }
    }
    if (pendingDefaultTarget && ! pendingRemote && ! restoringEffects
        && ! layoutPreparation)
    {
        const auto nextDefault = std::exchange (pendingDefaultTarget, {});
        if (nextDefault->isEmpty())
        {
            lastStatusMessage = pendingDefaultOutputError = "The system default audio output is unavailable.";
            ++stateRevision;
            ++outputConfigurationRevision;
        }
        else
        {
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
                pendingLiveInputError = status.error;
            }
            ++stateRevision;
            return true;
        }
        return outputChanged;
    }
    const auto changed = synchronizePlayback (audioEngine.getPlaybackProgress(), finishQueue, preparationFailed);
    if (changed || preloadPlanKey.isEmpty()) refreshRemotePreloads();
    if (upcomingPlaybackDirty) return refreshUpcomingPlayback() || changed || outputChanged;
    return changed || outputChanged;
}

bool PlayerController::synchronizePlayback (const AudioPlaybackProgress& progress, bool finishQueue,
                                             bool* preparationFailed)
{
    if (preparationFailed != nullptr) *preparationFailed = false;
    if (isLiveInputSelected() || pendingRemote) return false;
    bool changed = false;
    if (progress.generation == playbackGeneration)
        if (const auto found = playbackTracks.find (progress.token);
            found != playbackTracks.end() && playlist.indexOfId (found->second.id) < 0)
        {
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
    juce::StringArray failures;
    for (const auto& failure : audioEngine.drainPreparationFailures())
    {
        if (failure.generation != playbackGeneration) continue;
        if (preparationFailed != nullptr) *preparationFailed = true;
        const auto firstUnplayed = failure.sequence + (failure.hadBufferedAudio ? 1u : 0u);
        const auto [position, inserted] = failedPlaybackItems.emplace (failure.token, firstUnplayed);
        if (inserted || firstUnplayed < position->second)
        {
            position->second = firstUnplayed;
            ++playbackFailureRevision;
        }
        if (const auto found = playbackTracks.find (failure.token); found != playbackTracks.end())
        {
            setLibraryTrackAvailable (found->second.id, false);
            if (const auto* track = playlist.getTrack (playlist.indexOfId (found->second.id)); track && usesPreparedPlayback (*track))
                remoteError = failure.error;
            failures.add (failure.error);
        }
        changed = true;
    }
    if (progress.generation == playbackGeneration && ! playbackPlan.items.empty())
    {
        while (playbackSequence < progress.sequence)
        {
            const auto sequence = ++playbackSequence;
            auto index = sequence;
            if (index >= playbackPlan.items.size())
            {
                if (playbackPlan.repeatFrom < 0) break;
                const auto loopStart = static_cast<uint64_t> (playbackPlan.repeatFrom);
                index = loopStart + (index - playbackPlan.items.size())
                    % (playbackPlan.items.size() - loopStart);
            }
            const auto token = playbackPlan.items[static_cast<size_t> (index)].token;
            if (const auto failure = failedPlaybackItems.find (token);
                failure != failedPlaybackItems.end() && sequence >= failure->second)
                continue;
            const auto found = playbackTracks.find (token);
            if (found == playbackTracks.end()) continue;
            if (! playlist.recordPlayback (found->second.id)) continue;
            playbackCoordinator.trackStarted (found->second.id, playbackCoordinator.getIntent());
            lastPlayedOccurrence.clear();
            if (! isSystemPlaybackActive()) recordStartedOccurrence();
            if (found->second.observed)
                if (auto observed = found->second.observed()) recordRemotePresentation (found->second.id, *observed);
            audioEngine.resetLoudnessComparison();
            ++stateRevision;
            changed = true;
        }
        if (isSystemPlaybackActive() && audioEngine.isPlaying() && ! progress.buffering && ! progress.readError)
            recordStartedOccurrence();
        if (changed)
        {
            playbackCheckpoint.reset (playbackCoordinator.getLoadedTrackId(), progress.positionSeconds);
            if (const auto* track = playlist.getSelectedTrack())
                lastStatusMessage = (playbackCoordinator.getIntent() == TransportIntent::playing
                                         ? "Playing " : "Loaded ") + track->title;
        }
        if (finishQueue && progress.finished && ! progress.readError
            && playbackCoordinator.getIntent() == TransportIntent::playing)
        {
            execute (playbackCoordinator.playbackFinished ({}));
            ++stateRevision;
            changed = true;
            lastStatusMessage = "End of queue.";
        }
    }
    if (! failures.isEmpty())
    {
        ++stateRevision;
        lastStatusMessage = "Skipped unavailable audio: " + failures.joinIntoString (" ");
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
    std::vector<juce::String> ids;
    for (const auto& track : playlist.getTracks()) ids.push_back (track.id);
    removeCollectionEntries ("queue", ids);
    lastStatusMessage = "Queue cleared.";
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
        lastStatusMessage = "The playing song changed before seeking.";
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
        lastStatusMessage = length <= 0.0 ? "No seekable audio is loaded."
                                         : "The requested playback position is invalid.";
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
    if (! live && id.isNotEmpty() && playlist.indexOfId (id) >= 0)
    {
        if (! loadTrackById (id, false, {}, nullptr, position)) return false;
        if (intent == TransportIntent::playing) setPlaying (true);
    }
    lastStatusMessage = enabled ? "System playback enabled. Moonwake audio processing is bypassed for music playback."
                                : "Processed playback enabled.";
    return true;
}

void PlayerController::setVolume (double volume)
{
    if (juce::approximatelyEqual (audioEngine.getGain(), volume))
        return;
    audioEngine.setGain (volume);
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

bool PlayerController::setOutputChannelMix (juce::AudioChannelSet::ChannelType channel,
                                           float gain, bool muted, bool solo)
{
    if (restoringEffects)
    {
        lastStatusMessage = "Wait for the effect chain operation to finish.";
        return false;
    }

    const OutputChannelMix requested { channel, gain, muted, solo };
    const auto previous = audioEngine.getOutputChannelMix();
    if (std::find (previous.begin(), previous.end(), requested) != previous.end())
        return true;
    if (! audioEngine.setOutputChannelMix (channel, gain, muted, solo))
    {
        lastStatusMessage = "Choose a supported output channel and a finite gain between 0 and 2.";
        return false;
    }
    ++stateRevision;
    ++outputConfigurationRevision;
    return true;
}

void PlayerController::resetOutputChannelMix()
{
    if (restoringEffects)
    {
        lastStatusMessage = "Wait for the effect chain operation to finish.";
        return;
    }

    const auto previous = audioEngine.getOutputChannelMix();
    if (std::none_of (previous.begin(), previous.end(), [] (const auto& mix)
        { return mix != OutputChannelMix { mix.channel }; }))
        return;
    audioEngine.resetOutputChannelMix();
    ++stateRevision;
    ++outputConfigurationRevision;
}

juce::String PlayerController::setOutputLayout (OutputLayout layout)
{
    if (restoringEffects)
    {
        lastStatusMessage = "Wait for the effect chain operation to finish.";
        return lastStatusMessage;
    }

    for (const auto& slot : effectChain.getSlots())
    {
        juce::String error;
        if (! validateEffectScope (slot.scope, toAudioChannelSet (layout), error))
        {
            lastStatusMessage = slot.pluginName + ": " + error;
            return lastStatusMessage;
        }
    }
    if (layout == audioEngine.getOutputLayout())
    {
        retireOutputPreparation ("The output preparation was superseded.");
        return applyOutputLayout (layout, {});
    }
    return prepareOutputChange (layout, [this, layout] (auto reader) { return applyOutputLayout (layout, std::move (reader)); });
}

juce::String PlayerController::prepareOutputChange (OutputLayout layout, PreparedOutputChange apply, std::function<void (juce::String)> onFailure, bool prefillCurrent)
{
    retireOutputPreparation ("The output preparation was superseded.");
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
        lastStatusMessage = "Preparing " + toString (layout) + " playback.";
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
    if (error.isNotEmpty())
    {
        lastStatusMessage = error;
        retireOutputPreparation (std::move (error));
        ++stateRevision;
        return;
    }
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
    if (status == PreparedRead::failed)
    {
        lastStatusMessage = layoutPreparation->error();
        retireOutputPreparation (lastStatusMessage);
        ++stateRevision;
        return;
    }
    AudioEngine::ScopedPlaybackEdit edit (audioEngine);
    if (! matches (audioEngine.getPlaybackProgress())) { edit.release(); restart(); return; }
    edit.releaseWhenDeviceDetaches();
    outputPreparationFailed = {};
    apply (std::move (layoutPreparation));
}

juce::String PlayerController::applyOutputLayout (OutputLayout layout, std::shared_ptr<PreparedAudioReader> replacement)
{
    juce::String routingWarning;
    const auto error = audioEngine.setOutputLayout (layout, audioDevicePreferences.outputRoutes, &routingWarning,
                                                     std::move (replacement));
    lastStatusMessage = error.isNotEmpty()
                            ? error
                            : routingWarning.isNotEmpty() ? routingWarning
                            : "Output layout set to " + toString (audioEngine.getOutputLayout()) + ".";
    if (error.isEmpty())
    {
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
        lastStatusMessage = "Wait for the effect chain operation to finish.";
        return lastStatusMessage;
    }

    pendingDefaultTarget.reset();
    preparingDefaultTarget.reset();
    return prepareOutputChange (audioEngine.getOutputLayout(), [this, deviceName] (auto reader)
    {
        juce::String routingWarning;
        const auto error = audioEngine.selectOutputDevice (deviceName, audioDevicePreferences.outputRoutes, &routingWarning, std::move (reader));
        lastStatusMessage = error.isNotEmpty()
                                ? error
                                : routingWarning.isNotEmpty() ? routingWarning
                                : audioEngine.isSystemPlaybackDeviceChangePending() ? juce::String::fromUTF8 ("Changing output device…")
                                : "Output device set to " + audioEngine.getCurrentAudioDeviceName() + ".";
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
    if (restoringEffects) return lastStatusMessage = "Wait for the effect chain operation to finish.";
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
        ? juce::String::fromUTF8 ("Changing output device…") : "Following system default output: " + audioEngine.getCurrentAudioDeviceName() + ".";
    return result;
}

juce::String PlayerController::setOutputRouting (const std::vector<int>& routing)
{
    if (restoringEffects)
    {
        lastStatusMessage = "Wait for the effect chain operation to finish.";
        return lastStatusMessage;
    }

    const auto error = audioEngine.setOutputRouting (routing);
    if (error.isNotEmpty()) return lastStatusMessage = error;
    rememberOutputRouting();
    ++stateRevision;
    ++outputConfigurationRevision;
    lastStatusMessage = "Output routing updated.";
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
        lastStatusMessage = "Wait for the effect chain operation to finish.";
        return lastStatusMessage;
    }

    return prepareOutputChange (audioEngine.getOutputLayout(), [this, sampleRate] (auto reader)
    {
        return applySampleRate (sampleRate, std::move (reader));
    });
}

juce::String PlayerController::applySampleRate (double sampleRate, std::shared_ptr<PreparedAudioReader> reader)
{
    const auto error = audioEngine.setSampleRate (sampleRate, std::move (reader));
    lastStatusMessage = error.isNotEmpty()
                            ? error
                            : "Sample rate set to "
                                + juce::String (sampleRate, 0) + " Hz.";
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
        lastStatusMessage = "Wait for the effect chain operation to finish.";
        return lastStatusMessage;
    }

    const auto error = audioEngine.setBufferSize (bufferSize);
    lastStatusMessage = error.isNotEmpty()
                            ? error
                            : "Buffer size set to "
                                + juce::String (bufferSize) + " samples.";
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
    const auto layout = audioEngine.getOutputLayout();
    auto& routes = audioDevicePreferences.outputRoutes;
    const auto found = std::find_if (routes.begin(), routes.end(), [&] (const auto& route)
    {
        return route.deviceIdentifier == device.currentDeviceIdentifier && route.layout == layout;
    });
    AudioOutputRoute route { device.currentDeviceIdentifier, layout, device.outputRouting };
    if (found == routes.end()) routes.push_back (std::move (route));
    else *found = std::move (route);
}

void PlayerController::rememberAudioDeviceSettings()
{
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
            return "Could not restore output device " + preferences.outputDeviceName
                + ". Using " + audioEngine.getCurrentAudioDeviceName() + ". " + error;
    }
    if (preferences.sampleRate > 0.0)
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

void PlayerController::setSystemDarkAppearance (bool dark)
{
    systemDarkAppearance = dark;
    if (appearanceMode == AppearanceMode::system) setAppearanceMode (appearanceMode);
}

void PlayerController::setArtworkStyle (ArtworkStyle style)
{
    if (artworkStyle == style) return;
    artworkStyle = style;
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
    lastStatusMessage = started ? "Plug-in scan started." : "Could not start plug-in scan.";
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
        lastStatusMessage = "Finish or cancel the current scan before changing folders.";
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
    const auto plugins = getInsertEffectPlugins();
    const auto selected = std::find_if (plugins.begin(), plugins.end(), [&] (const auto& plugin)
        { return plugin.createIdentifierString() == identifier; });
    if (selected == plugins.end())
    {
        callback (false, identifier.isEmpty() ? "No plug-in selected."
            : "The selected plug-in is no longer available for insertion.");
        return;
    }

    if (restoringEffects)
    {
        callback (false, "Wait for the saved effect chain to finish restoring.");
        return;
    }

    juce::String scopeError;
    if (! validateEffectScope (scope, toAudioChannelSet (audioEngine.getOutputLayout()), scopeError))
    {
        callback (false, scopeError);
        return;
    }
    const auto description = *selected;
    const auto alive = lifetimeFlag;
    const auto generation = effectRestoreGeneration;
    pluginManager.createPluginInstanceAsync (
        description,
        44100.0,
        512,
        [this, alive, generation, description, requestedScope = std::move (scope), completion = std::move (callback)]
        (std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String& creationError) mutable
        {
            if (! alive->load())
                return;

            if (generation != effectRestoreGeneration)
            {
                completion (false, "The session changed before the plug-in was ready.");
                return;
            }
            if (restoringEffects)
            {
                completion (false, "Wait for the saved effect chain to finish restoring.");
                return;
            }
            if (! pluginManager.getFormatPreferences().allows (description.pluginFormatName))
            {
                completion (false, "This plug-in format was disabled before the plug-in was ready.");
                return;
            }
            if (plugin == nullptr)
            {
                completion (false,
                            creationError.isNotEmpty() ? creationError
                                                       : "The selected plug-in could not be instantiated.");
                return;
            }

            auto updatedChain = effectChain;
            const auto slotId = updatedChain.addSlot (description.name,
                                                       description.createIdentifierString(),
                                                       description.pluginFormatName, requestedScope);
            juce::String graphError;
            if (! audioEngine.addEffectPlugin (slotId, std::move (plugin), graphError, requestedScope))
            {
                lastStatusMessage = graphError;
                completion (false, graphError);
                return;
            }

            effectChain = std::move (updatedChain);
            if (auto* livePlugin = audioEngine.getEffectPlugin (slotId)) livePlugin->addListener (this);
            ++effectChainRevision;
            ++stateRevision;
            pluginStateRevision.fetch_add (1, std::memory_order_relaxed);
            synchronizeNativeEffectBypass();
            lastStatusMessage = "Inserted " + description.name + ".";
            completion (true, lastStatusMessage);
        });
}

bool PlayerController::removeEffectAtIndex (int effectIndex)
{
    const auto* slot = effectChain.getSlot (effectIndex);
    if (slot == nullptr)
        return false;

    const auto slotId = slot->id;
    if (slot->available)
    {
        if (! audioEngine.beginEffectStateCapture())
        {
            lastStatusMessage =
                "Timed out while preparing the effect for removal.";
            return false;
        }

        struct CaptureScope
        {
            AudioEngine& engine;
            ~CaptureScope() { engine.endEffectStateCapture(); }
        } captureScope { audioEngine };

        if (! audioEngine.removeEffectPlugin (slotId))
        {
            lastStatusMessage = "Could not remove the effect from the audio graph.";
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
    if (effectChain.getSlot (fromIndex) == nullptr || effectChain.getSlot (toIndex) == nullptr)
        return false;

    if (! effectChain.moveSlot (fromIndex, toIndex))
        return false;

    if (! audioEngine.setEffectPluginOrder (getAvailableEffectSlotIds()))
    {
        static_cast<void> (effectChain.moveSlot (toIndex, fromIndex));
        lastStatusMessage = "Could not reorder the effects in the audio graph.";
        return false;
    }

    ++effectChainRevision;
    ++stateRevision;
    return true;
}

bool PlayerController::setEffectBypassedAtIndex (int effectIndex, bool shouldBypass)
{
    const auto* slot = effectChain.getSlot (effectIndex);
    if (slot == nullptr)
        return false;

    if (slot->available && ! audioEngine.setEffectBypassed (slot->id, shouldBypass))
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
    lastStatusMessage = "Effect tails cleared.";
    return true;
}

bool PlayerController::setEffectScopeAtIndex (int effectIndex, const EffectScope& scope)
{
    if (restoringEffects)
    {
        lastStatusMessage = "Wait for the saved effect chain to finish restoring.";
        return false;
    }
    const auto* slot = effectChain.getSlot (effectIndex);
    if (slot == nullptr)
    {
        lastStatusMessage = "No effect selected.";
        return false;
    }
    if (! validateEffectScope (scope, toAudioChannelSet (audioEngine.getOutputLayout()), lastStatusMessage))
        return false;
    if (scope == slot->scope)
        return true;
    if (slot->available && ! audioEngine.setEffectScope (slot->id, scope, lastStatusMessage))
        return false;
    effectChain.getSlotById (slot->id)->scope = scope;
    ++effectChainRevision;
    ++stateRevision;
    lastStatusMessage = "Effect channel scope updated.";
    return true;
}

bool PlayerController::saveState (const juce::File& stateFile, const juce::File& pluginListFile)
{
    if (! pluginManager.cancelAndWaitForScan())
    {
        lastStatusMessage = "Timed out while stopping the plug-in scan; state was not saved.";
        return false;
    }

    // Explicit saves include the latest plug-in state, including during shutdown.
    if (isPlaying())
        static_cast<void> (setPlaying (false));
    juce::String stateError;
    PlayerAppState snapshot;
    const auto stateCaptured = captureStateSnapshot (snapshot, stateError);
    const auto artworkReferences = stateCaptured ? retainArtworkForStateSave (snapshot) : juce::StringArray {};
    const auto stateSaved = stateCaptured
                         && AppStateStore::writeAtomically (
                                snapshot, stateFile, stateError);
    if (stateSaved) acknowledgeSavedArtwork (artworkReferences);
    juce::String pluginError;
    const auto pluginCacheSaved = pluginManager.writeKnownPluginCacheAtomically (pluginListFile, pluginError);

    juce::StringArray failures;
    if (! stateSaved)
        failures.add ("Application state: " + stateError);
    if (! pluginCacheSaved)
        failures.add ("Plug-in cache: " + pluginError);

    if (! failures.isEmpty())
    {
        lastStatusMessage = "Could not save Moonwake data:\n"
                          + failures.joinIntoString ("\n");
        return false;
    }

    lastStatusMessage = "Application state and plug-in cache saved.";
    return true;
}

bool PlayerController::loadState (const juce::File& stateFile, const juce::File& pluginListFile)
{
    return applyPreparedState (StateRestoreService::prepare (
        stateFile, pluginListFile, artworkStore.root()));
}

bool PlayerController::applyPreparedState (StateRestoreResult result)
{
    if (result.cancelled)
    {
        lastStatusMessage = "Session restore cancelled.";
        return false;
    }

    if (result.presetFile != juce::File {}) presetFile = result.presetFile;
    if (result.presets) presetLibrary = std::move (*result.presets);

    const auto failed = result.errorMessage.isNotEmpty();
    restoreDiagnostics = std::move (result.warnings);
    if (failed)
        restoreDiagnostics.add (std::move (result.errorMessage));
    if (result.pluginCache != nullptr)
        pluginManager.restoreKnownPluginsFromXml (*result.pluginCache);
    if (! result.state || failed)
    {
        if (! restoreDiagnostics.isEmpty())
            lastStatusMessage = restoreDiagnostics.joinIntoString (" ");
        return ! failed;
    }

    auto artworkCandidates = result.savedArtworkReferences;
    for (const auto& track : library.getTracks()) artworkCandidates.add (track.artworkCacheKey);
    for (const auto& track : playlist.getTracks()) artworkCandidates.add (track.artworkCacheKey);
    for (const auto& saved : library.getPlaylists()) artworkCandidates.add (saved.artworkCacheKey);
    if (! restoreStateSnapshot (std::move (*result.state)))
    {
        if (! restoreDiagnostics.isEmpty())
            lastStatusMessage += " " + restoreDiagnostics.joinIntoString (" ");
        return false;
    }
    if (result.preparedArtwork != nullptr) result.preparedArtwork->keys.clear();
    for (const auto& key : result.savedArtworkReferences)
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
    return effectChain;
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
        lastStatusMessage = "Finish or cancel the current scan before changing plug-in formats.";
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
    const auto* slot = effectChain.getSlot (effectIndex);
    return slot != nullptr && slot->available ? audioEngine.getEffectPlugin (slot->id) : nullptr;
}

uint64_t PlayerController::getEffectChainRevision() const
{
    return effectChainRevision;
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
    return lastStatusMessage;
}

AudioDeviceSettingsView PlayerController::getAudioDeviceSettings() const
{
    return audioEngine.getDeviceSettings();
}

LiveInputStatus PlayerController::getLiveInputStatus() const
{
    return isLiveInputSelected() && liveInputCaptureAttempted ? audioEngine.getLiveInputStatus()
                                                            : LiveInputStatus {};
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
        state.selectedTrackTitle = selectedAudioInput.name;
        state.selectedTrackArtist = "Live input";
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
        state.selectedTrackArtworkPath = artworkStore.resolve (
            track->artworkCacheKey).getFullPathName();
        state.selectedTrackPath = track->file.getFullPathName();
        state.selectedTrackAvailable = track->available;
    }

    const bool buffering = ! isLiveInputSelected() && audioEngine.getPlaybackProgress().buffering;
    state.loading = pendingRemote.has_value() || buffering;
    state.loadingProgress = pendingRemote ? pendingRemote->fraction : -1;
    state.remotePlaybackError = remoteError;
    state.isPlaying = isPlaying();
    state.transportIntent = state.liveInputSelected
        ? (state.isPlaying ? TransportIntent::playing : TransportIntent::paused)
        : playbackCoordinator.getIntent();
    state.canPlay = state.liveInputSelected || state.selectedIndex >= 0;
    state.canGoNext = ! state.liveInputSelected && playlist.hasNavigationCandidate (PlaylistNavigation::manualNext);
    state.canGoPrevious = ! state.liveInputSelected && (playbackCoordinator.getLoadedTrackId().isNotEmpty()
        || playlist.hasNavigationCandidate (PlaylistNavigation::previous));
    state.systemPlaybackEnabled = isSystemPlaybackEnabled();
    state.systemPlaybackActive = isSystemPlaybackActive();
    state.allEffectsBypassed = audioEngine.areAllEffectsBypassed();
    state.playbackFinished = ! state.liveInputSelected && ! state.isPlaying && audioEngine.hasStreamFinished();
    state.positionSeconds = getCurrentPositionSeconds();
    state.lengthSeconds = getLengthInSeconds();
    state.seekRatio = state.lengthSeconds > 0.0
                          ? juce::jlimit (0.0, 1.0, state.positionSeconds / state.lengthSeconds)
                          : 0.0;
    state.volume = audioEngine.getGain();
    state.shuffleEnabled = playlist.isShuffleEnabled();
    state.repeatMode = playlist.getRepeatMode();
    state.outputLayout = audioEngine.getOutputLayout();
    state.availableOutputChannels = audioEngine.getAvailableOutputChannelCount();
    state.audioDeviceName = audioEngine.getCurrentAudioDeviceName();
    state.audioSampleRate = audioEngine.getCurrentAudioSampleRate();
    state.audioBufferSize = audioEngine.getCurrentAudioBufferSize();
    state.outputPeakLevels = audioEngine.getOutputPeakLevels();
    state.workspaceMode = workspaceMode;
    state.darkAppearance = darkAppearance;
    state.appearanceMode = appearanceMode;
    state.statusMessage = buffering && ! pendingRemote ? juce::String::fromUTF8 ("Buffering audio…") : lastStatusMessage;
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
        library.recordPlay (track->libraryId);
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
    if (track == nullptr) return false;
    if (trackId != playbackCoordinator.getLoadedTrackId()) lastPlayedOccurrence.clear();
    const auto title = track->title;
    const auto path = track->file.getFullPathName();
    returnToMusicLibrary (false);
    upcomingPlaybackDirty = false;
    const auto prepareSelection = [&]
    {
        const auto previousSelection = getSelectedTrackId();
        playlist.previewTrack (index, publishedTail ? std::optional (PlaylistNavigation::manualNext) : navigation);
        playbackCoordinator.trackStarted (trackId, shouldPlay ? TransportIntent::playing : TransportIntent::paused);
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
        setLibraryTrackAvailable (trackId, false);
        lastStatusMessage = "Could not load audio file: " + path;
        audioEngine.unload();
        playbackCoordinator.loadFailed();
        ++stateRevision;
        return false;
    }
    if (! isSystemPlaybackActive() && audioEngine.getPlaybackProgress().buffering) return prepareSelection();
    playbackTracks.insert_or_assign (1, std::move (published));
    setLibraryTrackAvailable (trackId, true);
    if (publishedTail != nullptr) playlist.recordPlayback (trackId);
    else if (navigation.has_value())
    {
        if (! playlist.commitPlayback (trackId, *navigation)) playlist.recordPlayback (trackId);
    }
    else playlist.selectTrack (index);
    playbackCoordinator.trackStarted (trackId, shouldPlay ? TransportIntent::playing : TransportIntent::paused);
    if (! refreshUpcomingPlayback (publishedTail))
    {
        audioEngine.unload();
        playbackCoordinator.loadFailed();
        return false;
    }
    if (shouldPlay)
    {
        stopCalibrationTestSignal();
        audioEngine.play();
        if (! isSystemPlaybackActive()) recordStartedOccurrence();
    }
    playbackCheckpoint.reset (trackId, audioEngine.getCurrentPositionSeconds());
    ++stateRevision;
    lastStatusMessage = (shouldPlay ? "Playing " : "Loaded ") + title;
    return true;
}

juce::String PlayerController::getSelectedTrackId() const
{
    if (const auto* track = playlist.getSelectedTrack())
        return track->id;

    return {};
}

bool PlayerController::captureEffectChainSnapshot (EffectChainState& snapshot,
                                                    juce::String& errorMessage, bool force)
{
    const PluginControlScope controlScope;
    errorMessage.clear();
    if (! juce::MessageManager::getInstance()->isThisTheMessageThread())
    {
        errorMessage = "Plug-in state must be captured on the message thread.";
        return false;
    }
    synchronizeNativeEffectBypass();
    const auto chainRevision = effectChainRevision;
    const auto pluginRevision = pluginStateRevision.load (std::memory_order_acquire);
    // Pausing or finishing advances the session revision and retries any deferred plug-in edits.
    if (! force && (pluginRevision == capturedPluginStateRevision || isPlaying()))
    {
        snapshot = effectChain;
        return true;
    }

    auto candidate = effectChain;
    const auto chainChanged = [&]
    {
        if (effectChainRevision == chainRevision) return false;
        errorMessage = "The effect chain changed while capturing plug-in state. Try saving again.";
        return true;
    };
    {
        std::optional<AudioEngine::ScopedPlaybackEdit> playbackEdit;
        if (force) playbackEdit.emplace (audioEngine);
        if (! audioEngine.beginEffectStateCapture())
        {
            errorMessage = "Timed out while preparing plug-ins for state capture.";
            return false;
        }
        juce::ScopeGuard release { [this] { audioEngine.endEffectStateCapture(); } };

        try
        {
            if (chainChanged()) return false;
            for (const auto& slot : candidate.getSlots())
            {
                // Keep this instance and its callback lock alive if a native message removes the slot.
                const auto node = audioEngine.getCapturedEffectNode (slot.id);
                if (node == nullptr) continue;
                auto* plugin = node->getProcessor();
                auto& saved = *candidate.getSlotById (slot.id);
                saved.serializedState.reset();
                const ScopedSynchronousPluginStateCapture suppressSynchronousNotification (this);
                const juce::ScopedLock callbackLock (plugin->getCallbackLock());
                plugin->getStateInformation (saved.serializedState);
                if (chainChanged()) return false;
                if (auto* bypass = plugin->getBypassParameter())
                    saved.bypassed = ! juce::approximatelyEqual (bypass->getValue(), 0.0f);
            }
        }
        catch (...)
        {
            errorMessage = "A plug-in failed while serializing its state.";
            return false;
        }
    }
    if (chainChanged()) return false;
    for (const auto& slot : candidate.getSlots())
        effectChain.getSlotById (slot.id)->serializedState = slot.serializedState;
    capturedPluginStateRevision = pluginRevision;
    snapshot = std::move (candidate);

    return true;
}

bool PlayerController::captureStateSnapshot (PlayerAppState& state,
                                             juce::String& errorMessage)
{
    const PluginControlScope controlScope;
    synchronizePlayback();
    errorMessage.clear();
    EffectChainState chain;
    if (! captureEffectChainSnapshot (chain, errorMessage, false)) return false;

    std::unordered_set<std::string> retained;
    for (const auto& track : playlist.getTracks()) retained.insert (track.libraryId.toStdString());
    for (const auto& edit : collectionUndo)
        for (const auto& track : edit.queue) retained.insert (track.libraryId.toStdString());
    const auto retiredArtwork = library.discardUnusedTracks (std::move (retained));
    if (! retiredArtwork.isEmpty()) discardUnreferencedArtwork (retiredArtwork);
    state = {};
    state.effectChain = std::move (chain);
    state.playlist = playlist;
    // The saved target will start a new preparation; its copy has no outstanding request.
    state.playlist.commitPreview();
    state.library = library;
    state.musicDirectories = musicDirectories;
    state.libraryCollectionId = libraryCollectionId;
    state.librarySearchQuery = librarySearchQuery;
    state.pluginFormats = pluginManager.getFormatPreferences();
    state.pluginReconfigurationMode = audioEngine.getPluginReconfigurationMode();
    state.systemPlaybackEnabled = isSystemPlaybackEnabled();
    state.customVst3Directories = pluginManager.getCustomVst3Directories();

    state.loudness = loudnessPreferences;
    state.volume = audioEngine.getGain();
    state.outputLayout = preferredOutputLayout;
    state.outputChannelMix = audioEngine.getOutputChannelMix();
    state.outputCalibration = audioEngine.getOutputCalibration();
    state.audioDevice = audioDevicePreferences;
    state.workspaceMode = workspaceMode;
    state.darkAppearance = darkAppearance;
    state.appearanceMode = appearanceMode;
    state.themeAccent = themeAccentColour;
    state.artworkStyle = artworkStyle;
    state.vuReferenceDb = vuReferenceDb;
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

bool PlayerController::restoreStateSnapshot (PlayerAppState state)
{
    const auto previousFormats = pluginManager.getFormatPreferences();
    if (! pluginManager.setFormatPreferences (state.pluginFormats))
    {
        lastStatusMessage = "Finish or cancel the current scan before restoring a session.";
        return false;
    }
    if (audioEngine.getEffectPluginCount() > 0)
    {
        if (! audioEngine.beginEffectStateCapture())
        {
            lastStatusMessage =
                "Timed out while preparing the existing effect chain for restore.";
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
                "Could not clear the existing effect chain during restore.";
            static_cast<void> (pluginManager.setFormatPreferences (previousFormats));
            return false;
        }
    }

    static_cast<void> (pluginManager.setCustomVst3Directories (state.customVst3Directories));
    if (const auto error = audioEngine.setSystemPlaybackEnabled (false); error.isNotEmpty())
    { lastStatusMessage = error; return false; }
    audioEngine.setPluginReconfigurationMode (state.pluginReconfigurationMode);
    const auto generation = ++effectRestoreGeneration;
    restoringEffects = false;
    activeEffectPresetId.clear();
    activeListeningPresetId.clear();
    stopCalibrationTestSignal();
    returnToMusicLibrary (false);
    effectChain = {};
    cancelRemotePlayback();
    audioEngine.unload();
    playbackCoordinator.loadFailed();
    playbackCheckpoint.reset ({}, 0.0);
    audioEngine.setAllEffectsBypassed (false);
    retainArtworkForStateSave (state);
    playlist = std::move (state.playlist);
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

    preferredOutputLayout = state.outputLayout;
    if (const auto deviceWarning = restoreAudioDeviceSettings (state);
        deviceWarning.isNotEmpty())
        restoreDiagnostics.add (deviceWarning);
    loudnessScan.cancel();
    loudnessPreferences = state.loudness;
    refreshNormalizationGains();
    audioEngine.setLoudnessComparisonEnabled (false);
    setVolume (state.volume);
    if (const auto layoutWarning = setOutputLayout (state.outputLayout);
        layoutWarning.isNotEmpty())
        restoreDiagnostics.add (layoutWarning);
    audioEngine.resetOutputChannelMix();
    for (const auto& mix : state.outputChannelMix)
        if (! audioEngine.setOutputChannelMix (mix.channel, mix.gain, mix.muted, mix.solo))
            restoreDiagnostics.add ("An invalid saved output channel mix was ignored.");
    audioEngine.resetOutputCalibration();
    for (const auto& calibration : state.outputCalibration)
        if (const auto error = audioEngine.setOutputCalibration (calibration.channel, calibration.trimDb,
                                                               calibration.delayMs, calibration.inverted);
            error.isNotEmpty()) restoreDiagnostics.add (error);
    if (state.systemPlaybackEnabled)
        if (const auto error = audioEngine.setSystemPlaybackEnabled (true); error.isNotEmpty())
            restoreDiagnostics.add (error);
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
    themeAccentColour = state.themeAccent.withAlpha (1.0f);
    artworkStyle = state.artworkStyle;
    vuReferenceDb = normaliseVuReferenceDb (state.vuReferenceDb);
    preferredListeningView = state.preferredListeningView;
    darkAppearance = appearanceMode == AppearanceMode::system ? systemDarkAppearance : state.darkAppearance;
    visualiserWorkspace = std::move (state.visualiserWorkspace);
    desktopLyricsPreferences = state.desktopLyrics;
    setSongTransitionSettings (state.songTransition);
    setSkinPersistenceState ({ state.activeSkinId, state.activeSkinVersion,
                               juce::File (state.developerSkinDirectory) });

    effectChain = state.effectChain;
    for (const auto& savedSlot : state.effectChain.getSlots())
        effectChain.setAvailability (savedSlot.id, false, "Restoring plug-in...");

    ++effectChainRevision;
    auto slots = std::make_shared<std::vector<EffectSlotState>> (state.effectChain.getSlots());
    restoringEffects = ! slots->empty();
    lastStatusMessage = "Saved session restored.";
    if (! restoreDiagnostics.isEmpty())
        lastStatusMessage += " " + restoreDiagnostics.joinIntoString (" ");
    if (restoringEffects)
        restoreNextEffect (std::move (slots), 0, generation);
    ++stateRevision;
    return true;
}

void PlayerController::restoreNextEffect (std::shared_ptr<std::vector<EffectSlotState>> slots, size_t index,
                                          uint64_t generation)
{
    if (generation != effectRestoreGeneration)
        return;
    while (index < slots->size() && effectChain.getSlotById ((*slots)[index].id) == nullptr)
        ++index;
    if (index >= slots->size())
    {
        restoringEffects = false;
        lastStatusMessage = "Saved effect chain restored.";
        if (! restoreDiagnostics.isEmpty())
            lastStatusMessage += " " + restoreDiagnostics.joinIntoString (" ");
        ++effectChainRevision;
        return;
    }

    const auto savedSlot = (*slots)[index];
    auto description = pluginManager.findPluginByIdentifier (savedSlot.pluginIdentifier);
    if (description == nullptr)
    {
        effectChain.setAvailability (savedSlot.id,
                                     false,
                                     "Plug-in is not installed or the cache needs to be rescanned.");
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
        44100.0,
        512,
        [this, alive, restoreSlots = std::move (slots), index, savedSlot, generation]
        (std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String& creationError) mutable
        {
            const PluginControlScope controlScope;
            if (! alive->load() || generation != effectRestoreGeneration)
                return;

            if (effectChain.getSlotById (savedSlot.id) == nullptr)
            {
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
                    installed = audioEngine.addEffectPlugin (savedSlot.id, std::move (plugin), error, savedSlot.scope);
                    if (installed)
                    {
                        installed = audioEngine.setEffectBypassed (savedSlot.id, savedSlot.bypassed);
                        if (installed)
                        {
                            effectChain.setAvailability (savedSlot.id, true);
                            installed = audioEngine.setEffectPluginOrder (getAvailableEffectSlotIds());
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
                if (auto* livePlugin = audioEngine.getEffectPlugin (savedSlot.id)) livePlugin->addListener (this);
                pluginStateRevision.fetch_add (1, std::memory_order_relaxed);
            }
            else
            {
                if (audioEngine.getEffectPlugin (savedSlot.id) != nullptr)
                    static_cast<void> (audioEngine.removeEffectPlugin (savedSlot.id));
                if (error.isEmpty()) error = "Plug-in could not be restored.";
                effectChain.setAvailability (savedSlot.id, false, error);
                restoreDiagnostics.add (savedSlot.pluginName + ": " + error);
            }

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
    for (const auto& slot : effectChain.getSlots())
        if (slot.available)
            if (auto* plugin = audioEngine.getEffectPlugin (slot.id))
                if (auto* bypass = plugin->getBypassParameter())
                {
                    const auto bypassed = ! juce::approximatelyEqual (bypass->getValue(), 0.0f);
                    if (bypassed != slot.bypassed)
                    {
                        effectChain.setBypassed (slot.id, bypassed);
                        changed = true;
                    }
                }
    if (changed)
    {
        ++effectChainRevision;
        ++stateRevision;
    }
}

void PlayerController::audioProcessorParameterChanged (
    juce::AudioProcessor*, int, float)
{
    if (synchronousPluginStateCaptureOwner != this)
        pluginStateRevision.fetch_add (1, std::memory_order_release);
}

void PlayerController::audioProcessorChanged (
    juce::AudioProcessor*,
    const juce::AudioProcessorListener::ChangeDetails&)
{
    if (synchronousPluginStateCaptureOwner != this)
        pluginStateRevision.fetch_add (1, std::memory_order_release);
}

std::vector<int> PlayerController::getAvailableEffectSlotIds() const
{
    std::vector<int> result;
    result.reserve (static_cast<size_t> (effectChain.size()));
    for (const auto& slot : effectChain.getSlots())
        if (slot.available && audioEngine.getEffectPlugin (slot.id) != nullptr)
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
    if (! occurrence || ! occurrence->source.isRemote()) return;
    const auto recordFormat = [&] (TrackItem& track)
    {
        track.formatName = format.sourceFormatName;
        track.sampleRate = format.sampleRate;
        track.channelCount = format.sourceChannels;
        track.inspectedPresentation = true;
    };
    const auto* canonical = library.getTrack (occurrence->libraryId);
    const auto& previous = canonical ? *canonical : *occurrence;
    if (previous.inspectedPresentation && previous.formatName == format.sourceFormatName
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

AudioPlaybackItem PlayerController::playbackItem (const TrackItem& track, uint64_t token, std::function<std::optional<PreparedAudioFormat>()>* observed)
{
    AudioPlaybackItem item { track.file, token };
    item.knownDurationSeconds = track.durationSeconds;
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
        item.trackIdentity = track.fileIdentity.isNotEmpty() ? track.fileIdentity : track.file.getFullPathName();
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
    if (! prepared && track.inspectedPresentation) item.ordinaryVersion = track.fileStamp();
#endif
    if (prepared || item.ordinaryVersion)
        item.openRemote = remotePlayback.reference (playbackSourceFor (track), expectedPresentation (track), observed);
    return item;
}

void PlayerController::cancelRemotePlayback (const TrackSource* preserveAddress)
{
    ++remoteRequest;
    if (preparingDefaultTarget && ! pendingDefaultTarget) pendingDefaultTarget = preparingDefaultTarget;
    preparingDefaultTarget.reset();
    retireOutputPreparation ("Playback changed during output preparation.");
    remotePlayback.cancelAll (preserveAddress);
    pendingRemote.reset();
    remoteError.clear();
}

void PlayerController::setRemotePlaybackResolver (RemotePlaybackService::Resolver resolver,
                                                  const std::function<bool (const TrackSource&)>& affected)
{
    remotePlayback.setResolver (std::move (resolver));
    refreshRemoteSources (affected, true);
}

void PlayerController::refreshRemoteSources (const std::function<bool (const TrackSource&)>& affected, bool representationChanged)
{
    preloadPlanKey.clear();
    remotePlayback.clearPreloads (affected);
    if (representationChanged)
    {
        std::set<juce::String> changedSources;
        for (const auto& track : playlist.getTracks())
            if (track.source.isRemote() && affected(track.source)) changedSources.insert(track.source.identity());
        for (const auto& identity : changedSources) ++transitionSourceRevisions[identity];
        // A provider/quality selection changes the requested representation even for dormant rows.
        // An authored format declaration remains until the provider supplies a new declaration.
        const auto reset = [] (TrackItem& record)
        {
            record.inspectedPresentation = false;
            record.formatName.clear();
            record.sampleRate = 0;
            record.channelCount = 0;
        };
        const auto observed = [&] (const TrackItem& record)
        { return record.inspectedPresentation && record.source.isRemote() && affected (record.source); };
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
        return;
    }

    std::optional<AudioEngine::ScopedPlaybackEdit> edit;
    edit.emplace (audioEngine);
    const auto progress = audioEngine.getPlaybackProgress();
    synchronizePlayback (progress, false, nullptr);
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
    if (initial) next.expected = std::move (*initial);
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
    lastStatusMessage = "Loading " + track.title;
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
            lastStatusMessage = "Loading " + current->title + " (" + juce::String (juce::roundToInt (update.fraction * 100)) + "%)";
            return;
        }
        auto pending = std::move (*pendingRemote);
        pendingRemote.reset();
        const auto shouldPlay = playbackCoordinator.getIntent() == TransportIntent::playing;
        if (update.error.isEmpty())
        {
            const auto observed = pending.lease->format();
            recordRemotePresentation (id, observed);
            current = playlist.getTrack (playlist.indexOfId (id));
            auto item = playbackItem (*current, 1);
            item.ordinaryVersion.reset();
            item.openRemote = [initialReader = std::make_shared<std::shared_ptr<PreparedAudioReader>> (pending.lease),
                replay = remotePlayback.reference (playbackSourceFor (*current), pending.lease->format())]
                (juce::AudioChannelSet layout)
            {
                if (*initialReader && (! (*initialReader)->format().targetSpecific || (*initialReader)->format().layout == layout))
                    return std::exchange (*initialReader, {});
                return replay (std::move (layout));
            };
            if (! audioEngine.loadPlaybackPlan ({ { std::move (item) }, -1 }, update.seconds))
                update.error = "Could not prepare the remote audio output.";
            else
            {
                if (local) setLibraryTrackAvailable (id, true);
                playbackGeneration = audioEngine.getPlaybackProgress().generation;
                playbackTracks.emplace (1, PublishedTrack { id, [observed] { return observed; } });
                if (pending.selectionOrigin)
                {
                    if (pending.queueEdited) playlist.commitPreview();
                    else
                    {
                        playlist.previewTrack (playlist.indexOfId (*pending.selectionOrigin));
                        if (pending.tail) playlist.recordPlayback (id);
                        else if (pending.retryNavigation)
                        {
                            if (! playlist.commitPlayback (id, *pending.retryNavigation)) playlist.recordPlayback (id);
                        }
                        else playlist.selectTrack (playlist.indexOfId (id));
                    }
                }
                if (! refreshUpcomingPlayback (pending.tail ? &*pending.tail : nullptr))
                    update.error = "Could not prepare continuous playback.";
            }
        }
        if (update.error.isNotEmpty())
        {
            audioEngine.unload();
            playbackCoordinator.loadFailed();
            remoteError = lastStatusMessage = update.error;
            if (pending.retryNavigation)
            {
                const auto candidates = pending.queueEdited ? playlist.navigationCandidates (*pending.retryNavigation)
                                                            : std::move (pending.remaining);
                playlist.cancelPreview();
                pending.failed.insert (id.toStdString());
                for (auto it = candidates.begin(); it != candidates.end(); ++it)
                {
                    if (! pending.failed.insert (it->toStdString()).second) continue;
                    if (! loadTrackById (*it, shouldPlay, pending.retryNavigation)) continue;
                    if (pendingRemote)
                    {
                        pendingRemote->retryNavigation = pending.retryNavigation;
                        pendingRemote->remaining.assign (std::next (it), candidates.end());
                        pendingRemote->failed = std::move (pending.failed);
                    }
                    break;
                }
            }
            else playlist.cancelPreview();
        }
        else
        {
            if (shouldPlay)
            {
                stopCalibrationTestSignal();
                audioEngine.play();
                recordStartedOccurrence();
            }
            playbackCheckpoint.reset (id, update.seconds);
            lastStatusMessage = (shouldPlay ? "Playing " : "Loaded ") + title;
        }
        ++stateRevision;
    }, toAudioChannelSet (audioEngine.getOutputLayout()), pendingRemote->expected);
}

void PlayerController::refreshRemotePreloads()
{
    if (! sourceActions || pendingRemote) return;
    const auto& config = sourceActions->view().configuration;
    std::vector<TrackSource> targets;
    if (! isLiveInputSelected() && playbackCoordinator.getLoadedTrackId().isNotEmpty())
    {
        const auto queue = publishedQueueFrom (playbackSequence);
        const auto count = juce::jmin (queue.navigation.trackIds.size(), static_cast<size_t> (config.preloadTracks + 1));
        for (size_t i = 0; i < count; ++i)
        {
            if (i == 0 && ! config.cacheCurrentTrack) continue;
            if (const auto* track = playlist.getTrack (playlist.indexOfId (queue.navigation.trackIds[i])); track && track->source.isRemote())
                targets.push_back (playbackSourceFor (*track));
        }
    }
    juce::String key = juce::String (config.cacheCurrentTrack ? 1 : 0) + ":" + juce::String (config.preloadTracks);
    for (const auto& source : targets) key += "\n" + source.identity() + "\n" + source.etag + "\n" + juce::String (source.sizeBytes);
    if (key == preloadPlanKey) return;
    preloadPlanKey = key;
    remotePlayback.setPreloadTargets (std::move (targets));
}
