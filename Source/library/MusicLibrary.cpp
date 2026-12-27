#include "MusicLibrary.h"

#include "playlist/TrackFileIdentity.h"

#include <algorithm>
#include <set>
#include <utility>

namespace
{
constexpr size_t maxPlayHistoryEntries = 500;

std::string pathIndexKey (const juce::File& file, const std::optional<AudioTrackRange>& range = {})
{
    const auto path = file.getFullPathName();
    return localTrackKey (juce::File::areFileNamesCaseSensitive() ? path : path.toUpperCase(), range).toStdString();
}

void removeIndexEntry (auto& index, const std::string& key, size_t trackIndex)
{
    const auto found = index.find (key);
    found->second.erase (trackIndex);
    if (found->second.empty()) index.erase (found);
}

bool sameWebDavVersion (const TrackSource& current, const TrackSource& incoming)
{
    if (current.etag != incoming.etag || current.sizeBytes != incoming.sizeBytes
        || current.modifiedAtMs != incoming.modifiedAtMs)
        return false;

    const auto& tag = incoming.etag;
    const bool strongTag = tag.length() >= 2 && tag.startsWithChar ('"') && tag.endsWithChar ('"')
        && ! tag.substring (1, tag.length() - 1).containsChar ('"');
    return strongTag || (incoming.sizeBytes > 0 && incoming.modifiedAtMs > 0);
}

// Upsert has already matched the logical source identity. Catalogue binding changes
// invalidate observations through replaceTrack before the next description arrives.
bool retainRemotePresentation (const TrackItem& current, const TrackItem& incoming)
{
    if (! current.inspectedPresentation || incoming.inspectedPresentation
        || incoming.sampleRate > 0.0 || incoming.channelCount > 0)
        return false;

    if (incoming.source.kind == TrackSource::Kind::catalog)
        return incoming.formatName.isEmpty();

    if (! sameWebDavVersion (current.source, incoming.source))
        return false;
    if (incoming.formatName.isEmpty())
        return true;

    // WebDAV import derives its format hint from the decoded filename extension.
    const auto name = juce::URL::removeEscapeChars (incoming.source.path.fromLastOccurrenceOf ("/", false, true));
    return incoming.formatName.equalsIgnoreCase (name.fromLastOccurrenceOf (".", false, false));
}
}

const std::vector<TrackItem>& MusicLibrary::getTracks() const noexcept { return tracks; }
int MusicLibrary::getSavedTrackCount() const
{
    return static_cast<int> (std::count_if (tracks.begin(), tracks.end(), [] (const auto& track) { return track.inLibrary; }));
}
const std::vector<SavedPlaylist>& MusicLibrary::getPlaylists() const noexcept { return playlists; }
const std::vector<juce::String>& MusicLibrary::getFavouriteTrackIds() const noexcept { return favourites; }

const TrackItem* MusicLibrary::getTrack (const juce::String& id) const
{
    const auto found = trackIndices.find (id.toStdString());
    return found != trackIndices.end() ? &tracks[found->second] : nullptr;
}

const TrackItem* MusicLibrary::findTrackBySource (const TrackSource& source) const
{
    const auto it = remoteIndices.find (source.identity().toStdString());
    return it == remoteIndices.end() ? nullptr : &tracks[it->second];
}

const TrackItem* MusicLibrary::findTrackByFile (const juce::File& file,
                                               const std::optional<AudioTrackRange>& range) const
{
    const auto path = filePathIndices.find (pathIndexKey (file, range));
    if (path != filePathIndices.end()) return &tracks[*path->second.begin()];
    const auto identity = fileIdentityIndices.find (localTrackKey (trackFileIdentity (file), range).toStdString());
    return identity != fileIdentityIndices.end() ? &tracks[*identity->second.begin()] : nullptr;
}

const SavedPlaylist* MusicLibrary::getPlaylist (const juce::String& id) const
{
    const auto found = std::find_if (playlists.begin(), playlists.end(),
                                    [&] (const auto& playlist) { return playlist.id == id; });
    return found != playlists.end() ? &*found : nullptr;
}

SavedPlaylist* MusicLibrary::editablePlaylist (const juce::String& id)
{
    return const_cast<SavedPlaylist*> (std::as_const (*this).getPlaylist (id));
}

juce::String MusicLibrary::upsertTrack (TrackItem track)
{
    std::optional<size_t> existing;
    juce::String identity;
    if (track.source.isRemote())
    {
        const auto key = track.source.identity();
        if (key.isEmpty()) return {};
        if (const auto found = remoteIndices.find (key.toStdString()); found != remoteIndices.end())
            existing = found->second;
    }
    else
    {
        identity = track.fileIdentity.isNotEmpty() ? track.fileIdentity : trackFileIdentity (track.file);
        const auto path = filePathIndices.find (pathIndexKey (track.file, track.cueRange));
        const auto alias = fileIdentityIndices.find (localTrackKey (identity, track.cueRange).toStdString());
        if (path != filePathIndices.end()) existing = *path->second.begin();
        else if (alias != fileIdentityIndices.end()) existing = *alias->second.begin();
    }
    if (existing)
    {
        const auto& current = tracks[*existing];
        const auto id = current.id;
        if (track.source.isRemote())
        {
            if (track.artworkCacheKey.isEmpty()) track.artworkCacheKey = current.artworkCacheKey;
            if (retainRemotePresentation (current, track))
            {
                track.formatName = current.formatName;
                track.sampleRate = current.sampleRate;
                track.channelCount = current.channelCount;
                track.inspectedPresentation = true;
            }
        }
        track.inLibrary = current.inLibrary || track.inLibrary;
        static_cast<void> (replaceTrackAt (*existing, std::move (track), std::move (identity)));
        return id;
    }
    while (track.id.isEmpty() || getTrack (track.id) != nullptr)
        track.id = juce::Uuid().toString();
    track.libraryId.clear();
    track.fileIdentity = std::move (identity);
    if (track.addedAtMs == 0) track.addedAtMs = juce::Time::currentTimeMillis();
    tracks.push_back (std::move (track));
    indexTrack (tracks.size() - 1);
    return tracks.back().id;
}

bool MusicLibrary::replaceTrack (const juce::String& id, TrackItem replacement)
{
    const auto existing = trackIndices.find (id.toStdString());
    if (existing == trackIndices.end()) return false;
    juce::String identity;
    if (! replacement.source.isRemote())
    {
        identity = replacement.fileIdentity.isNotEmpty() ? replacement.fileIdentity : trackFileIdentity (replacement.file);
        const auto& current = tracks[existing->second];
        if (! current.source.isRemote() && replacement.fileIdentity.isEmpty()
            && ! replacement.file.existsAsFile() && replacement.file == current.file)
            identity = current.fileIdentity;
    }
    replacement.inLibrary = tracks[existing->second].inLibrary;
    return replaceTrackAt (existing->second, std::move (replacement), std::move (identity));
}

void MusicLibrary::indexTrack (size_t index)
{
    const auto& track = tracks[index];
    trackIndices.emplace (track.id.toStdString(), index);
    reindexRecording (index, {});
    if (track.source.isRemote())
        remoteIndices.emplace (track.source.identity().toStdString(), index);
    else
    {
        filePathIndices[pathIndexKey (track.file, track.cueRange)].insert (index);
        fileIdentityIndices[localTrackKey (track.fileIdentity, track.cueRange).toStdString()].insert (index);
    }
}

bool MusicLibrary::replaceTrackAt (size_t index, TrackItem replacement, juce::String identity)
{
    const auto& current = tracks[index];
    const auto wasRemote = current.source.isRemote();
    const auto isRemote = replacement.source.isRemote();
    const auto previousSource = current.source.identity().toStdString();
    const auto nextSource = replacement.source.identity().toStdString();
    const auto oldPath = pathIndexKey (current.file, current.cueRange);
    const auto newPath = pathIndexKey (replacement.file, replacement.cueRange);
    const auto oldIdentity = localTrackKey (current.fileIdentity, current.cueRange).toStdString();
    const auto newIdentity = localTrackKey (identity, replacement.cueRange).toStdString();
    const auto pathChanged = wasRemote || oldPath != newPath;
    const auto identityChanged = wasRemote || oldIdentity != newIdentity;
    if (isRemote)
    {
        if (nextSource.empty() || (nextSource != previousSource && remoteIndices.contains (nextSource)))
            return false;
        if (nextSource != previousSource) remoteIndices.emplace (nextSource, index);
    }
    else
    {
        if (pathChanged && (filePathIndices.contains (newPath)
                            || (identityChanged && fileIdentityIndices.contains (newIdentity))))
            return false;
        if (pathChanged) filePathIndices[newPath].insert (index);
        if (identityChanged) fileIdentityIndices[newIdentity].insert (index);
    }

    if (wasRemote)
    {
        if (previousSource != nextSource) remoteIndices.erase (previousSource);
    }
    else
    {
        if (isRemote || pathChanged) removeIndexEntry (filePathIndices, oldPath, index);
        if (isRemote || identityChanged) removeIndexEntry (fileIdentityIndices, oldIdentity, index);
    }
    replacement.id = tracks[index].id;
    replacement.libraryId.clear();
    replacement.addedAtMs = tracks[index].addedAtMs;
    retainLibraryMetadata (replacement, current);
    replacement.fileIdentity = std::move (identity);
    const auto previous = recordingKey (current);
    tracks[index] = std::move (replacement);
    reindexRecording (index, previous);
    return true;
}

juce::String MusicLibrary::createPlaylist (juce::String name, const std::vector<juce::String>& trackIds)
{
    name = name.trim();
    if (name.isEmpty()) return {};
    SavedPlaylist playlist;
    playlist.name = std::move (name);
    playlist.entries = makePlaylistEntries (trackIds);
    playlist.createdAtMs = playlist.updatedAtMs = juce::Time::currentTimeMillis();
    playlists.push_back (std::move (playlist));
    return playlists.back().id;
}

bool MusicLibrary::renamePlaylist (const juce::String& id, juce::String name)
{
    auto* playlist = editablePlaylist (id);
    name = name.trim();
    if (playlist == nullptr || name.isEmpty() || (! playlist->usesImportedQueueName && playlist->name == name)) return false;
    playlist->usesImportedQueueName = false;
    playlist->name = std::move (name);
    playlist->updatedAtMs = juce::Time::currentTimeMillis();
    return true;
}

juce::String MusicLibrary::duplicatePlaylist (const juce::String& id, juce::String name)
{
    const auto* source = getPlaylist (id);
    if (source == nullptr || name.trim().isEmpty()) return {};
    auto duplicate = *source;
    duplicate.id = juce::Uuid().toString();
    duplicate.name = name.trim();
    duplicate.usesImportedQueueName = false;
    duplicate.createdAtMs = duplicate.updatedAtMs = juce::Time::currentTimeMillis();
    for (auto& entry : duplicate.entries) entry.id = juce::Uuid().toString();
    playlists.push_back (std::move (duplicate));
    return playlists.back().id;
}

bool MusicLibrary::setPlaylistArtwork (const juce::String& id, juce::String key)
{
    auto* playlist = editablePlaylist (id);
    if (playlist == nullptr || playlist->artworkCacheKey == key) return false;
    playlist->artworkCacheKey = std::move (key);
    playlist->updatedAtMs = juce::Time::currentTimeMillis();
    return true;
}

bool MusicLibrary::removePlaylist (const juce::String& id)
{
    const auto oldSize = playlists.size();
    std::erase_if (playlists, [&] (const auto& playlist) { return playlist.id == id; });
    return playlists.size() != oldSize;
}

bool MusicLibrary::movePlaylist (const juce::String& id, int toIndex)
{
    const auto* playlist = getPlaylist (id);
    if (playlist == nullptr || toIndex < 0 || toIndex >= static_cast<int> (playlists.size())) return false;
    const auto index = playlist - playlists.data();
    if (index == toIndex) return false;
    auto moved = std::move (playlists[static_cast<size_t> (index)]);
    moved.updatedAtMs = juce::Time::currentTimeMillis();
    playlists.erase (playlists.begin() + index);
    playlists.insert (playlists.begin() + toIndex, std::move (moved));
    return true;
}

std::vector<PlaylistEntry> MusicLibrary::makePlaylistEntries (const std::vector<juce::String>& trackIds)
{
    if (std::any_of (trackIds.begin(), trackIds.end(), [&] (const auto& id) { return getTrack (id) == nullptr; }))
        return {};
    std::vector<PlaylistEntry> entries;
    entries.reserve (trackIds.size());
    for (const auto& id : trackIds)
    {
        includeTrackInLibrary (id);
        entries.push_back ({ juce::Uuid().toString(), id });
    }
    return entries;
}

std::vector<PlaylistEntry> MusicLibrary::addToPlaylist (
    const juce::String& playlistId, const std::vector<juce::String>& trackIds, int insertIndex)
{
    auto* playlist = editablePlaylist (playlistId);
    if (playlist == nullptr || playlist->smartRules.has_value()) return {};
    auto added = makePlaylistEntries (trackIds);
    if (added.empty()) return {};
    const auto index = insertIndex < 0 ? static_cast<int> (playlist->entries.size())
                                      : juce::jmin (insertIndex, static_cast<int> (playlist->entries.size()));
    playlist->entries.insert (playlist->entries.begin() + index, added.begin(), added.end());
    playlist->updatedAtMs = juce::Time::currentTimeMillis();
    return added;
}

bool MusicLibrary::removeEntries (const juce::String& playlistId,
                                  const std::vector<juce::String>& entryIds)
{
    auto* playlist = editablePlaylist (playlistId);
    if (playlist == nullptr || playlist->smartRules.has_value() || entryIds.empty()) return false;
    std::unordered_set<std::string> requested;
    requested.reserve (entryIds.size());
    for (const auto& id : entryIds) requested.insert (id.toStdString());
    std::vector<PlaylistEntry> remaining;
    remaining.reserve (playlist->entries.size());
    size_t removed = 0;
    for (const auto& entry : playlist->entries)
        if (requested.contains (entry.id.toStdString())) ++removed;
        else remaining.push_back (entry);
    if (removed != requested.size()) return false;
    playlist->entries = std::move (remaining);
    playlist->updatedAtMs = juce::Time::currentTimeMillis();
    return true;
}

bool MusicLibrary::moveEntries (const juce::String& playlistId,
                                const std::vector<juce::String>& entryIds, int insertBeforeIndex)
{
    auto* playlist = editablePlaylist (playlistId);
    if (playlist == nullptr || playlist->smartRules.has_value() || entryIds.empty() || insertBeforeIndex < 0
        || insertBeforeIndex > static_cast<int> (playlist->entries.size())) return false;
    std::unordered_set<std::string> requested;
    requested.reserve (entryIds.size());
    for (const auto& id : entryIds) requested.insert (id.toStdString());
    std::vector<PlaylistEntry> moved, remaining;
    moved.reserve (requested.size());
    remaining.reserve (playlist->entries.size());
    int destination = 0;
    for (size_t index = 0; index < playlist->entries.size(); ++index)
    {
        const auto& entry = playlist->entries[index];
        if (requested.contains (entry.id.toStdString())) moved.push_back (entry);
        else
        {
            if (static_cast<int> (index) < insertBeforeIndex) ++destination;
            remaining.push_back (entry);
        }
    }
    if (moved.size() != requested.size()) return false;
    remaining.insert (remaining.begin() + destination, moved.begin(), moved.end());
    if (remaining == playlist->entries) return false;
    playlist->entries = std::move (remaining);
    playlist->updatedAtMs = juce::Time::currentTimeMillis();
    return true;
}

bool MusicLibrary::validEntries (const std::vector<PlaylistEntry>& entries) const
{
    std::set<juce::String> ids;
    for (const auto& entry : entries)
        if (entry.id.isEmpty() || ! ids.insert (entry.id).second || getTrack (entry.trackId) == nullptr)
            return false;
    return true;
}

bool MusicLibrary::replacePlaylistEntries (const juce::String& playlistId,
                                           std::vector<PlaylistEntry> entries)
{
    auto* playlist = editablePlaylist (playlistId);
    if (playlist == nullptr || playlist->smartRules.has_value() || ! validEntries (entries) || playlist->entries == entries) return false;
    for (const auto& entry : entries) includeTrackInLibrary (entry.trackId);
    playlist->entries = std::move (entries);
    playlist->updatedAtMs = juce::Time::currentTimeMillis();
    return true;
}

void MusicLibrary::reindexRecording (size_t index, const std::string& previous)
{
    const auto key = recordingKey (tracks[index]);
    if (key == previous) return;
    if (! previous.empty()) removeIndexEntry (recordingIndices, previous, index);
    if (! key.empty()) recordingIndices[key].insert (index);
}

std::vector<const TrackItem*> MusicLibrary::recordingVersions (const juce::String& id) const
{
    const auto* track = getTrack (id);
    if (track == nullptr) return {};
    if (remoteIndices.empty()) return { track };
    const auto found = recordingIndices.find (recordingKey (*track));
    if (found == recordingIndices.end() || found->second.size() < 2) return { track };

    // Ambiguous releases stay independent. A chain of near matches must never
    // connect two recordings whose lengths differ by more than two seconds.
    std::set<std::pair<TrackSource::Kind, juce::String>> origins;
    std::vector<const TrackItem*> versions;
    double shortest = track->durationSeconds, longest = shortest;
    for (const auto index : found->second)
    {
        const auto& item = tracks[index];
        const auto& source = item.source;
        const auto& provider = source.kind == TrackSource::Kind::catalog ? source.provider : source.connectionId;
        shortest = std::min (shortest, item.durationSeconds);
        longest = std::max (longest, item.durationSeconds);
        if (longest - shortest > 2.0 || ! origins.emplace (source.kind, provider).second) return { track };
        versions.push_back (&item);
    }
    return versions;
}

const TrackItem* MusicLibrary::findSavedRecording (const TrackItem& metadata) const
{
    const auto found = recordingIndices.find (recordingKey (metadata));
    if (found == recordingIndices.end()) return nullptr;
    const auto versions = recordingVersions (tracks[*found->second.begin()].id);
    if (versions.size() != found->second.size()) return nullptr;
    const TrackItem* match = nullptr;
    for (auto* version : versions)
    {
        if (std::abs (metadata.durationSeconds - version->durationSeconds) > 2.0) return nullptr;
        if (version->inLibrary && (! match || (! match->available && version->available))) match = version;
    }
    return match;
}

bool MusicLibrary::setFavourite (const juce::String& trackId, bool favourite)
{
    if (getTrack (trackId) == nullptr || isFavourite (trackId) == favourite) return false;
    if (favourite)
    {
        includeTrackInLibrary (trackId);
        favourites.push_back (trackId);
        favouriteIds.insert (trackId.toStdString());
    }
    else
    {
        for (auto* version : recordingVersions (trackId))
            if (favouriteIds.erase (version->id.toStdString())) std::erase (favourites, version->id);
    }
    return true;
}

bool MusicLibrary::isFavourite (const juce::String& trackId) const
{
    if (favouriteIds.empty()) return false;
    if (favouriteIds.contains (trackId.toStdString())) return true;
    if (! remoteIndices.empty())
        for (auto* version : recordingVersions (trackId))
            if (favouriteIds.contains (version->id.toStdString())) return true;
    return false;
}

void MusicLibrary::includeTrackInLibrary (const juce::String& id)
{
    tracks[trackIndices.at (id.toStdString())].inLibrary = true;
}

void MusicLibrary::recordPlay (const juce::String& trackId)
{
    if (getTrack (trackId) == nullptr) return;
    playHistory.insert (playHistory.begin(), { juce::Uuid().toString(), trackId, juce::Time::currentTimeMillis() });
    if (playHistory.size() > maxPlayHistoryEntries) playHistory.pop_back();
}

juce::StringArray MusicLibrary::discardUnusedTracks (std::unordered_set<std::string> retained)
{
    for (const auto& play : playHistory) retained.insert (play.trackId.toStdString());
    juce::StringArray artwork;
    const auto removed = std::erase_if (tracks, [&] (const TrackItem& track)
    {
        if (track.inLibrary || retained.contains (track.id.toStdString())) return false;
        if (track.artworkCacheKey.isNotEmpty()) artwork.add (track.artworkCacheKey);
        return true;
    });
    if (removed > 0)
    {
        trackIndices.clear();
        remoteIndices.clear();
        recordingIndices.clear();
        fileIdentityIndices.clear();
        filePathIndices.clear();
        for (size_t i = 0; i < tracks.size(); ++i) indexTrack (i);
    }
    return artwork;
}

bool MusicLibrary::restore (std::vector<TrackItem> restoredTracks,
                            std::vector<SavedPlaylist> restoredPlaylists,
                            std::vector<juce::String> restoredFavourites, std::vector<PlayHistoryEntry> history)
{
    MusicLibrary restored;
    std::set<juce::String> trackIds, playlistIds;
    for (auto& track : restoredTracks)
    {
        if (track.id.isEmpty() || ! trackIds.insert (track.id).second) return false;
        track.libraryId.clear();
        if (track.source.isRemote())
        {
            const auto key = track.source.identity();
            if (key.isEmpty() || restored.remoteIndices.contains (key.toStdString())) return false;
            track.fileIdentity.clear();
        }
        else if (track.fileIdentity.isEmpty())
            track.fileIdentity = trackFileIdentity (track.file);
        restored.tracks.push_back (std::move (track));
        restored.indexTrack (restored.tracks.size() - 1);
    }
    for (const auto& playlist : restoredPlaylists)
    {
        if (playlist.id.isEmpty() || playlist.name.trim().isEmpty()
            || ! playlistIds.insert (playlist.id).second || ! restored.validEntries (playlist.entries)
            || (playlist.smartRules.has_value() && (! playlist.entries.empty()
                || validateSmartPlaylistRules (*playlist.smartRules).failed())))
            return false;
        for (const auto& entry : playlist.entries) restored.includeTrackInLibrary (entry.trackId);
    }
    for (const auto& id : restoredFavourites)
    {
        if (restored.getTrack (id) == nullptr || ! restored.favouriteIds.insert (id.toStdString()).second) return false;
        restored.includeTrackInLibrary (id);
    }
    std::set<juce::String> historyIds;
    for (const auto& entry : history)
        if (entry.id.isEmpty() || ! historyIds.insert (entry.id).second || ! trackIds.contains (entry.trackId)
            || entry.playedAtMs <= 0) return false;
    if (history.size() > maxPlayHistoryEntries) history.resize (maxPlayHistoryEntries);
    restored.playHistory = std::move (history);
    restored.playlists = std::move (restoredPlaylists);
    restored.favourites = std::move (restoredFavourites);
    *this = std::move (restored);
    return true;
}


juce::String MusicLibrary::createSmartPlaylist (juce::String name, SmartPlaylistRules rules)
{
    if (validateSmartPlaylistRules (rules).failed()) return {};
    const auto id = createPlaylist (std::move (name));
    if (auto* playlist = editablePlaylist (id)) playlist->smartRules = std::move (rules);
    return id;
}

bool MusicLibrary::setSmartPlaylistRules (const juce::String& id, SmartPlaylistRules rules)
{
    auto* playlist = editablePlaylist (id);
    if (playlist == nullptr || ! playlist->smartRules.has_value()
        || validateSmartPlaylistRules (rules).failed() || *playlist->smartRules == rules) return false;
    playlist->smartRules = std::move (rules);
    playlist->updatedAtMs = juce::Time::currentTimeMillis();
    return true;
}

juce::String MusicLibrary::materializeSmartPlaylist (const juce::String& id, juce::String name,
                                                    juce::int64 nowMs)
{
    const auto* source = getPlaylist (id);
    if (source == nullptr || ! source->smartRules.has_value() || name.trim().isEmpty()) return {};
    SavedPlaylist saved;
    saved.name = name.trim();
    saved.artworkCacheKey = source->artworkCacheKey;
    saved.createdAtMs = saved.updatedAtMs = juce::Time::currentTimeMillis();
    for (const auto& track : tracks)
        if (matchesSmartPlaylistRules (*source->smartRules, track, isFavourite (track.id), nowMs))
            saved.entries.push_back ({ juce::Uuid().toString(), track.id });
    playlists.push_back (std::move (saved));
    return playlists.back().id;
}

bool MusicLibrary::setCatalogOrigin (const juce::String& id, juce::String source, juce::String provider,
                                     juce::String playlistId, juce::String accountBinding)
{
    auto* saved = editablePlaylist (id);
    if (! saved || saved->smartRules) return false;
    saved->catalogSourceId = std::move (source);
    saved->catalogProvider = std::move (provider);
    saved->catalogPlaylistId = std::move (playlistId);
    saved->catalogAccountBinding = std::move (accountBinding);
    return true;
}
