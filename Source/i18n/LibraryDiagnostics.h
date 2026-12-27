#pragma once

#include "TranslationManager.h"

namespace I18n
{
// Only called for locations emitted by PlaylistFile. A playlist name can itself
// contain a comma, a colon, or the word "row".
inline juce::String playlistLocation (const juce::String& location)
{
    const auto separator = location.lastIndexOf (", row ");
    if (separator < 0) return diagnostic (location);
    const auto row = location.substring (separator + 6);
    if (row.isEmpty() || ! row.containsOnly ("0123456789")) return location;
    return format ("library.namedPlaylistRow", {{ "name", location.substring (0, separator) }, { "row", row }});
}

inline juce::String playlistDiagnostic (const juce::String& warning)
{
    const auto row = warning.lastIndexOf (", row ");
    if (row >= 0)
    {
        const auto separator = warning.indexOf (row + 6, ": ");
        if (separator > row + 6 && warning.substring (row + 6, separator).containsOnly ("0123456789"))
            return format ("library.namedProblem", {{ "name", playlistLocation (warning.substring (0, separator)) },
                                                      { "error", diagnostic (warning.substring (separator + 2)) }});
    }
    return diagnostic (warning);
}

inline juce::String libraryDiagnostic (const juce::String& message)
{
    // The file scanners return "path (reason)". Restrict this parsing to their
    // output, so a provider error or user-entered name cannot be a global pattern.
    if (message.endsWithChar (')'))
    {
        const auto pos = message.lastIndexOf (" (");
        if (pos > 0)
        {
            const auto reason = message.substring (pos + 2, message.length() - 1);
            const auto translated = reason == "not found" ? tr ("library.pathMissing") : diagnostic (reason);
            if (translated != reason) return message.substring (0, pos + 2) + translated + ")";
        }
    }
    return playlistDiagnostic (message);
}

inline juce::String sessionDiagnostic (const juce::String& message)
{
    constexpr auto backup = " Backup recovery failed: ";
    const auto separator = message.indexOf (backup);
    if (separator > 0)
        return diagnostic (message.substring (0, separator)) + " " + diagnostic (message.substring (separator + 1));
    return diagnostic (message);
}
}
