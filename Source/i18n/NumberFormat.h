#pragma once

#include "TranslationManager.h"
#include <cmath>
#include <locale>
#include <optional>
#include <sstream>

namespace I18n
{
[[nodiscard]] inline bool usesDecimalComma (Language language = currentLanguage())
{
    return language == Language::french || language == Language::spanish;
}

[[nodiscard]] inline juce::String localiseDecimal (const juce::String& number)
{
    return usesDecimalComma() ? number.replaceCharacter ('.', ',') : number;
}

[[nodiscard]] inline juce::String decimal (double value, int decimals)
{
    return localiseDecimal (juce::String (value, decimals));
}

// Only UI text passes through here. Keep decimal parsing independent of the
// process locale and never accept a numeric prefix followed by junk.
[[nodiscard]] inline std::optional<double> parseNumber (juce::String text, bool allowComma)
{
    text = text.trim().replaceCharacter (0x2212, '-');
    if (allowComma) text = text.replaceCharacter (',', '.');
    if (text.isEmpty() || ! text.containsOnly ("0123456789+-.eE")) return {};

    std::istringstream input (text.toStdString());
    input.imbue (std::locale::classic());
    double value = 0;
    if (! (input >> std::noskipws >> value) || ! input.eof() || ! std::isfinite (value)) return {};
    if (juce::exactlyEqual (value, 0.0) && text.upToFirstOccurrenceOf ("e", false, true).containsAnyOf ("123456789")) return {};
    return value;
}

// Smart-playlist rules are entered in Hz, years, days or channels. Validate
// whole groups before stripping them so a mistyped rate cannot turn into a
// different threshold. Audio controls, by contrast, never group their digits.
[[nodiscard]] inline std::optional<double> parseRuleNumber (juce::String text, Language language = currentLanguage())
{
    text = text.trim();
    if (text.length() > 128 || text.startsWithChar ('+')) return {};
    const auto comma = usesDecimalComma (language);
    const auto group = language == Language::spanish ? '.' : language == Language::french ? ' ' : ',';
    if (language == Language::french)
        text = text.replaceCharacter (0xa0, ' ').replaceCharacter (0x202f, ' ');

    if (text.containsChar (group))
    {
        const auto point = text.indexOfChar (comma ? ',' : '.');
        const auto integer = point < 0 ? text : text.substring (0, point);
        const auto fraction = point < 0 ? juce::String {} : text.substring (point);
        if (fraction.containsChar (group)) return {};
        const auto first = integer.indexOfChar (group);
        if (first < 1 || first > 3 || integer.startsWithChar ('0')
            || ! integer.substring (0, first).containsOnly ("0123456789")) return {};
        for (int pos = first; pos < integer.length(); pos += 4)
            if (integer[pos] != group || pos + 4 > integer.length()
                || ! integer.substring (pos + 1, pos + 4).containsOnly ("0123456789")) return {};
        text = integer.removeCharacters (juce::String::charToString (group)) + fraction;
    }
    return parseNumber (text, comma);
}

[[nodiscard]] inline juce::String sampleRateText (double hz)
{
    if (hz < 1000.0) return juce::String (hz, 0) + " Hz";
    const auto khz = juce::String (hz / 1000.0, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return localiseDecimal (khz) + " kHz";
}

[[nodiscard]] inline juce::String fileSize (juce::int64 bytes)
{
    constexpr juce::int64 kb = 1024, mb = kb * 1024, gb = mb * 1024;
    if (bytes < kb)
        return format (bytes == 1 ? "library.sizeByte" : "library.sizeBytes", {{ "size", juce::String (bytes) }});
    const auto divisor = bytes < mb ? kb : bytes < gb ? mb : gb;
    return format (bytes < mb ? "library.sizeKB" : bytes < gb ? "library.sizeMB" : "library.sizeGB",
                   {{ "size", decimal (static_cast<double> (bytes) / static_cast<double> (divisor), 1) }});
}
}
