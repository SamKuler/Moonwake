#include "app/PlayerController.h"
#include "i18n/TranslationManager.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/SystemAudioFeed.h"
#include "fixtures/WavServer.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace
{
struct NativeState
{
    SystemPlaybackStatus status;
    bool playing = false;
    SystemPlaybackMedia media;
    bool open = false;
    int opens = 0, closes = 0;
};
class NativePlayer final : public SystemPlaybackBackend
{
public:
    explicit NativePlayer (NativeState& s) : state (s) {}
    juce::Result open (const SystemPlaybackMedia& media, const SystemPlaybackDevice&, double position) override
    {
        state.open = true; ++state.opens; state.media = media;
        state.status = { true, false, false, position, 10.0, {} };
        return juce::Result::ok();
    }
    void close() override { if (state.open) ++state.closes; state.open = false; }
    void setPlaying (bool playing) override { state.playing = playing; }
    bool seek (double position) override { state.status.positionSeconds = position; state.status.ended = false; return true; }
    void setGain (double) override {}
    juce::Result setDevice (const SystemPlaybackDevice&) override { return juce::Result::ok(); }
    SystemPlaybackStatus poll() override { return state.status; }
private:
    NativeState& state;
};
class TestPlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override
    { return { { "fixture-input", "Offline input", 0, false } }; }
};
class SystemPlaybackControllerTests final : public juce::UnitTest
{
public:
    SystemPlaybackControllerTests() : UnitTest ("SystemPlaybackController", "audio") {}
    void runTest() override
    {
        beginTest ("Switching output preserves selected media, paused position and stored effect bypass");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        const auto file = root.getChildFile ("original.wav");
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
            expect (writer != nullptr);
            if (! writer) return;
            juce::AudioBuffer<float> audio (2, 480000); audio.clear();
            for (int i = 0; i < audio.getNumSamples(); ++i) audio.setSample (0, i, 0.1f);
            expect (writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
        }
        NativeState native;
        TestPlayer player (std::make_unique<LibraryAudioBackend>(), PluginScannerConfiguration {},
            root.getChildFile ("art"), root.getChildFile ("cache"), MusicSourceStore {}, MusicSourceRuntime {}, {},
            [&] { return std::make_unique<NativePlayer> (native); });
        player.addFiles ({ file });
        expect (player.selectTrack (0));
        expect (player.seekToSeconds (2.5));
        player.setAllEffectsBypassed (true);

        expect (! player.isSystemPlaybackEnabled());
        const auto id = player.getViewState().selectedTrackId;
        expect (player.setSystemPlaybackEnabled (true), player.getLastStatusMessage());
        player.synchronizePlayback();
        expect (player.isSystemPlaybackActive());
        expect (native.media.file == file);
        expect (! native.playing);
        expectEquals (player.getViewState().selectedTrackId, id);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 2.5, 0.0001);
        expect (player.getViewState().allEffectsBypassed);
        expect (player.setSystemPlaybackEnabled (false), player.getLastStatusMessage());
        expect (! native.open);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 2.5, 0.0001);
        expect (! player.isPlaying());
        expect (player.getViewState().allEffectsBypassed);

        beginTest ("Playing intent survives switching paths and paused native seeking remains paused");
        expect (player.setPlaying (true));
        expect (player.setSystemPlaybackEnabled (true), player.getLastStatusMessage());
        player.synchronizePlayback();
        expect (native.playing && player.isPlaying());
        expect (player.setPlaying (false));
        expect (player.seekToSeconds (4.0));
        player.synchronizePlayback();
        expect (! native.playing && ! player.isPlaying());
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 4.0, 0.0001);

        beginTest ("Persisted preference restores native playback at the paused checkpoint");
        PlayerAppState saved;
        juce::String snapshotError;
        expect (player.captureStateSnapshot (saved, snapshotError), snapshotError);
        expect (saved.systemPlaybackEnabled);
        const auto decoded = AppStateStore::fromValueTree (AppStateStore::toValueTree (saved));
        expect (decoded.systemPlaybackEnabled);
        auto legacy = AppStateStore::toValueTree (saved); legacy.removeProperty ("systemPlayback", nullptr);
        expect (! AppStateStore::fromValueTree (legacy).systemPlaybackEnabled);
        expect (player.setSystemPlaybackEnabled (false));
        const auto stateFile = root.getChildFile ("state.xml");
        expect (AppStateStore::writeAtomically (decoded, stateFile, snapshotError), snapshotError);
        expect (player.loadState (stateFile, root.getChildFile ("plugins.xml")), player.getLastStatusMessage());
        player.synchronizePlayback();
        expect (player.isSystemPlaybackActive());
        expect (! player.isPlaying());
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 4.0, 0.0001);

        beginTest ("Live input with unknown channel metadata remains selectable and returning to music restores native position");
        expect (player.selectAudioInput ("fixture-input").isEmpty(), player.getLastStatusMessage());
        expect (player.getViewState().liveInputSelected && player.getViewState().canPlay);
        expect (player.isSystemPlaybackEnabled() && ! player.isSystemPlaybackActive());
        expect (! native.open);
        expect (player.selectAudioInput ({}).isEmpty());
        player.synchronizePlayback();
        expect (player.isSystemPlaybackActive());
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 4.0, 0.0001);
        expect (! player.isPlaying());

        beginTest ("Capture cleanup errors survive input changes and are consumed once on the control thread");
        for (const auto stopFirst : { false, true })
        {
            const auto previous = I18n::currentLanguage();
            juce::ScopeGuard language { [previous] { I18n::setLanguage (previous); } };
            SystemAudioFeed feed;
            PlayerController live (std::make_unique<LibraryAudioBackend>());
            expect (live.selectAudioInput (moonwake::live::systemAudioDeviceID).isEmpty());
            expect (live.setPlaying (true));
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            expectEquals (live.getLiveInputStatus().name, I18n::tr ("studio.systemAudio"));
            expectEquals (live.getViewState().selectedTrackTitle, I18n::tr ("studio.systemAudio"));
            const juce::String message = "System audio did not stop completely (Core Audio -50). "
                                         "Quit Moonwake to release the audio capture and restore source sound.";
            feed.failOnStop (message);
            if (stopFirst) expect (! live.setPlaying (false));
            expectEquals (live.selectAudioInput ({}), message);
            expectEquals (live.getLastStatusMessage(), message);
            expect (! live.isLiveInputSelected());
            live.synchronizePlayback();
            const auto error = live.takeAudioOutputError();
            expectEquals (error, message);
            const auto translated = I18n::diagnostic (error);
            expect (translated != error && translated.contains ("-50") && translated.contains ("Moonwake"));
            expect (live.takeAudioOutputError().isEmpty());
        }

        beginTest ("Switching a saved loop follows the system input clock and a spatial reset keeps its library");
        {
            SystemAudioFeed feed;
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto& device = *backend;
            PlayerController live (std::move (backend));
            expect (live.selectAudioInput (moonwake::live::systemAudioDeviceID).isEmpty());
            if (! live.setPlaying (true)) { expect (false, live.getLastStatusMessage()); return; }
            Spatial::Settings scene;
            scene.mode = Spatial::Mode::point;
            scene.period = 4;
            scene.path[0] = { -65.f, 10.f, 1.f };
            scene.path[1] = { -130.f, 25.f, 1.5f };
            scene.pathSize = 2;
            live.setSpatialSettings (scene);
            expect (live.saveSpatialPathPreset ("Sweep").wasOk());
            const auto pathId = live.currentSpatialPathPresetId();
            scene.motion = Spatial::Motion::custom;
            scene.path[0].azimuth = 45.f;
            scene.path[1].azimuth = 105.f;
            scene.period = 12;
            live.setSpatialSettings (scene);
            const auto attachments = device.callbackAttachments;
            juce::AudioBuffer<float> pcm (2, 256);
            feed.push (8);
            for (int i = 0; i < 64; ++i)
            {
                feed.push();
                device.render (pcm);
            }
            const auto time = live.spatialPositionSeconds();
            const auto before = Spatial::at (scene, time);
            expect (time > Spatial::pathEntryDuration && live.applySpatialPathPreset (pathId).wasOk());
            const auto after = live.getSpatialSettings();
            expectEquals (after.pathEntry, time);
            expect (Spatial::at (after, time) == before);
            expect (Spatial::at (after, time + Spatial::pathEntryDuration).azimuth < 0.f);
            expect (live.canResetStage (PlayerController::StageReset::spatial));
            expect (live.resetStage (PlayerController::StageReset::spatial).wasOk());
            expect (live.getSpatialSettings().mode == Spatial::Mode::direct && live.getSpatialSettings().pathSize == 0);
            expect (live.applySpatialPathPreset (pathId).wasOk() && live.getSpatialSettings().mode == Spatial::Mode::point);
            expectEquals (device.callbackAttachments, attachments);
            expect (live.setPlaying (false));
        }

#if JUCE_MAC
        beginTest ("Native media resolution skips the failed occurrence while output errors retain the selection");
        {
            NativeState session;
            TestPlayer playback (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("media-art"),
                                 root.getChildFile ("media-cache"), MusicSourceStore {}, {}, {},
                                 [&] { return std::make_unique<NativePlayer> (session); });
            expect (playback.setSystemPlaybackEnabled (true));
            playback.setRemotePlaybackResolver ([] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
            {
                return juce::Result::fail ("Media address unavailable.");
            });
            TrackMetadataResult remote;
            remote.ok = true;
            remote.track.source.kind = TrackSource::Kind::catalog;
            remote.track.source.provider = "fixture";
            remote.track.source.itemId = "offline";
            const auto local = TrackMetadataReader().read (file);
            playback.importPreparedTracks ({ local, remote }, "all");
            playback.setShuffleEnabled (true);
            expect (playback.playLibraryTracks ({ local.track.id }));
            expect (playback.enqueueLibraryTracks ({ remote.track.id, local.track.id, local.track.id }, true));
            const auto rows = playback.getPlaybackQueue();
            if (rows.size() != 4) { expect (false); return; }
            playback.synchronizePlayback();
            session.status.ended = true;
            const auto pollUntil = [&] (const auto& complete)
            {
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
                while (juce::Time::getMillisecondCounterHiRes() < deadline)
                {
                    playback.synchronizePlayback();
                    if (complete()) return true;
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
                }
                return false;
            };
            expect (pollUntil ([&] { return playback.handlePlaybackReadError(); }));
            playback.synchronizePlayback();
            expect (session.playing && playback.getLoadedTrackId() == rows[2].track.id);
            expect (playback.getPlaylist().playbackFailed (rows[1].track.id));
            expect (playback.takeQueueSkipNotice() && ! playback.takeQueueSkipNotice());
            expect (playback.getViewState().remotePlaybackError.isEmpty());
            expect (playback.getLibrary().getPlayHistory().size() == 2);

            WavServer source;
            playback.setRemotePlaybackResolver ([media = source.resource()] (const TrackSource&, const std::atomic_bool&,
                                                                              ResolvedMusicResource& result)
            {
                result = media;
                return juce::Result::ok();
            });
            expect (! playback.getPlaylist().playbackFailed (rows[1].track.id));
            expect (playback.previousTrack() && playback.getLoadedTrackId() == rows[0].track.id,
                    "A failed native opener must not become a previous song");
            expect (playback.selectTrack (playback.getPlaylist().indexOfId (rows[1].track.id), true));
            expect (pollUntil ([&] { return session.open && ! playback.getViewState().loading; }));
            session.status.error = "Audio output unavailable.";
            expect (pollUntil ([&] { return playback.handlePlaybackReadError(); }));
            expect (playback.getLoadedTrackId().isEmpty() && ! playback.isPlaying());
            expect (playback.getPlaylist().getSelectedTrack()->id == rows[1].track.id
                    && ! playback.getPlaylist().playbackFailed (rows[1].track.id) && ! playback.takeQueueSkipNotice());
        }

        beginTest ("Unknown duration keeps its pending seek and source refresh stays on the native path");
        {
            WavServer server (1000);
            // The native test backend accepts headerless PCM without a container probe.
            server.wav.reset();
            server.genericMime = true;
            for (int frame = 0; frame < 1000; ++frame) server.wav.writeShort (WavServer::sample (frame));
            std::atomic_bool release { false };
            juce::ScopeGuard releaseWorker { [&] { release = true; } };
            const auto resolver = [&] (const TrackSource&, const std::atomic_bool& cancelled, ResolvedMusicResource& resource)
            {
                while (! release && ! cancelled) juce::Thread::sleep (1);
                resource = server.resource();
                return cancelled ? juce::Result::fail ("Cancelled") : juce::Result::ok();
            };
            player.setRemotePlaybackResolver (resolver);
            TrackMetadataResult track;
            track.ok = true; track.track.id = juce::Uuid().toString(); track.track.title = "Native format";
            track.track.available = true; track.track.durationSeconds = 0;
            track.track.source.kind = TrackSource::Kind::catalog;
            track.track.source.provider = "fixture"; track.track.source.itemId = "native-only";
            player.importPreparedTracks ({ track }, "all");
            const auto priorHistory = player.getLibrary().getPlayHistory();
            expect (player.playLibraryTracks ({ track.track.id }));
            expect (player.setPlaying (false));
            expect (player.seekToSeconds (4.25));
            PlayerAppState pending;
            expect (player.captureStateSnapshot (pending, snapshotError), snapshotError);
            expectWithinAbsoluteError (pending.playbackPositionSeconds, 4.25, 0.0001);
            const auto awaitNative = [&]
            {
                const auto end = juce::Time::getMillisecondCounterHiRes() + 5000.0;
                do
                {
                    player.synchronizePlayback();
                    if (! player.getViewState().loading) return true;
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
                } while (juce::Time::getMillisecondCounterHiRes() < end);
                return false;
            };
            release = true;
            expect (awaitNative(), player.getLastStatusMessage());
            expect (native.open && ! native.playing);
            expect (player.getLibrary().getPlayHistory() == priorHistory);
            const auto beforeRefresh = native.opens;
            player.setRemotePlaybackResolver (resolver);
            expect (awaitNative(), player.getLastStatusMessage());
            expectEquals (native.opens, beforeRefresh + 1);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 4.25, 0.0001);
            expect (! player.isPlaying());
            expect (player.setPlaying (true));
            player.synchronizePlayback();
            expectEquals (static_cast<int> (player.getLibrary().getPlayHistory().size()), static_cast<int> (priorHistory.size()) + 1);
            expect (player.setPlaying (false));
            juce::MemoryBlock original (server.wav.getDataSize());
            expect (native.media.stream != nullptr);
            if (native.media.stream)
                expectEquals (native.media.stream->readAt (0, original.getData(), static_cast<int> (original.getSize())), static_cast<int> (original.getSize()));
            expect (original == juce::MemoryBlock (server.wav.getData(), server.wav.getDataSize()));
            // Return to the ordinary file for the following processed-playback recovery.
            player.addFiles ({ file });
            int localIndex = -1;
            for (int i = 0; i < player.getPlaylist().size(); ++i)
                if (player.getPlaylist().getTrack (i)->file == file) localIndex = i;
            expect (localIndex >= 0 && player.selectTrack (localIndex));
            expect (player.setSystemPlaybackEnabled (false));
            expect (player.setSystemPlaybackEnabled (true));
            player.synchronizePlayback();
        }
#endif

        beginTest ("Reloading the same occurrence after a native read error records a new playback start");
        expect (player.setPlaying (true));
        player.synchronizePlayback();
        const auto failedOccurrence = player.getLoadedTrackId();
        const auto previousPlayCount = static_cast<int> (player.getLibrary().getPlayHistory().size());
        native.status.error = "Native audio read failed.";
        player.synchronizePlayback();
        expect (player.handlePlaybackReadError());
        expect (player.getLoadedTrackId().isEmpty());
        expect (player.setPlaying (true));
        player.synchronizePlayback();
        expectEquals (player.getLoadedTrackId(), failedOccurrence);
        expectEquals (static_cast<int> (player.getLibrary().getPlayHistory().size()), previousPlayCount + 1);
        expect (player.setPlaying (false));
        expect (player.seekToSeconds (2.0));
        expect (player.setPlaying (true));
        player.synchronizePlayback();
        expectEquals (static_cast<int> (player.getLibrary().getPlayHistory().size()), previousPlayCount + 1);

        beginTest ("Radio waits for native readiness and skips a failed opener without recording it");
        {
            NativeState session;
            TestPlayer radio (std::make_unique<LibraryAudioBackend>(), PluginScannerConfiguration {},
                root.getChildFile ("radio-art"), root.getChildFile ("radio-cache"), MusicSourceStore {},
                MusicSourceRuntime {}, {}, [&] { return std::make_unique<NativePlayer> (session); });
            const auto rejected = root.getChildFile ("rejected.wav"), fallback = root.getChildFile ("fallback.wav");
            expect (file.copyFileTo (rejected) && file.copyFileTo (fallback));
            TrackMetadataReader reader;
            auto seed = reader.read (file), first = reader.read (rejected), second = reader.read (fallback);
            seed.track.artist = first.track.artist = "North";
            second.track.artist = "West";
            seed.track.genre = first.track.genre = second.track.genre = "Jazz";
            radio.importPreparedTracks ({ seed, first, second }, "all");
            expect (radio.setSystemPlaybackEnabled (true));
            radio.setRadioEnabled (true);
            expect (radio.playLibraryTracks ({ seed.track.id }));
            radio.synchronizePlayback();
            session.status.ended = true;
            radio.synchronizePlayback();
            expect (session.media.file == rejected && radio.getPlaylist().size() == 1);
            session.status.ready = false;
            PlayerAppState pending;
            expect (radio.captureStateSnapshot (pending, snapshotError), snapshotError);
            expect (pending.playlist.size() == 1 && pending.library.getPlayHistory().size() == 1);
            session.status.error = "Native decoder rejected this file.";
            radio.synchronizePlayback();
            expect (radio.handlePlaybackReadError());
            expect (session.media.file == fallback && radio.getPlaylist().size() == 1);
            radio.synchronizePlayback();
            expect (session.playing && radio.getPlaylist().size() == 2);
            expectEquals (radio.getPlaylist().getSelectedTrack()->libraryId, second.track.id);
            const auto& history = radio.getLibrary().getPlayHistory();
            expect (history.size() == 2 && history.front().trackId == second.track.id);
            expect (radio.getLibrary().getTrack (first.track.id)->available);
        }

       #if JUCE_MAC
        beginTest ("Removing a WebDAV connection during a native Radio handoff replaces the pending source");
        {
            WavServer server (1000);
            MusicSourceStore store (root.getChildFile ("radio-sources.xml"));
            MusicSourceConfiguration config;
            config.preloadTracks = 0;
            config.webDavConnections.push_back ({ "fixture", "Fixture",
                server.resource().url.toString (true).upToLastOccurrenceOf ("/", false, false) });
            expect (store.save (config).wasOk());
            NativeState session;
            TestPlayer radio (std::make_unique<LibraryAudioBackend>(), PluginScannerConfiguration {},
                root.getChildFile ("dav-art"), root.getChildFile ("dav-cache"), store,
                MusicSourceRuntime {}, {}, [&] { return std::make_unique<NativePlayer> (session); });
            const auto fallback = root.getChildFile ("alternative.wav");
            expect (file.copyFileTo (fallback));
            TrackMetadataReader reader;
            auto seed = reader.read (file), local = reader.read (fallback);
            TrackMetadataResult remote;
            remote.ok = true;
            remote.track.title = "Remote";
            remote.track.source.kind = TrackSource::Kind::webdav;
            remote.track.source.connectionId = "fixture";
            remote.track.source.path = "media.wav";
            seed.track.artist = remote.track.artist = "North";
            local.track.artist = "West";
            seed.track.genre = remote.track.genre = local.track.genre = "Jazz";
            radio.importPreparedTracks ({ seed, remote, local }, "all");
            expect (radio.setSystemPlaybackEnabled (true));
            radio.setRadioEnabled (true);
            expect (radio.playLibraryTracks ({ seed.track.id }));
            radio.synchronizePlayback();
            session.status.ended = true;
            radio.synchronizePlayback();
            expect (radio.getViewState().loading && ! session.open);
            expect (radio.musicSources().removeConnection ("fixture").wasOk());
            expect (session.media.file == fallback && session.playing);
            radio.synchronizePlayback();
            expect (radio.getPlaylist().size() == 2 && radio.getPlaylist().getSelectedTrack()->libraryId == local.track.id);
        }
       #endif

        beginTest ("Native format or output failures retain the file for processed playback");
        native.status.error = "Native decoder does not support this presentation.";
        player.synchronizePlayback();
        expect (player.handlePlaybackReadError());
        expect (player.getLastStatusMessage().contains ("Native decoder"));
        const auto* selected = player.getPlaylist().getSelectedTrack();
        expect (selected != nullptr && selected->available);
        expect (player.setSystemPlaybackEnabled (false));
        expect (player.setPlaying (true));
        expect (! native.open);
        expect (player.isPlaying());

        beginTest ("A mode change disables CUE playback in existing search results while preserving queue and save actions");
        auto cue = TrackMetadataReader().read (file);
        cue.track.title = "Excerpt";
        cue.track.cueRange = AudioTrackRange { 48000, 144000, 48000 };
        cue.track.durationSeconds = cue.track.cueRange->durationSeconds();
        player.importPreparedTracks ({ cue }, "all");
        auto& sources = player.musicSources();
        sources.globalSearch ("Excerpt", false);
        const auto& search = sources.globalSearchView();
        expect (search.results.size() == 1);
        if (search.results.size() != 1) return;
        const auto hit = search.results.front();
        expect (hit.track.available);
        const auto original = player.getLoadedTrackId();
        const auto size = player.getPlaylist().size();
        expect (player.setSystemPlaybackEnabled (true));
        expect (! search.results.front().track.available);
        for (auto action : { CatalogTrackAction::play, CatalogTrackAction::enqueue, CatalogTrackAction::playNext })
            expect (sources.useSearchResult (hit, action).failed());
        expect (! player.playLibraryTracks ({ hit.track.libraryId }));
        const auto destination = player.createSavedPlaylist ("CUE selections");
        expect (sources.useSearchResult (hit, CatalogTrackAction::library, destination).wasOk());
        expect (sources.useSearchResult (hit, CatalogTrackAction::favourite).wasOk());
        expect (player.getLibrary().isFavourite (hit.track.libraryId));
        const auto* list = player.getLibrary().getPlaylist (destination);
        expect (list && list->entries.size() == 1 && list->entries.front().trackId == hit.track.libraryId);
        expect (player.getPlaylist().size() == size && player.getLoadedTrackId() == original);
        const auto disabled = search.results.front();
        expect (player.setSystemPlaybackEnabled (false));
        expect (search.results.front().track.available);
        expect (sources.useSearchResult (disabled, CatalogTrackAction::play).wasOk());
        expect (player.getPlaylist().size() == 1 && player.getPlaylist().getTrack (0)->cueRange == cue.track.cueRange);
    }
};
SystemPlaybackControllerTests systemPlaybackControllerTests;
}
