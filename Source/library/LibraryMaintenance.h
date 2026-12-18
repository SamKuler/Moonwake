#pragma once

#include "playlist/TrackItem.h"

#include <atomic>
#include <functional>
#include <map>
#include <span>
#include <vector>

// Values are persisted as individual bits in TrackItem::metadataOverrides.
enum class LibraryMetadataField
{
    title = 1, artist = 2, album = 4, albumArtist = 8, genre = 16, year = 32, trackNumber = 64, discNumber = 128
};
using LibraryMetadataEdit = std::map<LibraryMetadataField, juce::String>;

[[nodiscard]] juce::String libraryMetadataValue (const TrackItem&, LibraryMetadataField);
void retainLibraryMetadata (TrackItem& refreshed, const TrackItem& saved);
[[nodiscard]] std::vector<TrackItem> possibleDuplicateTracks (std::span<const TrackItem>);

struct LibraryRelocation
{
    juce::String id;
    juce::File previousFile, file;
    TrackFileStamp previousStamp, stamp;
    std::optional<AudioTrackRange> range;
    bool previouslyAvailable = false;
};

struct LibraryRelocationScan
{
    std::vector<LibraryRelocation> matches;
    int missing = 0, ambiguous = 0, failed = 0;
    juce::String error;
    bool cancelled = false;
};

[[nodiscard]] LibraryRelocationScan findMissingLibraryFiles (
    std::span<const TrackItem>, const juce::File& folder, const std::atomic_bool& cancelled,
    const std::function<void (size_t, size_t)>& progress = {});
