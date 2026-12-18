#pragma once

#include "TrackItem.h"

#include <memory>
#include <optional>
#include <span>
#include <vector>

struct PlaylistFileEntry
{
    juce::File file;
    juce::String title;
    double durationSeconds = -1.0;
    std::optional<size_t> libraryIndex {};
};

struct PlaylistFileReviewRow
{
    // Positions refer to the resolved entries before any manual choices are applied.
    size_t beforeEntry = 0, groupIndex = 0;
    juce::String location, title, artist, album;
    bool ambiguous = false;
    std::shared_ptr<const std::vector<size_t>> candidates;
    std::optional<size_t> choice {};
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
    std::vector<PlaylistFileReviewRow> reviewRows {};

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

    // Library indices refer to the supplied snapshot. Playback skips unresolved
    // metadata with a warning, while migration can retain it for review.
    enum class Unmatched { warn, review };
    [[nodiscard]] static PlaylistFileReadResult read (const juce::File&, std::span<const TrackItem> library = {},
                                                      Unmatched = Unmatched::warn);

    enum class TableFormat { csv, txt };
    [[nodiscard]] static bool writeTable (const juce::File&, std::span<const TrackItem>, TableFormat, juce::String& error);

    [[nodiscard]] static bool writeM3u8 (const juce::File& target,
                                       const std::vector<TrackItem>& tracks,
                                       bool relativePaths,
                                       juce::String& error);
};
