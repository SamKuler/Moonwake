#include "library/LibraryProjection.h"
#include "library/OnlineMusicCatalog.h"
#include "library/RecordingVersions.h"
#include "ui/NowPlayingFormatDisplay.h"
#include "ui/RecordingVersionDisplay.h"

#if JUCE_MAC
 #include "app/PlayerController.h"
 #include "fixtures/LibraryAudioBackend.h"
 #include "fixtures/TemporaryDirectoryCleanup.h"
 #include "fixtures/WavServer.h"
 #include "library/WebDavLibraryImport.h"
#endif

namespace
{
TrackItem song (const juce::String& id)
{
    TrackItem item;
    item.id = id;
    item.title = "High Water";
    item.artist = "East / West";
    item.artists = { "East", "West" };
    item.album = "Currents";
    item.durationSeconds = 201;
    return item;
}

TrackItem catalogue (const juce::String& provider, const juce::String& itemId)
{
    auto item = song (provider + "-" + itemId);
    item.source.kind = TrackSource::Kind::catalog;
    item.source.provider = provider;
    item.source.itemId = itemId;
    item.artist = "East, West";
    return item;
}

class RecordingVersionsTests final : public juce::UnitTest
{
public:
    RecordingVersionsTests() : UnitTest ("Recording versions", "library") {}

    void runTest() override
    {
        using Groups = std::vector<RecordingVersions::Group>;
        auto local = song ("local");
        local.file = juce::File ("/music/high-water.flac");
        local.formatName = "FLAC";
        local.bitDepth = 24;
        local.sampleRate = 96000;
        local.durationSeconds = 200;
        auto server = song ("server");
        server.source.kind = TrackSource::Kind::webdav;
        server.source.connectionId = "home";
        server.source.path = "music/high-water.wav";
        server.title = " HIGH   water ";
        auto stream = catalogue ("first", "one");
        stream.durationSeconds = 202;

        beginTest ("Search preserves first rank, source order and the same recording identities as favourites");
        {
            auto live = catalogue ("first", "live");
            live.title += " (Live)";
            auto remaster = catalogue ("first", "remaster");
            remaster.album += " (Remastered)";
            auto instrumental = catalogue ("first", "instrumental");
            instrumental.title += juce::String::fromUTF8 (" (伴奏)");
            auto band = catalogue ("second", "band");
            band.artists = { "East / West" };
            band.artist = band.artists[0];
            const TrackItem* hits[] { &stream, &live, &server, &remaster, &instrumental, &local, &band };
            const auto groups = RecordingVersions::group (hits);
            expect (groups == Groups { { 0, 2, 5 }, { 1 }, { 3 }, { 4 }, { 6 } });
            MusicLibrary library;
            expect (library.restore ({ stream, live, server, remaster, instrumental, local, band }, {}, { server.id }));
            const auto versions = library.recordingVersions (local.id);
            expect (versions.size() == 3 && versions[0]->id == stream.id && versions[1]->id == server.id
                    && versions[2]->id == local.id);
            expect (library.isFavourite (stream.id) && ! library.isFavourite (live.id)
                && ! library.isFavourite (remaster.id) && ! library.isFavourite (instrumental.id)
                && ! library.isFavourite (band.id));
            expect (library.editMetadata ({ stream.id }, { { LibraryMetadataField::artist, "East" } }).wasOk());
            expect (! library.isFavourite (stream.id) && library.isFavourite (local.id));
        }

        beginTest ("Ambiguity keeps every result at its original rank, including late duplicate providers");
        {
            auto second = catalogue ("first", "two");
            auto unrelated = catalogue ("other", "unrelated");
            unrelated.title = "Different";
            const TrackItem* hits[] { &local, &unrelated, &stream, &server, &second };
            const Groups separate { { 0 }, { 1 }, { 2 }, { 3 }, { 4 } };
            expect (RecordingVersions::group (hits) == separate);
            second.source.provider = "second";
            second.durationSeconds = 203;
            expect (RecordingVersions::group (hits) == separate);
            second.durationSeconds = 0;
            expect (RecordingVersions::group (hits) == Groups { { 0, 2, 3 }, { 1 }, { 4 } });
        }

        beginTest ("Unknown release fields cannot bridge conflicting release dates or album positions");
        {
            for (auto field : { &TrackItem::year, &TrackItem::discNumber, &TrackItem::trackNumber })
            {
                auto first = local, other = stream;
                first.*field = 1;
                other.*field = 2;
                const TrackItem* hits[] { &server, &first, &other };
                expect (RecordingVersions::group (hits) == Groups { { 0 }, { 1 }, { 2 } });
                MusicLibrary library;
                expect (library.restore ({ server, first }, {}, { first.id }));
                expect (library.isFavourite (server.id) && ! library.findSavedRecording (other));
                expect (library.upsertTrack (other) == other.id && ! library.isFavourite (server.id));
            }
        }

        beginTest ("Restoring a WebDAV connection restores the saved version without changing the favourite");
        {
            MusicLibrary library;
            PlaylistModel queue;
            MusicSourceConfiguration config;
            expect (library.restore ({ server, stream, local }, {}, { server.id }));
            const auto choice = [&]
            {
                const auto rows = libraryTracks (library, queue, "favourites", 0, &config);
                return rows.size() == 1 && rows.front().available ? rows.front().libraryId : juce::String {};
            };
            expectEquals (choice(), local.id);
            config.webDavConnections.emplace_back().id = server.source.connectionId;
            expectEquals (choice(), server.id);
            expect (library.getFavouriteTrackIds() == std::vector<juce::String> { server.id });
        }

        beginTest ("Catalogue quality follows the eligible resolver until an observed presentation is available");
        {
            MusicSourceConfiguration config;
            auto& source = config.importedSources.emplace_back();
            auto& provider = source.providers[stream.source.provider];
            provider.actions = { "resolve" };
            provider.qualities = { "standard", "lossless" };
            auto& preference = config.preferences[stream.source.provider];
            preference.quality = "lossless";
            expect (! RecordingVersions::canPlay (stream, &config, false) && RecordingVersions::quality (stream, &config).isEmpty());
            source.enabled = true;
            expect (RecordingVersions::canPlay (stream, &config, false));
            const auto preferred = RecordingVersions::quality (stream, &config);
            expectEquals (OnlineMusicCatalog::playbackQuality (config, stream.source.provider, source), preference.quality);
            preference.quality = "unsupported";
            expectEquals (OnlineMusicCatalog::playbackQuality (config, stream.source.provider, source), provider.qualities[0]);
            expect (preferred.isNotEmpty() && preferred != RecordingVersions::quality (stream, &config));
            stream.formatName = "AAC";
            stream.sampleRate = 44100;
            stream.channelCount = 2;
            expectEquals (RecordingVersions::quality (stream, &config), buildTrackTechnicalPresentation (stream).text);
        }

        beginTest ("System Playback chooses a complete recording before filtering CUE-only daily picks");
        {
            auto cue = local;
            cue.cueRange = AudioTrackRange { 0, 9600000, 48000 };
            MusicLibrary library;
            PlaylistModel queue;
            MusicSourceConfiguration config;
            config.webDavConnections.emplace_back().id = server.source.connectionId;
            expect (library.restore ({ cue, server }, {}, { cue.id }));
            const auto daily = [&] (bool system) { return libraryTracks (library, queue, "daily", 0, &config, system); };
            const auto normal = daily (false);
            const auto native = daily (true);
            expect (normal.size() == 1 && normal.front().libraryId == cue.id);
            expect (native.size() == 1 && native.front().libraryId == server.id);
            config.webDavConnections.clear();
            expect (daily (true).empty());
            expectEquals (libraryCollectionSummary (library, queue, "daily", 0, &config, true).trackCount, 0);
            const auto favourites = libraryTracks (library, queue, "favourites", 0, &config, true);
            expect (favourites.size() == 1 && favourites.front().libraryId == cue.id && ! favourites.front().available);
        }

       #if JUCE_MAC
        beginTest ("Playing a WebDAV import supplies its missing duration and reimport validates the file version");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        WavServer audio;
        const WebDavConnection connection { "home", "Home", audio.resource().url.toString (true).upToLastOccurrenceOf ("/", false, false) };
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceConfiguration config;
        config.webDavConnections.push_back (connection);
        expect (store.save (config).wasOk());
        PlayerController player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("art"),
                                 root.getChildFile ("cache"), store);
        WebDavEntry file { "music.wav", "High Water.wav", false, static_cast<juce::int64> (audio.wav.getDataSize()), "\"v1\"" };
        const auto web = WebDavLibraryImport::prepareFile (connection, file);
        expect (web.has_value());
        if (! web) return;
        const auto wav = root.getChildFile (file.displayName);
        expect (wav.replaceWithData (audio.wav.getData(), audio.wav.getDataSize()));
        auto copy = TrackMetadataReader().read (wav);
        copy.track.title = web->track.title;
        player.importPreparedTracks ({ *web, copy }, "all");
        const auto id = web->track.id;
        expect (player.editLibraryMetadata ({ id, copy.track.id },
            { { LibraryMetadataField::artist, "Artist" }, { LibraryMetadataField::album, "Album" } }));
        const auto& library = player.getLibrary();
        expect (library.recordingVersions (id).size() == 1);
        expect (player.playLibraryTracks ({ id }));
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
        while (player.getViewState().loading && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expect (library.recordingVersions (id).size() == 2, player.getLastStatusMessage());
        const auto* active = player.getPlaylist().getSelectedTrack();
        expect (active && active->libraryId == id);
        if (active) expectWithinAbsoluteError (active->durationSeconds, copy.track.durationSeconds, 0.0001);
        PlayerAppState snapshot;
        juce::String error;
        expect (player.captureStateSnapshot (snapshot, error), error);
        const auto restored = AppStateStore::fromValueTree (AppStateStore::toValueTree (snapshot));
        expect (restored.library.recordingVersions (id).size() == 2);

        beginTest ("Play from changes only the chosen queue occurrence and keeps its playlist profile");
        const auto playlist = player.createSavedPlaylist ("Evening");
        expect (player.addTracksToSavedPlaylist (playlist, { id, id, id }));
        expect (player.playLibraryTracks ({ id, id, id }, 0, "playlist:" + playlist));
        const auto before = player.getPlaylist().getTracks();
        if (before.size() != 3) { expect (false); return; }
        expect (player.playQueueVersion (before[1].id, copy.track.id), player.getLastStatusMessage());
        const auto& after = player.getPlaylist().getTracks();
        expectEquals (player.getPlaylist().size(), 3);
        if (after.size() != 3) return;
        expect (after[0].id == before[0].id && after[2].id == before[2].id);
        expect (after[1].sourcePlaylistId == playlist && after[1].libraryId == copy.track.id);
        expect (after[1].id == player.getLoadedTrackId());
        expect (!player.playQueueVersion (before[1].id, id));
        expect (player.getPlaylist().getTracks()[1].libraryId == copy.track.id);
        player.clearPlaylist();
        player.importPreparedTracks ({ *web }, "all");
        expect (library.recordingVersions (id).size() == 2);
        beginTest ("Replacing the current shuffle occurrence retains the next priority after edits");
        player.setShuffleEnabled (true);
        expect (player.playLibraryTracks ({ id }));
        std::vector<juce::String> priority;
        expect (player.enqueueLibraryTracks ({ id }, true, {}, &priority));
        expect (player.playQueueVersion (player.getLoadedTrackId(), copy.track.id));
        expect (player.getViewState().canGoNext && player.enqueueLibraryTracks ({ id }, false));
        expect (priority.size() == 1 && player.nextTrack() && player.getLoadedTrackId() == priority.front());
        player.clearPlaylist();
        player.setShuffleEnabled (false);

        beginTest ("An unavailable replacement version continues at the next occurrence");
        expect (player.playLibraryTracks ({ id, id, id }));
        const auto original = player.getPlaylist().getTracks();
        if (original.size() != 3) { expect (false); return; }
        const auto offline = root.getChildFile ("moved.wav");
        expect (wav.moveFileTo (offline));
        expect (player.playQueueVersion (original[1].id, copy.track.id));
        const auto untilPlaying = juce::Time::getMillisecondCounterHiRes() + 5000;
        while (player.getViewState().loading && juce::Time::getMillisecondCounterHiRes() < untilPlaying)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        const auto replacement = player.getPlaybackQueue();
        expect (replacement.size() == 3 && replacement[1].track.id != original[1].id && replacement[1].failed
                && replacement[2].track.id == original[2].id && replacement[2].current && player.isPlaying());
        player.clearPlaylist();
        expect (offline.moveFileTo (wav));
        player.importPreparedTracks ({ copy }, "all");
        expect (library.recordingVersions (id).size() == 2);
        file.etag = "\"v2\"";
        if (const auto replaced = WebDavLibraryImport::prepareFile (connection, file))
            player.importPreparedTracks ({ *replaced }, "all");
        expect (library.recordingVersions (id).size() == 1);
       #endif
    }
};

static RecordingVersionsTests recordingVersionsTests;
}
