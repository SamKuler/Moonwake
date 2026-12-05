#pragma once

#include "TrackItem.h"

#include <span>
#include <vector>

struct PlaylistFileEntry
{
    juce::File file;
    juce::String title;
    double durationSeconds = -1.0;
};

struct PlaylistFileGroup
{
    juce::String name;
    size_t firstEntry = 0;
    size_t count = 0;
};

struct PlaylistFileReadResult
{
    std::vector<PlaylistFileEntry> entries;
    juce::StringArray warnings;
    juce::String error;
    std::vector<PlaylistFileGroup> groups;

    [[nodiscard]] bool ok() const noexcept { return error.isEmpty(); }
};

class PlaylistFile
{
public:
    static constexpr size_t maximumFileBytes = 16 * 1024 * 1024;
    static constexpr size_t maximumEntries = 100000;

    [[nodiscard]] static bool supports (const juce::File&);
    [[nodiscard]] static bool usesLibraryMetadata (const juce::File&);
    [[nodiscard]] static juce::String importWildcard();

    // Local paths and file URLs can remain as unavailable entries. Metadata rows
    // require a unique library match. These operations perform I/O.
    [[nodiscard]] static PlaylistFileReadResult read (const juce::File&, std::span<const TrackItem> library = {});

    [[nodiscard]] static bool writeM3u8 (const juce::File& target,
                                       const std::vector<TrackItem>& tracks,
                                       bool relativePaths,
                                       juce::String& error);
};
