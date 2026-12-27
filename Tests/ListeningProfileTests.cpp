#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "library/LibraryProjection.h"

namespace
{
class ListeningProfileTests final : public juce::UnitTest
{
public:
    ListeningProfileTests() : UnitTest ("Listening profiles", "app") {}

    void runTest() override
    {
        using Kind = PlayerController::PresetKind;
        beginTest ("Prepare listening presets and two recordings with the same album name");
        const auto folder = juce::File::createTempFile ("moonwake-profiles");
        expect (folder.createDirectory());
        const juce::ScopeGuard cleanup { [&] { expect (folder.deleteRecursively()); } };
        const auto session = folder.getChildFile ("state.xml"), plugins = folder.getChildFile ("plugins.xml");
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* audio = backend.get();
        auto initial = backend->getAudioDeviceSetup();
        initial.useDefaultOutputChannels = true;
        expect (backend->setAudioDeviceSetup (initial, true).isEmpty());
        PlayerController player (std::move (backend));
        expect (player.loadState (session, plugins));
        const auto makeTrack = [&] (const juce::String& artist, const juce::String& genre)
        {
            const auto file = folder.getChildFile (artist + ".wav");
            std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
            auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
            juce::AudioBuffer<float> samples (2, 48000);
            samples.clear();
            expect (writer && writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples()));
            writer.reset();
            auto track = TrackMetadataReader().read (file);
            track.track.albumArtist = artist;
            track.track.album = "Live";
            track.track.genre = genre;
            player.importPreparedTracks ({ std::move (track) }, "all");
            const auto* item = player.getLibrary().findTrackByFile (file);
            expect (item != nullptr);
            return item ? item->id : juce::String {};
        };
        const auto a = makeTrack ("One", " Jazz "), b = makeTrack ("Two", "JAZZ");
        const auto saved = player.createSavedPlaylist ("Morning");
        const auto origin = "playlist:" + saved;
        expect (player.addTracksToSavedPlaylist (saved, { a, a }));
        const auto save = [&] (const juce::String& name, float db)
        {
            expect (player.setChannelMix ("master", db, false, false, false).wasOk());
            expect (player.savePreset (Kind::listening, name).wasOk());
            return player.getActiveListeningPresetId();
        };
        const auto genre = save ("Jazz", -3), album = save ("One live", -6), playlist = save ("Morning mix", -9);
        const auto settle = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000;
            while (player.isPresetApplyRunning() && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (! player.isPresetApplyRunning());
        };
        const auto expectMix = [&] (const juce::String& id, float db)
        {
            settle();
            expectEquals (player.getActiveListeningPresetId(), id, player.getLastStatusMessage());
            expectWithinAbsoluteError (player.getConsoleState().findChannel ("master")->faderDb, db, .001f);
        };
        if (a.isEmpty() || b.isEmpty() || genre.isEmpty() || playlist.isEmpty() || album.isEmpty()) return;
        const auto albumKey = libraryAlbumId (*player.getLibrary().getTrack (a));
        expect (player.playLibraryTracks ({ a, a }, 0, origin));
        player.setLibraryBrowseState ("all", {});
        player.setVolume (.31);
        player.setWorkspaceMode (WorkspaceMode::studio);
        juce::AudioBuffer<float> pcm (2, 128);
        audio->render (pcm);
        const auto position = player.getCurrentPositionSeconds();
        const auto setups = audio->setupChanges, attachments = audio->callbackAttachments;
        int publications = 0;
        player.beforeListeningProfileApply = [&] { ++publications; };
        beginTest ("Queue origin takes priority over album and genre without reopening the device or losing position");
        expect (audio->getAudioDeviceSetup().useDefaultOutputChannels);
        expect (player.setListeningProfile ("genre:jazz", genre).wasOk());
        expectMix (genre, -3);
        expect (player.setListeningProfile (albumKey, album).wasOk());
        expectMix (album, -6);
        expect (player.setListeningProfile (origin, playlist).wasOk());
        expectMix (playlist, -9);
        expect (player.isPlaying() && player.getViewState().workspaceMode == WorkspaceMode::studio);
        expectWithinAbsoluteError (player.getViewState().volume, .31, .0001);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, .00001);
        expectEquals (audio->setupChanges, setups);
        expectEquals (audio->callbackAttachments, attachments);
        expectEquals (publications, 3);

        beginTest ("Renaming, queue edits and session recovery preserve occurrence and history attribution");
        expect (player.renameSavedPlaylist (saved, "Morning train"));
        expect (player.enqueueLibraryTracks ({ a, b }, false, "all"));
        expect (player.saveState (session, plugins));
        PlayerAppState restored;
        juce::String error;
        expect (AppStateStore::readFromFile (session, restored, error), error);
        expectEquals (restored.listeningProfiles[origin], playlist);
        expectEquals (restored.listeningProfiles[albumKey], album);
        expectEquals (restored.listeningProfiles["genre:jazz"], genre);
        const auto* first = restored.playlist.getTrack (0);
        const auto* third = restored.playlist.getTrack (2);
        expect (first && first->sourcePlaylistId == saved && third && third->sourcePlaylistId.isEmpty());
        const auto& history = restored.library.getPlayHistory();
        expect (! history.empty() && history.front().sourcePlaylistId == saved);

        beginTest ("Repeated ticks and consecutive matches leave the graph intact, manual choice lasts for the occurrence");
        // An explicit session save pauses playback to capture plug-in state.
        expect (player.setPlaying (true) && player.isPlaying(), player.getLastStatusMessage());
        expect (player.nextTrack());
        for (int tick = 0; tick < 8; ++tick) player.synchronizePlayback();
        expectMix (playlist, -9);
        expectEquals (publications, 3);
        expect (player.applyPreset (Kind::listening, genre, {}).wasOk());
        expectMix (genre, -3);
        for (int tick = 0; tick < 8; ++tick) player.synchronizePlayback();
        expectMix (genre, -3);
        expectEquals (publications, 3);
        expect (player.nextTrack());
        player.synchronizePlayback();
        expectMix (album, -6);
        expect (player.nextTrack());
        player.synchronizePlayback();
        expectMix (genre, -3);
        expectEquals (publications, 5);
        expect (player.setListeningProfile (origin, album).failed());
        expect (player.setListeningProfile ("genre:jazz", "unavailable").failed());

        beginTest ("Skipping a song cancels its outstanding apply and removing a rule exposes the next match");
        expect (player.selectTrack (0));
        player.synchronizePlayback();
        expect (player.isPresetApplyRunning());
        expect (player.selectTrack (3));
        expectMix (genre, -3);
        expectEquals (publications, 5);
        expect (player.selectTrack (0));
        player.synchronizePlayback();
        expectMix (playlist, -9);
        expect (player.setListeningProfile (origin, {}).wasOk());
        expectMix (album, -6);
        expect (player.setListeningProfile (albumKey, {}).wasOk());
        expectMix (genre, -3);
        expect (player.deletePreset (Kind::listening, genre).wasOk());
        PlayerAppState snapshot;
        expect (player.captureStateSnapshot (snapshot, error), error);
        expect (snapshot.listeningProfiles.empty());

        beginTest ("An audio-thread handoff supersedes automatic work before the next controller poll");
        const auto renderToNext = [&]
        {
            const auto before = player.getLoadedTrackId();
            const auto* next = player.getPlaylist().getTrack (3);
            if (! next) return false;
            for (int block = 0; block < 600; ++block)
            {
                audio->render (pcm);
                if (player.displayPlayback().outgoing == next)
                    return player.getLoadedTrackId() == before && before != next->id;
                juce::Thread::sleep (1);
            }
            return false;
        };
        expect (player.selectTrack (2));
        expect (player.setListeningProfile (albumKey, album).wasOk());
        expect (player.isPresetApplyRunning());
        const auto beforeHandoff = publications;
        expect (renderToNext());
        expectMix ({}, -3);
        expectEquals (publications, beforeHandoff);
        expect (player.takeAudioOutputError().isEmpty());
        player.synchronizePlayback();
        expectMix ({}, -3);

        beginTest ("Manual choices made across a handoff apply to the song already reaching the output");
        const auto otherAlbum = libraryAlbumId (*player.getLibrary().getTrack (b));
        expect (player.setListeningProfile (otherAlbum, album).wasOk());
        expectMix (album, -6);
        expect (player.selectTrack (2));
        expect (player.setListeningProfile (albumKey, {}).wasOk());
        expect (player.applyPreset (Kind::listening, playlist, {}).wasOk());
        expect (renderToNext());
        expectMix (playlist, -9);
        player.synchronizePlayback();
        expectMix (playlist, -9);
        expect (player.setListeningProfile (otherAlbum, {}).wasOk());
        expect (player.selectTrack (0));

        beginTest ("Deleting the origin playlist while preparing a profile cancels that assignment");
        expect (player.setListeningProfile (origin, album).wasOk());
        expect (player.isPresetApplyRunning());
        expect (player.deleteSavedPlaylist (saved));
        expectMix (playlist, -9);
        expect (player.takeAudioOutputError().isEmpty());

        beginTest ("Automatic insert loading records the in-flight plug-in, clears normal failures and respects interrupted loads");
        juce::PluginDescription missing;
        missing.name = "Offline fixture";
        missing.pluginFormatName = "VST3";
        missing.fileOrIdentifier = folder.getChildFile ("missing.vst3").getFullPathName();
        missing.uniqueId = 7943;
        juce::KnownPluginList catalog;
        catalog.addType (missing);
        StateRestoreResult update;
        update.pluginCache = catalog.createXml();
        update.presets = player.getPresetLibrary();
        auto unavailable = *update.presets->findListening (playlist);
        unavailable.id = juce::Uuid().toString();
        unavailable.name = "Missing effect";
        const auto identifier = missing.createIdentifierString();
        unavailable.chain.addSlot (missing.name, identifier, "VST3");
        unavailable.console.findChannel ("master")->inserts = unavailable.chain;
        expect (update.presets->put (unavailable).wasOk());
        expect (player.applyPreparedState (std::move (update)));
        player.setPluginIsolationEnabled (false);
        PluginRestoreGuard probe;
        probe.reset (folder.getChildFile ("Plugin Recovery"), false);
        expect (player.setListeningProfile (albumKey, unavailable.id).wasOk());
        expect (player.isPresetApplyRunning());
        auto recorded = std::make_shared<bool> (false);
        // Observe the interval between posting the JUCE creation request and its asynchronous result.
        expect (juce::MessageManager::callAsync ([probe, identifier, recorded] { *recorded = probe.interrupted (identifier); }));
        expectMix (playlist, -9);
        expect (*recorded && ! probe.interrupted (identifier));
        expect (player.takeAudioOutputError().isNotEmpty());
        expect (player.setListeningProfile (albumKey, {}).wasOk());
        expect (probe.begin (identifier));
        expect (player.setListeningProfile (albumKey, unavailable.id).wasOk());
        expect (! player.isPresetApplyRunning() && probe.interrupted (identifier));
        expect (player.takeAudioOutputError().isNotEmpty());
        expect (probe.finish (true));
        expect (player.setListeningProfile (albumKey, {}).wasOk());

        beginTest ("Incompatible output stays under manual control, with a single failure for this occurrence");
        expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());
        const auto changes = audio->setupChanges;
        expect (player.setListeningProfile (albumKey, album).wasOk());
        expect (player.takeAudioOutputError().isNotEmpty());
        player.synchronizePlayback();
        expect (! player.isPresetApplyRunning() && player.takeAudioOutputError().isEmpty());
        expect (player.getOutputLayout() == OutputLayout::fiveOne);
        expectEquals (audio->setupChanges, changes);
        expect (player.setListeningProfile (albumKey, {}).wasOk());
        expect (player.captureStateSnapshot (snapshot, error), error);
        expect (snapshot.listeningProfiles.empty());

        beginTest ("In-place changes retain all physical channels for stereo, 5.1, 5.1.2 and 7.1.2");
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            expect (player.setOutputLayout (layout).isEmpty());
            const auto id = save (toString (layout), -5);
            expect (player.setChannelMix ("master", -11, false, false, false).wasOk());
            const auto before = audio->callbackAttachments;
            expect (player.applyPreset (Kind::listening, id, {}).wasOk());
            expectMix (id, -5);
            expectEquals (audio->callbackAttachments, before);
            expectEquals (static_cast<int> (player.getAudioDeviceSettings().activeOutputChannels.size()), getChannelCount (layout));
            juce::AudioBuffer<float> output (getChannelCount (layout), 128);
            audio->render (output);
            expect (player.isPlaying() && player.getOutputLayout() == layout);
        }
    }
};

ListeningProfileTests listeningProfileTests;
}
