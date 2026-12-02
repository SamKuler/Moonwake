#pragma once

#include <juce_core/juce_core.h>
#include <cmath>
#include <regex>

namespace LyricsRecordingMatch
{
inline juce::String normalised (const juce::String& text)
{
    juce::String folded;
    for (auto character : text)
    {
        // Formatting boundaries are equivalent; words and recording qualifiers remain intact.
        if (character >= 0xff01 && character <= 0xff5e) character -= 0xfee0;
        if (character == 0x2018 || character == 0x2019) character = '\'';
        if (character == 0x201c || character == 0x201d) character = '"';
        if ((character >= 0x2010 && character <= 0x2015) || character == 0x2212) character = '-';
        if (juce::CharacterFunctions::isWhitespace (character)) character = ' ';
        folded += juce::String::charToString (character);
    }
    auto words = juce::StringArray::fromTokens (folded.toLowerCase(), " ()[]{}<>/-_.,:;!?\"'&+", "");
    words.removeEmptyStrings();
    return words.joinIntoString (" ");
}

// Credits are compared as complete names, never substrings of artist names.
inline juce::StringArray artistCredits (juce::String artist)
{
    for (const auto* separator : { " feat. ", " feat ", " featuring ", " ft. ", " ft ", " & ", " + " })
        artist = artist.replace (separator, ",", true);
    auto credits = juce::StringArray::fromTokens (artist, ",;", "");
    credits.trim();
    credits.removeEmptyStrings();
    return credits;
}

struct TitleCredits
{
    juce::String title;
    juce::StringArray guests;
};

inline TitleCredits splitTitleCredits (const juce::String& title)
{
    // Only explicitly labelled credits are movable; surrounding version clauses stay in the title.
    static const std::regex creditClause (
        R"(\((?:feat\.?|ft\.?|featuring)\s+([^()]*)\)|\[(?:feat\.?|ft\.?|featuring)\s+([^\[\]]*)\]|\s+(?:feat\.?|ft\.?|featuring)\s+([^()\[\]]+))",
        std::regex::icase);
    const auto text = title.toStdString();
    TitleCredits result;
    size_t position = 0;
    for (auto item = std::sregex_iterator (text.begin(), text.end(), creditClause);
         item != std::sregex_iterator(); ++item)
    {
        const auto start = static_cast<size_t> (item->position());
        auto names = juce::String ((*item)[1].matched ? (*item)[1].str()
            : (*item)[2].matched ? (*item)[2].str() : (*item)[3].str()).trim();
        // A structural suffix belongs to the recording version, even inside a credit clause.
        const auto suffix = names.indexOf (" - ");
        const auto version = suffix >= 0 ? " (" + names.substring (suffix + 3).trim() + ")" : juce::String {};
        if (suffix >= 0) names = names.substring (0, suffix).trim();
        if (names.isEmpty()) continue;
        result.title += juce::String::fromUTF8 (text.data() + position, static_cast<int> (start - position));
        result.title += " " + version;
        result.guests.addArray (artistCredits (names));
        position = start + static_cast<size_t> (item->length());
    }
    result.title += juce::String::fromUTF8 (text.data() + position, static_cast<int> (text.size() - position));
    result.title = juce::StringArray::fromTokens (result.title, " \t\r\n", "").joinIntoString (" ").trim();
    return result;
}

inline juce::String coreTitle (const juce::String& title)
{
    return splitTitleCredits (title).title;
}

inline juce::StringArray recordingCredits (const juce::String& artist, const TitleCredits& title)
{
    auto names = artistCredits (artist);
    names.addArray (title.guests);
    for (auto& name : names) name = normalised (name);
    names.removeEmptyStrings();
    names.removeDuplicates (false);
    return names;
}

inline bool includesCredits (const juce::StringArray& names, const juce::StringArray& required)
{
    for (const auto& name : required)
        if (! names.contains (normalised (name))) return false;
    return true;
}

inline bool artistsMatch (const juce::String& candidate, const juce::String& expected)
{
    auto left = artistCredits (candidate), right = artistCredits (expected);
    for (auto& credit : left) credit = normalised (credit);
    for (auto& credit : right) credit = normalised (credit);
    if (left.isEmpty() || right.isEmpty() || left[0] != right[0]) return false;
    const auto& shorter = left.size() <= right.size() ? left : right;
    const auto& longer = left.size() <= right.size() ? right : left;
    for (const auto& credit : shorter)
        if (! longer.contains (credit)) return false;
    return true;
}

inline bool matches (const juce::String& candidateTitle, const juce::String& candidateArtist,
                     const juce::String& candidateAlbum, double candidateDuration,
                     const juce::String& expectedTitle, const juce::String& expectedArtist,
                     const juce::String& expectedAlbum, double expectedDuration)
{
    const auto candidate = splitTitleCredits (candidateTitle), expected = splitTitleCredits (expectedTitle);
    const auto candidateCredits = recordingCredits (candidateArtist, candidate);
    const auto expectedCredits = recordingCredits (expectedArtist, expected);
    if (normalised (candidate.title).isEmpty() || normalised (expectedArtist).isEmpty()
        || normalised (candidate.title) != normalised (expected.title)
        || ! artistsMatch (candidateCredits.joinIntoString (", "), expectedCredits.joinIntoString (", "))
        || ! includesCredits (candidateCredits, expected.guests)
        || ! includesCredits (expectedCredits, candidate.guests)
        || ! std::isfinite (candidateDuration) || ! std::isfinite (expectedDuration)
        || candidateDuration < 0.0 || expectedDuration < 0.0) return false;
    const bool albumMatches = normalised (expectedAlbum).isNotEmpty()
        && normalised (candidateAlbum) == normalised (expectedAlbum);
    // A partial collaboration credit needs both album and duration corroboration.
    const bool completeCredits = candidateCredits.size() == expectedCredits.size()
        && includesCredits (candidateCredits, expectedCredits);
    if (! completeCredits && (! albumMatches || expectedDuration <= 0.0)) return false;
    if (expectedDuration > 0.0)
        return candidateDuration > 0.0 && std::abs (candidateDuration - expectedDuration) <= 2.0;
    return albumMatches;
}
}
