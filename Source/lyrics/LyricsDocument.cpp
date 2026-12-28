#include "LyricsDocument.h"
#include "i18n/TranslationManager.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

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

LyricLine parseWords (const juce::String& text, double lineTime)
{
    LyricLine line { lineTime, {} };
    int position = 0;
    std::optional<LyricWord> pending;
    const auto append = [&] (const juce::String& part)
    {
        const auto start = line.text.length();
        line.text += part;
        if (pending && part.isNotEmpty())
        {
            pending->characters = { start, line.text.length() };
            line.words.push_back (*pending);
            pending.reset();
        }
        else if (! line.words.empty())
            line.words.back().characters.setEnd (line.text.length());
    };
    while (position < text.length())
    {
        const auto open = text.indexOfChar (position, '<');
        if (open < 0) { append (text.substring (position)); break; }
        append (text.substring (position, open));
        const auto close = text.indexOfChar (open + 1, '>');
        if (close < 0) { append (text.substring (open)); break; }
        const auto tag = text.substring (open + 1, close);
        double seconds = 0;
        const auto comma = tag.indexOfChar (',');
        const bool relativeWord = comma > 0 && decimal (tag.substring (0, comma))
            && decimal (tag.substring (comma + 1));
        if (timestamp (tag, seconds) || relativeWord)
        {
            if (relativeWord) seconds = lineTime + tag.substring (0, comma).getDoubleValue() / 1000.0;
            if (! line.words.empty() && line.words.back().endSeconds < line.words.back().startSeconds)
                line.words.back().endSeconds = juce::jmax (line.words.back().startSeconds, seconds);
            pending = LyricWord { {}, seconds, relativeWord
                ? seconds + tag.substring (comma + 1).getDoubleValue() / 1000.0 : seconds - 1.0 };
            position = close + 1;
        }
        else { append ("<"); position = open + 1; }
    }
    // A lone opening tag duplicating the line timestamp provides no word boundaries.
    if (line.words.size() == 1)
    {
        const auto& word = line.words.front();
        if (word.characters.getStart() == 0 && juce::exactlyEqual (word.startSeconds, lineTime)
            && word.endSeconds < word.startSeconds)
            line.words.clear();
    }
    return line;
}
}

int LyricsDocument::activeLineAt (double positionSeconds) const noexcept
{
    if (! std::isfinite (positionSeconds)) return -1;
    const auto next = std::upper_bound (lines.begin(), lines.end(), positionSeconds,
        [] (double time, const LyricLine& line) { return time < line.timeSeconds; });
    return next == lines.begin() ? -1 : static_cast<int> (next - lines.begin() - 1);
}

OriginalLyricCue LyricsDocument::originalCueAt (double positionSeconds, double playbackEndSeconds) const noexcept
{
    auto index = activeLineAt (positionSeconds);
    while (index >= 0 && ! lines[static_cast<size_t> (index)].hasOriginalCue()) --index;
    if (index < 0) return {};

    const auto current = lines.begin() + index;
    if (current->text.isEmpty()) return {};

    const auto next = std::find_if (current + 1, lines.end(), [] (const LyricLine& line)
    {
        return line.hasOriginalCue();
    });
    const auto start = current->timeSeconds;
    auto end = next != lines.end() ? next->timeSeconds : playbackEndSeconds;
    if (! current->words.empty())
    {
        const auto& word = current->words.back();
        if (word.endSeconds > std::max (start, word.startSeconds) && (end <= start || word.endSeconds < end))
            end = word.endSeconds;
    }
    return { &*current, end > start
        ? std::optional { std::clamp ((positionSeconds - start) / (end - start), 0.0, 1.0) }
        : std::nullopt };
}

namespace
{
juce::Result parseStream (const juce::String& input, LyricsDocument& document, bool allowEmpty)
{
    document = {};
    if (input.getNumBytesAsUTF8() > 1024 * 1024)
        return juce::Result::fail (I18n::tr ("help.document.size"));
    auto text = input.replace ("\r\n", "\n").replaceCharacter ('\r', '\n');
    if (text.startsWithChar (0xfeff)) text = text.substring (1);
    const auto rows = juce::StringArray::fromLines (text);
    if (rows.size() > 20000) return juce::Result::fail (I18n::tr ("help.document.lines"));
    LyricsDocument parsed;
    juce::StringArray plain, untimedRows;
    double offsetSeconds = 0.0;
    bool malformedTiming = false;
    for (auto row : rows)
    {
        if (row.length() > 16384) return juce::Result::fail (I18n::tr ("help.document.length"));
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
                    return juce::Result::fail (I18n::tr ("help.document.offset"));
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
        const auto parsedRow = parseWords (row, times.empty() ? 0.0 : times.front());
        plain.add (parsedRow.text);
        if (times.empty()) untimedRows.add (parsedRow.text);
        for (const auto time : times)
        {
            if (parsed.lines.size() >= 20000) return juce::Result::fail (I18n::tr ("help.document.timestamps"));
            auto line = parsedRow;
            line.timeSeconds = time;
            for (auto& word : line.words)
            {
                word.startSeconds += time - parsedRow.timeSeconds;
                word.endSeconds += time - parsedRow.timeSeconds;
            }
            parsed.lines.push_back (std::move (line));
        }
    }
    parsed.plainText = plain.joinIntoString ("\n").trim();
    if ((! allowEmpty && parsed.plainText.isEmpty()) || (malformedTiming && parsed.lines.empty()))
        return juce::Result::fail (I18n::tr ("help.document.empty"));
    std::stable_sort (parsed.lines.begin(), parsed.lines.end(),
        [] (const auto& a, const auto& b) { return a.timeSeconds < b.timeSeconds; });
    std::vector<LyricLine> grouped;
    for (auto& line : parsed.lines)
    {
        line.timeSeconds -= offsetSeconds;
        for (auto& word : line.words)
        {
            word.startSeconds -= offsetSeconds;
            word.endSeconds -= offsetSeconds;
        }
        if (! grouped.empty() && std::abs (grouped.back().timeSeconds - line.timeSeconds) < 0.0005)
        {
            if (line.text.isNotEmpty())
            {
                auto& previous = grouped.back();
                const auto separator = previous.text.isEmpty() ? "" : "\n";
                const auto shift = previous.text.length() + juce::String (separator).length();
                previous.text += separator + line.text;
                for (auto word : line.words)
                {
                    word.characters = word.characters + shift;
                    previous.words.push_back (word);
                }
            }
        }
        else grouped.push_back (std::move (line));
    }
    for (size_t index = 0; index < grouped.size(); ++index)
        for (auto& word : grouped[index].words)
            if (word.endSeconds < word.startSeconds)
                word.endSeconds = index + 1 < grouped.size()
                    ? juce::jmax (word.startSeconds, grouped[index + 1].timeSeconds) : word.startSeconds;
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
    else
    {
        for (auto& line : original.lines)
        {
            const auto match = std::lower_bound (wordTimed.lines.begin(), wordTimed.lines.end(), line.timeSeconds - 0.0005,
                [] (const LyricLine& candidate, double time) { return candidate.timeSeconds < time; });
            if (match != wordTimed.lines.end() && std::abs (match->timeSeconds - line.timeSeconds) < 0.0005
                && match->text == line.text && ! match->words.empty()) line.words = match->words;
        }
    }
    if (auto status = parseStream (bundle.rlyric, reading, true); status.failed()) return status;
    if (auto status = parseStream (bundle.tlyric, translation, true); status.failed()) return status;

    if (original.plainText.isEmpty() && reading.plainText.isEmpty() && translation.plainText.isEmpty())
        return juce::Result::fail (I18n::tr ("help.document.empty"));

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
