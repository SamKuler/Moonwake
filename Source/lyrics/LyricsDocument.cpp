#include "LyricsDocument.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace
{
bool decimal (const juce::String& text)
{
    return text.isNotEmpty() && text.containsOnly ("0123456789");
}

bool timestamp (const juce::String& text, double& seconds)
{
    const auto colon = text.indexOfChar (':');
    if (colon < 1 || colon > 4) return false;
    const auto minutes = text.substring (0, colon);
    const auto remainder = text.substring (colon + 1);
    const auto dot = remainder.indexOfChar ('.');
    const auto whole = dot < 0 ? remainder : remainder.substring (0, dot);
    const auto fraction = dot < 0 ? juce::String() : remainder.substring (dot + 1);
    if (! decimal (minutes) || whole.length() != 2 || ! decimal (whole)
        || whole.getIntValue() >= 60
        || (dot >= 0 && (! decimal (fraction) || fraction.length() > 3))) return false;
    auto milliseconds = fraction.isEmpty() ? 0 : fraction.getIntValue();
    for (int places = fraction.length(); places < 3; ++places) milliseconds *= 10;
    seconds = static_cast<double> (minutes.getIntValue() * 60000 + whole.getIntValue() * 1000 + milliseconds) / 1000.0;
    return true;
}

juce::String readableWords (const juce::String& text)
{
    juce::String result;
    int position = 0;
    while (position < text.length())
    {
        const auto open = text.indexOfChar (position, '<');
        if (open < 0) { result += text.substring (position); break; }
        result += text.substring (position, open);
        const auto close = text.indexOfChar (open + 1, '>');
        if (close < 0) { result += text.substring (open); break; }
        const auto tag = text.substring (open + 1, close);
        double seconds = 0;
        const auto comma = tag.indexOfChar (',');
        const bool relativeWord = comma > 0 && decimal (tag.substring (0, comma))
            && decimal (tag.substring (comma + 1));
        if (timestamp (tag, seconds) || relativeWord) position = close + 1;
        else { result += '<'; position = open + 1; }
    }
    return result;
}
}

int LyricsDocument::activeLineAt (double positionSeconds) const noexcept
{
    if (! std::isfinite (positionSeconds)) return -1;
    const auto next = std::upper_bound (lines.begin(), lines.end(), positionSeconds,
        [] (double time, const LyricLine& line) { return time < line.timeSeconds; });
    return next == lines.begin() ? -1 : static_cast<int> (next - lines.begin() - 1);
}

namespace
{
juce::Result parseStream (const juce::String& input, LyricsDocument& document, bool allowEmpty)
{
    document = {};
    if (input.getNumBytesAsUTF8() > 1024 * 1024)
        return juce::Result::fail ("Lyrics exceed the 1 MiB limit.");
    auto text = input.replace ("\r\n", "\n").replaceCharacter ('\r', '\n');
    if (text.startsWithChar (0xfeff)) text = text.substring (1);
    const auto rows = juce::StringArray::fromLines (text);
    if (rows.size() > 20000) return juce::Result::fail ("Lyrics contain too many lines.");
    LyricsDocument parsed;
    juce::StringArray plain, untimedRows;
    double offsetSeconds = 0.0;
    bool malformedTiming = false;
    for (auto row : rows)
    {
        if (row.length() > 16384) return juce::Result::fail ("A lyric line is too long.");
        row = row.trim();
        std::vector<double> times;
        bool metadata = false, badTiming = false;
        while (row.startsWithChar ('['))
        {
            const auto close = row.indexOfChar (']');
            if (close < 0)
            {
                if (row.length() > 1 && juce::CharacterFunctions::isDigit (row[1]))
                    malformedTiming = badTiming = true;
                break;
            }
            const auto tag = row.substring (1, close);
            double time = 0.0;
            if (timestamp (tag, time)) times.push_back (time);
            else if (tag.startsWithIgnoreCase ("offset:"))
            {
                const auto value = tag.substring (7).trim();
                const auto digits = value.startsWithChar ('-') || value.startsWithChar ('+') ? value.substring (1) : value;
                if (! decimal (digits) || digits.length() > 8)
                    return juce::Result::fail ("Invalid lyric offset.");
                offsetSeconds = static_cast<double> (value.getIntValue()) / 1000.0;
                metadata = true;
            }
            else if (tag.isNotEmpty() && juce::CharacterFunctions::isDigit (tag[0]))
            {
                malformedTiming = badTiming = true;
            }
            else if (tag.containsChar (':')) metadata = true;
            else break;
            row = row.substring (close + 1).trimStart();
        }
        if (badTiming && times.empty()) continue;
        if (metadata && times.empty() && row.isEmpty()) continue;
        row = readableWords (row);
        plain.add (row);
        if (times.empty()) untimedRows.add (row);
        for (const auto time : times)
        {
            if (parsed.lines.size() >= 20000) return juce::Result::fail ("Lyrics contain too many timestamps.");
            parsed.lines.push_back ({ time, row });
        }
    }
    parsed.plainText = plain.joinIntoString ("\n").trim();
    if ((! allowEmpty && parsed.plainText.isEmpty()) || (malformedTiming && parsed.lines.empty()))
        return juce::Result::fail ("No readable lyrics were found.");
    std::stable_sort (parsed.lines.begin(), parsed.lines.end(),
        [] (const auto& a, const auto& b) { return a.timeSeconds < b.timeSeconds; });
    std::vector<LyricLine> grouped;
    for (auto& line : parsed.lines)
    {
        line.timeSeconds -= offsetSeconds;
        if (! grouped.empty() && std::abs (grouped.back().timeSeconds - line.timeSeconds) < 0.0005)
        {
            if (line.text.isNotEmpty())
                grouped.back().text += (grouped.back().text.isEmpty() ? "" : "\n") + line.text;
        }
        else grouped.push_back (std::move (line));
    }
    parsed.lines = std::move (grouped);
    if (parsed.isSynced()) parsed.untimedOriginal = untimedRows.joinIntoString ("\n").trim();
    document = std::move (parsed);
    return juce::Result::ok();
}

}

juce::Result parseLyrics (const juce::String& input, LyricsDocument& document)
{
    return parseStream (input, document, false);
}

juce::Result parseLyricsBundle (const LyricsBundle& bundle, LyricsDocument& document)
{
    document = {};
    LyricsDocument original, wordTimed, reading, translation;
    auto primaryStatus = parseStream (bundle.lyric, original, true);
    auto wordStatus = parseStream (bundle.lxlyric, wordTimed, true);
    if (wordStatus.failed()) return wordStatus;
    // A synchronized word-timed stream supplies sentence timing when the original
    // is absent or only plain text. Its untouched source remains in the cache.
    if (wordTimed.isSynced() && (! original.isSynced() || original.plainText.isEmpty())) original = std::move (wordTimed);
    else if (primaryStatus.failed()) return primaryStatus;
    if (auto status = parseStream (bundle.rlyric, reading, true); status.failed()) return status;
    if (auto status = parseStream (bundle.tlyric, translation, true); status.failed()) return status;

    if (original.plainText.isEmpty() && reading.plainText.isEmpty() && translation.plainText.isEmpty())
        return juce::Result::fail ("No readable lyrics were found.");

    if (! original.isSynced() && original.plainText.isNotEmpty())
    {
        original.plainRomanization = reading.plainText;
        original.plainTranslation = translation.plainText;
        document = std::move (original);
        return juce::Result::ok();
    }

    std::map<int64_t, LyricLine> groups;
    for (auto& line : original.lines)
    {
        const auto time = static_cast<int64_t> (std::llround (line.timeSeconds * 1000.0));
        line.timeSeconds = static_cast<double> (time) / 1000.0;
        line.originalBreak = line.text.isEmpty();
        groups.emplace (time, std::move (line));
    }
    const auto attach = [&] (const LyricsDocument& stream, juce::String LyricLine::* role)
    {
        for (const auto& line : stream.lines)
        {
            if (line.text.isEmpty()) continue;
            const auto time = static_cast<int64_t> (std::llround (line.timeSeconds * 1000.0));
            auto& group = groups[time];
            group.timeSeconds = static_cast<double> (time) / 1000.0;
            group.*role = line.text;
        }
    };
    attach (reading, &LyricLine::romanization);
    attach (translation, &LyricLine::translation);
    original.lines.clear();
    for (auto& [time, line] : groups)
    {
        juce::ignoreUnused (time);
        original.lines.push_back (std::move (line));
    }
    original.plainRomanization = reading.isSynced() ? reading.untimedOriginal : reading.plainText;
    original.plainTranslation = translation.isSynced() ? translation.untimedOriginal : translation.plainText;
    document = std::move (original);
    return juce::Result::ok();
}
