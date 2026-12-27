#include "RecordingVersions.h"

#include "MusicLibrary.h"
#include "OnlineMusicCatalog.h"
#include "TrackMetadataText.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>

namespace
{
constexpr double durationToleranceSeconds = 2.0;

bool agrees (int& known, int value)
{
    if (known == 0) known = value;
    return value == 0 || value == known;
}

// All pairs must agree. A chain of nearby lengths cannot bridge a different cut,
// and two candidates from a single source leave the release ambiguous.
bool unambiguous (const auto& indices, const auto& trackAt, const TrackItem* probe = nullptr)
{
    std::set<std::pair<TrackSource::Kind, juce::String>> origins;
    const auto& anchor = probe ? *probe : trackAt (*indices.begin());
    double shortest = anchor.durationSeconds, longest = shortest;
    int year = anchor.year, disc = anchor.discNumber, number = anchor.trackNumber;
    for (const auto index : indices)
    {
        const auto& item = trackAt (index);
        const auto& source = item.source;
        const auto& provider = source.kind == TrackSource::Kind::catalog ? source.provider : source.connectionId;
        shortest = std::min (shortest, item.durationSeconds);
        longest = std::max (longest, item.durationSeconds);
        if (longest - shortest > durationToleranceSeconds || ! agrees (year, item.year)
            || ! agrees (disc, item.discNumber) || ! agrees (number, item.trackNumber)
            || ! origins.emplace (source.kind, provider).second)
            return false;
    }
    return true;
}
}

std::string RecordingVersions::key (const TrackItem& track)
{
    if (track.durationSeconds <= 0 || ! std::isfinite (track.durationSeconds)) return {};
    const auto title = moonwake::trackMetadataComparisonText (track.title);
    const auto artists = track.artistNames();
    if (title.isEmpty() || artists.isEmpty()) return {};
    // Local tags and catalogues use different separators for the same ordered credits.
    juce::String identity;
    const auto append = [&] (const juce::String& text) { identity << text.length() << ":" << text; };
    append (title);
    for (const auto& artist : artists) append (moonwake::trackMetadataComparisonText (artist));
    append (moonwake::trackMetadataComparisonText (track.album));
    return identity.toStdString();
}

std::vector<RecordingVersions::Group> RecordingVersions::group (std::span<const TrackItem* const> tracks)
{
    std::vector<Group> groups (tracks.size());
    std::unordered_map<std::string, size_t> first;
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        auto metadata = key (*tracks[i]);
        const auto row = metadata.empty() ? i : first.try_emplace (std::move (metadata), i).first->second;
        groups[row].push_back (i);
    }

    for (auto& indices : groups)
    {
        if (indices.size() < 2 || unambiguous (indices, [&] (size_t i) -> const TrackItem& { return *tracks[i]; }))
            continue;
        for (size_t i = 1; i < indices.size(); ++i)
            groups[indices[i]].push_back (indices[i]);
        indices.resize (1);
    }
    std::erase_if (groups, [] (const auto& indices) { return indices.empty(); });
    return groups;
}

bool RecordingVersions::canPlay (const TrackItem& track, const MusicSourceConfiguration* config, bool systemPlayback)
{
    if (! track.available || (systemPlayback && track.cueRange)) return false;
    if (! config) return true;
    if (track.source.kind == TrackSource::Kind::catalog)
        return OnlineMusicCatalog::canPlay (*config, track.source.provider);
    if (track.source.kind == TrackSource::Kind::webdav)
        return std::any_of (config->webDavConnections.begin(), config->webDavConnections.end(),
            [&] (const auto& connection) { return connection.id == track.source.connectionId; });
    return true;
}

std::vector<const TrackItem*> MusicLibrary::recordingVersions (const juce::String& id) const
{
    const auto* track = getTrack (id);
    if (track == nullptr) return {};
    if (remoteIndices.empty()) return { track };
    const auto found = recordingIndices.find (RecordingVersions::key (*track));
    if (found == recordingIndices.end() || found->second.size() < 2) return { track };

    if (! unambiguous (found->second, [this] (size_t i) -> const TrackItem& { return tracks[i]; }))
        return { track };
    std::vector<const TrackItem*> versions;
    for (const auto index : found->second) versions.push_back (&tracks[index]);
    return versions;
}

const TrackItem* MusicLibrary::findSavedRecording (const TrackItem& metadata) const
{
    const auto found = recordingIndices.find (RecordingVersions::key (metadata));
    if (found == recordingIndices.end()) return nullptr;
    if (! unambiguous (found->second, [this] (size_t i) -> const TrackItem& { return tracks[i]; }, &metadata))
        return nullptr;
    const TrackItem* match = nullptr;
    for (const auto index : found->second)
    {
        const auto& version = tracks[index];
        if (version.inLibrary && (! match || (! match->available && version.available))) match = &version;
    }
    return match;
}
