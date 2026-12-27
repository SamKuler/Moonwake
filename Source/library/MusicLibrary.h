#pragma once

#include "playlist/TrackItem.h"
#include "SmartPlaylistRules.h"
#include "LibraryMaintenance.h"

#include <optional>
#include <vector>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>

struct PlaylistEntry
{
    juce::String id { juce::Uuid().toString() };
    juce::String trackId;

    bool operator== (const PlaylistEntry&) const = default;
};

struct SavedPlaylist
{
    juce::String id { juce::Uuid().toString() };
    juce::String name;
    std::vector<PlaylistEntry> entries;
    // Unix epoch milliseconds; zero means the saved time is unknown.
    juce::int64 createdAtMs = 0;
    juce::int64 updatedAtMs = 0;
    juce::String artworkCacheKey;
    std::optional<SmartPlaylistRules> smartRules;
    juce::String catalogSourceId, catalogProvider, catalogPlaylistId;
    juce::String catalogAccountBinding;
    // Preserve literal user names, including one identical to the legacy migration label.
    bool usesImportedQueueName = false;
    [[nodiscard]] juce::String displayName() const;
};

struct PlayHistoryEntry
{
    juce::String id, trackId;
    juce::int64 playedAtMs;
    juce::String sourcePlaylistId {};
    bool operator== (const PlayHistoryEntry&) const = default;
};

class MusicLibrary
{
public:
    [[nodiscard]] const std::vector<TrackItem>& getTracks() const noexcept;
    [[nodiscard]] int getSavedTrackCount() const;
    [[nodiscard]] const std::vector<SavedPlaylist>& getPlaylists() const noexcept;
    [[nodiscard]] const TrackItem* getTrack (const juce::String& id) const;
    [[nodiscard]] const TrackItem* findTrackBySource (const TrackSource&) const;
    [[nodiscard]] const TrackItem* findTrackByFile (const juce::File&,
                                                    const std::optional<AudioTrackRange>& = {}) const;
    [[nodiscard]] const SavedPlaylist* getPlaylist (const juce::String& id) const;
    juce::String upsertTrack (TrackItem);
    bool replaceTrack (const juce::String& id, TrackItem);
    juce::Result editMetadata (const std::vector<juce::String>& ids, LibraryMetadataEdit changes);
    bool applyRelocation (const LibraryRelocation&);

    juce::String createPlaylist (juce::String name, const std::vector<juce::String>& trackIds = {});
    juce::String createSmartPlaylist (juce::String name, SmartPlaylistRules);
    bool setSmartPlaylistRules (const juce::String& id, SmartPlaylistRules);
    juce::String materializeSmartPlaylist (const juce::String& id, juce::String name,
                                          juce::int64 nowMs = juce::Time::currentTimeMillis());
    bool setCatalogOrigin (const juce::String& id, juce::String source, juce::String provider, juce::String playlistId,
                           juce::String accountBinding = {});
    bool renamePlaylist (const juce::String& id, juce::String name);
    juce::String duplicatePlaylist (const juce::String& id, juce::String name);
    bool setPlaylistArtwork (const juce::String& id, juce::String cacheKey);
    bool removePlaylist (const juce::String& id);
    bool movePlaylist (const juce::String& id, int toIndex);
    std::vector<PlaylistEntry> addToPlaylist (
        const juce::String& playlistId, const std::vector<juce::String>& trackIds,
        int insertIndex = -1);
    // Unknown entry IDs reject the entire edit; repeated request IDs identify one entry.
    bool removeEntries (const juce::String& playlistId,
                        const std::vector<juce::String>& entryIds);
    // The destination is a gap in the original list, before any entries are removed.
    bool moveEntries (const juce::String& playlistId,
                      const std::vector<juce::String>& entryIds, int insertBeforeIndex);
    bool replacePlaylistEntries (const juce::String& playlistId,
                                 std::vector<PlaylistEntry> entries);
    [[nodiscard]] const TrackItem* findSavedRecording (const TrackItem& metadata) const;
    // Source-specific IDs remain the storage and playback keys.
    [[nodiscard]] std::vector<const TrackItem*> recordingVersions (const juce::String& id) const;
    bool setFavourite (const juce::String& trackId, bool favourite);
    [[nodiscard]] bool isFavourite (const juce::String& trackId) const;
    [[nodiscard]] const std::vector<juce::String>& getFavouriteTrackIds() const noexcept;
    void recordPlay (const juce::String& trackId, const juce::String& sourcePlaylistId = {});
    [[nodiscard]] const std::vector<PlayHistoryEntry>& getPlayHistory() const noexcept { return playHistory; }
    juce::StringArray discardUnusedTracks (std::unordered_set<std::string> retained);

    // Restores the complete graph atomically; duplicate IDs and dangling references fail.
    bool restore (std::vector<TrackItem>, std::vector<SavedPlaylist>,
                  std::vector<juce::String> favouriteTrackIds, std::vector<PlayHistoryEntry> history = {});

private:
    std::vector<TrackItem> tracks;
    std::vector<SavedPlaylist> playlists;
    std::vector<juce::String> favourites;
    std::vector<PlayHistoryEntry> playHistory;
    std::unordered_set<std::string> favouriteIds;
    std::unordered_map<std::string, size_t> trackIndices, remoteIndices;
    // Restored records can share a physical file; the first record remains the alias match.
    std::unordered_map<std::string, std::set<size_t>> filePathIndices, fileIdentityIndices;

    std::unordered_map<std::string, std::set<size_t>> recordingIndices;
    void reindexRecording (size_t, const std::string& previous);
    void indexTrack (size_t index);
    void includeTrackInLibrary (const juce::String& id);
    bool replaceTrackAt (size_t index, TrackItem, juce::String fileIdentity);
    SavedPlaylist* editablePlaylist (const juce::String& id);
    std::vector<PlaylistEntry> makePlaylistEntries (const std::vector<juce::String>& trackIds);
    bool validEntries (const std::vector<PlaylistEntry>&) const;
};
