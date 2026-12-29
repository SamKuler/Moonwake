#pragma once

#include "audio/AudioEngine.h"
#include "audio/ConsoleState.h"
#include "audio/LiveAudioInput.h"
#include "library/TrackMetadataReader.h"
#include "app/PlaybackCheckpoint.h"
#include "app/RemotePlaybackService.h"
#include "app/PlaybackCoordinator.h"
#include "app/PlayerViewState.h"
#include "app/PlayerMusicSources.h"
#include "playlist/PlaylistModel.h"
#include "plugins/EffectChainState.h"
#include "plugins/PluginManager.h"
#include "state/AppStateStore.h"
#include "state/ListeningPresetStore.h"
#include "state/StateRestoreService.h"
#include "state/PluginRestoreGuard.h"
#include "library/ArtworkStore.h"
#include "library/MusicDirectoryScanService.h"
#include "library/LoudnessScanService.h"

#include <atomic>
#include <functional>
#include <memory>
#include <map>
#include <set>
#include <tuple>
#include <vector>
#include <unordered_map>

struct SkinPersistenceState
{
    juce::String activeSkinId = "builtin.default";
    juce::String activeSkinVersion;
    juce::File developerDirectory;
};

struct PlaybackTimeText
{
    juce::String elapsed, total;
};

struct PlaybackQueueEntry
{
    TrackItem track;
    juce::String key;
    bool current = false;
    bool failed = false;
};

class PlayerController
{
    friend class PlayerEffectControllerTests;
    friend class ConsoleControllerTests;
    friend class PlayerMusicSources;
public:
    using PluginInsertionCallback = std::function<void (bool, const juce::String&)>;
    enum class PresetKind { effectChain, listening };
    enum class ChannelReset { strip, equalizer, routing, inserts };
    enum class StageReset { speed, normalization, spatial, transitions, levelMatch, monitor, volume,
                            calibration, outputPorts, ratePolicy, resampling, exclusive };

    const ConsoleState& getConsoleState() const noexcept { return console; }
    [[nodiscard]] bool hasActiveConsoleInserts() const;
    [[nodiscard]] bool hasSmallConsoleBank() const;
    bool selectConsoleChannel (const ConsoleChannelId&);
    void setConsoleInspectorExpanded (bool);
    void setConsoleRackVisibility (bool pre, bool eq, bool inserts, bool sends, bool routing);
    ConsoleChannelId createVirtualChannel (ConsoleBusRole, ConsoleBusFormat, juce::String name = {},
                                           const ConsoleChannelId& sendFrom = {});
    ConsoleChannelId duplicateVirtualChannel (const ConsoleChannelId&);
    juce::Result removeVirtualChannel (const ConsoleChannelId&);
    juce::Result renameVirtualChannel (const ConsoleChannelId&, juce::String);
    juce::Result setVirtualChannelColour (const ConsoleChannelId&, juce::Colour);
    juce::Result reorderVirtualChannel (const ConsoleChannelId&, int virtualIndex);
    juce::Result setVirtualChannelBusFormat (const ConsoleChannelId&, ConsoleBusFormat);
    juce::Result setChannelPre (const ConsoleChannelId&, float trimDb, bool polarityInverted);
    juce::Result setChannelEqualizer (const ConsoleChannelId&, OutputEqualizer);
    juce::Result setChannelMix (const ConsoleChannelId&, float faderDb, bool muted, bool solo, bool soloSafe);
    juce::Result setChannelOutputRoute (const ConsoleChannelId&, ConsoleOutputRouteState);
    [[nodiscard]] bool canResetChannel (const ConsoleChannelId&, ChannelReset) const;
    juce::Result resetChannel (const ConsoleChannelId&, ChannelReset);
    [[nodiscard]] bool canResetStage (StageReset);
    juce::Result resetStage (StageReset);
    juce::Result addChannelSend (const ConsoleChannelId&, ConsoleSendState);
    juce::Result updateChannelSend (const ConsoleChannelId&, ConsoleSendState);
    juce::Result removeChannelSend (const ConsoleChannelId&, const juce::String& sendId);
    void addPluginToChannelAsync (const ConsoleChannelId&, const juce::String& identifier,
                                  PluginInsertionCallback, EffectScope scope = {});
    void replacePluginInChannelAsync (const ConsoleChannelId&, int stableSlotId,
                                      const juce::String& identifier, PluginInsertionCallback);
    bool removePluginFromChannel (const ConsoleChannelId&, int index);
    juce::Result retryPluginInChannel (const ConsoleChannelId&, int slotId);
    bool movePluginInChannel (const ConsoleChannelId&, int fromIndex, int toIndex);
    enum class InsertTransfer { move, copy };
    void movePluginBetweenChannels (const ConsoleChannelId& from, int index, const ConsoleChannelId& to,
                                    int toIndex, PluginInsertionCallback, InsertTransfer = InsertTransfer::move);
    bool toggleInsertBypass (const ConsoleChannelId&, int index);
    bool setPluginBypassedInChannel (const ConsoleChannelId&, int index, bool bypassed);
    juce::AudioPluginInstance* getChannelPluginForEditor (const ConsoleChannelId&, int index) const;
    juce::AudioProcessorGraph::Node::Ptr retainChannelPluginForEditor (const ConsoleChannelId&, int slotId) const;
    void setMasterDim (bool enabled) { audioEngine.setMasterDim (enabled); }
    void setMasterMonoCheck (bool enabled) { audioEngine.setMasterMonoCheck (enabled); }
    bool isMasterDim() const { return audioEngine.isMasterDim(); }
    bool isMasterMonoCheck() const { return audioEngine.isMasterMonoCheck(); }
    auto getConsoleMeter (const ConsoleChannelId& id) const { return audioEngine.getConsoleMeter (id); }
    void setStripVuEnabled (bool enabled) { audioEngine.setStripVuEnabled (enabled); }
    void clearConsoleMeter (const ConsoleChannelId& id) { audioEngine.clearConsoleMeter (id); }

    [[nodiscard]] const ListeningPresetLibrary& getPresetLibrary() const noexcept { return presetLibrary; }
    [[nodiscard]] juce::String getActiveEffectPresetId() const { return activeEffectPresetId; }
    [[nodiscard]] juce::String getActiveListeningPresetId() const { return activeListeningPresetId; }
    [[nodiscard]] bool isEffectPresetModified() const;
    [[nodiscard]] bool isListeningPresetModified() const;
    [[nodiscard]] bool isPresetApplyRunning() const noexcept { return restoringEffects; }
    struct ListeningProfileTarget
    {
        enum class Kind { playlist, album, genre };
        Kind kind;
        juce::String key, name, presetId;
    };
    [[nodiscard]] std::vector<ListeningProfileTarget> listeningProfileTargets() const;
    juce::Result setListeningProfile (const juce::String& target, const juce::String& presetId);
    std::function<void()> beforeListeningProfileApply;
    juce::Result savePreset (PresetKind, const juce::String& name, const juce::String& overwriteId = {});
    juce::Result renamePreset (PresetKind, const juce::String& id, const juce::String& name);
    juce::Result duplicatePreset (PresetKind, const juce::String& id, const juce::String& name);
    juce::Result deletePreset (PresetKind, const juce::String& id);
    juce::Result importPreset (const juce::File&);
    juce::Result exportPreset (PresetKind, const juce::String& id, const juce::File&);
    juce::Result applyPreset (PresetKind, const juce::String& id, PluginInsertionCallback completed,
                              std::function<void()> beforeCommit = {});
    [[nodiscard]] std::vector<OutputChannelCalibration> getOutputCalibration() const { return audioEngine.getOutputCalibration(); }
    juce::Result setOutputCalibration (const OutputChannelCalibration&);
    void resetOutputCalibration();
    [[nodiscard]] OutputEqualizer getHeadphoneEqualizer() const { return audioEngine.getHeadphoneEqualizer(); }
    juce::Result setHeadphoneEqualizer (const OutputEqualizer&);
    juce::Result setCalibrationTestSignal (CalibrationTestSignal);
    [[nodiscard]] CalibrationTestSignal getCalibrationTestSignal() const { return audioEngine.getCalibrationTestSignal(); }
    void stopCalibrationTestSignal();


    PlayerController();
    explicit PlayerController (std::unique_ptr<IAudioDeviceBackend>);
    PlayerController (std::unique_ptr<IAudioDeviceBackend>, PluginScannerConfiguration,
                      juce::File artworkCacheRoot = {}, juce::File remoteCacheRoot = {}, MusicSourceStore = {}, MusicSourceRuntime = {},
                      std::shared_ptr<SourceCredentials> = {},
                      std::function<std::unique_ptr<SystemPlaybackBackend>()> systemPlaybackFactory = AudioEngine::supportsSystemPlayback() ? &createSystemPlaybackBackend : nullptr);
    virtual ~PlayerController();
    PlayerMusicSources& musicSources() noexcept { return *sourceActions; }

    juce::String addFiles (const juce::Array<juce::File>& files);
    juce::String addPreparedTracks (std::vector<TrackMetadataResult> tracks);
    [[nodiscard]] std::vector<PlaybackQueueEntry> getPlaybackQueue() const;
    [[nodiscard]] std::function<juce::String()> takeQueueSkipNotice();
    struct DisplayPlayback
    {
        const TrackItem* outgoing = nullptr;
        const TrackItem* incoming = nullptr;
        double position = 0, duration = 0, overlap = 0;
        uint64_t sequence = 0;
        uint64_t selectionRevision = 0;
        const TrackItem* track() const { return overlap >= .5 ? incoming : outgoing; }
    };
    [[nodiscard]] DisplayPlayback displayPlayback() const;
    bool seekDisplayedTrack (double seconds, const juce::String& id);
    [[nodiscard]] auto getPlaybackQueueVersion() const
    { return std::make_tuple (playbackGeneration, playbackSequence, playbackQueueRevision, playbackCoordinator.getLoadedTrackId()); }
    [[nodiscard]] const MusicLibrary& getLibrary() const noexcept { return library; }
    [[nodiscard]] juce::File resolveArtworkFile (const juce::String& key) const { return artworkStore.resolve (key); }
    [[nodiscard]] juce::String getLoadedTrackId() const { return playbackCoordinator.getLoadedTrackId(); }
    [[nodiscard]] juce::String getLibraryCollectionId() const { return libraryCollectionId; }
    [[nodiscard]] juce::String getLibrarySearchQuery() const { return librarySearchQuery; }
    void setLibraryBrowseState (juce::String collectionId, juce::String query);
    juce::String importPreparedTracks (std::vector<TrackMetadataResult>,
                                      const juce::String& targetCollectionId,
                                      juce::String* warningMessage = nullptr,
                                      std::vector<juce::String>* queuedOccurrenceIds = nullptr);
    bool playDroppedTracks (std::vector<TrackMetadataResult>, juce::String* warningMessage = nullptr);
    struct PreparedPlaylist
    {
        juce::String name;
        std::vector<TrackMetadataResult> tracks;
    };
    juce::String importPreparedPlaylist (juce::String name, std::vector<TrackMetadataResult>,
                                        juce::String* warningMessage = nullptr);
    juce::String importPreparedPlaylists (std::vector<PreparedPlaylist>, juce::String* warningMessage = nullptr);
    juce::String createSavedPlaylist (juce::String name);
    juce::String createSmartPlaylist (juce::String name, const SmartPlaylistRules&);
    bool updateSmartPlaylist (const juce::String& id, juce::String name, const SmartPlaylistRules&);
    juce::String materializeSmartPlaylist (const juce::String& id);
    [[nodiscard]] const std::vector<MusicDirectory>& getMusicDirectories() const noexcept { return musicDirectories; }
    juce::String addMusicDirectory (const juce::File&);
    bool removeMusicDirectory (const juce::String& id);
    bool setMusicDirectoryExclusions (const juce::String& id, juce::StringArray rules);
    bool setMusicDirectoryAutomatic (const juce::String& id, bool enabled);
    bool applyMusicDirectoryScan (MusicDirectoryScanResult);
    [[nodiscard]] auto getMusicDirectoryStatus() const { return musicDirectoryStatus; }
    void choosePlaylistArtwork (const juce::String& id, juce::File image,
                                std::function<void(bool, const juce::String&)> completion);
    bool resetPlaylistArtwork (const juce::String& id);
    void repairArtworkCache (const juce::File&, std::function<void(bool, const juce::String&)>);
    void inspectArtworkCache (ArtworkStore::Action, std::function<void (ArtworkStore::Usage)>);
    bool renameSavedPlaylist (const juce::String& id, juce::String name);
    juce::String duplicateSavedPlaylist (const juce::String& id);
    bool deleteSavedPlaylist (const juce::String& id);
    bool moveSavedPlaylist (const juce::String& id, int toIndex);
    bool addTracksToSavedPlaylist (const juce::String& id, const std::vector<juce::String>& libraryIds);
    bool setTrackFavourites (const std::vector<juce::String>& libraryIds, bool favourite);
    bool playQueueVersion (juce::String occurrenceId, juce::String libraryId);
    bool playLibraryTracks (const std::vector<juce::String>& libraryIds, int startIndex = 0,
                            const juce::String& sourceCollection = {});
    bool enqueueLibraryTracks (const std::vector<juce::String>& libraryIds, bool playNext,
                               const juce::String& sourceCollection = {},
                               std::vector<juce::String>* queuedOccurrenceIds = nullptr);
    juce::String saveQueueAsPlaylist (juce::String name);
    bool removeCollectionEntries (const juce::String& collectionId,
                                  const std::vector<juce::String>& entryIds);
    bool moveCollectionEntries (const juce::String& collectionId,
                                const std::vector<juce::String>& entryIds, int beforeIndex);
    bool sortCollectionEntries (const juce::String& collectionId,
                                const juce::String& key, bool descending = false);
    bool undoCollectionEdit (const juce::String& collectionId);
    [[nodiscard]] bool canUndoCollectionEdit (const juce::String& collectionId) const;
    bool relocateLibraryTrack (const juce::String& id, TrackMetadataResult replacement);
    bool applyLibraryRelocations (const LibraryRelocationScan&);
    bool editLibraryMetadata (const std::vector<juce::String>& ids, LibraryMetadataEdit changes);
    void setRemotePlaybackResolver (RemotePlaybackService::Resolver,
        const std::function<bool (const TrackSource&)>& affected = [] (const TrackSource& source)
        { return source.kind == TrackSource::Kind::catalog; });
    bool selectTrack (int index, bool forcePlay = false);
    bool playOrPause();
    bool setPlaying (bool shouldPlay);
    DopOutput& singleTrackDop() noexcept { return audioEngine.singleTrackDop(); }
    bool nextTrack();
    bool previousTrack();
    bool handlePlaybackFinished();
    bool handlePlaybackReadError();
    bool synchronizePlayback (bool finishQueue = true, bool* preparationFailed = nullptr);
    bool removeUpcomingQueueEntries (const std::vector<juce::String>& ids);
    [[nodiscard]] bool canMoveUpcomingQueueEntry (const juce::String& id, int direction) const;
    bool moveUpcomingQueueEntry (const juce::String& id, int direction);
    bool removeTrack (int index);
    bool moveTrack (int fromIndex, int toIndex);
    void clearPlaylist();
    bool seekToRatio (double ratio);
    bool seekToSeconds (double seconds, const juce::String& expectedTrackId = {});
    void checkpointPlaybackPosition();
    void setShuffleEnabled (bool shouldShuffle);
    void setRepeatMode (RepeatMode mode);
    void setRadioEnabled (bool);
    [[nodiscard]] bool isRadioEnabled() const noexcept { return radioEnabled; }
    void setVolume (double volume);
    void setSourceEffects (SourceEffects);
    SourceEffects getSourceEffects() const noexcept { return audioEngine.getSourceEffects(); }
    bool hasUsedSourceEffects() const noexcept { return sourceEffectsUsed; }
    bool supportsSourceEffects() const noexcept { return audioEngine.supportsSourceEffects(); }
    double getPlaybackRate() const noexcept { return audioEngine.getPlaybackRate(); }
    [[nodiscard]] Spatial::Settings getSpatialSettings() const { return audioEngine.getSpatialSettings(); }
    Spatial::HeadTracking& headTracking() { return audioEngine.headTracking(); }
    void setHeadTrackingEnabled (bool enabled) { audioEngine.setHeadTrackingEnabled (enabled); }
    [[nodiscard]] juce::String audioDiagnostics() { return audioEngine.audioDiagnostics(); }
    void setSpatialSettings (Spatial::Settings);
    [[nodiscard]] const std::vector<SpatialPathPreset>& getSpatialPathPresets() const noexcept { return spatialPathPresets; }
    [[nodiscard]] juce::String currentSpatialPathPresetId (Spatial::MotionTarget = {}) const;
    juce::Result saveSpatialPathPreset (const juce::String& name, const juce::String& overwriteId = {}, Spatial::MotionTarget = {});
    juce::Result renameSpatialPathPreset (const juce::String& id, const juce::String& name);
    juce::Result deleteSpatialPathPreset (const juce::String& id);
    juce::Result applySpatialPathPreset (const juce::String& id, Spatial::MotionTarget = {});
    bool setSystemPlaybackEnabled (bool);
    [[nodiscard]] bool isSystemPlaybackEnabled() const noexcept { return audioEngine.isSystemPlaybackEnabled(); }
    [[nodiscard]] bool isSystemPlaybackActive() const noexcept { return audioEngine.isSystemPlaybackActive(); }
    [[nodiscard]] static bool supportsSystemPlayback() noexcept { return AudioEngine::supportsSystemPlayback(); }
    [[nodiscard]] LoudnessPreferences getLoudnessPreferences() const noexcept { return loudnessPreferences; }
    void setLoudnessPreferences (LoudnessPreferences);
    bool startLoudnessScan();
    void cancelLoudnessScan();
    [[nodiscard]] const LoudnessScanUpdate& getLoudnessScanStatus() const noexcept { return loudnessScanStatus; }
    [[nodiscard]] int getMeasuredTrackCount() const;
    void setLoudnessComparisonEnabled (bool);
    void resetLoudnessComparison() noexcept { audioEngine.resetLoudnessComparison(); }
    [[nodiscard]] LoudnessComparisonStatus getLoudnessComparisonStatus();
    [[nodiscard]] std::vector<OutputChannelMix> getOutputChannelMix() const { return audioEngine.getOutputChannelMix(); }
    bool setOutputChannelMix (juce::AudioChannelSet::ChannelType, float gain, bool muted, bool solo);
    void resetOutputChannelMix();
    [[nodiscard]] const DesktopLyricsPreferences& getDesktopLyricsPreferences() const { return desktopLyricsPreferences; }
    void setDesktopLyricsPreferences (const DesktopLyricsPreferences& value)
    {
        if (desktopLyricsPreferences == value) return;
        desktopLyricsPreferences = value;
        ++stateRevision;
    }
    [[nodiscard]] SongTransitionReport getSongTransitionStatus() const { return audioEngine.getSongTransitionStatus(); }
    [[nodiscard]] SongTransitionSettings getSongTransitionSettings() const { return songTransitionSettings; }
    void setSongTransitionSettings (SongTransitionSettings value)
    {
        songTransitionSettings = value.sanitised();
        audioEngine.setSongTransitionSettings (songTransitionSettings);
        ++stateRevision;
    }
    const VisualiserWorkspaceState& getVisualiserWorkspace() const { return visualiserWorkspace; }
    void setVisualiserPanels (const std::vector<VisualiserPanelState>& next,
                             const std::optional<VisualiserLayoutNode>& layout = {})
    {
        if (visualiserWorkspace.panels == next && visualiserWorkspace.layout == layout) return;
        visualiserWorkspace.panels = next;
        visualiserWorkspace.layout = layout;
        ++stateRevision;
    }
    void setVisualiserWindows (const std::vector<VisualiserWindowState>& next)
    {
        if (visualiserWorkspace.windows == next) return;
        visualiserWorkspace.windows = next;
        ++stateRevision;
    }
    void setSkinPersistenceState (SkinPersistenceState);
    juce::String setOutputLayout (OutputLayout layout);
    [[nodiscard]] OutputLayout getOutputLayout() const { return audioEngine.getOutputLayout(); }
    [[nodiscard]] OutputLayout getDeviceOutputLayout() const { return audioEngine.getDeviceOutputLayout(); }
    [[nodiscard]] MonitorMode getMonitorMode() const { return audioEngine.getMonitorMode(); }
    juce::String setMonitorMode (MonitorMode);
    juce::String setMixAndMonitor (OutputLayout, MonitorMode);
    [[nodiscard]] OutputLayout mixForMonitor (MonitorMode) const noexcept;
    [[nodiscard]] MonitorMode afterMixMonitor() const noexcept { return beforeMixReturnMonitor; }
    [[nodiscard]] std::array<float, 2> getMonitorPeaks() const noexcept { return audioEngine.getMonitorPeaks(); }
    [[nodiscard]] AudioVisualiser& getMonitorVisualiser() noexcept { return audioEngine.getMonitorVisualiser(); }
    juce::String selectOutputDevice (const juce::String& deviceName);
    juce::String selectAudioInput (const juce::String& id);
    [[nodiscard]] const juce::String& getSelectedAudioInputId() const noexcept { return selectedAudioInput.id; }
    [[nodiscard]] bool isLiveInputSelected() const noexcept { return selectedAudioInput.id.isNotEmpty(); }
    [[nodiscard]] virtual std::vector<LiveInputDevice> getAudioInputDevices() const { return LiveAudioInput::availableDevices(); }
    [[nodiscard]] LiveInputStatus getLiveInputStatus() const;
    juce::String setAudioSampleRate (double sampleRate);
    std::optional<float> currentNormalizationGain (const TrackItem&) const;
    OutputPolicy getOutputPolicy() const noexcept { return audioDevicePreferences.policy; }
    juce::String setOutputPolicy (OutputPolicy);
    juce::Result rememberDeviceProfile();
    bool hasDeviceProfile() const;
    void forgetDeviceProfile();
    juce::String setAudioBufferSize (int bufferSize);
    void setWorkspaceMode (WorkspaceMode mode);
    void rememberListeningView (ListeningView);
    [[nodiscard]] ListeningView getPreferredListeningView() const noexcept { return preferredListeningView; }
    void setDarkAppearance (bool);
    void setAppearanceMode (AppearanceMode);
    void setCompactCollection (bool);
    [[nodiscard]] bool isCompactCollection() const noexcept { return compactCollection; }
    void setSystemDarkAppearance (bool);
    void setThemeAccentColour (juce::Colour);
    void setArtworkStyle (ArtworkStyle);
    void setArtworkPresentation (ArtworkStyle, ArtworkPresentation);
    [[nodiscard]] ArtworkPresentation getArtworkPresentation() const { return artworkPreferences.forStyle (artworkStyle); }
    void setVuReferenceDb (int);
    void setConsoleVuTap (ConsoleVuTap);
    [[nodiscard]] ConsoleVuTap getConsoleVuTap() const noexcept { return audioEngine.getConsoleVuTap(); }
    [[nodiscard]] int getVuReferenceDb() const noexcept { return vuReferenceDb; }
    [[nodiscard]] ArtworkStyle getArtworkStyle() const noexcept { return artworkStyle; }
    [[nodiscard]] AppearanceMode getAppearanceMode() const noexcept { return appearanceMode; }
    [[nodiscard]] bool isDarkAppearance() const noexcept { return darkAppearance; }
    [[nodiscard]] juce::Colour getThemeAccentColour() const noexcept { return themeAccentColour; }
    bool startPluginScan (const juce::File& customVst3Directory = {},
                          PluginScanScope scope = PluginScanScope::enabledFormats);
    [[nodiscard]] juce::StringArray getPluginCustomVst3Directories() const;
    [[nodiscard]] juce::StringArray getDefaultVst3Directories() const;
    bool setPluginCustomVst3Directories (juce::StringArray);
    void cancelPluginScan();
    [[nodiscard]] PluginScanStatus getPluginScanStatus() const;
    void addPluginByIdentifierAsync (const juce::String& identifier, PluginInsertionCallback callback,
                                EffectScope scope = {});
    bool removeEffectAtIndex (int effectIndex);
    bool moveEffect (int fromIndex, int toIndex);
    bool setEffectBypassedAtIndex (int effectIndex, bool shouldBypass);
    void setAllEffectsBypassed (bool value) noexcept { audioEngine.setAllEffectsBypassed (value); }
    [[nodiscard]] bool areAllEffectsBypassed() const noexcept { return audioEngine.areAllEffectsBypassed(); }
    bool clearEffectTails();
    bool setEffectScopeAtIndex (int effectIndex, const EffectScope&);
    [[nodiscard]] bool captureStateSnapshot (PlayerAppState&,
                                             juce::String& errorMessage,
                                             bool forcePluginState = false);
    juce::StringArray retainArtworkForStateSave (const PlayerAppState&);
    void acknowledgeSavedArtwork (juce::StringArray references);
    bool saveState (const juce::File& stateFile, const juce::File& pluginListFile);
    bool loadState (const juce::File& stateFile, const juce::File& pluginListFile);
    bool applyPreparedState (StateRestoreResult result, bool skipPlugins = false);

    juce::String takeAudioOutputError();
    [[nodiscard]] const juce::String& getAudioInitialisationError() const noexcept { return audioInitialisationError; }
    [[nodiscard]] const juce::StringArray& getRestoreDiagnostics() const noexcept { return restoreDiagnostics; }
    [[nodiscard]] const PlaylistModel& getPlaylist() const;
    [[nodiscard]] const EffectChainState& getEffectChain() const;
    [[nodiscard]] juce::Array<juce::PluginDescription> getKnownPlugins() const;
    [[nodiscard]] juce::Array<juce::PluginDescription> getInsertEffectPlugins() const;
    [[nodiscard]] juce::StringArray getRegisteredPluginFormats() const;
    [[nodiscard]] PluginFormatPreferences getPluginFormatPreferences() const;
    bool setPluginFormatPreferences (PluginFormatPreferences);
    [[nodiscard]] bool isPluginIsolationEnabled() const noexcept;
    void setPluginIsolationEnabled (bool);
    [[nodiscard]] PluginReconfigurationMode getPluginReconfigurationMode() const noexcept;
    void setPluginReconfigurationMode (PluginReconfigurationMode);
    [[nodiscard]] juce::AudioPluginInstance* getEffectPluginForEditor (int effectIndex) const;
    [[nodiscard]] uint64_t getEffectChainRevision() const;
    [[nodiscard]] double getPlaybackRatio() const;
    [[nodiscard]] juce::String getPlaybackTimeText() const;
    [[nodiscard]] PlaybackTimeText getPlaybackTimeParts() const;
    [[nodiscard]] double getCurrentPositionSeconds() const;
    [[nodiscard]] double videoPositionSeconds() const
    {
        const auto position = getCurrentPositionSeconds();
        return isPlaying() ? std::max (0.0, position - getPlaybackRate() * audioEngine.outputLatencySeconds())
                           : position;
    }
    [[nodiscard]] ObjectAudio::Scene getObjectScene() const;
    [[nodiscard]] bool hasObjectPresentation() const;
    [[nodiscard]] ObjectAudio::Presentation getAudioPresentation() const;
    juce::Result setAudioPresentation (ObjectAudio::Selection);
    [[nodiscard]] ObjectAudio::ObjectMix getObjectMix() const
    {
        return pendingRemote ? pendingRemote->objectMix : audioEngine.getObjectMix();
    }
    bool setObjectMix (const ObjectAudio::ObjectMix& mix)
    {
        return ! pendingRemote && ! isLiveInputSelected() && ! isSystemPlaybackActive() && audioEngine.setObjectMix (mix);
    }
    [[nodiscard]] Spatial::Monitor spatialMonitor() const
    {
        if (isSystemPlaybackActive()) return {};
        if (isLiveInputSelected()) return audioEngine.spatialMonitor();
        if (pendingRemote)
        {
            auto info = pendingRemote->monitor;
            if (pendingRemote->expected.targetSpecific) info.input = Spatial::Input::objects;
            return info;
        }
        return audioEngine.spatialMonitor();
    }
    [[nodiscard]] bool isSpatialSourceAvailable() const
    {
        return ! pendingRemote && spatialMonitor().input == Spatial::Input::stereo;
    }
    [[nodiscard]] double spatialPositionSeconds() const
    {
        return isLiveInputSelected() ? audioEngine.livePosition() : getCurrentPositionSeconds();
    }
    [[nodiscard]] double getLengthInSeconds() const;
    [[nodiscard]] juce::String getLastStatusMessage() const;
    [[nodiscard]] juce::String remotePlaybackErrorText() const;
    [[nodiscard]] AudioDeviceSettingsView getAudioDeviceSettings() const;
    [[nodiscard]] uint64_t getAudioDeviceConfigurationRevision() const noexcept { return audioEngine.getDeviceConfigurationRevision(); }
    juce::String selectSystemDefaultOutput();
    juce::String setOutputRouting (const std::vector<int>&);
    juce::String openAudioDeviceConfiguration();
    [[nodiscard]] bool isPlaying() const;
    [[nodiscard]] PlayerViewState getViewState() const;
    [[nodiscard]] OutputMeterReadings getOutputMeterReadings() const { return audioEngine.getOutputMeterReadings(); }
    [[nodiscard]] AudioVisualiser& getVisualiser() noexcept { return audioEngine.getVisualiser(); }
    [[nodiscard]] AudioVisualiser& getInputVisualiser() noexcept { return audioEngine.getInputVisualiser(); }
    [[nodiscard]] SourceMonitorReadings getSourceMonitor() const noexcept { return audioEngine.getSourceMonitor(); }
    void resetOutputMeter() noexcept { audioEngine.resetOutputMeter(); }
    [[nodiscard]] SkinPersistenceState getSkinPersistenceState() const;
    [[nodiscard]] uint64_t getStateRevision() const noexcept;

private:
    std::unique_ptr<PlayerMusicSources> sourceActions;
    PlaylistModel playlist;
    MusicLibrary library;
    std::vector<MusicDirectory> musicDirectories;
    std::function<juce::String()> musicDirectoryStatus;
    void setMusicDirectoryStatus (std::function<juce::String()>);
    juce::String libraryCollectionId = "all";
    juce::String librarySearchQuery;
    struct CollectionEdit
    {
        juce::String collectionId;
        std::vector<TrackItem> queue;
        std::vector<PlaylistPendingNextTrack> pendingNextTracks;
        PlaylistModel::PlaybackStates removedStates;
        std::vector<PlaylistEntry> entries;
        std::vector<juce::String> favourites;
    };
    std::vector<CollectionEdit> collectionUndo;
    [[nodiscard]] CollectionEdit captureCollectionEdit (const juce::String&) const;
    void recordCollectionEdit (CollectionEdit);
    void invalidateCollectionUndo (const juce::String&);
    juce::String storePreparedLibraryTrack (TrackMetadataResult&, juce::StringArray& warnings,
                                            juce::StringArray& artworkCandidates);
    void discardUnreferencedArtwork (const juce::StringArray& candidates);
    bool recoverQueueSources (const std::function<bool (const TrackItem&)>& affected);
    void refreshQueueMetadata (const std::unordered_set<juce::String>& verified = {});
    void setLibraryTrackAvailable (const juce::String& occurrenceId, bool available);
    bool finishQueueEdit();
    bool insertLibraryTracks (const std::vector<juce::String>& ids, int beforeIndex, bool playNext = false,
                              const juce::String& sourceCollection = {}, std::vector<juce::String>* queuedOccurrenceIds = nullptr);
    bool makeQueueOccurrences (const std::vector<juce::String>&, std::vector<TrackItem>&,
                               const juce::String& sourceCollection);
    ListeningPresetLibrary presetLibrary;
    std::map<juce::String, juce::String> listeningProfiles;
    juce::String lastProfileOccurrence;
    void synchronizeListeningProfile();
    std::vector<SpatialPathPreset> spatialPathPresets;
    juce::String lastSpatialPathId;
    juce::File presetFile;
    juce::String activeEffectPresetId, activeListeningPresetId;
    uint64_t outputConfigurationRevision = 0;
    std::pair<uint64_t, uint64_t> effectPresetBaseline {};
    std::tuple<uint64_t, uint64_t, uint64_t, uint64_t> listeningPresetBaseline {};
    [[nodiscard]] bool captureConsoleSnapshot (ConsoleState&, juce::String&, bool force);
    [[nodiscard]] ListeningOutputConfiguration captureListeningOutput() const;
    juce::Result persistPresetLibrary (ListeningPresetLibrary);
    struct PresetRevision
    {
        uint64_t effects = 0, parameters = 0, output = 0, device = 0;
    };
    [[nodiscard]] PresetRevision capturePresetRevision() const;
    void markPresetActive (PresetKind, const juce::String&, const PresetRevision&);
    struct PendingPresetApply;
    void prepareNextPresetEffect (std::shared_ptr<PendingPresetApply>, size_t index);
    void finishPresetApply (const std::shared_ptr<PendingPresetApply>&, juce::String error);
    ConsoleState console = makeDefaultConsoleState();
    bool publishingInserts = false;
    void prepareChannelInsert (const ConsoleChannelId&, const juce::String& identifier, int replaceSlot,
                               EffectScope, PluginInsertionCallback);
    juce::Result commitConsole (ConsoleState, bool mixChanged = true);
    juce::Result consoleFailure (juce::String);
    juce::Result editChannel (const ConsoleChannelId&, const std::function<void (ConsoleChannelState&)>&,
                              bool virtualOnly = false, bool mixChanged = true);
    struct RestoreSlot { ConsoleChannelId channelId; EffectSlotState slot; };
    void startChannelRestore (std::vector<RestoreSlot>, bool retry = false);
    static bool channelActive (const ConsoleChannelState&, OutputLayout);
    LoudnessPreferences loudnessPreferences;
    LoudnessScanService loudnessScan;
    LoudnessScanUpdate loudnessScanStatus;
    struct NormalizationEntry
    {
        TrackItem source;
        std::shared_ptr<std::atomic<float>> gain;
    };
    std::map<juce::String, NormalizationEntry> normalizationGains;
    std::map<juce::String, juce::String> albumSignatures;
    uint64_t comparisonEffectRevision = 0, comparisonParameterRevision = 0;
    void pollLoudnessScan();
    void refreshNormalizationGains();
    std::shared_ptr<std::atomic<float>> normalizationGainFor (const TrackItem&);
    RemotePlaybackService remotePlayback;
    struct PendingRemote
    {
        juce::String id;
        std::shared_ptr<PreparedAudioReader> lease;
        std::optional<PlaylistPlaybackPlan> tail;
        std::vector<juce::String> remaining;
        std::optional<PlaylistNavigation> retryNavigation;
        std::unordered_set<juce::String> unavailableSources;
        bool queueEdited = false;
        std::optional<juce::String> selectionOrigin;
        bool restoringSession = false;
        PreparedAudioFormat expected;
        std::optional<PreparedAudioFormat> previousPresentation;
        RemotePlaybackService::ErrorText presentationError;
        ObjectAudio::ObjectMix objectMix;
        Spatial::Monitor monitor;
        double target = 0, fraction = -1;
        bool ratio = false;
    };
    std::optional<PendingRemote> pendingRemote, heldRemote;
    std::shared_ptr<PreparedAudioReader> layoutPreparation;
    uint64_t layoutRequest = 0;
    using PreparedOutputChange = std::function<juce::String (std::shared_ptr<PreparedAudioReader>)>;
    juce::String prepareOutputChange (OutputLayout, PreparedOutputChange, std::function<void (juce::String)> onFailure = {}, bool prefillCurrent = false);
    void retireOutputPreparation (juce::String);
    juce::String applyDefaultOutput (std::shared_ptr<PreparedAudioReader>, bool automatic);
    std::function<void (juce::String)> outputPreparationFailed;
    void finishPreparedOutput (uint64_t request, uint64_t restoreGeneration, AudioPlaybackProgress, OutputLayout, PreparedOutputChange, juce::String error = {});
    juce::String applySampleRate (double, std::shared_ptr<PreparedAudioReader>);
    juce::String applyOutputLayout (OutputLayout, MonitorMode, std::shared_ptr<PreparedAudioReader>);
    uint64_t remoteRequest = 0;
    struct RemoteError
    {
        RemoteError (juce::String message = {}, RemotePlaybackService::ErrorText render = {}, uint64_t sequence = 0)
            : original (std::move (message)), describe (std::move (render)), id (sequence) {}
        juce::String text() const { return describe ? describe() : original; }
        juce::String original;
        RemotePlaybackService::ErrorText describe;
        uint64_t id = 0;
    };
    uint64_t remoteErrorSequence = 0;
    RemoteError remoteError;
    void setRemoteError (juce::String, RemotePlaybackService::ErrorText = {});
    double heldRemotePosition = 0;
    void cancelRemotePlayback (const TrackSource* preserveAddress = nullptr);
    void refreshRemoteSources (const std::function<bool (const TrackSource&)>& affected, bool representationChanged);
    void prepareRemote (TrackItem, double, bool, const PlaylistPlaybackPlan* = nullptr,
                        std::optional<PreparedAudioFormat> initial = {});
    AudioPlaybackItem playbackItem (const TrackItem&, uint64_t,
                                    std::function<std::optional<PreparedAudioFormat>()>* observed = nullptr,
                                    std::optional<PreparedAudioFormat> preparedFormat = {});
    PreparedAudioFormat observedPresentation (const TrackItem&, const AudioPlaybackProgress&) const;
    void recordRemotePresentation (const juce::String& occurrenceId, const PreparedAudioFormat&);
    PreparedAudioFormat heldPresentation;
    std::optional<juce::String> pendingDefaultTarget, preparingDefaultTarget;
    bool usesPreparedPlayback (const TrackItem&) const;
    AudioEngine audioEngine;
    std::atomic<uint64_t>& pluginStateRevision = audioEngine.effectStateChanges().revision;
    LiveInputDevice selectedAudioInput;
    juce::String heldFileTrackId;
    bool heldFileSystemPlayback = false;
    TransportIntent heldFileIntent = TransportIntent::stopped;
    juce::String reportedLiveInputError, pendingLiveInputError;
    juce::String pendingPluginHostError;
    bool liveInputCaptureAttempted = false;
    void returnToMusicLibrary (bool restoreIntent);
    PluginManager pluginManager;
    TrackMetadataReader metadataReader;
    ArtworkStore artworkStore;
    std::unordered_set<std::string> savedArtworkReferences;
    std::unordered_set<std::string> durableArtworkReferences;
    bool artworkReferencesKnown = true;
    juce::StringArray deferredArtworkRemoval;
    juce::ThreadPool artworkJobs { 1 };
    std::map<juce::String, uint64_t> artworkRequests;
    uint64_t nextArtworkRequest = 0;
    PlaybackCoordinator playbackCoordinator;
    juce::String lastPlayedOccurrence;
    void recordStartedOccurrence();
    PlaybackCheckpoint playbackCheckpoint;
    WorkspaceMode workspaceMode = WorkspaceMode::listening;
    ListeningView preferredListeningView = ListeningView::deck;
    bool darkAppearance = false;
    bool systemDarkAppearance = false;
    AppearanceMode appearanceMode = AppearanceMode::light;
    bool compactCollection = false;
    ArtworkStyle artworkStyle = ArtworkStyle::cover;
    ArtworkPreferences artworkPreferences;
    bool sourceEffectsUsed = false;
    int vuReferenceDb = defaultVuReferenceDb;
    juce::Colour themeAccentColour { 0xff60646a };
    VisualiserWorkspaceState visualiserWorkspace;
    DesktopLyricsPreferences desktopLyricsPreferences;
    SongTransitionSettings songTransitionSettings;
    SkinPersistenceState skinPersistenceState;
    AudioDevicePreferences audioDevicePreferences;
    juce::String lastRateTrack, rateFallback;
    double attemptedRate = 0;
    void resetRateAttempt();
    bool matchSourceRate();
    void installPolicy (OutputPolicy);
    std::optional<juce::String> selectDeviceProfile (const juce::String&, bool followDefault);
    juce::Result startPresetApply (PresetKind, const juce::String&, PluginInsertionCallback, std::function<void()>,
                                   std::optional<DeviceProfile>, bool followDefault, juce::String automaticOccurrence = {});
    void rememberDeviceVolume();
    void resolveStartupProfile (PlayerAppState&);
    OutputLayout preferredOutputLayout = OutputLayout::stereo;
    OutputLayout beforeMixReturnLayout = OutputLayout::stereo;
    MonitorMode beforeMixReturnMonitor = MonitorMode::binaural;
    juce::String lastStatusMessage;
    juce::String audioInitialisationError;
    std::shared_ptr<std::atomic_bool> lifetimeFlag { std::make_shared<std::atomic_bool> (true) };
    uint64_t effectChainRevision = 0, selectedChannelRevision = 0;
    uint64_t stateRevision = 0;
    uint64_t capturedPluginStateRevision = 0;
    uint64_t synchronizedPluginStateRevision = 0;
    void synchronizeNativeEffectBypass();
    PluginRestoreGuard restoreGuard;
    bool restoringEffects = false;
    uint64_t effectRestoreGeneration = 0;
    AudioPlaybackPlan playbackPlan;
    std::map<juce::String, uint64_t> transitionSourceRevisions;
    struct PublishedTrack
    {
        juce::String id;
        std::function<std::optional<PreparedAudioFormat>()> observed;
    };
    std::unordered_map<uint64_t, PublishedTrack> playbackTracks;
    struct PlaybackFailure
    {
        uint64_t firstUnplayed;
        std::optional<uint64_t> lastBufferedPass;
        RemotePlaybackService::ErrorText describeError;
    };
    std::unordered_map<uint64_t, PlaybackFailure> failedPlaybackItems;
    struct QueueSkip
    {
        RemotePlaybackService::ErrorText describeError;
        bool afterPlayback = false;
    };
    std::map<juce::String, QueueSkip> pendingQueueSkips;
    void recordQueueSkip (const juce::String&, RemotePlaybackService::ErrorText = {}, bool afterPlayback = false);
    void clearQueueFailure (const juce::String&);
    void reportPlaybackFailure (const juce::String& id, juce::String error,
                                RemotePlaybackService::ErrorText describe = {});
    uint64_t playbackGeneration = 0;
    uint64_t playbackSequence = 0;
    uint64_t selectionRevision = 0;
    uint64_t playbackQueueRevision = 0;
    bool upcomingPlaybackDirty = false;
    bool radioEnabled = false;
    std::optional<TrackItem> radioCandidate;
    std::unordered_set<std::string> radioExclusions;
    bool radioExhausted = false;
    juce::String commitRadioTrack();
    bool prepareRadio (const AudioPlaybackProgress&);
    juce::StringArray restoreDiagnostics;

    bool execute (const PlaybackAction& action);
    juce::String pendingDefaultOutputError;
    void rememberAudioDeviceSettings();
    void rememberOutputRouting();
    juce::String restoreAudioDeviceSettings (const PlayerAppState&);
    bool loadTrackById (const juce::String& trackId, bool shouldPlay,
                        std::optional<PlaylistNavigation> navigation = {},
                        const PlaylistPlaybackPlan* publishedTail = nullptr, double startSeconds = 0.0);
    [[nodiscard]] std::optional<PlaylistPlaybackPlan> selectionTail (const juce::String&) const;
    bool startPlaybackAt (const juce::String&, bool shouldPlay, std::optional<PlaylistPlaybackPlan> tail = {});
    bool navigatePlayback (PlaylistNavigation, bool shouldPlay);
    bool playCandidates (PlaylistNavigation, bool shouldPlay, PlaylistPlaybackPlan, bool published,
                         std::unordered_set<juce::String> unavailableSources = {});
    struct PublishedQueue
    {
        PlaylistPlaybackPlan navigation;
        std::vector<uint64_t> sequences;
    };
    [[nodiscard]] PublishedQueue publishedQueueFrom (uint64_t sequence) const;
    bool refreshUpcomingPlayback (const PlaylistPlaybackPlan* publishedTail = nullptr,
                                  std::optional<TrackItem> radio = {});
    void refreshRemotePreloads();
    juce::String preloadPlanKey;
    bool synchronizePlayback (const AudioPlaybackProgress&, bool finishQueue, bool* preparationFailed,
                              bool planRadio = false);
    [[nodiscard]] juce::String getSelectedTrackId() const;
    [[nodiscard]] bool restoreStateSnapshot (PlayerAppState, juce::File recoveryDirectory, bool skipPlugins);
    void restoreNextEffect (std::shared_ptr<std::vector<RestoreSlot>> slots, size_t index,
                            uint64_t generation);
    [[nodiscard]] std::vector<int> getAvailableEffectSlotIds (const ConsoleChannelId&) const;
};
