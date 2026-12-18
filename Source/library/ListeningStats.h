#pragma once

#include "MusicLibrary.h"

#include <array>

enum class ListeningPeriod { last7Days, last30Days, savedHistory };

struct ListeningStats
{
    struct Rank
    {
        juce::String key;
        int plays = 0;
        juce::int64 lastPlayedAtMs = 0;
        bool operator== (const Rank&) const = default;
    };

    int plays = 0, activeDays = 0;
    // Six-hour intervals starting at local midnight.
    std::array<int, 4> playsByTime {};
    // Tracks use the library recording ID. Artists and genres use their metadata names.
    std::vector<Rank> tracks, artists, genres;
};

// The last 7 or 30 local calendar days include today up to the report time.
[[nodiscard]] ListeningStats listeningStats (const MusicLibrary&, ListeningPeriod, juce::Time now);
