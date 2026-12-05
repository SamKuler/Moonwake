#include "SpotifyPlaylistFile.h"
#include "PlaylistFile.h"

namespace
{
// JUCE validates the first JSON value but does not require end-of-input.
bool endsAfterRootObject (std::string_view text)
{
    constexpr auto whitespace = " \t\r\n";
    const auto first = text.find_first_not_of (whitespace);
    if (first == std::string_view::npos || text[first] != '{') return false;

    size_t depth = 0;
    bool quoted = false;
    for (size_t index = first; index < text.size(); ++index)
    {
        const auto character = text[index];
        if (quoted && character == '\\')
            ++index;
        else if (character == '"')
            quoted = ! quoted;
        else if (! quoted && character == '{')
            ++depth;
        else if (! quoted && character == '}' && --depth == 0)
            return text.find_first_not_of (whitespace, index + 1) == std::string_view::npos;
    }
    return false;
}

juce::String trimmedString (const juce::var& value)
{
    return value.isString() ? value.toString().trim() : juce::String();
}
}

juce::String readSpotifyPlaylistRows (
    std::string_view utf8,
    const std::function<void (const juce::String& name)>& beginPlaylist,
    const std::function<void (size_t row, const juce::String& title,
                              const juce::String& artist, const juce::String& album)>& emit)
{
    juce::var root;
    const auto parsed = juce::JSON::parse (juce::String::fromUTF8 (utf8.data(), static_cast<int> (utf8.size())), root);
    if (parsed.failed())
        return "Invalid Spotify playlist JSON. " + parsed.getErrorMessage();

    const auto* playlists = root["playlists"].getArray();
    if (playlists == nullptr)
        return "Select a playlist JSON file from your Spotify Account data export.";
    if (! endsAfterRootObject (utf8))
        return "Spotify playlist JSON contains data after the playlist export.";

    if (static_cast<size_t> (playlists->size()) > PlaylistFile::maximumEntries)
        return "Spotify export exceeds the 100,000 playlist limit.";

    size_t totalItems = 0;
    for (const auto& playlist : *playlists)
    {
        const auto* items = playlist["items"].getArray();
        if (trimmedString (playlist["name"]).isEmpty() || items == nullptr)
            return "A Spotify playlist is missing its name or items array.";

        totalItems += static_cast<size_t> (items->size());
        if (totalItems > PlaylistFile::maximumEntries)
            return "Spotify export exceeds the 100,000 playlist item limit.";
    }

    for (const auto& playlist : *playlists)
    {
        beginPlaylist (trimmedString (playlist["name"]));
        size_t row = 0;
        for (const auto& item : *playlist["items"].getArray())
        {
            ++row;
            const auto& track = item["track"];
            const auto title = trimmedString (track["trackName"]);
            const auto artist = trimmedString (track["artistName"]);
            const auto& album = track["albumName"];
            if (title.isEmpty() || artist.isEmpty() || (! album.isVoid() && ! album.isString()))
                emit (row, {}, {}, {});
            else
                emit (row, title, artist, trimmedString (album));
        }
    }

    return {};
}
