#include "OnlineMusicCatalog.h"
#include "sources/SourceScriptLimits.h"
#include "sources/SourceScriptResult.h"

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <variant>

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

bool summaryFields (const juce::var& item, CatalogAlbumSummary& summary)
{
    if (! item["id"].isString() || ! OnlineMusicCatalog::validItemId (item["id"].toString())
        || ! string (item["name"], 1024) || ! optionalArtists (item, "artists", summary.artists)
        || ! optionalBoundedInt (item, "year", summary.year) || ! optionalUrl (item, "artworkUrl", summary.artworkUrl))
        return false;
    summary.id = item["id"].toString();
    summary.name = item["name"].toString();
    return true;
}

bool searchResults (const juce::var& value, const juce::Identifier& key, int limit,
                    std::vector<CatalogAlbumSummary>& results, bool& provided)
{
    provided = value.hasProperty (key);
    if (! provided) return true;
    const auto* items = value[key].getArray();
    if (! items || items->size() > limit) return false;
    juce::StringArray ids;
    for (const auto& item : *items)
    {
        CatalogAlbumSummary summary;
        if (! summaryFields (item, summary)
            || (summary.artworkUrl.isNotEmpty() && ! summary.artworkUrl.startsWithIgnoreCase ("https://")))
            return false;
        if (ids.addIfNotAlreadyThere (summary.id)) results.push_back (std::move (summary));
    }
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
        if (! v["publicMusicInfo"].isObject())
            return juce::Result::fail ("Invalid or oversized public music metadata.");
        item.publicInfoBytes = juce::JSON::toString (v["publicMusicInfo"], true).getNumBytesAsUTF8();
        if (item.publicInfoBytes > 128 * 1024)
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

// All copies of a catalogue share public metadata. Account operations, audio URLs
// and user credentials have their own lifetimes and never enter this cache.
struct OnlineMusicCatalog::Requests
{
    using Clock = std::chrono::steady_clock;
    using Scope = std::pair<juce::String, juce::String>;
    using Value = std::variant<CatalogPage, CatalogCollectionPage, CatalogArtistAlbumsPage, std::vector<CatalogTrack>>;
    struct Key
    {
        Scope scope;
        juce::String digest, action, params;
        bool allowHttp;
        bool operator== (const Key&) const = default;
    };
    struct Entry
    {
        explicit Entry (Key k) : key (std::move (k)) {}
        Key key;
        Value value;
        juce::Result status = juce::Result::ok();
        size_t bytes = 0;
        Clock::time_point expires;
        bool complete = false, discarded = false;
        std::optional<std::atomic_bool> searchInterrupted;
    };
    struct Gate
    {
        std::shared_ptr<Entry> active;
        Clock::time_point nextStart, blockedUntil;
    };

    std::mutex mutex;
    std::condition_variable changed;
    std::map<Scope, Gate> gates;
    std::vector<std::shared_ptr<Entry>> recent;
    static constexpr size_t maxEntries = 128, maxBytes = 8 * 1024 * 1024;

    void invalidate (const juce::String& source, const juce::String& provider)
    {
        const auto match = [&] (const Scope& scope)
        {
            return scope.first == source && (provider.isEmpty() || scope.second == provider);
        };
        const std::lock_guard lock (mutex);
        std::erase_if (recent, [&] (const auto& item) { return match (item->key.scope); });
        for (auto& [scope, gate] : gates)
            if (match (scope) && gate.active) gate.active->discarded = true;
    }

    template <typename T, typename Parse>
    juce::Result read (const MusicSourceRuntime& runner, const ImportedMusicSource& source, const juce::String& provider,
                       const juce::String& action, const juce::var& params, const std::atomic_bool& cancel,
                       T& output, Parse parse, MusicSourceRuntime::SearchDeadline searchDeadline = {},
                       DetailPurpose purpose = DetailPurpose::catalogue)
    {
        using namespace std::chrono;
        if (! OnlineMusicCatalog::supports (source, provider, action) || source.digest.isEmpty())
            return juce::Result::fail ("Choose an enabled source with the requested catalogue action.");
        const Key key { { source.id, provider }, source.digest, action, juce::JSON::toString (params, true), source.allowInsecureHttp };
        const auto cancelled = [] { return juce::Result::fail ("Catalogue request cancelled."); };
        const auto timedOut = [] { return juce::Result::fail ("Search timed out. Try again."); };
        const auto deadline = searchDeadline.value_or (Clock::now() + seconds (sourceScriptLimits::seconds));
        std::shared_ptr<Entry> entry;
        const auto deliver = [&]
        {
            if (cancel) return cancelled();
            if (searchDeadline && Clock::now() >= deadline) return timedOut();
            if (entry->status.wasOk())
            {
                output = std::get<T> (entry->value);
                // A caller may edit a publicMusicInfo object. Keep cached responses immutable.
                if constexpr (std::is_same_v<T, CatalogPage>)
                    for (auto& item : output.items) item.publicMusicInfo = item.publicMusicInfo.clone();
                else if constexpr (std::is_same_v<T, std::vector<CatalogTrack>>)
                    for (auto& item : output) item.publicMusicInfo = item.publicMusicInfo.clone();
            }
            return entry->status;
        };
        std::unique_lock lock (mutex);
        for (;;)
        {
            if (cancel) return cancelled();
            const auto now = Clock::now();
            if (now >= deadline) return searchDeadline ? timedOut() : juce::Result::fail ("The catalogue is busy. Try again shortly.");
            std::erase_if (recent, [now] (const auto& item) { return item->expires <= now; });
            const auto hit = std::find_if (recent.begin(), recent.end(), [&] (const auto& item) { return item->key == key; });
            if (hit != recent.end())
            {
                entry = *hit;
                std::rotate (hit, hit + 1, recent.end());
                lock.unlock();
                return deliver();
            }
            std::erase_if (gates, [now] (const auto& pair)
            {
                const auto& gate = pair.second;
                return ! gate.active && gate.nextStart <= now && gate.blockedUntil <= now;
            });
            auto& gate = gates[key.scope];
            if (gate.blockedUntil > now)
                return juce::Result::fail ("Catalogue requests paused. Try again in "
                    + juce::String (static_cast<int> (ceil<seconds> (gate.blockedUntil - now).count())) + " s.");
            if (! gate.active && gate.nextStart <= now)
            {
                entry = gate.active = std::make_shared<Entry> (key);
                if (searchDeadline) entry->searchInterrupted.emplace (false);
                gate.nextStart = now + milliseconds (250);
                break;
            }
            // A provider serialises its requests before they reach the shared helper pool.
            if (purpose == DetailPurpose::playback && gate.active && gate.active->searchInterrupted)
                *gate.active->searchInterrupted = true;
            if (gate.active && gate.active->key == key && ! gate.active->discarded)
            {
                entry = gate.active;
                while (! entry->complete && ! cancel && Clock::now() < deadline)
                    changed.wait_for (lock, milliseconds (15));
                if (entry->complete && ! entry->discarded)
                {
                    lock.unlock();
                    return deliver();
                }
            }
            else changed.wait_for (lock, milliseconds (15));
        }
        lock.unlock();
        sourceScriptResult::Job job { cancel };
        job.playback = purpose == DetailPurpose::playback;
        if (searchDeadline)
        {
            job.deadline = std::min (job.deadline, *searchDeadline);
            job.searchInterrupted = &*entry->searchInterrupted;
        }
        auto reply = runner.invoke (source, provider, action, params, job);
        entry->status = reply.status;
        if (reply.status.wasOk())
            entry->status = parse (reply.value, entry->value.emplace<T>());
        lock.lock();
        auto& gate = gates.at (key.scope);
        gate.active.reset();
        const auto now = Clock::now();
        if (reply.retryAfterSeconds > 0) gate.blockedUntil = now + seconds (reply.retryAfterSeconds);
        entry->complete = true;
        // A coalesced foreground request retains its own budget if the search
        // timed out or yielded its helper to playback.
        if (cancel || (searchDeadline && (now >= deadline || entry->status.failed()))) entry->discarded = true;
        // A partial details response is useful to its caller, but a later retry may recover missing IDs.
        bool complete = true;
        if constexpr (std::is_same_v<T, std::vector<CatalogTrack>>)
            if (entry->status.wasOk())
                complete = static_cast<int> (std::get<T> (entry->value).size()) == params["ids"].size();
        if (! entry->discarded && entry->status.wasOk() && complete && reply.responseBytes > 0)
        {
            entry->bytes = reply.responseBytes + key.params.getNumBytesAsUTF8();
            entry->expires = now + minutes (2);
            recent.push_back (entry);
            size_t used = 0;
            for (const auto& cached : recent) used += cached->bytes;
            while (recent.size() > maxEntries || used > maxBytes)
            {
                used -= recent.front()->bytes;
                recent.erase (recent.begin());
            }
        }
        lock.unlock();
        changed.notify_all();
        return deliver();
    }
};

OnlineMusicCatalog::OnlineMusicCatalog (MusicSourceRuntime r, Notice n)
    : runtime (std::move (r)), notice (std::move (n)), requests (std::make_shared<Requests>()) {}

void OnlineMusicCatalog::invalidate (const juce::String& sourceId, const juce::String& provider) const
{
    requests->invalidate (sourceId, provider);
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
    if (action == "search"
        && (! searchResults (v, "artistResults", limit, page.artistResults, page.artistResultsProvided)
            || ! searchResults (v, "albumResults", limit, page.albumResults, page.albumResultsProvided)))
        return juce::Result::fail ("Invalid catalogue artist or album search results.");
    if (action == "search" && v.hasProperty ("searchScope"))
    {
        const auto scope = v["searchScope"].toString();
        if (scope == "suggestions") page.searchScope = CatalogPage::SearchScope::suggestions;
        else if (scope == "artist") page.searchScope = CatalogPage::SearchScope::artist;
        else if (scope == "album") page.searchScope = CatalogPage::SearchScope::album;
        else return juce::Result::fail ("Invalid catalogue search scope.");
    }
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
        if (! summaryFields (item, album)
            || (item.hasProperty ("description") && ! string (item["description"], 4096, true)))
            return juce::Result::fail ("Invalid catalogue album metadata.");
        if (item.hasProperty ("trackCount") && ! item["trackCount"].isVoid())
        {
            const auto& count = item["trackCount"];
            if ((! count.isInt() && ! count.isInt64()) || static_cast<juce::int64> (count) < 0)
                return juce::Result::fail ("Invalid catalogue album metadata.");
            album.trackCount = static_cast<juce::int64> (count);
        }
        if (ids.contains (album.id)) return juce::Result::fail ("Catalogue returned a repeated album ID.");
        ids.add (album.id);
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
    return requests->read (runtime, source, provider, "collections", params, cancelled, result,
        [&] (const juce::var& value, CatalogCollectionPage& parsed)
        {
            auto status = parseCollections (provider, value, 50, parsed);
            if (status.failed()) return status;
            parsed.sourceId = source.id; parsed.digest = source.digest; parsed.cursor = cursor;
            return juce::Result::ok();
        });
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
    return requests->read (runtime, source, provider, "artist", params, cancelled, result,
        [&] (const juce::var& value, CatalogArtistAlbumsPage& parsed)
        {
            auto status = parseArtistAlbums (provider, value, 50, parsed);
            if (status.failed()) return status;
            if (parsed.artistId != artistId)
                return juce::Result::fail ("Catalogue returned a mismatched artist ID.");
            parsed.sourceId = source.id;
            parsed.digest = source.digest;
            parsed.cursor = cursor;
            return juce::Result::ok();
        });
}

bool OnlineMusicCatalog::supports (const ImportedMusicSource& source, const juce::String& provider, const juce::String& action)
{
    const auto it = source.providers.find (provider);
    return source.enabled && it != source.providers.end() && it->second.actions.contains (action);
}

bool OnlineMusicCatalog::supportsCatalogue (const ImportedMusicSource& source, const juce::String& provider)
{
    const auto it = source.providers.find (provider);
    if (! source.enabled || it == source.providers.end()) return false;
    const auto& actions = it->second.actions;
    return actions.contains ("search") || actions.contains ("playlist") || actions.contains ("details")
        || actions.contains ("artist") || actions.contains ("album");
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
        if (playback ? ! supports (source, provider, "resolve") : ! supportsCatalogue (source, provider)) continue;
        if (match) return nullptr;
        match = &source;
    }
    return match;
}

std::vector<const ImportedMusicSource*> OnlineMusicCatalog::playbackSources (const MusicSourceConfiguration& config,
                                                                            const juce::String& provider)
{
    const auto* catalogue = selected (config, provider, false);
    const bool hasDetails = catalogue && supports (*catalogue, provider, "details");
    const auto preference = config.preferences.find (provider);
    std::vector<const ImportedMusicSource*> result;
    for (const auto& source : config.importedSources)
    {
        if (! supports (source, provider, "resolve")
            || (source.protocol == MusicSourceProtocol::lxDesktop && ! hasDetails)) continue;
        if (preference != config.preferences.end() && source.id == preference->second.playback)
            result.insert (result.begin(), &source);
        else result.push_back (&source);
    }
    return result;
}

juce::String OnlineMusicCatalog::playbackQuality (const MusicSourceConfiguration& config, const juce::String& provider,
                                                 const ImportedMusicSource& source)
{
    const auto preference = config.preferences.find (provider);
    const auto& qualities = source.providers.at (provider).qualities;
    return preference != config.preferences.end() && qualities.contains (preference->second.quality)
        ? preference->second.quality : qualities.isEmpty() ? juce::String {} : qualities[0];
}

bool OnlineMusicCatalog::canPlay (const MusicSourceConfiguration& config, const juce::String& provider)
{
    return ! playbackSources (config, provider).empty();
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
    const juce::String& input, const juce::String& cursor, const std::atomic_bool& cancelled, CatalogPage& result, int searchGroup,
    MusicSourceRuntime::SearchDeadline searchDeadline) const
{
    const bool entityAction = action == "album" || action == "artist";
    if ((action != "search" && action != "playlist" && ! entityAction)
        || input.trim().isEmpty() || input.length() > 4096 || cursor.length() > 1024
        || (entityAction && ! validItemId (input)))
        return juce::Result::fail ("Invalid catalogue request.");
    juce::var params (new juce::DynamicObject);
    if (action == "search")
    {
        constexpr const char* types[] { "all", "songs", "artists", "albums" };
        if (! juce::isPositiveAndBelow (searchGroup, 4)) return juce::Result::fail ("Invalid catalogue search type.");
        params.getDynamicObject()->setProperty ("query", input);
        params.getDynamicObject()->setProperty ("type", types[searchGroup]);
    }
    else if (action == "playlist") params.getDynamicObject()->setProperty ("input", input);
    else
    {
        params.getDynamicObject()->setProperty ("id", input);
        if (action == "artist") params.getDynamicObject()->setProperty ("section", "tracks");
    }
    if (cursor.isNotEmpty()) params.getDynamicObject()->setProperty ("cursor", cursor);
    params.getDynamicObject()->setProperty ("limit", 50);
    return requests->read (runtime, source, provider, action, params, cancelled, result,
        [&] (const juce::var& value, CatalogPage& parsed)
        {
            auto status = parsePage (provider, action, value, 50, parsed);
            if (status.failed()) return status;
            if (entityAction && parsed.entityId != input)
                return juce::Result::fail ("Catalogue returned a mismatched " + action + " ID.");
            parsed.sourceId = source.id;
            parsed.digest = source.digest;
            parsed.input = input;
            parsed.cursor = cursor;
            if (action == "search") parsed.searchGroup = searchGroup;
            if (action == "playlist" && cursor.isEmpty() && value.hasProperty ("orderedTrackIds")
                && supports (source, provider, "details"))
            {
                const auto* raw = value["orderedTrackIds"].getArray();
                const auto count = static_cast<int> (parsed.items.size());
                if (! raw || raw->size() > 10000 || count > raw->size() || (parsed.total && *parsed.total != raw->size())
                    || (count < raw->size() && count == 0))
                    return juce::Result::fail ("The playlist track order is incomplete.");
                auto order = std::make_shared<juce::StringArray>();
                for (const auto& rawId : *raw)
                {
                    const auto id = rawId.toString();
                    if (! rawId.isString() || ! validItemId (id)
                        || (order->size() < count && parsed.items[static_cast<size_t> (order->size())].track.source.itemId != id))
                        return juce::Result::fail ("The playlist track order does not match its songs.");
                    order->add (id);
                }
                parsed.total = order->size();
                parsed.nextCursor = count < order->size() ? juce::String (count) : juce::String {};
                parsed.orderedTrackIds = std::move (order);
            }
            return juce::Result::ok();
        }, searchDeadline);
}

juce::Result OnlineMusicCatalog::details (const ImportedMusicSource& source, const juce::String& provider, const juce::StringArray& ids,
    const std::atomic_bool& cancelled, std::vector<CatalogTrack>& tracks, DetailPurpose purpose) const
{
    if (ids.isEmpty() || ids.size() > 50) return juce::Result::fail ("Request between one and 50 catalogue IDs.");
    for (const auto& id : ids) if (! validItemId (id)) return juce::Result::fail ("Invalid catalogue ID.");
    juce::var params (new juce::DynamicObject);
    params.getDynamicObject()->setProperty ("ids", ids);
    return requests->read (runtime, source, provider, "details", params, cancelled, tracks,
        [&] (const juce::var& value, std::vector<CatalogTrack>& parsed)
        {
            CatalogPage result;
            if (auto status = parsePage (provider, "details", value, ids.size(), result); status.failed()) return status;
            juce::StringArray seen;
            for (const auto& item : result.items)
            {
                const auto& id = item.track.source.itemId;
                if (! ids.contains (id) || seen.contains (id)) return juce::Result::fail ("Catalogue details returned an unexpected ID.");
                seen.add (id);
            }
            parsed = std::move (result.items);
            return juce::Result::ok();
        }, {}, purpose);
}

juce::Result OnlineMusicCatalog::playlistTracks (const ImportedMusicSource& source, const juce::String& provider,
    const juce::StringArray& order, int offset, const std::atomic_bool& cancelled, CatalogPage& page) const
{
    const auto end = juce::jmin (offset + 50, order.size());
    juce::StringArray ids;
    for (int i = offset; i < end; ++i) ids.addIfNotAlreadyThere (order[i]);
    std::vector<CatalogTrack> fetched;
    if (auto status = details (source, provider, ids, cancelled, fetched); status.failed()) return status;
    page.items.reserve (static_cast<size_t> (end - offset));
    for (int i = offset; i < end; ++i)
    {
        auto found = std::find_if (fetched.begin(), fetched.end(),
            [&] (const auto& entry) { return entry.track.source.itemId == order[i]; });
        if (found == fetched.end())
            return juce::Result::fail ("Missing catalogue details for playlist track " + juce::String (i + 1) + ".");
        page.items.push_back (*found);
    }
    page.total = order.size();
    if (end < order.size()) page.nextCursor = juce::String (end);
    return juce::Result::ok();
}

juce::Result OnlineMusicCatalog::prepareInfo (const MusicSourceConfiguration& config, const ImportedMusicSource& source,
    const TrackSource& track, juce::var& info, const std::atomic_bool& cancelled, DetailPurpose purpose) const
{
    const auto* catalog = selected (config, track.provider, false);
    const bool hasDetails = catalog && supports (*catalog, track.provider, "details");
    if (source.protocol == MusicSourceProtocol::lxDesktop && ! hasDetails)
        return juce::Result::fail ("Choose a catalogue source with details to use this LX source.");
    if (info.isVoid() && hasDetails)
    {
        std::vector<CatalogTrack> fetched;
        if (auto r = details (*catalog, track.provider, { track.itemId }, cancelled, fetched, purpose); r.failed()) return r;
        if (! fetched.empty()) info = fetched.front().publicMusicInfo;
    }
    return juce::Result::ok();
}

juce::Result OnlineMusicCatalog::resolve (const MusicSourceConfiguration& config, const TrackSource& track, juce::var info,
    const std::atomic_bool& cancelled, ResolvedMusicResource& resource, const ImportedMusicSource* source) const
{
    if (! validItemId (track.itemId)) return juce::Result::fail ("Invalid catalogue track identity.");
    if (! source)
    {
        const auto candidates = playbackSources (config, track.provider);
        if (candidates.empty()) return juce::Result::fail ("Choose an enabled playback source for " + track.provider + ".");
        source = candidates.front();
    }
    // Moonwake resolvers also accept a stable ID alone. LX requires the catalogue object.
    const auto metadata = prepareInfo (config, *source, track, info, cancelled, DetailPurpose::playback);
    if (metadata.failed() && (cancelled || source->protocol == MusicSourceProtocol::lxDesktop))
        return metadata;
    const auto quality = playbackQuality (config, track.provider, *source);
    auto result = runtime.resolve (*source, track, quality, info, cancelled);
    if (notice && ! cancelled && (result.updateLog.isNotEmpty() || result.updateUrl.isNotEmpty()))
        notice (*source, result.updateLog, result.updateUrl);
    if (result.status.wasOk())
    {
        resource = std::move (result.value);
        resource.cacheScope = source->id + "\n" + source->digest + "\n" + quality
            + "\nhttp=" + (source->allowInsecureHttp ? "1" : "0");
    }
    if (result.status.failed() && metadata.failed() && ! cancelled)
        return juce::Result::fail ("Playback source: " + result.status.getErrorMessage()
                                   + "\nCatalogue details: " + metadata.getErrorMessage());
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
    if (auto status = prepareInfo (config, *source, track, info, cancelled, DetailPurpose::catalogue); status.failed()) return status;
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
