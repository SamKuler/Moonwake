#include "app/PlayerController.h"
#include "state/StateRestoreService.h"
#include "state/ListeningPresetStore.h"
#include "library/ArtworkStore.h"
#include "fixtures/TemporaryDirectoryCleanup.h"

#include <juce_events/juce_events.h>

#include <stdexcept>

namespace
{
bool dispatchRestoreUntil (const std::function<bool()>& complete)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
    while (! complete() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return complete();
}

class RestoreOfflineBackend final : public IAudioDeviceBackend
{
public:
    juce::String initialiseWithDefaultDevices (int, int) override { return "No test device."; }
    juce::StringArray getOutputDeviceNames() const override { return {}; }
    AudioDeviceBackendState getCurrentDeviceState() const override { return {}; }
    juce::AudioDeviceManager::AudioDeviceSetup getAudioDeviceSetup() const override { return {}; }
    juce::String setAudioDeviceSetup (
        const juce::AudioDeviceManager::AudioDeviceSetup&, bool) override { return "No test device."; }
    void addAudioCallback (juce::AudioIODeviceCallback*) override {}
    void removeAudioCallback (juce::AudioIODeviceCallback*) override {}
};

class StateRestoreServiceTests final : public juce::UnitTest
{
public:
    StateRestoreServiceTests() : UnitTest ("StateRestoreService", "state") {}

    void runTest() override
    {
        const juce::File statePath ("/tmp/moonwake-restore-fixture.xml");

        beginTest ("prepares off the message thread while the UI dispatches messages");
        {
            juce::WaitableEvent entered;
            juce::WaitableEvent release;
            std::atomic_bool workerThread { false };
            StateRestoreService service ([&] (const juce::File&, const juce::File&,
                                              const std::atomic_bool*)
            {
                workerThread.store (! juce::MessageManager::getInstance()->isThisTheMessageThread());
                entered.signal();
                release.wait (2000);
                StateRestoreResult result;
                result.state.emplace();
                return result;
            });
            bool completed = false;
            bool busyDuringCompletion = false;
            bool uiDispatched = false;
            expect (service.start (statePath, {}, [&] (StateRestoreResult result)
            {
                completed = true;
                busyDuringCompletion = service.isRunning();
                expect (juce::MessageManager::getInstance()->isThisTheMessageThread());
                expect (result.state.has_value());
            }));
            expect (entered.wait (1000));
            expect (workerThread.load());
            expect (! service.start (statePath, {}, [] (StateRestoreResult) {}));
            juce::MessageManager::callAsync ([&] { uiDispatched = true; });
            expect (dispatchRestoreUntil ([&] { return uiDispatched; }));
            expect (! completed);
            release.signal();
            expect (dispatchRestoreUntil ([&] { return completed; }));
            expect (busyDuringCompletion);
            expect (! service.isRunning());
        }

        beginTest ("cancellation also invalidates a completed result waiting for delivery");
        {
            StateRestoreService service ([] (const juce::File&, const juce::File&,
                                             const std::atomic_bool*)
            {
                StateRestoreResult result;
                result.state.emplace();
                result.pluginCache = std::make_unique<juce::XmlElement> ("KNOWNPLUGINS");
                return result;
            });
            bool completed = false;
            expect (service.start (statePath, {}, [&] (StateRestoreResult result)
            {
                expect (result.cancelled);
                expect (! result.state);
                expect (result.pluginCache == nullptr);
                completed = true;
            }));
            expect (service.waitForPendingRestore (1000));
            expect (! completed);
            service.cancel();
            expect (dispatchRestoreUntil ([&] { return completed; }));
        }

        beginTest ("destroying the service suppresses queued completion");
        {
            bool completed = false;
            {
                StateRestoreService service ([] (const juce::File&, const juce::File&,
                                                 const std::atomic_bool*)
                {
                    StateRestoreResult result;
                    result.state.emplace();
                    return result;
                });
                expect (service.start (statePath, {}, [&] (StateRestoreResult) { completed = true; }));
                expect (service.waitForPendingRestore (1000));
            }
            bool drained = false;
            juce::MessageManager::callAsync ([&] { drained = true; });
            expect (dispatchRestoreUntil ([&] { return drained; }));
            expect (! completed);
        }

        beginTest ("reports preparation exceptions to the completion callback");
        {
            StateRestoreService service ([] (const juce::File&, const juce::File&,
                                             const std::atomic_bool*) -> StateRestoreResult
            {
                throw std::runtime_error ("fixture restore failure");
            });
            bool completed = false;
            expect (service.start (statePath, {}, [&] (StateRestoreResult result)
            {
                expect (! result.state);
                expect (result.errorMessage.contains ("fixture restore failure"));
                completed = true;
            }));
            expect (dispatchRestoreUntil ([&] { return completed; }));
        }

        beginTest ("prepares saved state and preserves a missing selection checkpoint");
        {
            const auto root = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("moonwake-state-restore", {});
            expect (root.createDirectory());
            const auto stateFile = root.getChildFile ("state.xml");
            const auto plugins = root.getChildFile ("plugins.xml");
            PlayerAppState saved;
            TrackItem missing { root.getChildFile ("missing.wav"), "Saved title", 120.0 };
            missing.id = "missing-id";
            missing.artist = "Saved artist";
            missing.libraryId = saved.library.upsertTrack (missing);
            const auto playlistId = saved.library.createPlaylist ("Saved list");
            const auto entries = saved.library.addToPlaylist (playlistId, { missing.libraryId, missing.libraryId });
            saved.library.setFavourite (missing.libraryId, true);
            saved.libraryCollectionId = "playlist:" + playlistId;
            saved.librarySearchQuery = "Saved artist";
            saved.playlist.addTrack (missing);
            saved.playbackPositionSeconds = 47.25;
            saved.activeSkinId = "example.skin";
            juce::String error;
            expect (AppStateStore::writeAtomically (saved, stateFile, error), error);
            expect (plugins.replaceWithText ("<KNOWNPLUGINS/>"));
            {
                StateRestoreService service (root.getChildFile ("artwork"));
                expectEquals (static_cast<int> (service.getProgress().second), 0);
                bool completed = false;
                expect (service.start (stateFile, plugins, [&] (StateRestoreResult prepared)
                {
                    expect (prepared.state.has_value());
                    const auto [done, total] = service.getProgress();
                    expectEquals (static_cast<int> (done), 1);
                    expectEquals (static_cast<int> (total), 1);
                    completed = true;
                }));
                expect (dispatchRestoreUntil ([&] { return completed; }));
            }
            auto result = StateRestoreService::prepare (stateFile, plugins, root.getChildFile ("artwork"));
            expect (result.errorMessage.isEmpty(), result.errorMessage);
            expect (result.state.has_value());
            expect (result.pluginCache != nullptr);
            if (result.state)
            {
                expectEquals (result.state->playlist.getSelectedTrack()->id, missing.id);
                expectEquals (result.state->playlist.getSelectedTrack()->artist, missing.artist);
                expect (! result.state->playlist.getSelectedTrack()->available);
                expectWithinAbsoluteError (result.state->playbackPositionSeconds, 47.25, 0.001);
                expectEquals (result.state->activeSkinId, saved.activeSkinId);
                expectEquals (result.state->playlist.getSelectedTrack()->libraryId, missing.libraryId);
                expect (! result.state->library.getTrack (missing.libraryId)->available);
                expect (result.state->library.getPlaylist (playlistId)->entries == entries);
                expect (result.state->library.isFavourite (missing.libraryId));
                expectEquals (result.state->libraryCollectionId, saved.libraryCollectionId);
                expectEquals (result.state->librarySearchQuery, saved.librarySearchQuery);
            }
            expect (stateFile.replaceWithText ("<MoonwakeState schemaVersion=\"999\"/>"));
            const auto incompatible = StateRestoreService::prepare (stateFile, plugins, {});
            expect (! incompatible.state);
            expect (incompatible.errorMessage.containsIgnoreCase ("newer"));
            expect (root.deleteRecursively());
        }

        beginTest ("restored artwork belongs to preparation until apply and saved references survive until acknowledgement");
        {
            const auto root = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("moonwake-restore-artwork", {});
            expect (root.createDirectory());
            const auto audio = root.getChildFile ("song.wav");
            {
                std::unique_ptr<juce::OutputStream> output = audio.createOutputStream();
                juce::WavAudioFormat wav;
                auto writer = wav.createWriterFor (output, juce::AudioFormatWriterOptions()
                    .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
                expect (writer != nullptr);
                if (writer != nullptr)
                {
                    juce::AudioBuffer<float> samples (2, 480);
                    samples.clear();
                    expect (writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples()));
                }
            }
            const auto cover = root.getChildFile ("cover.png");
            const auto writeCover = [&] (juce::Colour colour)
            {
                juce::Image image (juce::Image::RGB, 8, 8, true);
                image.clear (image.getBounds(), colour);
                juce::MemoryOutputStream encoded;
                expect (juce::PNGImageFormat().writeImageToStream (image, encoded));
                expect (cover.replaceWithData (encoded.getData(), encoded.getDataSize()));
            };
            writeCover (juce::Colours::red);
            TrackMetadataReader reader;
            auto metadata = reader.read (audio);
            expect (metadata.ok && ! metadata.artworkData.isEmpty());
            const auto cache = root.getChildFile ("cache");
            ArtworkStore artwork (cache);
            juce::String error;
            const auto originalKey = artwork.store ("original", metadata.artworkData, error);
            expect (artwork.isValid (originalKey), error);
            metadata.track.artworkCacheKey = originalKey;
            PlayerAppState saved;
            const auto id = saved.library.upsertTrack (metadata.track);
            const auto stateFile = root.getChildFile ("state.xml");
            expect (AppStateStore::writeAtomically (saved, stateFile, error), error);
            writeCover (juce::Colours::blue);
            expect (audio.setLastModificationTime (juce::Time (metadata.track.fileModifiedAtMs + 5000)));
            const auto cacheFileCount = [&]
            {
                return cache.findChildFiles (juce::File::findFiles, false, "*.png").size();
            };
            {
                auto dropped = StateRestoreService::prepare (stateFile, {}, cache);
                expect (dropped.state.has_value());
                expect (dropped.savedArtworkReferences.contains (originalKey));
                expect (dropped.preparedArtwork != nullptr && dropped.preparedArtwork->keys.size() == 1);
                expectEquals (cacheFileCount(), 2);
            }
            expectEquals (cacheFileCount(), 1);
            expect (artwork.isValid (originalKey));
            {
                auto library = saved.library;
                PlaylistModel invalidQueue;
                TrackItem unresolved;
                unresolved.libraryId = "absent-library-record";
                invalidQueue.addTrack (unresolved);
                juce::StringArray warnings;
                expect (! prepareLibraryRestore (library, invalidQueue, cache, nullptr, warnings));
                expectEquals (library.getTrack (id)->artworkCacheKey, originalKey);
                expectEquals (cacheFileCount(), 1);
            }
            {
                StateRestoreService service (cache);
                bool completed = false;
                expect (service.start (stateFile, {}, [&] (StateRestoreResult result)
                {
                    expect (result.cancelled && ! result.state);
                    completed = true;
                }));
                expect (service.waitForPendingRestore (2000));
                expectEquals (cacheFileCount(), 2);
                service.cancel();
                expect (dispatchRestoreUntil ([&] { return completed; }));
                expectEquals (cacheFileCount(), 1);
                expect (artwork.isValid (originalKey));
            }
            {
                bool completed = false;
                {
                    StateRestoreService service (cache);
                    expect (service.start (stateFile, {}, [&] (StateRestoreResult) { completed = true; }));
                    expect (service.waitForPendingRestore (2000));
                    expectEquals (cacheFileCount(), 2);
                }
                bool drained = false;
                juce::MessageManager::callAsync ([&] { drained = true; });
                expect (dispatchRestoreUntil ([&] { return drained; }));
                expect (! completed);
                expectEquals (cacheFileCount(), 1);
            }
            {
                PlayerController controller (std::make_unique<RestoreOfflineBackend>(), PluginScannerConfiguration {}, cache);
                auto prepared = StateRestoreService::prepare (stateFile, {}, cache);
                expect (controller.applyPreparedState (std::move (prepared)), controller.getLastStatusMessage());
                const auto firstRestoredKey = controller.getLibrary().getTrack (id)->artworkCacheKey;
                expect (firstRestoredKey.isNotEmpty() && firstRestoredKey != originalKey);
                expect (artwork.isValid (firstRestoredKey) && artwork.isValid (originalKey));
                auto repeated = StateRestoreService::prepare (stateFile, {}, cache);
                expect (controller.applyPreparedState (std::move (repeated)), controller.getLastStatusMessage());
                const auto currentKey = controller.getLibrary().getTrack (id)->artworkCacheKey;
                expect (currentKey.isNotEmpty() && currentKey != firstRestoredKey);
                expect (artwork.isValid (firstRestoredKey));
                PlayerAppState snapshot;
                expect (controller.captureStateSnapshot (snapshot, error), error);
                const auto references = controller.retainArtworkForStateSave (snapshot);
                expect (AppStateStore::writeAtomically (snapshot, stateFile, error), error);
                controller.acknowledgeSavedArtwork (references);
                expect (artwork.isValid (originalKey), "The recovery snapshot retains the original artwork.");
                auto restarted = StateRestoreService::prepare (stateFile, {}, cache);
                expect (restarted.backupArtworkReferences.contains (originalKey));
                expect (AppStateStore::writeAtomically (snapshot, stateFile, error), error);
                controller.acknowledgeSavedArtwork (references);
                expect (! artwork.resolve (originalKey).existsAsFile());
                expect (! artwork.resolve (firstRestoredKey).existsAsFile());
                expect (artwork.isValid (currentKey));
                expectEquals (cacheFileCount(), 1);
            }
            expect (root.deleteRecursively());
        }

        beginTest ("an absent state is a normal first launch and cache failures remain visible");
        {
            const auto root = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("moonwake-first-restore", {});
            expect (root.createDirectory());
            const auto missingState = root.getChildFile ("state.xml");
            const auto plugins = root.getChildFile ("plugins.xml");
            auto absent = StateRestoreService::prepare (missingState, plugins, {});
            expect (! absent.state);
            expect (absent.errorMessage.isEmpty());
            PlayerController controller (std::make_unique<RestoreOfflineBackend>());
            expect (controller.applyPreparedState (std::move (absent)));
            expect (plugins.replaceWithText ("<wrong-root/>"));
            auto cacheFailure = StateRestoreService::prepare (missingState, plugins, {});
            expect (cacheFailure.pluginCache == nullptr);
            expect (! cacheFailure.warnings.isEmpty());
            expect (controller.applyPreparedState (std::move (cacheFailure)));
            expect (controller.getLastStatusMessage().containsIgnoreCase ("cache"));
            expect (root.deleteRecursively());
        }

        beginTest ("Startup recovers a missing or damaged primary with a warning and fails if both saves are damaged");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile ("MoonwakeRestore-" + juce::Uuid().toString());
            const juce::ScopeGuard cleanup { [&] { expect (deleteTestDirectory (root)); } };
            const auto file = root.getChildFile ("state.xml");
            const auto backup = AppStateStore::backupFileFor (file);
            const auto prepare = [&] { return StateRestoreService::prepare (file, {}, root.getChildFile ("artwork")); };
            PlayerAppState saved;
            saved.workspaceMode = WorkspaceMode::studio;
            juce::String error;
            expect (AppStateStore::writeAtomically (saved, file, error), error);
            saved.workspaceMode = WorkspaceMode::listening;
            expect (AppStateStore::writeAtomically (saved, file, error), error);
            expect (file.deleteFile());
            for (const bool missing : { true, false })
            {
                if (! missing) expect (file.replaceWithText ("<MoonwakeState>"));
                const auto prepared = prepare();
                expect (prepared.state && prepared.state->workspaceMode == WorkspaceMode::studio);
                expect (prepared.errorMessage.isEmpty() && ! prepared.warnings.isEmpty());
                expect (file.exists() != missing);
            }
            expect (backup.replaceWithText ("<truncated"));
            const auto broken = prepare();
            expect (! broken.state && broken.errorMessage.isNotEmpty());
            expect (! AppStateStore::writeAtomically (saved, file, error));
        }

        beginTest ("Preset recovery rejects trailing XML and embedded NULs without losing the open session");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile ("MoonwakePresets-" + juce::Uuid().toString());
            const juce::ScopeGuard cleanup { [&] { expect (deleteTestDirectory (root)); } };
            const auto file = root.getChildFile ("presets.xml");
            const auto session = root.getChildFile ("state.xml");
            juce::String error;
            expect (AppStateStore::writeAtomically ({}, session, error), error);
            EffectChainPreset preset;
            preset.name = "Room EQ";
            ListeningPresetLibrary library;
            expect (library.put (preset).wasOk());
            expect (ListeningPresetStore::writeAtomically (library, file, error), error);
            expect (ListeningPresetStore::writeAtomically ({}, file, error), error);
            const auto empty = file.loadFileAsString();
            for (const bool nul : { false, true })
            {
                expect (file.replaceWithText (empty));
                if (nul) expect (file.appendData ("\0", 1));
                expect (file.appendText ("<broken/>"));
                const auto prepared = StateRestoreService::prepare (session, {}, root.getChildFile ("artwork"));
                expect (prepared.state && prepared.errorMessage.isEmpty() && ! prepared.warnings.isEmpty());
                expect (prepared.presets && prepared.presets->findEffectChain (preset.id));
            }
        }

        beginTest ("Spatial edits schedule a session save and survive restoration without an audio device");
        {
            PlayerController controller (std::make_unique<RestoreOfflineBackend>());
            auto settings = controller.getSpatialSettings();
            settings.mode = Spatial::Mode::point;
            settings.headphones = true;
            settings.motion = Spatial::Motion::custom;
            settings.pathSize = 2;
            settings.path[0] = { -60, 10, 1 };
            settings.path[1] = { 75, -5, 2 };
            const auto initial = controller.getStateRevision();
            controller.setSpatialSettings (settings);
            const auto edited = controller.getStateRevision();
            expect (edited > initial);
            controller.setSpatialSettings (settings);
            expect (controller.getStateRevision() == edited);

            settings.renderer = Spatial::Renderer::native;
            settings.layout = Spatial::Layout::sevenOneFour;
            controller.setSpatialSettings (settings);
            const auto rendererEdit = controller.getStateRevision();
            expect (rendererEdit > edited);
            settings.yaw = 85.25f;
            settings.pitch = -25.5f;
            controller.setSpatialSettings (settings);
            expect (controller.getStateRevision() > rendererEdit);

            const auto root = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("moonwake-spatial-restore", {});
            const auto file = root.getChildFile ("state.xml");
            PlayerAppState snapshot;
            juce::String error;
            expect (controller.captureStateSnapshot (snapshot, error), error);
            expect (AppStateStore::writeAtomically (snapshot, file, error), error);
            controller.setSpatialSettings ({});
            auto prepared = StateRestoreService::prepare (file, {}, {});
            expect (controller.applyPreparedState (std::move (prepared)), controller.getLastStatusMessage());
            expect (controller.getSpatialSettings() == settings);
            expect (root.deleteRecursively());
        }

        beginTest ("applying prepared state preserves metadata and rejects cancelled replacement");
        {
            PlayerController controller (std::make_unique<RestoreOfflineBackend>());
            StateRestoreResult prepared;
            prepared.state.emplace();
            int identityReads = 0;
            prepared.state->playlist = PlaylistModel ([&] (const juce::File& file)
            {
                ++identityReads;
                return file.getFullPathName();
            });
            TrackItem track { juce::File ("/tmp/absent-prepared-track.wav"), "Prepared title", 120.0 };
            track.id = "prepared-id";
            track.available = false;
            prepared.state->playlist.addTrack (track);
            prepared.state->playbackPositionSeconds = 47.25;
            prepared.state->audioDevice.outputDeviceName = "Unavailable output";
            prepared.state->effectChain.addSlot ("Missing effect", "missing-effect-id");
            prepared.warnings.add ("Prepared artwork warning.");
            expect (controller.applyPreparedState (std::move (prepared)));
            expectEquals (identityReads, 1);
            expectEquals (controller.getPlaylist().getSelectedTrack()->id, track.id);
            expectEquals (controller.getPlaylist().getSelectedTrack()->title, track.title);
            expect (dispatchRestoreUntil ([&]
            {
                return controller.getLastStatusMessage().contains ("Saved effect chain restored.");
            }));
            expect (controller.getLastStatusMessage().contains ("Prepared artwork warning."));
            expect (controller.getLastStatusMessage().contains ("Unavailable output"));
            PlayerAppState captured;
            juce::String error;
            expect (controller.captureStateSnapshot (captured, error), error);
            expectWithinAbsoluteError (captured.playbackPositionSeconds, 47.25, 0.001);
            StateRestoreResult cancelled;
            cancelled.state.emplace();
            cancelled.cancelled = true;
            expect (! controller.applyPreparedState (std::move (cancelled)));
            expectEquals (controller.getPlaylist().getSelectedTrack()->id, track.id);
            StateRestoreResult failed;
            failed.errorMessage = "Unreadable session.";
            expect (! controller.applyPreparedState (std::move (failed)));
            expectEquals (controller.getLastStatusMessage(), juce::String ("Unreadable session."));
            expectEquals (controller.getPlaylist().getSelectedTrack()->id, track.id);
        }
    }
};

StateRestoreServiceTests stateRestoreServiceTests;
} // namespace
