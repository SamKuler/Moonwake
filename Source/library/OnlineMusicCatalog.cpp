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

bool optionalBoundedInt (const juce::var& record, const juce::Identifier& key, int& target, int maxValue = 100000)
{
    if (! record.hasProperty (key) || record[key].isVoid()) return true;
    const auto& v = record[key];
    if ((! v.isInt() && ! v.isInt64()) || static_cast<juce::int64> (v) < 0 || static_cast<juce::int64> (v) > maxValue)
        return false;
    target = static_cast<int> (static_cast<juce::int64> (v));
    return true;
}

bool optionalArtists (const juce::var& record, const juce::Identifier& key, juce::StringArray& artists)
{
    if (! record.hasProperty (key) || record[key].isVoid()) return true;
    const auto* array = record[key].getArray();
    if (! array || array->size() > 64) return false;
    for (const auto& name : *array)
    {
        if (! string (name, 512)) return false;
        artists.add (name.toString());
    }
    return true;
}

bool optionalEntityRefs (const juce::var& record, const juce::Identifier& key,
                         std::vector<CatalogEntityRef>& refs, int maxNameLength = 512)
{
    if (! record.hasProperty (key) || record[key].isVoid()) return true;
    const auto* array = record[key].getArray();
    if (! array || array->size() > 64) return false;
    for (const auto& entry : *array)
    {
        if (! entry.isObject() || ! entry["id"].isString() || ! OnlineMusicCatalog::validItemId (entry["id"].toString())
            || ! string (entry["name"], maxNameLength))
            return false;
        refs.push_back ({ entry["id"].toString(), entry["name"].toString() });
    }
    return true;
}

bool optionalEntityRef (const juce::var& record, const juce::Identifier& key,
                        std::optional<CatalogEntityRef>& ref, int maxNameLength = 1024)
{
    if (! record.hasProperty (key) || record[key].isVoid()) return true;
    const auto& entry = record[key];
    if (! entry.isObject() || ! entry["id"].isString() || ! OnlineMusicCatalog::validItemId (entry["id"].toString())
        || ! string (entry["name"], maxNameLength))
        return false;
    ref = CatalogEntityRef { entry["id"].toString(), entry["name"].toString() };
    return true;
}

juce::Result parseContinuation (const juce::var& value, juce::String& nextCursor, std::optional<juce::int64>& total)
{
    if (! value.hasProperty ("nextCursor") || (! value["nextCursor"].isVoid() && ! string (value["nextCursor"], 1024)))
        return juce::Result::fail ("Invalid catalogue continuation cursor.");
    nextCursor = value["nextCursor"].toString();
    if (value.hasProperty ("total"))
    {
        const auto count = value["total"];
        if ((! count.isInt() && ! count.isInt64()) || static_cast<juce::int64> (count) < 0)
            return juce::Result::fail ("Invalid catalogue total.");
        total = static_cast<juce::int64> (count);
    }
    return juce::Result::ok();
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
        || ! optionalUrl (v, "artworkUrl", track.artworkUrl) || ! optionalUrl (v, "externalUrl", track.externalUrl)
        || ! optionalEntityRefs (v, "artistRefs", item.artistRefs, 512)
        || ! optionalEntityRef (v, "albumRef", item.albumRef, 1024)
        || ! optionalBoundedInt (v, "trackNumber", track.trackNumber)
        || ! optionalBoundedInt (v, "discNumber", track.discNumber)
        || ! optionalBoundedInt (v, "year", track.year))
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
        if (auto parsed = parseContinuation (v, page.nextCursor, page.total); parsed.failed()) return parsed;
    if (action == "playlist")
    {
        if (! string (v["id"], 256) || ! TrackSource::isValidIdentifier (v["id"].toString())
            || ! string (v["name"], 1024) || (v.hasProperty ("description") && ! string (v["description"], 4096, true))
            || ! optionalUrl (v, "artworkUrl", page.artworkUrl)) return juce::Result::fail ("Invalid catalogue playlist.");
        page.playlistId = v["id"].toString();
        page.entityId = page.playlistId;
        page.name = v["name"].toString();
        page.description = v["description"].toString();
    }
    else if (action == "album")
    {
        if (! v["id"].isString() || ! validItemId (v["id"].toString())
            || ! string (v["name"], 1024)
            || (v.hasProperty ("description") && ! string (v["description"], 4096, true))
            || ! optionalUrl (v, "artworkUrl", page.artworkUrl)
            || ! optionalArtists (v, "artists", page.artists)
            || ! optionalEntityRefs (v, "artistRefs", page.artistRefs, 512)
            || ! optionalBoundedInt (v, "year", page.year))
            return juce::Result::fail ("Invalid catalogue album.");
        page.entityId = v["id"].toString();
        page.name = v["name"].toString();
        page.description = v["description"].toString();
    }
    else if (action == "artist")
    {
        if (! v["id"].isString() || ! validItemId (v["id"].toString())
            || ! string (v["name"], 1024)
            || (v.hasProperty ("description") && ! string (v["description"], 4096, true))
            || ! optionalUrl (v, "artworkUrl", page.artworkUrl))
            return juce::Result::fail ("Invalid catalogue artist.");
        page.entityId = v["id"].toString();
        page.name = v["name"].toString();
        page.description = v["description"].toString();
    }
    for (const auto& raw : *items)
        if (auto result = parseTrack (provider, raw, page.items.emplace_back()); result.failed()) return result;
    output = std::move (page);
    return juce::Result::ok();
}

juce::Result OnlineMusicCatalog::parseArtistAlbums (const juce::String& provider, const juce::var& value,
                                                    int limit, CatalogArtistAlbumsPage& output)
{
    const auto* items = value["items"].getArray();
    if (! TrackSource::isValidIdentifier (provider) || limit < 1 || limit > 50 || ! items || items->size() > limit)
        return juce::Result::fail ("Invalid catalogue artist albums page or item limit.");
    CatalogArtistAlbumsPage page;
    page.provider = provider;
    if (auto parsed = parseContinuation (value, page.nextCursor, page.total); parsed.failed()) return parsed;
    if (! value["id"].isString() || ! validItemId (value["id"].toString())
        || ! string (value["name"], 1024)
        || (value.hasProperty ("description") && ! string (value["description"], 4096, true))
        || ! optionalUrl (value, "artworkUrl", page.artworkUrl))
        return juce::Result::fail ("Invalid catalogue artist metadata.");
    page.artistId = value["id"].toString();
    page.name = value["name"].toString();
    page.description = value["description"].toString();
    juce::StringArray ids;
    for (const auto& item : *items)
    {
        CatalogAlbumSummary album;
        if (! item["id"].isString() || ! validItemId (item["id"].toString())
            || ! string (item["name"], 1024)
            || ! optionalArtists (item, "artists", album.artists)
            || ! optionalBoundedInt (item, "year", album.year)
            || (item.hasProperty ("description") && ! string (item["description"], 4096, true))
            || ! optionalUrl (item, "artworkUrl", album.artworkUrl))
            return juce::Result::fail ("Invalid catalogue album metadata.");
        if (item.hasProperty ("trackCount") && ! item["trackCount"].isVoid())
        {
            const auto& count = item["trackCount"];
            if ((! count.isInt() && ! count.isInt64()) || static_cast<juce::int64> (count) < 0)
                return juce::Result::fail ("Invalid catalogue album metadata.");
            album.trackCount = static_cast<juce::int64> (count);
        }
        album.id = item["id"].toString();
        if (ids.contains (album.id)) return juce::Result::fail ("Catalogue returned a repeated album ID.");
        ids.add (album.id);
        album.name = item["name"].toString();
        album.description = item["description"].toString();
        page.items.push_back (std::move (album));
    }
    output = std::move (page);
    return juce::Result::ok();
}

juce::Result OnlineMusicCatalog::parseCollections (const juce::String& provider, const juce::var& value,
                                                     int limit, CatalogCollectionPage& output)
{
    const auto* items = value["items"].getArray();
    if (! TrackSource::isValidIdentifier (provider) || limit < 1 || limit > 50 || ! items || items->size() > limit)
        return juce::Result::fail ("Invalid catalogue collection page or item limit.");
    CatalogCollectionPage page;
    page.provider = provider;
    if (auto parsed = parseContinuation (value, page.nextCursor, page.total); parsed.failed()) return parsed;
    juce::StringArray ids;
    for (const auto& item : *items)
    {
        CatalogCollection collection;
        if (! string (item["id"], 256) || ! TrackSource::isValidIdentifier (item["id"].toString())
            || ! string (item["name"], 1024) || ! item["kind"].isString()
            || (item["kind"].toString() != "chart" && item["kind"].toString() != "playlist" && item["kind"].toString() != "newRelease")
            || (item.hasProperty ("category") && ! string (item["category"], 128))
            || (item.hasProperty ("description") && ! string (item["description"], 4096, true))
            || ! optionalUrl (item, "artworkUrl", collection.artworkUrl))
            return juce::Result::fail ("Invalid catalogue collection metadata.");
        collection.id = item["id"].toString();
        if (ids.contains (collection.id)) return juce::Result::fail ("Catalogue returned a repeated collection ID.");
        ids.add (collection.id);
        collection.name = item["name"].toString();
        collection.kind = item["kind"].toString();
        collection.category = item["category"].toString();
        collection.description = item["description"].toString();
        page.items.push_back (std::move (collection));
    }
    output = std::move (page);
    return juce::Result::ok();
}

juce::Result OnlineMusicCatalog::collections (const ImportedMusicSource& source, const juce::String& provider,
    const juce::String& cursor, const std::atomic_bool& cancelled, CatalogCollectionPage& result) const
{
    if (cursor.length() > 1024 || ! supports (source, provider, "playlist"))
        return juce::Result::fail ("Collection browsing requires playlist access and a valid cursor.");
    juce::var params (new juce::DynamicObject);
    params.getDynamicObject()->setProperty ("limit", 50);
    if (cursor.isNotEmpty()) params.getDynamicObject()->setProperty ("cursor", cursor);
    auto reply = runtime.invoke (source, provider, "collections", params, cancelled);
    if (reply.status.failed()) return reply.status;
    auto status = parseCollections (provider, reply.value, 50, result);
    if (status.wasOk()) { result.sourceId = source.id; result.digest = source.digest; result.cursor = cursor; }
    return status;
}

juce::Result OnlineMusicCatalog::artistAlbums (const ImportedMusicSource& source, const juce::String& provider,
    const juce::String& artistId, const juce::String& cursor, const std::atomic_bool& cancelled, CatalogArtistAlbumsPage& result) const
{
    if (! validItemId (artistId) || cursor.length() > 1024 || ! supports (source, provider, "artist"))
        return juce::Result::fail ("Artist album browsing requires artist access and a valid ID and cursor.");
    juce::var params (new juce::DynamicObject);
    params.getDynamicObject()->setProperty ("id", artistId);
    params.getDynamicObject()->setProperty ("section", "albums");
    params.getDynamicObject()->setProperty ("limit", 50);
    if (cursor.isNotEmpty()) params.getDynamicObject()->setProperty ("cursor", cursor);
    auto reply = runtime.invoke (source, provider, "artist", params, cancelled);
    if (reply.status.failed()) return reply.status;
    CatalogArtistAlbumsPage parsed;
    auto status = parseArtistAlbums (provider, reply.value, 50, parsed);
    if (status.failed()) return status;
    if (parsed.artistId != artistId)
        return juce::Result::fail ("Catalogue returned a mismatched artist ID.");
    parsed.sourceId = source.id;
    parsed.digest = source.digest;
    parsed.cursor = cursor;
    result = std::move (parsed);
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
                         || supports (source, provider, "details") || supports (source, provider, "artist")
                         || supports (source, provider, "album"))) continue;
        if (match) return nullptr;
        match = &source;
    }
    return match;
}

const ImportedMusicSource* OnlineMusicCatalog::contentSource (const MusicSourceConfiguration& config, const juce::String& provider,
                                                              const juce::String& action)
{
    if (action == "lyrics")
    {
        const auto choice = config.preferences.find (provider);
        if (choice != config.preferences.end() && choice->second.lyrics.isNotEmpty())
        {
            for (const auto& source : config.importedSources)
                if (source.id == choice->second.lyrics && supports (source, provider, action)) return &source;
            return nullptr;
        }
    }
    for (const auto playback : { false, true })
        if (auto* source = selected (config, provider, playback); source && supports (*source, provider, action)) return source;
    if (action == "lyrics")
    {
        const ImportedMusicSource* candidate = nullptr;
        for (const auto& source : config.importedSources)
            if (supports (source, provider, action))
            {
                if (candidate) return nullptr;
                candidate = &source;
            }
        return candidate;
    }
    return nullptr;
}

juce::Result OnlineMusicCatalog::page (const ImportedMusicSource& source, const juce::String& provider, const juce::String& action,
    const juce::String& input, const juce::String& cursor, const std::atomic_bool& cancelled, CatalogPage& result) const
{
    const bool entityAction = action == "album" || action == "artist";
    if ((action != "search" && action != "playlist" && ! entityAction)
        || input.trim().isEmpty() || input.length() > 4096 || cursor.length() > 1024
        || (entityAction && ! validItemId (input)))
        return juce::Result::fail ("Invalid catalogue request.");
    juce::var params (new juce::DynamicObject);
    if (action == "search") params.getDynamicObject()->setProperty ("query", input);
    else if (action == "playlist") params.getDynamicObject()->setProperty ("input", input);
    else
    {
        params.getDynamicObject()->setProperty ("id", input);
        if (action == "artist") params.getDynamicObject()->setProperty ("section", "tracks");
    }
    if (cursor.isNotEmpty()) params.getDynamicObject()->setProperty ("cursor", cursor);
    params.getDynamicObject()->setProperty ("limit", 50);
    auto reply = runtime.invoke (source, provider, action, params, cancelled);
    if (reply.status.failed()) return reply.status;
    CatalogPage parsed;
    auto status = parsePage (provider, action, reply.value, 50, parsed);
    if (status.failed()) return status;
    if (entityAction && parsed.entityId != input)
        return juce::Result::fail ("Catalogue returned a mismatched " + action + " ID.");
    parsed.sourceId = source.id;
    parsed.digest = source.digest;
    parsed.input = input;
    parsed.cursor = cursor;
    result = std::move (parsed);
    return juce::Result::ok();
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
    if (result.status.wasOk())
    {
        resource = std::move (result.value);
        resource.cacheScope = source->id + "\n" + source->digest + "\n" + quality
            + "\nhttp=" + (source->allowInsecureHttp ? "1" : "0");
    }
    return result.status;
}

juce::Result OnlineMusicCatalog::content (const MusicSourceConfiguration& config, const TrackSource& track,
    const juce::String& action, juce::var info, const std::atomic_bool& cancelled, juce::var& value) const
{
    auto* source = contentSource (config, track.provider, action);
    if (! source)
    {
        value = juce::var {};
        return action == "artwork" ? juce::Result::ok()
                                   : juce::Result::fail ("The selected sources do not provide " + action + ".");
    }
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
        if (! result.value.isObject() && ! result.value.isVoid())
            return juce::Result::fail ("Invalid artwork response.");
        const auto& field = result.value["url"];
        juce::String url;
        if (! field.isVoid() && ! (field.isString() && field.toString().isEmpty())
            && ! optionalUrl (result.value, "url", url))
            return juce::Result::fail ("Invalid artwork URL.");
    }
    else if (action == "lyrics")
    {
        if (! string (result.value["lyric"], 512 * 1024, true)) return juce::Result::fail ("Invalid source lyrics.");
        bool readable = result.value["lyric"].toString().trim().isNotEmpty();
        for (auto key : { "tlyric", "rlyric", "lxlyric" })
        {
            if (result.value[key].isVoid()) continue;
            if (! string (result.value[key], 512 * 1024, true)) return juce::Result::fail ("Invalid alternate lyrics.");
            readable = readable || result.value[key].toString().trim().isNotEmpty();
        }
        if (! readable) return juce::Result::fail ("The source returned empty lyrics.");
    }
    value = std::move (result.value);
    return juce::Result::ok();
}
