#include "LibraryProjection.h"
#include "i18n/TranslationManager.h"
#include "OnlineMusicCatalog.h"

#include <algorithm>
#include <map>
#include <cmath>
#include <random>
#include <tuple>

juce::String SavedPlaylist::displayName() const
{
    return usesImportedQueueName ? I18n::tr ("library.importedQueue") : name;
}

namespace
{
juce::String albumArtist (const TrackItem& track)
{
    return track.albumArtist.isNotEmpty() ? track.albumArtist : track.artist;
}

bool albumTrackLess (const TrackItem& a, const TrackItem& b)
{
    return std::make_tuple (a.discNumber, a.trackNumber, a.title)
         < std::make_tuple (b.discNumber, b.trackNumber, b.title);
}

TrackItem libraryRow (const TrackItem& track, const juce::String& occurrenceId)
{
    auto row = track;
    row.libraryId = track.id;
    row.id = occurrenceId;
    return row;
}

// Preserve the source the listener saved. If it is missing, offer an available
// copy of the recording without rewriting favourites, playlists or history.
std::vector<const TrackItem*> recordings (const MusicLibrary& library, bool favouritesOnly, const MusicSourceConfiguration* sources)
{
    std::vector<const TrackItem*> rows;
    std::unordered_set<const TrackItem*> seen;
    const auto append = [&] (const TrackItem* saved)
    {
        if (seen.contains (saved)) return;
        const auto versions = library.recordingVersions (saved->id);
        const TrackItem* choice = nullptr;
        for (auto* item : versions)
        {
            if (! item->inLibrary) continue;
            seen.insert (item);
            if (item->available && (! choice || item == saved)
                && (! sources || item->source.kind != TrackSource::Kind::catalog
                    || OnlineMusicCatalog::canPlay (*sources, item->source.provider)))
                choice = item;
        }
        if (choice || favouritesOnly) rows.push_back (choice ? choice : saved);
    };
    if (favouritesOnly)
    {
        for (const auto& id : library.getFavouriteTrackIds()) append (library.getTrack (id));
    }
    else
    {
        for (const auto& item : library.getTracks())
            if (item.inLibrary) append (&item);
    }
    return rows;
}

std::vector<const TrackItem*> dailyMix (const MusicLibrary& library, juce::int64 nowMs, const MusicSourceConfiguration* sources)
{
    const juce::Time today (nowMs);
    const auto midnight = juce::Time (today.getYear(), today.getMonth(), today.getDayOfMonth(), 0, 0).toMilliseconds();
    constexpr juce::int64 week = 7 * 24 * 60 * 60 * 1000LL;
    std::map<juce::String, double> affinity;
    std::set<const TrackItem*> recent;
    for (const auto& id : library.getFavouriteTrackIds())
        if (const auto* item = library.getTrack (id); item->artist.isNotEmpty())
            affinity[item->artist.toLowerCase()] += 1.0;
    // Exclude today's plays so advancing the queue cannot reorder today's list.
    for (const auto& play : library.getPlayHistory())
    {
        if (play.playedAtMs >= midnight || play.playedAtMs < midnight - 4 * week) continue;
        const auto* item = library.getTrack (play.trackId);
        if (item->artist.isNotEmpty()) affinity[item->artist.toLowerCase()] += 0.5;
        if (play.playedAtMs >= midnight - week)
            for (auto* version : library.recordingVersions (play.trackId)) recent.insert (version);
    }

    struct Pick { const TrackItem* track; double rank; };
    std::vector<Pick> pool;
    std::mt19937_64 random (static_cast<uint64_t> (midnight));
    for (const auto* item : recordings (library, false, sources))
    {
        const auto artist = affinity.find (item->artist.toLowerCase());
        double weight = 1.0 + (artist == affinity.end() ? 0.0 : std::min (3.0, artist->second));
        if (library.isFavourite (item->id)) weight += 1.0;
        if (recent.contains (item)) weight *= 0.2;
        const auto u = std::generate_canonical<double, 53> (random);
        pool.push_back ({ item, -std::log1p (-u) / weight });
    }
    const auto count = std::min<size_t> (20, pool.size());
    std::partial_sort (pool.begin(), pool.begin() + static_cast<std::ptrdiff_t> (count), pool.end(),
        [] (const auto& a, const auto& b) { return a.rank < b.rank; });
    std::vector<const TrackItem*> result;
    for (size_t i = 0; i < count; ++i)
    {
        if (i > 0 && result.back()->artist.isNotEmpty())
            for (size_t j = i; j < count; ++j)
                if (! result.back()->artist.equalsIgnoreCase (pool[j].track->artist))
                {
                    std::swap (pool[i], pool[j]);
                    break;
                }
        result.push_back (pool[i].track);
    }
    return result;
}
}

juce::String libraryAlbumId (const TrackItem& track)
{
    const auto artist = albumArtist (track);
    return "album:" + juce::String (artist.length()) + ":" + artist + track.album;
}

std::vector<LibraryCollection> libraryCollections (const MusicLibrary& library)
{
    // Localise built-in entries only. User playlists may share their display names.
    const auto sectionName = I18n::tr ("library.playlists");
    std::vector<LibraryCollection> result {
        { "all", I18n::tr ("library.allSongs"), {} },
        { "favourites", I18n::tr ("library.favourites"), sectionName },
        { "history", I18n::tr ("library.playHistory"), sectionName },
        { "daily", I18n::tr ("library.dailyMix"), sectionName }
    };
    for (const auto& playlist : library.getPlaylists())
        result.push_back ({ "playlist:" + playlist.id, playlist.displayName(), sectionName });

    std::map<juce::String, juce::String> albums, artists;
    for (const auto& track : library.getTracks())
    {
        if (! track.inLibrary) continue;
        if (track.album.isNotEmpty())
        {
            const auto artist = albumArtist (track);
            albums[libraryAlbumId (track)] = track.album
                + (artist.isEmpty() ? juce::String{} : juce::String::fromUTF8 (" — ") + artist);
        }
        for (const auto& artist : track.artistNames())
            artists["artist:" + artist] = artist;
    }
    const auto appendSorted = [&result] (const auto& values, const juce::String& section)
    {
        std::vector<LibraryCollection> sorted;
        for (const auto& [id, name] : values) sorted.push_back ({ id, name, section });
        std::stable_sort (sorted.begin(), sorted.end(), [] (const auto& a, const auto& b)
        {
            return a.name.compareNatural (b.name) < 0;
        });
        result.insert (result.end(), sorted.begin(), sorted.end());
    };
    appendSorted (albums, I18n::tr ("library.albums"));
    appendSorted (artists, I18n::tr ("library.artists"));
    return result;
}

std::vector<TrackItem> libraryTracks (const MusicLibrary& library,
                                     const PlaylistModel& queue,
                                     const juce::String& collectionId, juce::int64 nowMs, const MusicSourceConfiguration* sources)
{
    if (collectionId == "queue") return queue.getTracks();
    if (collectionId == "duplicates") return possibleDuplicateTracks (library.getTracks());

    std::vector<TrackItem> result;
    if (collectionId == "daily" || collectionId == "favourites")
    {
        const auto items = collectionId == "daily" ? dailyMix (library, nowMs, sources) : recordings (library, true, sources);
        for (auto* item : items)
        {
            auto row = libraryRow (*item, item->id);
            if (sources && row.source.kind == TrackSource::Kind::catalog)
                row.available &= OnlineMusicCatalog::canPlay (*sources, row.source.provider);
            result.push_back (std::move (row));
        }
        return result;
    }
    if (collectionId == "history")
    {
        for (const auto& entry : library.getPlayHistory())
            if (const auto* track = library.getTrack (entry.trackId)) result.push_back (libraryRow (*track, entry.id));
        return result;
    }
    if (collectionId.startsWith ("playlist:"))
    {
        if (const auto* playlist = library.getPlaylist (collectionId.substring (9)))
        {
            if (playlist->smartRules.has_value())
            {
                for (const auto& track : library.getTracks())
                    if (matchesSmartPlaylistRules (*playlist->smartRules, track, library.isFavourite (track.id), nowMs))
                        result.push_back (libraryRow (track, track.id));
            }
            else
                for (const auto& entry : playlist->entries)
                    if (const auto* track = library.getTrack (entry.trackId))
                        result.push_back (libraryRow (*track, entry.id));
        }
        return result;
    }
    const bool isFolder = collectionId.startsWith ("folder:");
    const auto folderPath = collectionId.substring (7);
    if (isFolder && ! juce::File::isAbsolutePath (folderPath)) return {};
    const auto folder = isFolder ? juce::File (folderPath) : juce::File();
    const auto isAlbum = collectionId.startsWith ("album:");
    const auto isArtist = collectionId.startsWith ("artist:");
    for (const auto& track : library.getTracks())
    {
        if (! track.inLibrary) continue;
        if (isFolder && (track.source.isRemote() || track.file.getParentDirectory() != folder)) continue;
        if (isAlbum && libraryAlbumId (track) != collectionId) continue;
        if (isArtist && ! track.artistNames().contains (collectionId.substring (7))) continue;
        result.push_back (libraryRow (track, track.id));
    }
    if (isAlbum)
        std::stable_sort (result.begin(), result.end(), albumTrackLess);
    return result;
}

namespace
{
void appendSummaryTrack (LibraryCollectionSummary& summary, const TrackItem& track)
{
    ++summary.trackCount;
    summary.durationSeconds += juce::jmax (0.0, track.durationSeconds);
    if (summary.artworkKeys.size() < 4 && track.artworkCacheKey.isNotEmpty())
        summary.artworkKeys.addIfNotAlreadyThere (track.artworkCacheKey);
}
}

bool isManagedMusicFolder (const juce::File& folder, const std::vector<MusicDirectory>& roots)
{
    return std::any_of (roots.begin(), roots.end(), [&] (const auto& root)
        { return root.folder == folder || folder.isAChildOf (root.folder); });
}

std::vector<LibraryCollectionSummary> libraryFolderSummaries (
    const MusicLibrary& library, const std::vector<MusicDirectory>& roots, const juce::File& parent)
{
    if (parent != juce::File() && ! isManagedMusicFolder (parent, roots)) return {};
    std::map<juce::String, LibraryCollectionSummary> children;
    const auto folderRow = [&] (const juce::File& folder) -> LibraryCollectionSummary&
    {
        auto& row = children[folder.getFullPathName()];
        row.id = "folders:" + folder.getFullPathName();
        row.name = folder.getFileName();
        row.subtitle = folder.getFullPathName();
        return row;
    };
    LibraryCollectionSummary songs;
    songs.id = "folder:" + parent.getFullPathName();
    songs.name = I18n::tr ("library.songsInThisFolder");
    if (parent == juce::File())
        for (const auto& root : roots) folderRow (root.folder);
    for (const auto& track : library.getTracks())
    {
        if (! track.inLibrary || track.source.isRemote() || track.file == juce::File()) continue;
        if (parent == juce::File())
        {
            for (const auto& root : roots)
                if (track.file.isAChildOf (root.folder)) appendSummaryTrack (folderRow (root.folder), track);
        }
        else if (track.file.isAChildOf (parent))
        {
            auto folder = track.file.getParentDirectory();
            if (folder == parent) appendSummaryTrack (songs, track);
            else
            {
                while (folder.getParentDirectory() != parent) folder = folder.getParentDirectory();
                appendSummaryTrack (folderRow (folder), track);
            }
        }
    }
    std::vector<LibraryCollectionSummary> result;
    if (songs.trackCount > 0) result.push_back (std::move (songs));
    for (auto& entry : children) result.push_back (std::move (entry.second));
    return result;
}

std::vector<LibraryCollectionSummary> libraryCollectionSummaries (
    const MusicLibrary& library, const juce::String& category, juce::int64 nowMs, const MusicSourceConfiguration* sources)
{
    std::vector<LibraryCollectionSummary> result;
    if (category == "playlists")
    {
        LibraryCollectionSummary favourites;
        favourites.id = "favourites";
        favourites.name = I18n::tr ("library.favourites");
        for (const auto* track : recordings (library, true, sources)) appendSummaryTrack (favourites, *track);
        result.push_back (std::move (favourites));
        LibraryCollectionSummary history;
        history.id = "history";
        history.name = I18n::tr ("library.playHistory");
        for (const auto& entry : library.getPlayHistory())
            if (const auto* track = library.getTrack (entry.trackId)) appendSummaryTrack (history, *track);
        result.push_back (std::move (history));
        LibraryCollectionSummary daily;
        daily.id = "daily";
        daily.name = I18n::tr ("library.dailyMix");
        daily.subtitle = I18n::tr ("library.pickedFromYourLibrary");
        for (const auto* track : dailyMix (library, nowMs, sources)) appendSummaryTrack (daily, *track);
        result.push_back (std::move (daily));
        for (const auto& playlist : library.getPlaylists())
        {
            LibraryCollectionSummary summary;
            summary.id = "playlist:" + playlist.id;
            summary.name = playlist.displayName();
            summary.createdAtMs = playlist.createdAtMs;
            if (playlist.smartRules.has_value())
            {
                summary.subtitle = I18n::tr ("library.smartPlaylist");
                for (const auto& track : library.getTracks())
                    if (matchesSmartPlaylistRules (*playlist.smartRules, track, library.isFavourite (track.id), nowMs))
                        appendSummaryTrack (summary, track);
            }
            else
                for (const auto& entry : playlist.entries)
                    if (const auto* track = library.getTrack (entry.trackId)) appendSummaryTrack (summary, *track);
            if (playlist.artworkCacheKey.isNotEmpty()) summary.artworkKeys = { playlist.artworkCacheKey };
            result.push_back (std::move (summary));
        }
        return result;
    }
    const auto album = category == "albums";
    std::map<juce::String, std::vector<const TrackItem*>> groups;
    for (const auto& track : library.getTracks())
    {
        if (! track.inLibrary) continue;
        if (album)
        {
            if (track.album.isNotEmpty()) groups[libraryAlbumId (track)].push_back (&track);
        }
        else
            for (const auto& artist : track.artistNames())
                groups["artist:" + artist].push_back (&track);
    }
    for (auto& [id, tracks] : groups)
    {
        if (album)
            std::stable_sort (tracks.begin(), tracks.end(), [] (const auto* a, const auto* b)
                { return albumTrackLess (*a, *b); });
        LibraryCollectionSummary summary;
        summary.id = id;
        summary.name = album ? tracks.front()->album : id.substring (7);
        summary.subtitle = album ? albumArtist (*tracks.front()) : juce::String {};
        for (const auto* track : tracks) appendSummaryTrack (summary, *track);
        result.push_back (std::move (summary));
    }
    std::stable_sort (result.begin(), result.end(), [] (const auto& a, const auto& b)
    {
        return a.name.compareNatural (b.name) < 0;
    });
    return result;
}

LibraryCollectionSummary libraryCollectionSummary (
    const MusicLibrary& library, const PlaylistModel& queue, const juce::String& collectionId, juce::int64 nowMs, const MusicSourceConfiguration* sources)
{
    LibraryCollectionSummary result;
    result.id = collectionId;
    if (collectionId == "all") result.name = I18n::tr ("library.allSongs");
    else if (collectionId == "duplicates")
    {
        result.name = I18n::tr ("library.possibleDuplicates");
        result.subtitle = I18n::tr ("library.sameTitleAndArtistWithin2Seconds");
    }
    else if (collectionId == "favourites") result.name = I18n::tr ("library.favourites");
    else if (collectionId == "daily")
    {
        result.name = I18n::tr ("library.dailyMix");
        result.subtitle = I18n::tr ("library.pickedFromYourLibrary");
    }
    else if (collectionId == "history") result.name = I18n::tr ("library.playHistory");
    else if (collectionId.startsWith ("folder:") && juce::File::isAbsolutePath (collectionId.substring (7)))
    {
        const juce::File folder (collectionId.substring (7));
        result.name = folder.getFileName();
        result.subtitle = folder.getFullPathName();
    }
    else if (collectionId == "queue") result.name = I18n::tr ("library.playQueue");
    else if (collectionId.startsWith ("playlist:"))
        if (const auto* playlist = library.getPlaylist (collectionId.substring (9)))
        {
            result.name = playlist->displayName();
            result.createdAtMs = playlist->createdAtMs;
            if (playlist->smartRules.has_value()) result.subtitle = I18n::tr ("library.smartPlaylist");
        }
    const auto tracks = libraryTracks (library, queue, collectionId, nowMs, sources);
    if (! tracks.empty())
    {
        if (collectionId.startsWith ("album:"))
        {
            result.name = tracks.front().album;
            result.subtitle = albumArtist (tracks.front());
        }
        else if (collectionId.startsWith ("artist:")) result.name = collectionId.substring (7);
    }
    for (const auto& track : tracks) appendSummaryTrack (result, track);
    if (collectionId.startsWith ("playlist:"))
        if (const auto* playlist = library.getPlaylist (collectionId.substring (9));
            playlist != nullptr && playlist->artworkCacheKey.isNotEmpty())
            result.artworkKeys = { playlist->artworkCacheKey };
    return result;
}
