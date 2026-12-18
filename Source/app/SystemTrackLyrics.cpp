#include "SystemTrackLyrics.h"

#if JUCE_MAC
 #include "lyrics/LyricsRecordingMatch.h"
 #include "playlist/TrackItem.h"
 #include <libxml/parser.h>
 #include <chrono>
 #include <map>
 #include <optional>
 #include <set>
#endif

namespace SystemTrackLyrics
{
juce::String Result::description() const
{
    switch (status)
    {
        case Status::permissionRequired: return "Choose Lyrics source > System player to allow access to the current player.";
        case Status::denied: return "Player access denied. Check Privacy & Security > Automation.";
        case Status::unavailable: return "Lyrics are unavailable from this player.";
        case Status::noLyrics: return "The player has no lyrics for this track.";
        case Status::changed: return "The current track changed.";
        case Status::timedOut: return "The player took too long to respond.";
        case Status::tooLarge: return "The player's lyrics exceed the size limit.";
        case Status::failed: return "Could not read lyrics from the player.";
        case Status::cancelled: return "Lyrics lookup cancelled.";
        case Status::granted:
        case Status::found: return {};
    }
    return {};
}

#if JUCE_MAC
namespace
{
using juce::String;

struct Properties
{
    String current, title, artist, lyrics, identifier;
};

String attribute (const xmlNode* node, const char* name)
{
    auto* property = xmlGetProp (node, reinterpret_cast<const xmlChar*> (name));
    const auto value = String::fromUTF8 (reinterpret_cast<const char*> (property));
    xmlFree (property);
    return value;
}

bool named (const xmlNode* node, const char* name)
{
    return node && xmlStrEqual (node->name, reinterpret_cast<const xmlChar*> (name)) != 0;
}

String scalarType (const xmlNode* field)
{
    if (auto type = attribute (field, "type"); type.isNotEmpty()) return type;
    for (auto* child = field->children; child; child = child->next)
        if (named (child, "type") && attribute (child, "list") != "yes") return attribute (child, "type");
    return {};
}

// Only the declared type of application.current track and its ancestors supply track properties.
std::optional<Properties> resolve (const juce::String& source, Player& player)
{
    if (source.isEmpty()) return {};
    const auto data = player.open (source);
    if (data.isEmpty() || data.getSize() > maximumBytes) return {};
    const std::unique_ptr<xmlDoc, decltype (&xmlFreeDoc)> document (xmlReadMemory (
        static_cast<const char*> (data.getData()), static_cast<int> (data.getSize()), nullptr, nullptr,
        XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING), xmlFreeDoc);
    if (! document || (document->intSubset && document->intSubset->children)) return {};
    const auto* root = xmlDocGetRootElement (document.get());
    if (! named (root, "dictionary")) return {};

    struct Class { String base; std::map<String, String> fields; };
    std::map<String, Class> classes;
    Properties result;
    String track;
    for (auto* suite = root->children; suite; suite = suite->next)
    {
        if (! named (suite, "suite")) continue;
        for (auto* node = suite->children; node; node = node->next)
        {
            const bool extension = named (node, "class-extension");
            if (! extension && ! named (node, "class")) continue;
            const auto name = attribute (node, extension ? "extends" : "name");
            auto& type = classes[name];
            if (! extension) type.base = attribute (node, "inherits");
            for (auto* field = node->children; field; field = field->next)
            {
                if (! named (field, "property")) continue;
                const auto access = attribute (field, "access");
                if (access.isNotEmpty() && access != "r" && access != "rw") continue;
                const auto code = attribute (field, "code");
                if (code.length() != 4 || code.getNumBytesAsUTF8() != 4) continue;
                const auto property = attribute (field, "name").toLowerCase();
                const auto valueType = scalarType (field);
                if (name == "application" && property == "current track")
                {
                    result.current = code;
                    track = valueType;
                }
                else if (valueType == "text" || (valueType == "integer" && property == "id"))
                    type.fields[property] = code;
            }
        }
    }

    std::set<String> visited;
    while (track.isNotEmpty() && visited.insert (track).second)
    {
        const auto entry = classes.find (track);
        if (entry == classes.end()) break;
        const auto& type = entry->second;
        const auto inherit = [&] (String& code, const char* property)
        {
            if (code.isNotEmpty()) return;
            if (const auto it = type.fields.find (property); it != type.fields.end()) code = it->second;
        };
        inherit (result.title, "name");
        inherit (result.title, "title");
        inherit (result.artist, "artist");
        inherit (result.lyrics, "lyrics");
        inherit (result.identifier, "persistent id");
        inherit (result.identifier, "id");
        track = type.base;
    }
    if (result.title.isEmpty() || result.artist.isEmpty() || result.lyrics.isEmpty()) return {};
    return result;
}
}

Status requestPermission (const juce::String& source, Player& player)
{
    return resolve (source, player) ? player.permission (true) : Status::unavailable;
}

Result read (const juce::String& source, const TrackItem& expected, const Cancelled& cancelled, Player& player)
{
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + milliseconds (1500);
    if (cancelled && cancelled()) return {Status::cancelled};
    if (expected.id.startsWith ("system:") && ! expected.id.startsWith ("system:" + source + "|"))
        return {Status::changed};
    const auto title = LyricsRecordingMatch::normalised (expected.title);
    const auto artist = LyricsRecordingMatch::normalised (expected.artist);
    if (title.isEmpty() || artist.isEmpty()) return {Status::unavailable};
    const auto fields = resolve (source, player);
    if (! fields) return {Status::unavailable};
    if (const auto access = player.permission (false); access != Status::granted) return {access};
    const auto get = [&] (const juce::String& code) -> Result
    {
        if (cancelled && cancelled()) return {Status::cancelled};
        const auto left = duration_cast<milliseconds> (deadline - steady_clock::now()).count();
        if (left < 17) return {Status::timedOut};
        auto value = player.get (fields->current, code, static_cast<int> (std::min<int64_t> (500, left)));
        if (cancelled && cancelled()) return {Status::cancelled};
        if (steady_clock::now() >= deadline) return {Status::timedOut};
        if (value.status != Status::found) return {value.status};
        const auto limit = code == fields->lyrics ? maximumBytes : 8192;
        if (value.text.getNumBytesAsUTF8() > limit) return {Status::tooLarge};
        return value;
    };
    const auto matches = [&]
    {
        const auto name = get (fields->title);
        if (name.status != Status::found) return name.status;
        if (LyricsRecordingMatch::normalised (name.text) != title) return Status::changed;
        const auto credit = get (fields->artist);
        if (credit.status != Status::found) return credit.status;
        return LyricsRecordingMatch::normalised (credit.text) == artist ? Status::found : Status::changed;
    };

    juce::String identity;
    if (fields->identifier.isNotEmpty())
    {
        const auto id = get (fields->identifier);
        if (id.status != Status::found && id.status != Status::noLyrics) return {id.status};
        identity = id.text;
    }
    if (const auto match = matches(); match != Status::found) return {match};
    auto lyrics = get (fields->lyrics);
    if (lyrics.status != Status::found) return lyrics;
    if (identity.isNotEmpty())
    {
        const auto id = get (fields->identifier);
        if (id.status != Status::found) return {id.status};
        if (id.text != identity) return {Status::changed};
    }
    else if (const auto match = matches(); match != Status::found) return {match};
    if (lyrics.text.trim().isEmpty()) return {Status::noLyrics};
    lyrics.text = lyrics.text.replace ("\r\n", "\n").replaceCharacter ('\r', '\n');
    return lyrics;
}
#else
Result read (const juce::String&, const TrackItem&, const Cancelled&) { return {Status::unavailable}; }
void requestPermission (const juce::String&, std::function<void(Status)> completion) { completion (Status::unavailable); }
#endif
}
