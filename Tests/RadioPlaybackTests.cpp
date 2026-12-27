#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "library/LibraryProjection.h"

namespace
{
class RadioPlaybackTests final : public juce::UnitTest
{
public:
    RadioPlaybackTests() : UnitTest ("Radio playback", "app") {}

    void runTest() override
    {
        beginTest ("Radio ranks matching recordings by favourites and recent listening, excluding queued versions");
        {
            MusicLibrary library;
            PlaylistModel queue;
            MusicSourceConfiguration sources;
            TrackItem seed { juce::File ("/radio/seed.wav"), "Seed", 180.0 };
            seed.artist = "North";
            seed.genre = "Jazz";
            auto alias = seed;
            alias.id = "remote";
            alias.file = juce::File {};
            alias.source.kind = TrackSource::Kind::webdav;
            alias.source.connectionId = "home";
            alias.source.path = "seed.wav";
            TrackItem first { juce::File ("/radio/first.wav"), "First", 195.0 };
            first.artist = "West";
            first.genre = "Jazz";
            auto second = first;
            second.id = "second";
            second.title = "Second";
            second.file = juce::File ("/radio/second.wav");
            second.artist = "East";
            auto unavailable = seed;
            unavailable.id = "missing";
            unavailable.title = "Missing";
            unavailable.file = juce::File ("/radio/missing.wav");
            unavailable.available = false;
            auto history = first;
            history.id = "history";
            history.file = juce::File ("/radio/history.wav");
            history.title = "Earlier";
            history.inLibrary = false;
            expect (library.restore ({ seed, alias, first, second, unavailable, history }, {}, {}));
            alias.libraryId = alias.id;
            queue.addTrack (alias);
            const auto pick = [&] { return libraryRadioTrack (library, queue, sources, {}, false); };
            library.recordPlay (history.id);
            expect (pick() == library.getTrack (first.id));
            expect (library.setFavourite (second.id, true));
            expect (pick() == library.getTrack (second.id));
            library.recordPlay (second.id);
            expect (pick() == library.getTrack (first.id));
            expect (! libraryRadioTrack (library, queue, sources, { first.id.toStdString(), second.id.toStdString() }, false));
        }

        beginTest ("Prepare distinct offline audio tracks");
        juce::TemporaryFile a (".wav"), b (".wav"), c (".wav"), d (".wav");
        const auto song = [this] (const juce::File& file, float level, juce::String artist, juce::String genre)
        {
            {
                std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
                auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                    .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
                juce::AudioBuffer<float> signal (2, 8192);
                for (int channel = 0; channel < 2; ++channel)
                    juce::FloatVectorOperations::fill (signal.getWritePointer (channel), level, signal.getNumSamples());
                expect (writer && writer->writeFromAudioSampleBuffer (signal, 0, signal.getNumSamples()));
            }
            auto result = TrackMetadataReader().read (file);
            expect (result.ok, result.error);
            result.track.artist = std::move (artist);
            result.track.genre = std::move (genre);
            return result;
        };
        const auto seed = song (a.getFile(), 0.15f, "North", "Jazz");
        const auto related = song (b.getFile(), -0.35f, "North", "Jazz");
        const auto sameGenre = song (c.getFile(), 0.25f, "West", "Jazz");
        const auto unrelated = song (d.getFile(), 0.5f, "South", "Rock");
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        PlayerController controller (std::move (backend));
        controller.importPreparedTracks ({ seed, related, sameGenre, unrelated }, "all");
        const auto& library = controller.getLibrary();
        const auto& queue = controller.getPlaylist();
        const auto seedId = library.findTrackByFile (a.getFile())->id;
        const auto relatedId = library.findTrackByFile (b.getFile())->id;
        const auto genreId = library.findTrackByFile (c.getFile())->id;
        juce::AudioBuffer<float> output (2, 256);
        const auto render = [&] (int count)
        {
            for (int i = 0; i < count; ++i)
            {
                device->render (output);
                juce::Thread::sleep (1);
            }
        };
        const auto until = [&] (auto done)
        {
            for (int i = 0; i < 300 && ! done(); ++i)
            {
                render (1);
                controller.synchronizePlayback();
            }
            expect (done(), controller.getLastStatusMessage());
        };

        beginTest ("Only opted-in sessions continue and a saved queue omits the unplayed recommendation");
        expect (controller.playLibraryTracks ({ seedId }));
        until ([&] { return controller.getLoadedTrackId().isEmpty(); });
        expectEquals (queue.size(), 1);
        expect (controller.playLibraryTracks ({ seedId }));
        controller.setRadioEnabled (true);
        PlayerAppState saved;
        juce::String error;
        expect (controller.captureStateSnapshot (saved, error), error);
        StateRestoreResult restored;
        restored.state = AppStateStore::fromValueTree (AppStateStore::toValueTree (saved));
        expect (controller.applyPreparedState (std::move (restored)));
        expect (controller.getViewState().radioEnabled && ! controller.isPlaying());
        expectEquals (queue.size(), 1);

        beginTest ("The decoder hands off before the next UI poll and history records each started song once");
        expect (controller.setPlaying (true));
        controller.synchronizePlayback();
        expect (controller.editLibraryMetadata ({ relatedId }, { { LibraryMetadataField::album, "Revised" } }));
        const auto plays = library.getPlayHistory().size();
        render (40);
        expect (output.getSample (0, 128) < -0.05f, "The related track should already be audible.");
        controller.synchronizePlayback();
        expectEquals (queue.size(), 2);
        expectEquals (queue.getSelectedTrack()->libraryId, relatedId);
        const auto targets = controller.listeningProfileTargets();
        expect (! targets.empty() && targets.front().key == libraryAlbumId (*library.getTrack (relatedId)));
        until ([&] { return controller.getLoadedTrackId().isEmpty(); });
        expectEquals (queue.size(), 3);
        expectEquals (queue.getSelectedTrack()->libraryId, genreId);
        expect (library.getPlayHistory().size() == plays + 2);
        expectEquals (library.getPlayHistory().front().trackId, genreId);

        beginTest ("A late poll still extends the exhausted decoder, and Next consumes a prepared choice once");
        expect (controller.playLibraryTracks ({ seedId }));
        render (40);
        controller.synchronizePlayback();
        until ([&] { return queue.size() == 2; });
        expectEquals (queue.getSelectedTrack()->libraryId, relatedId);
        expect (controller.getViewState().canGoNext && controller.nextTrack());
        expectEquals (queue.size(), 3);
        expectEquals (queue.getSelectedTrack()->libraryId, genreId);
        expect (! controller.nextTrack());

        beginTest ("A file dropped during a Radio handoff starts the dropped occurrence");
        expect (controller.playLibraryTracks ({ seedId }));
        controller.synchronizePlayback();
        render (40);
        expect (controller.playDroppedTracks ({ sameGenre }));
        expectEquals (queue.size(), 3);
        expectEquals (queue.getTrack (1)->libraryId, relatedId);
        expectEquals (queue.getSelectedTrack()->libraryId, genreId);
        expectEquals (queue.getSelectedIndex(), 2);

        beginTest ("Queue actions associate the added row with its occurrence during a Radio handoff");
        expect (controller.playLibraryTracks ({ seedId }));
        controller.synchronizePlayback();
        render (40);
        std::vector<juce::String> added;
        expect (controller.enqueueLibraryTracks ({ genreId }, false, {}, &added));
        expect (queue.size() == 3 && added == std::vector<juce::String> { queue.getTrack (2)->id });
        expectEquals (queue.getSelectedTrack()->libraryId, relatedId);

        beginTest ("Clear includes a handoff that has reached the audio output before the next poll");
        expect (controller.playLibraryTracks ({ seedId }));
        controller.synchronizePlayback();
        render (40);
        controller.clearPlaylist();
        expect (queue.isEmpty() && controller.getLoadedTrackId().isEmpty() && ! controller.isPlaying());
        expect (controller.undoCollectionEdit ("queue"));
        expectEquals (queue.size(), 2);
        expectEquals (queue.getTrack (1)->libraryId, relatedId);
        expect (! controller.isPlaying());

        beginTest ("A paused queue, a manual addition and an explicit removal keep their intent under shuffle");
        controller.setShuffleEnabled (true);
        expect (controller.playLibraryTracks ({ seedId }));
        controller.synchronizePlayback();
        expect (controller.setPlaying (false));
        render (40);
        controller.synchronizePlayback();
        expect (! controller.isPlaying() && queue.size() == 1);
        expect (controller.enqueueLibraryTracks ({ relatedId, genreId }, true));
        expect (controller.removeTrack (1));
        expect (controller.setPlaying (true));
        until ([&] { return controller.getLoadedTrackId().isEmpty(); });
        expectEquals (queue.size(), 2);
        expectEquals (queue.getSelectedTrack()->libraryId, genreId);

        beginTest ("Repeat and disabling Radio withdraw the speculative tail");
        controller.setShuffleEnabled (false);
        expect (controller.playLibraryTracks ({ seedId }));
        controller.synchronizePlayback();
        for (const auto mode : { RepeatMode::one, RepeatMode::all })
        {
            controller.setRepeatMode (mode);
            render (40);
            controller.synchronizePlayback();
            expect (controller.isPlaying() && queue.size() == 1);
        }
        controller.setRepeatMode (RepeatMode::off);
        controller.synchronizePlayback();
        controller.setRadioEnabled (false);
        until ([&] { return controller.getLoadedTrackId().isEmpty(); });
        expectEquals (queue.size(), 1);

        beginTest ("A failed speculative read falls through to the next related song without a failed queue entry");
        expect (b.getFile().deleteFile());
        expect (controller.playLibraryTracks ({ seedId }));
        controller.setRadioEnabled (true);
        until ([&] { return controller.getLoadedTrackId().isEmpty(); });
        expect (! library.getTrack (relatedId)->available);
        expectEquals (queue.size(), 2);
        expectEquals (queue.getSelectedTrack()->libraryId, genreId);

        beginTest ("A metadata edit can supply a match while the final track is playing");
        expect (controller.playLibraryTracks ({ library.findTrackByFile (d.getFile())->id }));
        controller.synchronizePlayback();
        expect (! controller.getViewState().canGoNext);
        expect (controller.editLibraryMetadata ({ genreId }, { { LibraryMetadataField::genre, "Rock" } }));
        controller.synchronizePlayback();
        expect (controller.getViewState().canGoNext && controller.nextTrack());
        expectEquals (queue.getSelectedTrack()->libraryId, genreId);

        beginTest ("The first favourite can start Radio from an untagged seed without restarting playback");
        {
            PlayerController fresh (std::make_unique<LibraryAudioBackend>());
            auto plain = seed;
            plain.track.artist.clear();
            plain.track.genre.clear();
            fresh.importPreparedTracks ({ plain, sameGenre }, "all");
            fresh.setRadioEnabled (true);
            expect (fresh.playLibraryTracks ({ plain.track.id }));
            fresh.synchronizePlayback();
            expect (! fresh.getViewState().canGoNext);
            expect (fresh.setTrackFavourites ({ sameGenre.track.id }, true));
            fresh.synchronizePlayback();
            expect (fresh.getViewState().canGoNext && fresh.nextTrack());
            expectEquals (fresh.getPlaylist().getSelectedTrack()->libraryId, sameGenre.track.id);
        }
    }
};

static RadioPlaybackTests radioPlaybackTests;
}
