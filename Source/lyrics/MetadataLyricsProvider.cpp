#include "MetadataLyricsProvider.h"
#include "LyricsRecordingMatch.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <regex>

namespace
{
bool cancelled (const LyricsService::Cancelled& stop) { return stop && stop(); }

juce::Result fetch (const juce::URL& url, const LyricsService::HttpGet& get,
                    const LyricsService::Cancelled& stop, juce::var& value)
{
    if (cancelled (stop)) return juce::Result::fail ("Lyrics lookup cancelled.");
    const auto response = get (url, stop);
    if (cancelled (stop)) return juce::Result::fail ("Lyrics lookup cancelled.");
    if (response.statusCode == 404) { value = juce::var {}; return juce::Result::ok(); }
    if (response.error.isNotEmpty()) return juce::Result::fail (response.error);
    if (response.statusCode < 200 || response.statusCode >= 300)
        return juce::Result::fail ("Metadata lyrics request failed (HTTP " + juce::String (response.statusCode) + ").");
    if (juce::JSON::parse (response.body, value).failed() || ! value.isObject()
        || ! value.hasProperty ("code"))
        return juce::Result::fail ("Invalid metadata lyrics response.");
    if (static_cast<int> (value["code"]) == 404) { value = juce::var {}; return juce::Result::ok(); }
    if (static_cast<int> (value["code"]) != 200)
        return juce::Result::fail ("Metadata lyrics service rejected the request.");
    return juce::Result::ok();
}

bool numeric (const juce::var& value)
{
    return value.isInt() || value.isInt64() || value.isDouble();
}

bool milliseconds (const std::string& text, juce::int64& value)
{
    // The LRC parser accepts at most four minute digits.
    if (text.empty() || text.size() > 9) return false;
    value = juce::String (text).getLargeIntValue();
    return value >= 0 && value < 600000000;
}

juce::String timestamp (juce::int64 value)
{
    return juce::String (value / 60000).paddedLeft ('0', 2) + ":"
        + juce::String ((value / 1000) % 60).paddedLeft ('0', 2) + "."
        + juce::String (value % 1000).paddedLeft ('0', 3);
}

juce::Result convertCredit (const juce::String& row, juce::String& output)
{
    juce::var credit;
    if (juce::JSON::parse (row, credit).failed() || ! credit.isObject() || ! numeric (credit["t"]))
        return juce::Result::fail ("Invalid lyrics credit metadata.");
    const double time = static_cast<double> (credit["t"]);
    const auto* parts = credit["c"].getArray();
    if (! std::isfinite (time) || time < 0.0 || time >= 600000000.0 || std::floor (time) != time || parts == nullptr)
        return juce::Result::fail ("Invalid lyrics credit metadata.");
    juce::String text;
    for (const auto& part : *parts)
    {
        if (! part["tx"].isString()) return juce::Result::fail ("Invalid lyrics credit text.");
        text += part["tx"].toString();
    }
    text = text.replace ("\r\n", " ").replaceCharacters ("\r\n", "  ").trim();
    if (text.isNotEmpty()) output += "[" + timestamp (static_cast<juce::int64> (time)) + "]" + text + "\n";
    return juce::Result::ok();
}

juce::Result normaliseCredits (juce::String& stream)
{
    if (stream.isEmpty()) return juce::Result::ok();
    juce::String converted;
    for (const auto& row : juce::StringArray::fromLines (stream))
    {
        if (row.trimStart().startsWithChar ('{'))
        {
            if (auto status = convertCredit (row, converted); status.failed()) return status;
        }
        else converted += row + "\n";
    }
    stream = std::move (converted);
    return juce::Result::ok();
}

juce::Result convertYrc (const juce::String& input, juce::String& output)
{
    static const std::regex lineTag (R"(^\[([0-9]+),([0-9]+)\])");
    static const std::regex wordTag (R"(\(([0-9]+),([0-9]+),[0-9]+\))");
    bool hasWordTiming = false;
    for (const auto& raw : juce::StringArray::fromLines (input))
    {
        const auto row = raw.trimStart();
        if (row.isEmpty()) continue;
        if (row.startsWithChar ('{'))
        {
            if (auto status = convertCredit (row, output); status.failed()) return status;
            continue;
        }
        const auto utf8 = row.toStdString();
        std::smatch line;
        juce::int64 lineStart = 0, lineDuration = 0;
        if (! std::regex_search (utf8, line, lineTag)
            || ! milliseconds (line[1].str(), lineStart) || ! milliseconds (line[2].str(), lineDuration))
            return juce::Result::fail ("Invalid word-timed lyrics line.");
        const auto text = utf8.substr (static_cast<size_t> (line.length()));
        std::sregex_iterator word (text.begin(), text.end(), wordTag), end;
        if (word == end || word->position() != 0)
            return juce::Result::fail ("Invalid word-timed lyrics token.");
        juce::String converted = "[" + timestamp (lineStart) + "]";
        auto previousStart = lineStart;
        for (; word != end; ++word)
        {
            juce::int64 wordStart = 0, wordDuration = 0;
            if (! milliseconds ((*word)[1].str(), wordStart)
                || ! milliseconds ((*word)[2].str(), wordDuration) || wordStart < previousStart)
                return juce::Result::fail ("Invalid word-timed lyrics timestamp.");
            previousStart = wordStart;
            const auto next = std::next (word);
            const auto start = static_cast<size_t> (word->position() + word->length());
            const auto finish = next == end ? text.size() : static_cast<size_t> (next->position());
            // YRC word starts are absolute milliseconds. LX tokens are relative to the line.
            converted += "<" + juce::String (wordStart - lineStart) + "," + juce::String (wordDuration) + ">"
                + juce::String::fromUTF8 (text.data() + start, static_cast<int> (finish - start));
        }
        output += converted + "\n";
        hasWordTiming = true;
    }
    if (! hasWordTiming) output.clear();
    return juce::Result::ok();
}

juce::String alignAuxiliary (const juce::String& auxiliary, const juce::String& original,
                             const juce::String& wordTimed)
{
    if (auxiliary.isEmpty() || auxiliary.containsIgnoreCase ("[offset:")
        || original.containsIgnoreCase ("[offset:")) return auxiliary;
    LyricsDocument source, target;
    if (parseLyrics (original, source).failed() || parseLyrics (wordTimed, target).failed()) return auxiliary;
    const auto textKey = [] (const juce::String& text)
    {
        auto words = juce::StringArray::fromTokens (text, " \t\r\n", "");
        words.removeEmptyStrings();
        return words.joinIntoString (" ");
    };
    const auto indexLines = [&] (const LyricsDocument& document)
    {
        std::map<juce::String, std::vector<double>> index;
        for (const auto& line : document.lines) index[textKey (line.text)].push_back (line.timeSeconds);
        return index;
    };
    const auto sourceIndex = indexLines (source), targetIndex = indexLines (target);
    std::map<juce::int64, juce::int64> times;
    double previousTarget = -1.0;
    for (const auto& line : source.lines)
    {
        const auto key = textKey (line.text);
        if (key.isEmpty()) continue;
        const auto match = targetIndex.find (key);
        if (sourceIndex.at (key).size() != 1 || match == targetIndex.end() || match->second.size() != 1) continue;
        const auto targetTime = match->second.front();
        if (targetTime <= previousTarget) return auxiliary;
        previousTarget = targetTime;
        times[std::llround (line.timeSeconds * 1000.0)] = std::llround (targetTime * 1000.0);
    }
    static const std::regex timeTag (R"(\[([0-9]{1,4}):([0-5][0-9])(?:\.([0-9]{1,3}))?\])");
    const auto input = auxiliary.toStdString();
    juce::String output;
    size_t position = 0;
    for (std::sregex_iterator tag (input.begin(), input.end(), timeTag), end; tag != end; ++tag)
    {
        const auto start = static_cast<size_t> (tag->position());
        output += juce::String::fromUTF8 (input.data() + position, static_cast<int> (start - position));
        const auto fraction = juce::String ((*tag)[3].str()).paddedRight ('0', 3).getIntValue();
        const auto time = juce::String ((*tag)[1].str()).getLargeIntValue() * 60000
            + juce::String ((*tag)[2].str()).getIntValue() * 1000 + fraction;
        if (const auto match = times.find (time); match != times.end()) output += "[" + timestamp (match->second) + "]";
        else output += juce::String (tag->str());
        position = start + static_cast<size_t> (tag->length());
    }
    output += juce::String::fromUTF8 (input.data() + position, static_cast<int> (input.size() - position));
    return output;
}

juce::Result lyricField (const juce::var& value, const char* key, juce::String& text)
{
    const auto stream = value[key];
    if (stream.isVoid() || stream.isUndefined()) return juce::Result::ok();
    if (! stream.isObject() || (! stream["lyric"].isVoid() && ! stream["lyric"].isString()))
        return juce::Result::fail ("Invalid metadata lyrics stream.");
    text = stream["lyric"].toString();
    return juce::Result::ok();
}
}

juce::Result findMetadataLyrics (const TrackItem& track, const LyricsService::HttpGet& get,
                                 const LyricsService::Cancelled& stop, LyricsBundle& bundle)
{
    bundle = {};
    if (cancelled (stop)) return juce::Result::fail ("Lyrics lookup cancelled.");
    const auto artist = track.artistNames().joinIntoString (", ");
    const auto credits = LyricsRecordingMatch::artistCredits (artist);
    if (track.title.trim().isEmpty() || credits.isEmpty()) return juce::Result::ok();
    juce::var search;
    const auto searchUrl = juce::URL ("https://music.163.com/api/search/get")
        .withParameter ("s", LyricsRecordingMatch::coreTitle (track.title) + " " + credits[0])
        .withParameter ("type", "1").withParameter ("limit", "30").withParameter ("offset", "0");
    if (auto status = fetch (searchUrl, get, stop, search); status.failed()) return status;
    if (search.isVoid()) return juce::Result::ok();
    const auto result = search["result"];
    const auto* songs = result["songs"].getArray();
    if (songs == nullptr)
    {
        if (result.isObject() && numeric (result["songCount"]) && static_cast<int> (result["songCount"]) == 0)
            return juce::Result::ok();
        return juce::Result::fail ("Invalid metadata lyrics search results.");
    }
    struct Candidate { juce::int64 id; bool albumMatches; double durationDifference; };
    std::vector<Candidate> candidates;
    for (const auto& song : *songs)
    {
        if (! numeric (song["id"]) || static_cast<juce::int64> (song["id"]) <= 0
            || ! numeric (song["duration"])) continue;
        const auto* artists = song["artists"].getArray();
        if (artists == nullptr) continue;
        juce::StringArray names;
        for (const auto& entry : *artists)
            if (entry["name"].isString()) names.add (entry["name"].toString());
        const auto album = song["album"]["name"].toString();
        const double duration = static_cast<double> (song["duration"]) / 1000.0;
        if (! LyricsRecordingMatch::matches (song["name"].toString(), names.joinIntoString (", "), album, duration,
                                             track.title, artist, track.album, track.durationSeconds)) continue;
        const auto id = static_cast<juce::int64> (song["id"]);
        if (std::any_of (candidates.begin(), candidates.end(), [id] (const auto& item) { return item.id == id; })) continue;
        candidates.push_back ({ id, LyricsRecordingMatch::normalised (track.album).isNotEmpty()
            && LyricsRecordingMatch::normalised (album) == LyricsRecordingMatch::normalised (track.album),
            track.durationSeconds > 0.0 ? std::abs (duration - track.durationSeconds) : 0.0 });
    }
    if (candidates.empty()) return juce::Result::ok();
    std::sort (candidates.begin(), candidates.end(), [] (const auto& left, const auto& right)
    {
        if (left.albumMatches != right.albumMatches) return left.albumMatches;
        return left.durationDifference < right.durationDifference;
    });
    // Small differences may be duration rounding, so they cannot identify a recording reliably.
    if (candidates.size() > 1 && candidates[0].albumMatches == candidates[1].albumMatches
        && candidates[1].durationDifference - candidates[0].durationDifference <= 0.25)
        return juce::Result::ok();
    juce::var response;
    const auto lyricUrl = juce::URL ("https://music.163.com/api/song/lyric/v1")
        .withParameter ("id", juce::String (candidates.front().id)).withParameter ("cp", "false")
        .withParameter ("tv", "0").withParameter ("lv", "0").withParameter ("rv", "0")
        .withParameter ("kv", "0").withParameter ("yv", "0").withParameter ("ytv", "0").withParameter ("yrv", "0");
    if (auto status = fetch (lyricUrl, get, stop, response); status.failed()) return status;
    if (response.isVoid()) return juce::Result::ok();
    LyricsBundle found;
    if (auto status = lyricField (response, "lrc", found.lyric); status.failed()) return status;
    if (auto status = lyricField (response, "tlyric", found.tlyric); status.failed()) return status;
    if (auto status = lyricField (response, "romalrc", found.rlyric); status.failed()) return status;
    for (auto* stream : { &found.lyric, &found.tlyric, &found.rlyric })
        if (auto status = normaliseCredits (*stream); status.failed()) return status;
    juce::String yrc;
    if (auto status = lyricField (response, "yrc", yrc); status.failed()) return status;
    if (auto status = convertYrc (yrc, found.lxlyric); status.failed()) return status;
    if (found.lxlyric.isNotEmpty())
    {
        found.tlyric = alignAuxiliary (found.tlyric, found.lyric, found.lxlyric);
        found.rlyric = alignAuxiliary (found.rlyric, found.lyric, found.lxlyric);
        found.lyric = found.lxlyric;
    }
    if (cancelled (stop)) return juce::Result::fail ("Lyrics lookup cancelled.");
    bundle = std::move (found);
    return juce::Result::ok();
}
