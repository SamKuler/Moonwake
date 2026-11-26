#include "OnlineMusicCatalog.h"

#include <cmath>

namespace
{
bool string (const juce::var& v, int limit, bool allowEmpty = false)
{
    return v.isString() && v.toString().length() <= limit && (allowEmpty || v.toString().trim().isNotEmpty());
}

bool optionalUrl (const juce::var& record, const juce::Identifier& key, juce::String& url)
{
    if (! record.hasProperty (key)) return true;
    const auto& v = record[key];
    if (! string (v, 16384) || ! SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (v.toString()))) return false;
    url = v.toString();
    return true;
}

juce::Result parseTrack (const juce::String& provider, const juce::var& v, CatalogTrack& item)
{
    auto& track = item.track;
    const auto& duration = v["durationSeconds"];
    const auto* artists = v["artists"].getArray();
    if (! v["id"].isString() || ! OnlineMusicCatalog::validItemId (v["id"].toString())
        || ! string (v["title"], 1024) || ! string (v["album"], 1024, true) || ! artists || artists->size() > 64
        || (! duration.isDouble() && ! duration.isInt() && ! duration.isInt64())
        || ! std::isfinite (static_cast<double> (duration)) || static_cast<double> (duration) < 0
        || ! optionalUrl (v, "artworkUrl", track.artworkUrl) || ! optionalUrl (v, "externalUrl", track.externalUrl))
        return juce::Result::fail ("Invalid catalogue track metadata.");
    for (const auto& name : *artists)
    {
        if (! string (name, 512)) return juce::Result::fail ("Invalid catalogue artist.");
        track.artists.add (name.toString());
    }
    if (v.hasProperty ("publicMusicInfo"))
    {
        if (! v["publicMusicInfo"].isObject() || juce::JSON::toString (v["publicMusicInfo"], true).getNumBytesAsUTF8() > 128 * 1024)
            return juce::Result::fail ("Invalid or oversized public music metadata.");
        item.publicMusicInfo = v["publicMusicInfo"];
    }
    track.title = v["title"].toString();
    track.album = v["album"].toString();
    track.durationSeconds = static_cast<double> (duration);
    track.artist = track.artists.joinIntoString (", ");
    track.source.kind = TrackSource::Kind::catalog;
    track.source.provider = provider;
    track.source.itemId = v["id"].toString();
    return juce::Result::ok();
}
}

bool OnlineMusicCatalog::validItemId (const juce::String& id)
{
    return id.length() <= 256 && TrackSource::isValidIdentifier (id);
}

juce::Result OnlineMusicCatalog::parsePage (const juce::String& provider, const juce::String& action,
                                             const juce::var& v, int limit, CatalogPage& output)
{
    const auto* items = v["items"].getArray();
    if (! TrackSource::isValidIdentifier (provider) || (limit < 1 || limit > 50)
        || ! items || items->size() > limit) return juce::Result::fail ("Invalid catalogue page or item limit.");
    CatalogPage page;
    page.provider = provider;
    page.action = action;
    if (action != "details")
    {
        if (! v.hasProperty ("nextCursor") || (! v["nextCursor"].isVoid() && ! string (v["nextCursor"], 1024)))
            return juce::Result::fail ("Invalid catalogue continuation cursor.");
        page.nextCursor = v["nextCursor"].toString();
        if (v.hasProperty ("total"))
        {
            const auto total = v["total"];
            if ((! total.isInt() && ! total.isInt64()) || static_cast<juce::int64> (total) < 0)
                return juce::Result::fail ("Invalid catalogue total.");
            page.total = static_cast<juce::int64> (total);
        }
    }
    if (action == "playlist")
    {
        if (! string (v["id"], 256) || ! TrackSource::isValidIdentifier (v["id"].toString())
            || ! string (v["name"], 1024) || (v.hasProperty ("description") && ! string (v["description"], 4096, true))
            || ! optionalUrl (v, "artworkUrl", page.artworkUrl)) return juce::Result::fail ("Invalid catalogue playlist.");
        page.playlistId = v["id"].toString();
        page.name = v["name"].toString();
        page.description = v["description"].toString();
    }
    for (const auto& raw : *items)
        if (auto result = parseTrack (provider, raw, page.items.emplace_back()); result.failed()) return result;
    output = std::move (page);
    return juce::Result::ok();
}

bool OnlineMusicCatalog::supports (const ImportedMusicSource& source, const juce::String& provider, const juce::String& action)
{
    const auto it = source.providers.find (provider);
    return source.enabled && it != source.providers.end() && it->second.actions.contains (action);
}

const ImportedMusicSource* OnlineMusicCatalog::selected (const MusicSourceConfiguration& config, const juce::String& provider, bool playback)
{
    const auto preference = config.preferences.find (provider);
    const auto id = preference == config.preferences.end() ? juce::String {}
        : playback ? preference->second.playback : preference->second.catalog;
    const ImportedMusicSource* match = nullptr;
    for (const auto& source : config.importedSources)
    {
        if (id.isNotEmpty() && source.id != id) continue;
        if (playback ? ! supports (source, provider, "resolve")
                     : ! (supports (source, provider, "search") || supports (source, provider, "playlist")
                         || supports (source, provider, "details"))) continue;
        if (match) return nullptr;
        match = &source;
    }
    return match;
}

const ImportedMusicSource* OnlineMusicCatalog::contentSource (const MusicSourceConfiguration& config, const juce::String& provider,
                                                              const juce::String& action)
{
    for (const auto playback : { false, true })
        if (auto* source = selected (config, provider, playback); source && supports (*source, provider, action)) return source;
    return nullptr;
}

juce::Result OnlineMusicCatalog::page (const ImportedMusicSource& source, const juce::String& provider, const juce::String& action,
    const juce::String& input, const juce::String& cursor, const std::atomic_bool& cancelled, CatalogPage& result) const
{
    if ((action != "search" && action != "playlist") || input.trim().isEmpty() || input.length() > 4096 || cursor.length() > 1024)
        return juce::Result::fail ("Invalid catalogue request.");
    juce::var params (new juce::DynamicObject);
    params.getDynamicObject()->setProperty (action == "search" ? "query" : "input", input);
    if (cursor.isNotEmpty()) params.getDynamicObject()->setProperty ("cursor", cursor);
    params.getDynamicObject()->setProperty ("limit", 50);
    auto reply = runtime.invoke (source, provider, action, params, cancelled);
    if (reply.status.failed()) return reply.status;
    auto status = parsePage (provider, action, reply.value, 50, result);
    if (status.wasOk()) { result.sourceId = source.id; result.digest = source.digest; result.input = input; result.cursor = cursor; }
    return status;
}

juce::Result OnlineMusicCatalog::details (const ImportedMusicSource& source, const juce::String& provider, const juce::StringArray& ids,
    const std::atomic_bool& cancelled, std::vector<CatalogTrack>& tracks) const
{
    if (ids.isEmpty() || ids.size() > 50) return juce::Result::fail ("Request between one and 50 catalogue IDs.");
    for (const auto& id : ids) if (! validItemId (id)) return juce::Result::fail ("Invalid catalogue ID.");
    juce::var params (new juce::DynamicObject);
    params.getDynamicObject()->setProperty ("ids", ids);
    auto reply = runtime.invoke (source, provider, "details", params, cancelled);
    if (reply.status.failed()) return reply.status;
    CatalogPage result;
    if (auto parsed = parsePage (provider, "details", reply.value, ids.size(), result); parsed.failed()) return parsed;
    juce::StringArray seen;
    for (const auto& item : result.items)
    {
        const auto& id = item.track.source.itemId;
        if (! ids.contains (id) || seen.contains (id)) return juce::Result::fail ("Catalogue details returned an unexpected ID.");
        seen.add (id);
    }
    tracks = std::move (result.items);
    return juce::Result::ok();
}

juce::Result OnlineMusicCatalog::prepareInfo (const MusicSourceConfiguration& config, const ImportedMusicSource& source,
    const TrackSource& track, juce::var& info, const std::atomic_bool& cancelled) const
{
    const auto* catalog = selected (config, track.provider, false);
    const bool hasDetails = catalog && supports (*catalog, track.provider, "details");
    if (source.protocol == MusicSourceProtocol::lxDesktop && ! hasDetails)
        return juce::Result::fail ("Choose a catalogue source with details to use this LX source.");
    if (info.isVoid() && hasDetails)
    {
        std::vector<CatalogTrack> fetched;
        if (auto r = details (*catalog, track.provider, { track.itemId }, cancelled, fetched); r.failed()) return r;
        if (! fetched.empty()) info = fetched.front().publicMusicInfo;
    }
    return juce::Result::ok();
}

juce::Result OnlineMusicCatalog::resolve (const MusicSourceConfiguration& config, const TrackSource& track, juce::var info,
    const std::atomic_bool& cancelled, ResolvedMusicResource& resource) const
{
    if (! validItemId (track.itemId)) return juce::Result::fail ("Invalid catalogue track identity.");
    const auto* source = selected (config, track.provider, true);
    if (! source) return juce::Result::fail ("Choose an enabled playback source for " + track.provider + ".");
    if (auto status = prepareInfo (config, *source, track, info, cancelled); status.failed()) return status;
    auto preference = config.preferences.find (track.provider);
    const auto& qualities = source->providers.at (track.provider).qualities;
    const auto quality = preference != config.preferences.end() && qualities.contains (preference->second.quality)
        ? preference->second.quality : qualities.isEmpty() ? juce::String {} : qualities[0];
    auto result = runtime.resolve (*source, track, quality, info, cancelled);
    if (notice && ! cancelled && (result.updateLog.isNotEmpty() || result.updateUrl.isNotEmpty()))
        notice (*source, result.updateLog, result.updateUrl);
    if (result.status.wasOk()) resource = std::move (result.value);
    return result.status;
}

juce::Result OnlineMusicCatalog::content (const MusicSourceConfiguration& config, const TrackSource& track,
    const juce::String& action, juce::var info, const std::atomic_bool& cancelled, juce::var& value) const
{
    auto* source = contentSource (config, track.provider, action);
    if (! source) return juce::Result::fail ("The selected sources do not provide " + action + ".");
    if (auto status = prepareInfo (config, *source, track, info, cancelled); status.failed()) return status;
    juce::var params (new juce::DynamicObject);
    params.getDynamicObject()->setProperty ("id", track.itemId);
    if (! info.isVoid()) params.getDynamicObject()->setProperty ("publicMusicInfo", info);
    auto result = runtime.invoke (*source, track.provider, action, params, cancelled);
    if (notice && ! cancelled && (result.updateLog.isNotEmpty() || result.updateUrl.isNotEmpty()))
        notice (*source, result.updateLog, result.updateUrl);
    if (result.status.failed()) return result.status;
    if (action == "artwork")
    {
        juce::String url;
        if (! optionalUrl (result.value, "url", url) || url.isEmpty()) return juce::Result::fail ("Invalid artwork URL.");
    }
    else if (action == "lyrics")
    {
        if (! string (result.value["lyric"], 512 * 1024)) return juce::Result::fail ("Invalid source lyrics.");
        for (auto key : { "tlyric", "rlyric", "lxlyric" })
            if (result.value.hasProperty (key) && ! string (result.value[key], 512 * 1024, true)) return juce::Result::fail ("Invalid alternate lyrics.");
    }
    value = std::move (result.value);
    return juce::Result::ok();
}
