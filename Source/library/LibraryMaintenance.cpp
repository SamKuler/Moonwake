#include "LibraryMaintenance.h"

#include "LibraryImportService.h"
#include "LibraryReadBatch.h"
#include "MusicLibrary.h"
#include "TrackMetadataText.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace
{
juce::String comparisonText (const juce::String& text)
{
    auto value = moonwake::compactTrackMetadataWhitespace (text);
   #if JUCE_MAC
    value = value.convertToPrecomposedUnicode();
   #endif
    return value.toLowerCase();
}

juce::String numberText (int value) { return value == 0 ? juce::String {} : juce::String (value); }

bool matchesAudio (const TrackItem& previous, const TrackItem& read)
{
    return previous.fileSizeBytes == read.fileSizeBytes
        && previous.durationSeconds > 0 && std::abs (previous.durationSeconds - read.durationSeconds) < 0.01
        && (previous.sampleRate <= 0 || juce::approximatelyEqual (previous.sampleRate, read.sampleRate))
        && (previous.channelCount <= 0 || previous.channelCount == read.channelCount);
}
}

juce::String libraryMetadataValue (const TrackItem& track, LibraryMetadataField field)
{
    using Field = LibraryMetadataField;
    switch (field)
    {
        case Field::title: return track.title;
        case Field::artist: return track.artistNames().joinIntoString ("; ");
        case Field::album: return track.album;
        case Field::albumArtist: return track.albumArtist;
        case Field::genre: return track.genre;
        case Field::year: return numberText (track.year);
        case Field::trackNumber: return numberText (track.trackNumber);
        case Field::discNumber: return numberText (track.discNumber);
    }
    return {};
}

void retainLibraryMetadata (TrackItem& refreshed, const TrackItem& saved)
{
    if (saved.metadataOverrides == 0) return;
    using Field = LibraryMetadataField;
    const auto keep = [&] (Field field) { return (saved.metadataOverrides & static_cast<int> (field)) != 0; };
    refreshed.metadataOverrides = saved.metadataOverrides;
    if (keep (Field::title)) refreshed.title = saved.title;
    if (keep (Field::artist)) { refreshed.artist = saved.artist; refreshed.artists = saved.artists; }
    if (keep (Field::album)) refreshed.album = saved.album;
    if (keep (Field::albumArtist)) refreshed.albumArtist = saved.albumArtist;
    if (keep (Field::genre)) refreshed.genre = saved.genre;
    if (keep (Field::year)) refreshed.year = saved.year;
    if (keep (Field::trackNumber)) refreshed.trackNumber = saved.trackNumber;
    if (keep (Field::discNumber)) refreshed.discNumber = saved.discNumber;
}

std::string MusicLibrary::recordingKey (const TrackItem& track)
{
    if (track.durationSeconds <= 0 || ! std::isfinite (track.durationSeconds)) return {};
    const auto title = comparisonText (track.title);
    const auto artist = comparisonText (track.artist);
    if (title.isEmpty() || artist.isEmpty()) return {};
    return (juce::String (title.length()) + ":" + title + juce::String (artist.length()) + ":" + artist
            + comparisonText (track.album)).toStdString();
}

juce::Result MusicLibrary::editMetadata (const std::vector<juce::String>& ids, LibraryMetadataEdit changes)
{
    using Field = LibraryMetadataField;
    if (ids.empty() || changes.empty()) return juce::Result::fail ("Choose songs and edit a field.");
    std::set<size_t> selected;
    for (const auto& id : ids)
    {
        const auto found = trackIndices.find (id.toStdString());
        if (found == trackIndices.end() || ! tracks[found->second].inLibrary)
            return juce::Result::fail ("A selected song is no longer in the library.");
        selected.insert (found->second);
    }
    juce::StringArray artists;
    for (auto& [field, value] : changes)
    {
        value = moonwake::compactTrackMetadataWhitespace (value);
        if (value.length() > 1024) return juce::Result::fail ("Use at most 1,024 characters per field.");
        if (field == Field::title && value.isEmpty()) return juce::Result::fail ("Enter a title.");
        if (field == Field::artist)
        {
            artists.addTokens (value, ";", {});
            artists.trim();
            artists.removeEmptyStrings();
            artists.removeDuplicates (true);
            if (artists.isEmpty() && value.isNotEmpty()) return juce::Result::fail ("Enter artist names separated by semicolons.");
        }
        if ((field == Field::year || field == Field::trackNumber || field == Field::discNumber)
            && value.isNotEmpty() && (value.length() > 4 || ! value.containsOnly ("0123456789") || value.getIntValue() == 0))
            return juce::Result::fail ("Use a number from 1 to 9999, or clear the field.");
    }
    bool changed = false;
    for (const auto index : selected)
    {
        auto& track = tracks[index];
        const auto previous = recordingKey (track);
        for (const auto& [field, value] : changes)
        {
            if (libraryMetadataValue (track, field) == value) continue;
            switch (field)
            {
                case Field::title: track.title = value; break;
                case Field::artist: track.artists = artists; track.artist = artists.joinIntoString (" / "); break;
                case Field::album: track.album = value; break;
                case Field::albumArtist: track.albumArtist = value; break;
                case Field::genre: track.genre = value; break;
                case Field::year: track.year = value.getIntValue(); break;
                case Field::trackNumber: track.trackNumber = value.getIntValue(); break;
                case Field::discNumber: track.discNumber = value.getIntValue(); break;
            }
            track.metadataOverrides |= static_cast<int> (field);
            changed = true;
        }
        reindexRecording (index, previous);
    }
    return changed ? juce::Result::ok() : juce::Result::fail ("The selected songs already have these values.");
}

std::vector<TrackItem> possibleDuplicateTracks (std::span<const TrackItem> library)
{
    using Key = std::pair<juce::String, juce::String>;
    std::map<Key, std::vector<const TrackItem*>> groups;
    for (const auto& track : library)
    {
        if (! track.inLibrary || track.durationSeconds <= 0) continue;
        auto title = comparisonText (track.title);
        auto artist = comparisonText (track.artist);
        if (title.isEmpty() || artist.isEmpty()) continue;
        groups[{ std::move (title), std::move (artist) }].push_back (&track);
    }
    std::vector<TrackItem> result;
    for (auto& [key, group] : groups)
    {
        if (group.size() < 2) continue;
        std::stable_sort (group.begin(), group.end(), [] (const auto* a, const auto* b)
            { return a->durationSeconds < b->durationSeconds; });
        for (size_t i = 0; i < group.size(); ++i)
        {
            const auto duration = group[i]->durationSeconds;
            if ((i > 0 && duration - group[i - 1]->durationSeconds <= 2.0)
                || (i + 1 < group.size() && group[i + 1]->durationSeconds - duration <= 2.0))
            {
                result.push_back (*group[i]);
                result.back().libraryId = group[i]->id;
            }
        }
    }
    return result;
}

LibraryRelocationScan findMissingLibraryFiles (std::span<const TrackItem> library, const juce::File& folder,
                                              const std::atomic_bool& cancelled,
                                              const std::function<void (size_t, size_t)>& progress)
{
    LibraryRelocationScan result;
    const auto stop = [&] { return cancelled.load(); };
    std::vector<const TrackItem*> missing;
    for (const auto& track : library)
    {
        if (stop()) { result.cancelled = true; return result; }
        if (track.inLibrary && ! track.source.isRemote() && (! track.available || ! track.file.existsAsFile()))
            missing.push_back (&track);
    }
    result.missing = static_cast<int> (missing.size());
    if (missing.empty()) return result;

    juce::StringArray skipped;
    const auto files = LibraryImportService::collectAudioFiles ({ folder }, &cancelled, &skipped);
    if (stop()) { result.cancelled = true; return result; }
    if (! skipped.isEmpty())
    {
        result.error = skipped[0];
        return result;
    }

    using FileKey = std::pair<juce::String, juce::int64>;
    std::map<FileKey, int> byNameAndSize;
    std::map<juce::String, int> byIdentity;
    for (int i = 0; i < files.size(); ++i)
    {
        if (stop()) { result.cancelled = true; return result; }
        const auto& file = files.getReference (i);
        const auto stamp = trackFileStamp (file);
        if (stamp.identity.isEmpty()) continue;
        byIdentity.emplace (stamp.identity, i);
        const auto [it, inserted] = byNameAndSize.emplace (FileKey { file.getFileName(), stamp.size }, i);
        if (! inserted) it->second = -1;
    }

    struct Candidate { const TrackItem* track; int fileIndex; };
    std::vector<Candidate> candidates;
    struct Claim
    {
        juce::String source;
        std::set<juce::int64> starts;
        bool ambiguous = false;
    };
    std::map<int, Claim> claims;
    for (const auto* track : missing)
    {
        if (track->fileSizeBytes <= 0 || track->durationSeconds <= 0) continue;
        int index = -1;
        if (const auto identity = byIdentity.find (track->fileIdentity); identity != byIdentity.end())
            index = identity->second;
        else if (const auto found = byNameAndSize.find ({ track->file.getFileName(), track->fileSizeBytes });
                 found != byNameAndSize.end())
        {
            index = found->second;
            if (index < 0) ++result.ambiguous;
        }
        if (index < 0) continue;
        candidates.push_back ({ track, index });
        // Several CUE entries may point at distinct intervals of one moved file.
        auto& claim = claims[index];
        const auto source = track->file.getFullPathName();
        if (claim.source.isEmpty()) claim.source = source;
        if (source != claim.source || ! claim.starts.insert (track->cueRange ? track->cueRange->startSample : -1).second)
            claim.ambiguous = true;
    }
    result.ambiguous += static_cast<int> (std::erase_if (candidates, [&] (const auto& candidate)
        { return claims.at (candidate.fileIndex).ambiguous; }));

    std::vector<TrackMetadataResult> reads (candidates.size());
    readLibraryBatch (candidates.size(), stop,
        [&] (size_t i, TrackMetadataReader& reader, ArtworkStore::EncodingCache&)
        {
            const auto& request = candidates[i];
            reads[i] = reader.read (files.getReference (request.fileIndex), false, stop, request.track);
        }, [&] (size_t completed, size_t) { if (progress) progress (completed, candidates.size()); });
    for (size_t i = 0; i < candidates.size(); ++i)
    {
        if (stop()) break;
        const auto& old = *candidates[i].track;
        const auto& read = reads[i];
        const auto& file = read.track;
        const auto sameIdentity = old.fileIdentity == file.fileIdentity && ! old.fileIdentity.startsWith ("path:");
        const auto sameTimestamp = old.fileModifiedAtMs > 0 && old.fileModifiedAtMs == file.fileModifiedAtMs;
        const auto sameTags = ! old.cueRange && old.artist.isNotEmpty() && comparisonText (old.artist) == comparisonText (file.artist)
            && comparisonText (old.title) == comparisonText (file.title);
        if (! read.ok || ! matchesAudio (old, file) || (! sameIdentity && ! sameTimestamp && ! sameTags)
            || (old.available && old.file.existsAsFile())
            || ! file.fileStamp().matches (file.file))
        {
            ++result.failed;
            continue;
        }
        result.matches.push_back ({ old.id, old.file, file.file, old.fileStamp(), file.fileStamp(), old.cueRange, old.available });
    }
    result.cancelled = stop();
    if (result.cancelled) result.matches.clear();
    return result;
}

bool MusicLibrary::applyRelocation (const LibraryRelocation& match)
{
    const auto* track = getTrack (match.id);
    if (! track || ! track->inLibrary || track->source.isRemote() || track->file != match.previousFile
        || track->cueRange != match.range || track->fileStamp() != match.previousStamp || track->available != match.previouslyAvailable)
        return false;
    const auto occupied = fileIdentityIndices.find (localTrackKey (match.stamp.identity, match.range).toStdString());
    if (occupied != fileIdentityIndices.end() && (occupied->second.size() != 1 || tracks[*occupied->second.begin()].id != match.id))
        return false;
    auto moved = *track;
    moved.file = match.file;
    moved.fileIdentity = match.stamp.identity;
    moved.fileSizeBytes = match.stamp.size;
    moved.fileModifiedAtMs = match.stamp.modifiedAtMs;
    moved.available = true;
    return replaceTrack (match.id, std::move (moved));
}
