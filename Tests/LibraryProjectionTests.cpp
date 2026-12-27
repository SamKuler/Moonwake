#include "library/LibraryProjection.h"
#include "library/LibraryFilter.h"

#include <algorithm>

namespace
{
class LibraryProjectionTests final : public juce::UnitTest
{
public:
    LibraryProjectionTests() : UnitTest ("Library projection", "library") {}

    void runTest() override
    {
        beginTest ("A heart follows one recording across local, WebDAV and catalogue versions");
        {
            MusicLibrary library;
            PlaylistModel queue;
            TrackItem local { juce::File ("/library/sunrise.wav"), "Sunrise", 212.2 };
            local.artist = "North"; local.album = "At Sea";
            auto web = local;
            web.file = juce::File(); web.id = "server"; web.title = " SUNRISE ";
            web.source.kind = TrackSource::Kind::webdav;
            web.source.connectionId = "home"; web.source.path = "sunrise.wav";
            web.durationSeconds = 213.0;
            auto online = web;
            online.id = "stream"; online.source = {};
            online.source.kind = TrackSource::Kind::catalog;
            online.source.provider = "radio"; online.source.itemId = "one";
            expect (library.restore ({ local, web, online }, {}, { web.id }));
            expect (library.isFavourite (local.id) && library.isFavourite (online.id));
            auto system = local;
            system.id = "system:player"; system.file = juce::File();
            const auto* match = library.findSavedRecording (system);
            expect (match && library.isFavourite (match->id));
            system.durationSeconds = 290.0;
            expect (! library.findSavedRecording (system));
            const auto liked = libraryTracks (library, queue, "favourites");
            expect (liked.size() == 1 && liked.front().libraryId == web.id);
            expectEquals (static_cast<int> (libraryTracks (library, queue, "daily").size()), 1);
            expectEquals (static_cast<int> (libraryTracks (library, queue, "all").size()), 3);
            web.available = false;
            expect (library.replaceTrack (web.id, web));
            const auto alternative = libraryTracks (library, queue, "favourites");
            expect (alternative.size() == 1 && alternative.front().libraryId == local.id);
            expect (library.getFavouriteTrackIds() == std::vector<juce::String> { web.id });
            expect (library.editMetadata ({ local.id }, { { LibraryMetadataField::album, "Live" } }).wasOk());
            expect (! library.isFavourite (local.id) && library.isFavourite (online.id));
            expect (library.setFavourite (online.id, false) && ! library.isFavourite (web.id));
            expect (library.restore ({ local, web, online }, {}, { local.id, online.id }));
            expect (libraryTracks (library, queue, "favourites").size() == 1);
            expect (library.setFavourite (web.id, false) && library.getFavouriteTrackIds().empty());
            online.durationSeconds = 215.0;
            expect (library.restore ({ local, web, online }, {}, { local.id }));
            expect (! library.isFavourite (online.id));
            online.durationSeconds = 213;
            auto duplicate = web;
            duplicate.id = "other"; duplicate.source.path = "other.wav";
            expect (library.restore ({ local, web, online, duplicate }, {}, { local.id }));
            expect (! library.isFavourite (web.id) && ! library.isFavourite (online.id));
            expect (! library.findSavedRecording (local));
        }

        beginTest ("Daily Mix is stable within a local date, changes across dates and skips unavailable tracks");
        {
            MusicLibrary library;
            PlaylistModel queue;
            const auto noon = juce::Time (2026, 5, 1, 12, 0).toMilliseconds();
            std::vector<TrackItem> pool;
            for (int i = 0; i < 48; ++i)
            {
                const auto number = juce::String (i);
                TrackItem item { juce::File ("/songs/" + number + ".flac"), "Song " + number, 200 };
                item.id = number;
                item.artist = i % 2 == 0 ? "First" : "Second";
                item.available = i != 0;
                item.inLibrary = i != 1;
                pool.push_back (item);
            }
            const auto ids = [&] (juce::int64 time)
            {
                juce::StringArray result;
                for (const auto& item : libraryTracks (library, queue, "daily", time)) result.add (item.libraryId);
                return result;
            };
            expect (library.restore (pool, {}, {}));
            const auto baseline = ids (noon);
            expect (library.restore (pool, {}, { "2" }, { { "play", "4", noon - 86400000 } }));
            const auto today = ids (noon);
            expect (today != baseline && today.size() == 20 && ! today.contains ("0") && ! today.contains ("1"));
            expect (library.restore (pool, {}, { "2" }, { { "today", "6", noon }, { "play", "4", noon - 86400000 } }));
            expect (today == ids (noon + 1000) && today != ids (noon + 86400000));
            const auto cards = libraryCollectionSummaries (library, "playlists", noon);
            expect (cards.back() == libraryCollectionSummary (library, queue, "daily", noon));
        }

        beginTest ("managed folder views resolve direct children and preserve recording identity without a disk crawl");
        {
            const juce::File root ("/virtual-library");
            const auto album = root.getChildFile ("Album");
            MusicLibrary library;
            const auto single = library.upsertTrack ({ root.getChildFile ("single.wav"), "Single", 10.0 });
            const auto song = library.upsertTrack ({ album.getChildFile ("song.wav"), "Song", 5.0 });
            const std::vector<MusicDirectory> roots { { "local", root, true } };
            const auto top = libraryFolderSummaries (library, roots, {});
            expectEquals (static_cast<int> (top.size()), 1);
            if (! top.empty()) expectEquals (top.front().trackCount, 2);
            expect (libraryFolderSummaries (library, {}, album).empty());
            expect (! isManagedMusicFolder (album, {}));
            const auto children = libraryFolderSummaries (library, roots, root);
            expectEquals (static_cast<int> (children.size()), 2);
            for (const auto& entry : children) expectEquals (entry.trackCount, 1);
            const PlaylistModel queue;
            const auto singles = libraryTracks (library, queue, "folder:" + root.getFullPathName());
            const auto songs = libraryTracks (library, queue, "folder:" + album.getFullPathName());
            expectEquals (static_cast<int> (singles.size()), 1);
            expectEquals (static_cast<int> (songs.size()), 1);
            if (! singles.empty()) expectEquals (singles.front().libraryId, single);
            if (! songs.empty()) expectEquals (songs.front().libraryId, song);
        }

        beginTest ("collaborations belong once to each artist while albums retain their album artist");
        {
            MusicLibrary library;
            TrackItem track { juce::File ("/music/collaboration.wav"), "Collaboration", 12.0 };
            track.artist = "Shared credit";
            track.artists = { "First", "Second", "First", " ", " Second " };
            track.album = "Collection";
            track.albumArtist = "Curator";
            const auto id = library.upsertTrack (track);
            PlaylistModel queue;
            const auto cards = libraryCollectionSummaries (library, "artists");
            expectEquals (static_cast<int> (cards.size()), 2);
            for (const auto& card : cards)
            {
                expect (card.name == "First" || card.name == "Second");
                expectEquals (card.trackCount, 1);
                expectWithinAbsoluteError (card.durationSeconds, 12.0, 0.0001);
                const auto rows = libraryTracks (library, queue, card.id);
                expectEquals (static_cast<int> (rows.size()), 1);
                if (! rows.empty()) expectEquals (rows.front().libraryId, id);
                expect (libraryCollectionSummary (library, queue, card.id) == card);
            }
            const auto albums = libraryCollectionSummaries (library, "albums");
            expectEquals (static_cast<int> (albums.size()), 1);
            if (! albums.empty())
            {
                expectEquals (albums.front().name, juce::String ("Collection"));
                expectEquals (albums.front().subtitle, juce::String ("Curator"));
                expectEquals (albums.front().trackCount, 1);
            }
            const auto collections = libraryCollections (library);
            expectEquals (static_cast<int> (std::count_if (collections.begin(), collections.end(),
                [] (const auto& item) { return item.section == "Artists"; })), 2);
            LibraryFilter filter;
            filter.setQuery ("Second");
            std::vector<TrackItem> tracks { track };
            filter.rebuild (tracks);
            expectEquals (filter.visibleCount(), 1);
            tracks.front().artists = { "First", "Third" };
            filter.rebuild (tracks);
            expectEquals (filter.visibleCount(), 0);
            filter.setQuery ("Third");
            filter.rebuild (tracks);
            expectEquals (filter.visibleCount(), 1);
        }

        beginTest ("smart projections and summaries follow rules favourites availability and clock without queue changes");
        {
            constexpr juce::int64 day = 86400000;
            MusicLibrary library;
            TrackItem a { juce::File ("/music/smart-projection-a.wav"), "A", 12.0 };
            a.addedAtMs = 8 * day;
            a.artworkCacheKey = "cover-a";
            TrackItem b { juce::File ("/music/smart-projection-b.wav"), "B", 20.0 };
            b.addedAtMs = 9 * day;
            b.available = false;
            expect (library.restore ({ a, b }, {}, { a.id }));
            PlaylistModel queue;
            queue.addTrack (b);
            SmartPlaylistRules rules { SmartPlaylistMatch::all, {
                { SmartPlaylistField::addedWithinDays, SmartPlaylistOperator::withinLastDays, {}, 2.0 },
                { SmartPlaylistField::favourite, SmartPlaylistOperator::equals, {}, 0.0, true } } };
            const auto id = library.createSmartPlaylist ("Recent favourites", rules);
            const auto rows = libraryTracks (library, queue, "playlist:" + id, 10 * day);
            expectEquals (static_cast<int> (rows.size()), 1);
            if (! rows.empty())
            {
                expectEquals (rows[0].libraryId, a.id);
                expectEquals (rows[0].id, a.id);
            }
            const auto summary = libraryCollectionSummary (library, queue, "playlist:" + id, 10 * day);
            expectEquals (summary.trackCount, 1);
            expectWithinAbsoluteError (summary.durationSeconds, 12.0, 0.001);
            expect (summary.artworkKeys == juce::StringArray { "cover-a" });
            const auto cards = libraryCollectionSummaries (library, "playlists", 10 * day);
            expectEquals (static_cast<int> (cards.size()), 4);
            if (cards.size() == 4) expect (cards.back() == summary);
            expect (libraryTracks (library, queue, "playlist:" + id, 10 * day + 1).empty());
            expect (library.setFavourite (b.id, true));
            const auto later = libraryTracks (library, queue, "playlist:" + id, 10 * day + 1);
            expectEquals (static_cast<int> (later.size()), 1);
            if (! later.empty()) expect (! later[0].available);
            expectEquals (queue.size(), 1);
            expectEquals (queue.getTrack (0)->id, b.id);
        }

        beginTest ("favourites is a permanent playlist and custom covers override mosaics");
        {
            MusicLibrary library;
            PlaylistModel queue;
            const auto empty = libraryCollectionSummaries (library, "playlists");
            expectEquals (static_cast<int> (empty.size()), 3);
            expectEquals (empty.front().id, juce::String ("favourites"));
            const auto id = library.createPlaylist ("Custom cover");
            expect (library.setPlaylistArtwork (id, "custom-key"));
            const auto gallery = libraryCollectionSummaries (library, "playlists");
            expect (gallery.back().artworkKeys == juce::StringArray { "custom-key" });
            expect (libraryCollectionSummary (library, queue, "playlist:" + id).artworkKeys == gallery.back().artworkKeys);
            const auto collections = libraryCollections (library);
            expect (std::none_of (collections.begin(), collections.end(), [] (const auto& item) { return item.id == "queue"; }));
        }

        beginTest ("playlist and queue projections retain independent occurrence identities");
        {
            MusicLibrary library;
            PlaylistModel queue;
            const auto a = library.upsertTrack ({ juce::File ("/music/A.wav"), "A", 30.0 });
            const auto b = library.upsertTrack ({ juce::File ("/music/B.wav"), "B", 60.0 });
            const auto playlist = library.createPlaylist ("Repeated");
            const auto entries = library.addToPlaylist (playlist, { a, b, a });
            auto rows = libraryTracks (library, queue, "playlist:" + playlist);
            expectEquals (static_cast<int> (rows.size()), 3);
            if (rows.size() == 3)
            {
                expectEquals (rows[0].libraryId, a);
                expectEquals (rows[2].libraryId, a);
                expect (rows[0].id != rows[2].id);
                for (size_t index = 0; index < rows.size(); ++index)
                    expectEquals (rows[index].id, entries[index].id);
                for (auto& row : rows) row.id = juce::Uuid().toString();
                expect (queue.replaceTracks (rows));
                const auto queued = libraryTracks (library, queue, "queue");
                expectEquals (queued[0].id, rows[0].id);
                expectEquals (queued[2].id, rows[2].id);
                expect (queued[0].id != entries[0].id);
                expectEquals (queued[2].libraryId, a);
            }
            const auto all = libraryTracks (library, queue, "all");
            expectEquals (static_cast<int> (all.size()), 2);
            for (const auto& row : all) expectEquals (row.id, row.libraryId);
            expect (libraryTracks (library, queue, "playlist:deleted").empty());
        }

        beginTest ("album groups use album artist and sort discs before track numbers");
        {
            MusicLibrary library;
            PlaylistModel queue;
            const auto add = [&] (const juce::String& title, const juce::String& artist,
                                 const juce::String& albumArtist, int disc, int number)
            {
                TrackItem track { juce::File ("/music/" + title + ".wav"), title, 10.0 };
                track.artist = artist;
                track.albumArtist = albumArtist;
                track.album = "Shared album";
                track.discNumber = disc;
                track.trackNumber = number;
                return library.upsertTrack (track);
            };
            const auto last = add ("Disc two", "Guest", "Ensemble", 2, 1);
            const auto second = add ("Second", "Soloist", "Ensemble", 1, 2);
            const auto first = add ("First", "Soloist", "Ensemble", 1, 1);
            const auto other = add ("Other recording", "Other artist", {}, 1, 1);
            const auto album = libraryAlbumId (*library.getTrack (first));
            const auto rows = libraryTracks (library, queue, album);
            expectEquals (static_cast<int> (rows.size()), 3);
            if (rows.size() == 3)
            {
                expectEquals (rows[0].libraryId, first);
                expectEquals (rows[1].libraryId, second);
                expectEquals (rows[2].libraryId, last);
            }
            expect (album != libraryAlbumId (*library.getTrack (other)));
            const auto soloist = libraryTracks (library, queue, "artist:Soloist");
            expectEquals (static_cast<int> (soloist.size()), 2);
            const auto collections = libraryCollections (library);
            expectEquals (static_cast<int> (std::count_if (collections.begin(), collections.end(),
                [] (const auto& item) { return item.section == "Albums"; })), 2);
            expectEquals (static_cast<int> (std::count_if (collections.begin(), collections.end(),
                [] (const auto& item) { return item.section == "Artists"; })), 3);
        }

        beginTest ("favourites and projected search preserve missing repeated entries");
        {
            MusicLibrary library;
            PlaylistModel queue;
            TrackItem track { juce::File ("/missing/recording.wav"), juce::String::fromUTF8 ("Café"), 10.0 };
            track.artist = "Artist";
            track.available = false;
            const auto id = library.upsertTrack (track);
            const auto playlist = library.createPlaylist ("Duplicates");
            const auto entries = library.addToPlaylist (playlist, { id, id });
            expect (library.setFavourite (id, true));
            const auto favourites = libraryTracks (library, queue, "favourites");
            expectEquals (static_cast<int> (favourites.size()), 1);
            if (! favourites.empty()) expect (! favourites.front().available);
            const auto rows = libraryTracks (library, queue, "playlist:" + playlist);
            LibraryFilter filter;
            filter.setQuery ("cafe artist");
            filter.rebuild (rows);
            expectEquals (filter.visibleCount(), 2);
            if (filter.visibleCount() == 2)
            {
                expectEquals (rows[static_cast<size_t> (filter.playlistIndexForRow (0))].id, entries[0].id);
                expectEquals (rows[static_cast<size_t> (filter.playlistIndexForRow (1))].id, entries[1].id);
            }
            expect (library.setFavourite (id, false));
            expect (libraryTracks (library, queue, "favourites").empty());
            expectEquals (static_cast<int> (libraryTracks (library, queue, "playlist:" + playlist).size()), 2);
        }

        beginTest ("Playlist mosaics share artwork across tracks on the same release without merging songs");
        {
            MusicLibrary library;
            PlaylistModel queue;
            const auto playlist = library.createPlaylist ("Night drive");
            std::vector<juce::String> ids;
            for (int i = 0; i < 5; ++i)
            {
                const auto name = "Song " + juce::String (i);
                TrackItem track { juce::File ("/music/" + name + ".wav"), name, 12.0 };
                track.album = "Live";
                track.albumArtist = i < 3 ? "Sea" : "Sky";
                track.artworkCacheKey = "cover-" + juce::String (i);
                ids.push_back (library.upsertTrack (track));
            }
            library.addToPlaylist (playlist, ids);
            const auto card = libraryCollectionSummaries (library, "playlists").back();
            expectEquals (card.trackCount, 5);
            expect (card.artworkKeys == juce::StringArray { "cover-0", "cover-3" });
            expect (libraryCollectionSummary (library, queue, "playlist:" + playlist).artworkKeys == card.artworkKeys);
        }

        beginTest ("playlist gallery summaries count occurrences and keep the first four distinct artwork references");
        {
            MusicLibrary library;
            PlaylistModel queue;
            const std::vector<double> durations { 12.5, 0.0, -8.0, 31.25, 2.0, 7.0, 9.0 };
            const juce::StringArray artwork { "cover-a", "cover-b", "cover-a", "", "cover-c", "cover-d", "cover-e" };
            std::vector<juce::String> ids;
            for (size_t index = 0; index < durations.size(); ++index)
            {
                TrackItem track { juce::File ("/music/gallery-" + juce::String (static_cast<int> (index)) + ".wav"),
                                  "Track " + juce::String (static_cast<int> (index)), durations[index] };
                track.artworkCacheKey = artwork[static_cast<int> (index)];
                track.available = index != 3;
                ids.push_back (library.upsertTrack (track));
            }
            const auto firstId = library.createPlaylist ("Shared name");
            const auto secondId = library.createPlaylist ("Shared name");
            library.addToPlaylist (firstId, { ids[0], ids[0], ids[1], ids[2], ids[3], ids[4], ids[5], ids[6] });
            auto saved = library.getPlaylists();
            saved[0].createdAtMs = 1704164645123LL;
            saved[0].updatedAtMs = 1750000000789LL;
            saved[1].createdAtMs = saved[1].updatedAtMs = 0;
            expect (library.restore (library.getTracks(), saved, { ids[0], ids[1] }));
            const auto summaries = libraryCollectionSummaries (library, "playlists");
            expectEquals (static_cast<int> (summaries.size()), 5);
            expectEquals (summaries.front().id, juce::String ("favourites"));
            if (summaries.size() == 5)
            {
                expectEquals (summaries[3].id, "playlist:" + firstId);
                expectEquals (summaries[4].id, "playlist:" + secondId);
                expectEquals (summaries[3].name, juce::String ("Shared name"));
                expectEquals (summaries[4].name, summaries[3].name);
                expectEquals (summaries[3].trackCount, 8);
                expectWithinAbsoluteError (summaries[3].durationSeconds, 74.25, 0.000001);
                expectEquals (summaries[3].createdAtMs, saved[0].createdAtMs);
                expect (summaries[3].artworkKeys == juce::StringArray { "cover-a", "cover-b", "cover-c", "cover-d" });
                expectEquals (summaries[4].trackCount, 0);
                expectWithinAbsoluteError (summaries[4].durationSeconds, 0.0, 0.000001);
                expectEquals (summaries[4].createdAtMs, juce::int64 { 0 });
                expect (summaries[4].artworkKeys.isEmpty());
                expect (libraryCollectionSummary (library, queue, "playlist:" + firstId) == summaries[3]);
            }
            const auto all = libraryCollectionSummary (library, queue, "all");
            expectEquals (all.name, juce::String ("All songs"));
            expectEquals (all.trackCount, 7);
            expectWithinAbsoluteError (all.durationSeconds, 61.75, 0.000001);
            expectEquals (all.createdAtMs, juce::int64 { 0 });
            const auto favourites = libraryCollectionSummary (library, queue, "favourites");
            expectEquals (favourites.trackCount, 2);
            expectWithinAbsoluteError (favourites.durationSeconds, 12.5, 0.000001);
            expect (favourites.artworkKeys == juce::StringArray { "cover-a", "cover-b" });
            for (const auto& id : { ids[0], ids[0], ids[6] })
            {
                auto occurrence = *library.getTrack (id);
                occurrence.libraryId = id;
                occurrence.id = juce::Uuid().toString();
                queue.addTrack (std::move (occurrence));
            }
            const auto queued = libraryCollectionSummary (library, queue, "queue");
            expectEquals (queued.name, juce::String ("Play Queue"));
            expectEquals (queued.trackCount, 3);
            expectWithinAbsoluteError (queued.durationSeconds, 34.0, 0.000001);
            expect (queued.artworkKeys == juce::StringArray { "cover-a", "cover-e" });
            expectEquals (queued.createdAtMs, juce::int64 { 0 });
            const auto missing = libraryCollectionSummary (library, queue, "playlist:deleted");
            expectEquals (missing.trackCount, 0);
            expect (missing.name.isEmpty() && missing.artworkKeys.isEmpty());
            expectEquals (missing.createdAtMs, juce::int64 { 0 });
        }

        beginTest ("album and artist gallery summaries use their own metadata groups and natural album order");
        {
            MusicLibrary library;
            PlaylistModel queue;
            const auto add = [&] (const juce::String& title, const juce::String& artist,
                                 const juce::String& albumArtist, const juce::String& album,
                                 int disc, double duration, const juce::String& artwork)
            {
                TrackItem track { juce::File ("/music/" + title + ".wav"), title, duration };
                track.artist = artist;
                track.albumArtist = albumArtist;
                track.album = album;
                track.discNumber = disc;
                track.trackNumber = 1;
                track.artworkCacheKey = artwork;
                return library.upsertTrack (track);
            };
            const auto discTwo = add ("Disc two", "Solo Artist", "Ensemble", "Album 10", 2, 30.0, "disc-two");
            const auto discOne = add ("Disc one", "Guest Artist", "Ensemble", "Album 10", 1, 10.0, "disc-one");
            const auto fallback = add ("Earlier album", "Solo Artist", {}, "Album 2", 1, 20.0, "earlier");
            const auto other = add ("Other album", "Other Artist", "Other Ensemble", "Album 10", 1, 40.0, "other");
            add ("Untagged", {}, "Ensemble", {}, 0, 50.0, {});
            const auto albums = libraryCollectionSummaries (library, "albums");
            expectEquals (static_cast<int> (albums.size()), 3);
            if (! albums.empty()) expectEquals (albums.front().name, juce::String ("Album 2"));
            const auto ensembleId = libraryAlbumId (*library.getTrack (discOne));
            expectEquals (ensembleId, libraryAlbumId (*library.getTrack (discTwo)));
            expect (ensembleId != libraryAlbumId (*library.getTrack (other)));
            for (const auto& summary : albums)
            {
                expectEquals (summary.createdAtMs, juce::int64 { 0 });
                if (summary.id == ensembleId)
                {
                    expectEquals (summary.name, juce::String ("Album 10"));
                    expectEquals (summary.subtitle, juce::String ("Ensemble"));
                    expectEquals (summary.trackCount, 2);
                    expectWithinAbsoluteError (summary.durationSeconds, 40.0, 0.000001);
                    expect (summary.artworkKeys == juce::StringArray { "disc-one", "disc-two" });
                    const auto detail = libraryCollectionSummary (library, queue, summary.id);
                    expect (detail == summary, "Album cards and details share metadata and the projected track order.");
                }
                else if (summary.id == libraryAlbumId (*library.getTrack (fallback)))
                {
                    expectEquals (summary.subtitle, juce::String ("Solo Artist"));
                    expectEquals (summary.trackCount, 1);
                    expectWithinAbsoluteError (summary.durationSeconds, 20.0, 0.000001);
                }
                else
                {
                    expectEquals (summary.id, libraryAlbumId (*library.getTrack (other)));
                    expectEquals (summary.subtitle, juce::String ("Other Ensemble"));
                    expectEquals (summary.trackCount, 1);
                    expectWithinAbsoluteError (summary.durationSeconds, 40.0, 0.000001);
                }
            }
            const auto artists = libraryCollectionSummaries (library, "artists");
            expectEquals (static_cast<int> (artists.size()), 3);
            if (artists.size() == 3)
            {
                expectEquals (artists[0].name, juce::String ("Guest Artist"));
                expectEquals (artists[1].name, juce::String ("Other Artist"));
                expectEquals (artists[2].name, juce::String ("Solo Artist"));
                expectEquals (artists[2].id, juce::String ("artist:Solo Artist"));
                expectEquals (artists[2].trackCount, 2);
                expectWithinAbsoluteError (artists[2].durationSeconds, 50.0, 0.000001);
                expect (artists[2].artworkKeys == juce::StringArray { "disc-two", "earlier" });
                for (const auto& summary : artists) expectEquals (summary.createdAtMs, juce::int64 { 0 });
            }
        }

        beginTest ("album card covers follow track order before choosing the first four unique images");
        {
            MusicLibrary library;
            PlaylistModel queue;
            juce::String albumId;
            for (int number = 6; number >= 1; --number)
            {
                TrackItem track { juce::File ("/music/reversed-album-" + juce::String (number) + ".wav"),
                                  "Song " + juce::String (number), 10.0 };
                track.artist = "Performer";
                track.albumArtist = "Album Artist";
                track.album = "Out of order imports";
                track.discNumber = 1;
                track.trackNumber = number;
                track.artworkCacheKey = "cover-" + juce::String (number);
                albumId = libraryAlbumId (track);
                library.upsertTrack (track);
            }
            const auto cards = libraryCollectionSummaries (library, "albums");
            expectEquals (static_cast<int> (cards.size()), 1);
            if (! cards.empty())
            {
                expectEquals (cards[0].trackCount, 6);
                expectWithinAbsoluteError (cards[0].durationSeconds, 60.0, 0.000001);
                expect (cards[0].artworkKeys == juce::StringArray { "cover-1", "cover-2", "cover-3", "cover-4" });
                expect (libraryCollectionSummary (library, queue, albumId) == cards[0]);
            }
        }

        beginTest ("album keys distinguish concatenation collisions");
        {
            TrackItem first, second;
            first.artist = "ab";
            first.album = "c";
            second.artist = "a";
            second.album = "bc";
            expect (libraryAlbumId (first) != libraryAlbumId (second));
        }
    }
};

LibraryProjectionTests libraryProjectionTests;
}
