#include "CueSheet.h"

#include "TrackMetadataText.h"
#include "audio/ObjectAudioReader.h"
#include "playlist/PlaylistFile.h"

#include <set>

namespace CueSheet
{
namespace
{
int decimal (const juce::String& text, int maxDigits = 2)
{
    return text.isNotEmpty() && text.length() <= maxDigits && text.containsOnly ("0123456789")
        ? text.getIntValue() : -1;
}

int frames (const juce::String& time)
{
    const auto fields = juce::StringArray::fromTokens (time, ":", "");
    if (fields.size() != 3) return -1;
    const auto minutes = decimal (fields[0], 5), seconds = decimal (fields[1]), frame = decimal (fields[2]);
    if (minutes < 0 || seconds < 0 || seconds >= 60 || frame < 0 || frame >= 75) return -1;
    return (minutes * 60 + seconds) * 75 + frame;
}

juce::Result read (const juce::File& sheet, std::vector<Track>& tracks)
{
    using Result = juce::Result;
    constexpr int maxSheetBytes = 1024 * 1024;
    auto input = sheet.createInputStream();
    if (! input || input->getTotalLength() <= 0 || input->getTotalLength() > maxSheetBytes)
        return Result::fail ("Cannot read the CUE sheet or it exceeds 1 MiB.");
    juce::MemoryBlock bytes;
    if (input->readIntoMemoryBlock (bytes, maxSheetBytes) != static_cast<size_t> (input->getTotalLength()))
        return Result::fail ("The CUE sheet changed while reading.");
    const auto text = juce::String::createStringFromData (bytes.getData(), static_cast<int> (bytes.getSize()));

    juce::StringPairArray album;
    juce::File file;
    Track* current = nullptr;
    int lineNumber = 0;
    const auto error = [&] (const juce::String& message)
    {
        return Result::fail ("CUE line " + juce::String (lineNumber) + ": " + message);
    };
    for (const auto& line : juce::StringArray::fromLines (text))
    {
        ++lineNumber;
        auto parts = juce::StringArray::fromTokens (line, " \t", "\"");
        parts.removeEmptyStrings();
        if (parts.isEmpty()) continue;
        const auto command = parts[0].toUpperCase();
        if (command == "FILE")
        {
            if (parts.size() != 3 || (file != juce::File() && ! current))
                return error ("Expected FILE \"name\" type and audio tracks.");
            const auto path = parts[1].unquoted().replaceCharacter ('\\', '/');
            if (path.isEmpty() || path.contains ("://") || path.startsWith ("//"))
                return error ("A local audio file is required.");
            const auto type = parts[2].toUpperCase();
            if (type != "WAVE" && type != "AIFF" && type != "MP3" && type != "FLAC")
                return error ("Unsupported CUE file type " + type + ".");
            file = sheet.getSiblingFile (path);
            if (file.hasFileExtension ("cue;dsf;dff"))
                return error ("CUE requires a directly seekable PCM source.");
            current = nullptr;
        }
        else if (command == "TRACK")
        {
            if (file == juce::File() || parts.size() != 3 || ! parts[2].equalsIgnoreCase ("AUDIO"))
                return error ("Only AUDIO tracks following FILE are supported.");
            const auto number = decimal (parts[1]);
            if (number < 1 || (! tracks.empty() && number <= tracks.back().number))
                return error ("Track numbers must increase from 01 to 99.");
            current = &tracks.emplace_back();
            current->number = number;
            current->file = file;
            current->tags = album;
        }
        else if (command == "INDEX")
        {
            const int index = decimal (parts[1]), at = frames (parts[2]);
            if (! current || parts.size() != 3 || index < 0 || at < 0)
                return error ("Expected INDEX nn mm:ss:ff with 75 frames per second.");
            if (index != 1) continue;
            if (current->startFrame >= 0) return error ("Duplicate INDEX 01.");
            current->startFrame = at;
            if (tracks.size() >= 2)
            {
                auto& previous = tracks[tracks.size() - 2];
                if (previous.file == current->file)
                {
                    if (previous.startFrame >= at) return error ("INDEX 01 must increase within each file.");
                    previous.endFrame = at;
                }
            }
        }
        else if (command == "PREGAP" || command == "POSTGAP")
        {
            if (frames (parts[1]) != 0) return error ("Synthetic gaps are unsupported. Use in-file INDEX positions.");
        }
        else if (command == "FLAGS" && parts.contains ("PRE", true))
            return error ("CUE pre-emphasis requires de-emphasis processing.");
        else
        {
            const auto rem = command == "REM";
            const auto key = rem ? parts[1].toUpperCase() : command;
            auto& tags = current ? current->tags : album;
            const auto value = moonwake::compactTrackMetadataWhitespace (
                parts.joinIntoString (" ", rem ? 2 : 1).unquoted().substring (0, 1024));
            if (key == "TITLE") tags.set (current ? "title" : "album", value);
            else if (key == "PERFORMER")
            {
                tags.set ("artist", value);
                if (! current) tags.set ("albumartist", value);
            }
            else if (key == "DATE" || key == "GENRE" || key == "DISCNUMBER" || key.startsWith ("REPLAYGAIN_"))
                tags.set (key, value);
        }
    }
    if (! current) return Result::fail ("Missing CUE audio tracks.");
    for (const auto& track : tracks)
        if (track.startFrame < 0) return Result::fail ("Missing INDEX 01 for track " + juce::String (track.number) + ".");
    return Result::ok();
}

bool supportsRange (const TrackItem& audio, const AudioTrackRange& range)
{
    return range.valid() && juce::approximatelyEqual (audio.sampleRate, range.sampleRate)
        && ! ObjectAudio::needsPreparation (audio.file, audio.formatName, audio.inspectedPresentation)
        && range.endSample <= std::llround (audio.durationSeconds * audio.sampleRate);
}
}

Rows expand (juce::Array<juce::File>& files, std::map<int, size_t>& libraryRows,
             juce::StringArray& errors, const std::function<bool()>& cancelled)
{
    std::map<int, std::vector<Track>> sheets;
    std::set<juce::String> referenced;
    size_t expandedCount = static_cast<size_t> (files.size());
    for (int index = 0; index < files.size(); ++index)
    {
        if (cancelled && cancelled()) return {};
        const auto& file = files.getReference (index);
        if (! file.hasFileExtension ("cue") || libraryRows.contains (index)) continue;
        auto& tracks = sheets[index];
        const auto result = read (file, tracks);
        if (result.failed() || expandedCount - 1 + tracks.size() > PlaylistFile::maximumEntries)
        {
            errors.add (file.getFullPathName() + " (" + (result.failed() ? result.getErrorMessage()
                                                                        : "CUE track-count limit reached.") + ")");
            tracks.clear();
        }
        expandedCount = expandedCount - 1 + tracks.size();
        for (const auto& track : tracks) referenced.insert (trackFileIdentity (track.file));
    }
    if (sheets.empty()) return {};

    Rows rows;
    juce::Array<juce::File> expanded;
    std::map<int, size_t> bindings;
    for (int index = 0; index < files.size(); ++index)
    {
        if (cancelled && cancelled()) return {};
        if (auto found = sheets.find (index); found != sheets.end())
        {
            for (auto& track : found->second)
            {
                expanded.add (track.file);
                rows.emplace (expanded.size() - 1, std::move (track));
            }
            continue;
        }
        const auto& file = files.getReference (index);
        if (const auto match = libraryRows.find (index); match != libraryRows.end())
            bindings.emplace (expanded.size(), match->second);
        else if (referenced.contains (trackFileIdentity (file))) continue;
        expanded.add (file);
    }
    files.swapWith (expanded);
    libraryRows.swap (bindings);
    return rows;
}

juce::Result Track::apply (TrackItem& audio) const
{
    const auto sample = [&] (int frame) { return std::llround (frame * audio.sampleRate / 75.0); };
    const AudioTrackRange range { sample (startFrame),
        endFrame < 0 ? std::llround (audio.durationSeconds * audio.sampleRate) : sample (endFrame), audio.sampleRate };
    if (ObjectAudio::needsPreparation (audio.file, audio.formatName, audio.inspectedPresentation))
        return juce::Result::fail ("CUE track " + juce::String (number) + " requires a directly seekable PCM source.");
    if (! range.valid() || range.endSample > std::llround (audio.durationSeconds * audio.sampleRate))
        return juce::Result::fail ("CUE track " + juce::String (number) + " is outside the audio duration.");

    audio.id = juce::Uuid().toString();
    audio.cueRange = range;
    audio.durationSeconds = range.durationSeconds();
    audio.trackNumber = number;
    audio.title = tags.getValue ("title", "Track " + juce::String (number).paddedLeft ('0', 2));
    if (const auto artist = tags["artist"]; artist.isNotEmpty())
    {
        audio.artist = artist;
        audio.artists = { artist };
    }
    audio.album = tags.getValue ("album", audio.album);
    audio.albumArtist = tags.getValue ("albumartist", audio.albumArtist);
    audio.genre = tags.getValue ("GENRE", audio.genre);
    if (const auto year = tags["DATE"].getIntValue(); year > 0) audio.year = year;
    if (const auto disc = tags["DISCNUMBER"].getIntValue(); disc > 0) audio.discNumber = disc;
    audio.loudness = readReplayGainTags (tags);
    return juce::Result::ok();
}

void restore (TrackMetadataResult& wholeFile, const TrackItem& saved)
{
    auto& audio = wholeFile.track;
    if (! supportsRange (audio, *saved.cueRange))
    {
        wholeFile.error = "The CUE range no longer fits " + audio.file.getFileName() + ". Import the cue sheet again.";
        audio = saved;
        wholeFile.ok = audio.available = false;
        return;
    }
    audio.cueRange = saved.cueRange;
    audio.durationSeconds = audio.cueRange->durationSeconds();
    audio.title = saved.title;
    audio.artist = saved.artist;
    audio.artists = saved.artists;
    audio.album = saved.album;
    audio.albumArtist = saved.albumArtist;
    audio.genre = saved.genre;
    audio.year = saved.year;
    audio.trackNumber = saved.trackNumber;
    audio.discNumber = saved.discNumber;
    audio.loudness = ! saved.loudness.measured || saved.fileStamp() == audio.fileStamp() ? saved.loudness : TrackLoudness {};
}
}
