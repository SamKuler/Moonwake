#pragma once

#include "MusicLibrary.h"
#include "MusicDirectory.h"
#include "playlist/PlaylistModel.h"

struct MusicSourceConfiguration;

struct LibraryCollection
{
    juce::String id;
    juce::String name;
    juce::String section;
    bool operator== (const LibraryCollection&) const = default;
};

[[nodiscard]] std::vector<LibraryCollection> libraryCollections (const MusicLibrary&);
// Projected IDs identify list occurrences; libraryId identifies the shared recording.
[[nodiscard]] std::vector<TrackItem> libraryTracks (
    const MusicLibrary&, const PlaylistModel& queue, const juce::String& collectionId,
    juce::int64 nowMs = juce::Time::currentTimeMillis(), const MusicSourceConfiguration* sources = nullptr,
    bool systemPlayback = false);
[[nodiscard]] juce::String libraryAlbumId (const TrackItem&);
[[nodiscard]] const TrackItem* libraryRadioTrack (
    const MusicLibrary&, const PlaylistModel&, const MusicSourceConfiguration&,
    const std::unordered_set<std::string>& excludedIds, bool systemPlayback);

struct LibraryCollectionSummary
{
    juce::String id, name, subtitle;
    int trackCount = 0;
    double durationSeconds = 0.0;
    juce::int64 createdAtMs = 0;
    juce::StringArray artworkKeys;
    bool operator== (const LibraryCollectionSummary& other) const
    {
        return id == other.id && name == other.name && subtitle == other.subtitle
            && trackCount == other.trackCount && juce::exactlyEqual (durationSeconds, other.durationSeconds)
            && createdAtMs == other.createdAtMs && artworkKeys == other.artworkKeys;
    }
};

[[nodiscard]] bool isManagedMusicFolder (const juce::File&, const std::vector<MusicDirectory>&);
[[nodiscard]] std::vector<LibraryCollectionSummary> libraryFolderSummaries (
    const MusicLibrary&, const std::vector<MusicDirectory>&, const juce::File& parent);

[[nodiscard]] std::vector<LibraryCollectionSummary> libraryCollectionSummaries (
    const MusicLibrary&, const juce::String& category,
    juce::int64 nowMs = juce::Time::currentTimeMillis(), const MusicSourceConfiguration* sources = nullptr,
    bool systemPlayback = false);
[[nodiscard]] LibraryCollectionSummary libraryCollectionSummary (
    const MusicLibrary&, const PlaylistModel&, const juce::String& collectionId,
    juce::int64 nowMs = juce::Time::currentTimeMillis(), const MusicSourceConfiguration* sources = nullptr,
    bool systemPlayback = false);
