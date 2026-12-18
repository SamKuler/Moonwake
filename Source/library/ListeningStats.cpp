#include "ListeningStats.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <tuple>

namespace
{
std::chrono::sys_days localDate (juce::Time time)
{
    return std::chrono::year (time.getYear()) / (time.getMonth() + 1) / time.getDayOfMonth();
}

using Counts = std::map<juce::String, ListeningStats::Rank>;

void add (Counts& counts, const juce::String& key, int plays, juce::int64 when)
{
    auto& rank = counts.try_emplace (key, key).first->second;
    rank.plays += plays;
    rank.lastPlayedAtMs = std::max (rank.lastPlayedAtMs, when);
}

std::vector<ListeningStats::Rank> ranked (const Counts& counts)
{
    std::vector<ListeningStats::Rank> result;
    result.reserve (counts.size());
    for (const auto& entry : counts) result.push_back (entry.second);
    std::stable_sort (result.begin(), result.end(), [] (const auto& a, const auto& b)
    {
        return std::tie (a.plays, a.lastPlayedAtMs) > std::tie (b.plays, b.lastPlayedAtMs);
    });
    return result;
}
}

ListeningStats listeningStats (const MusicLibrary& library, ListeningPeriod period, juce::Time now)
{
    ListeningStats result;
    Counts tracks, artists, genres;
    std::set<std::chrono::sys_days> dates;
    const auto today = localDate (now);
    for (const auto& play : library.getPlayHistory())
    {
        const juce::Time started (play.playedAtMs);
        if (started > now) continue;
        const auto date = localDate (started);
        const auto age = (today - date).count();
        if ((period == ListeningPeriod::last7Days && age >= 7)
            || (period == ListeningPeriod::last30Days && age >= 30)) continue;

        ++result.plays;
        ++result.playsByTime[static_cast<size_t> (started.getHours() / 6)];
        dates.insert (date);
        add (tracks, play.trackId, 1, play.playedAtMs);
    }
    for (const auto& [id, rank] : tracks)
    {
        const auto& track = *library.getTrack (id);
        for (const auto& artist : track.artistNames()) add (artists, artist, rank.plays, rank.lastPlayedAtMs);
        if (const auto genre = track.genre.trim(); genre.isNotEmpty()) add (genres, genre, rank.plays, rank.lastPlayedAtMs);
    }
    result.activeDays = static_cast<int> (dates.size());
    result.tracks = ranked (tracks);
    result.artists = ranked (artists);
    result.genres = ranked (genres);
    return result;
}
