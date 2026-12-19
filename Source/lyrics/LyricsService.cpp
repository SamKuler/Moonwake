#include "LyricsService.h"
#include "LyricsRecordingMatch.h"
#include "app/ProductIdentity.h"
#include "library/TrackTagReader.h"

#include <juce_cryptography/juce_cryptography.h>
#include <juce_events/juce_events.h>
#include <array>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace
{
constexpr int maximumLyricsBytes = 1024 * 1024;
constexpr int maximumResponseBytes = 2 * maximumLyricsBytes;
// Four bounded streams plus JSON escaping and cache metadata.
constexpr int maximumStoredBytes = 24 * maximumLyricsBytes + 4096;
constexpr int networkTimeoutMs = 8000;
constexpr auto lrclibOverride = "lrclib";
using State = LyricsLoadResult::State;

LyricsService::Lookup lookupForTrack (const TrackItem& track,
                                      LyricsService::Lookup kind = LyricsService::Lookup::catalogue)
{
    return track.fileIdentity.startsWith ("system:") ? LyricsService::Lookup::externalMedia : kind;
}

bool hasText (const LyricsBundle& bundle)
{
    return bundle.lyric.containsNonWhitespaceChars() || bundle.lxlyric.containsNonWhitespaceChars()
        || bundle.tlyric.containsNonWhitespaceChars() || bundle.rlyric.containsNonWhitespaceChars();
}

juce::Result readText (const juce::File& file, juce::String& text, int maximumBytes)
{
    juce::FileInputStream input (file);
    if (! input.openedOk()) return juce::Result::fail ("Could not read " + file.getFileName() + ".");
    if (input.getTotalLength() > maximumBytes) return juce::Result::fail ("Lyrics file exceeds the size limit.");
    juce::MemoryBlock bytes;
    input.readIntoMemoryBlock (bytes, maximumBytes + 1);
    if (input.getStatus().failed() || bytes.getSize() != static_cast<size_t> (input.getTotalLength()))
        return juce::Result::fail ("The lyrics file could not be read completely.");
    if (bytes.getSize() > static_cast<size_t> (maximumBytes))
        return juce::Result::fail ("Lyrics file exceeds the size limit.");
    const auto* data = static_cast<const char*> (bytes.getData());
    const auto count = static_cast<int> (bytes.getSize());
    // UTF-16 with a BOM is accepted by JUCE's text decoder; other input must be UTF-8.
    const auto* unsignedData = static_cast<const unsigned char*> (bytes.getData());
    const bool utf16 = count >= 2 && ((unsignedData[0] == 0xff && unsignedData[1] == 0xfe)
                                    || (unsignedData[0] == 0xfe && unsignedData[1] == 0xff));
    if ((utf16 && count % 2 != 0) || (! utf16 && ! juce::CharPointer_UTF8::isValidString (data, count)))
        return juce::Result::fail ("Lyrics must use UTF-8 or UTF-16 text encoding.");
    text = juce::String::createStringFromData (data, count);
    return juce::Result::ok();
}

juce::Result writeJson (const juce::File& file, const juce::var& value)
{
    const auto created = file.getParentDirectory().createDirectory();
    if (created.failed()) return created;
    juce::TemporaryFile temporary (file);
    {
        juce::FileOutputStream output (temporary.getFile());
        const auto text = juce::JSON::toString (value);
        if (! output.openedOk() || ! output.write (text.toRawUTF8(), text.getNumBytesAsUTF8()))
            return juce::Result::fail ("Could not save lyrics: " + output.getStatus().getErrorMessage());
        output.flush();
        if (output.getStatus().failed()) return output.getStatus();
    } // Close the file before replacing it; Windows does not allow renaming this open handle.
    if (! temporary.overwriteTargetFileWithTemporary())
        return juce::Result::fail ("Could not replace the saved lyrics file.");
    return juce::Result::ok();
}

using LyricsRecordingMatch::normalised;

bool matchesRecording (const LyricsSearchResult& candidate, const TrackItem& track)
{
    return LyricsRecordingMatch::matches (candidate.title, candidate.artist, candidate.album, candidate.durationSeconds,
                                         track.title, track.artist, track.album, track.durationSeconds);
}

std::vector<juce::URL> searchUrls (const TrackItem& track)
{
    const auto base = juce::URL ("https://lrclib.net/api/search").withParameter ("track_name", track.title);
    std::vector<juce::URL> urls { base.withParameter ("artist_name", track.artist) };
    const auto credits = LyricsRecordingMatch::artistCredits (track.artist);
    if (credits.size() > 1) urls.push_back (base.withParameter ("artist_name", credits[0]));
    urls.push_back (base);
    const auto core = LyricsRecordingMatch::coreTitle (track.title);
    if (core != track.title)
    {
        const auto coreSearch = juce::URL ("https://lrclib.net/api/search").withParameter ("track_name", core);
        if (! credits.isEmpty()) urls.push_back (coreSearch.withParameter ("artist_name", credits[0]));
        urls.push_back (coreSearch);
    }
    return urls;
}

juce::Result parseRecord (const juce::var& json, LyricsSearchResult& result)
{
    if (! json.isObject() || ! json["trackName"].isString() || ! json["artistName"].isString()
        || ! (json["duration"].isDouble() || json["duration"].isInt() || json["duration"].isInt64()))
        return juce::Result::fail ("The lyrics provider returned an invalid record.");
    result.id = static_cast<juce::int64> (json["id"]);
    result.title = json["trackName"].toString();
    result.artist = json["artistName"].toString();
    result.album = json["albumName"].toString();
    result.durationSeconds = static_cast<double> (json["duration"]);
    if (! std::isfinite (result.durationSeconds) || result.durationSeconds < 0.0)
        return juce::Result::fail ("The lyrics provider returned an invalid duration.");
    result.document.instrumental = static_cast<bool> (json["instrumental"]);
    result.document.sourceLabel = "LRCLIB";
    if (result.document.instrumental) return juce::Result::ok();
    for (const auto* field : { "syncedLyrics", "plainLyrics" })
        if (! json[field].isVoid() && ! json[field].isString())
            return juce::Result::fail ("The lyrics provider returned an invalid lyrics field.");
    if (json["syncedLyrics"].toString().trim().isEmpty() && json["plainLyrics"].toString().trim().isEmpty())
        return juce::Result::ok();
    result.rawText = json["syncedLyrics"].toString();
    auto parsed = parseLyrics (result.rawText, result.document);
    if (parsed.failed())
    {
        result.rawText = json["plainLyrics"].toString();
        parsed = parseLyrics (result.rawText, result.document);
    }
    result.document.sourceLabel = "LRCLIB";
    return parsed;
}

bool hasLyrics (const LyricsSearchResult& candidate)
{
    return candidate.document.instrumental || candidate.document.isSynced()
        || candidate.document.plainText.isNotEmpty();
}

std::optional<LyricsSearchResult> selectAutomaticResult (const juce::var& response, const TrackItem& track,
                                                        juce::String& error, bool& hasMatchingRecord)
{
    const auto* records = response.getArray();
    if (! records)
    {
        error = "The lyrics provider returned an invalid search response.";
        return {};
    }
    std::optional<LyricsSearchResult> match;
    int bestRank = 0;
    bool ambiguous = false, hasValidRecord = false;
    for (int index = 0; index < records->size(); ++index)
    {
        LyricsSearchResult candidate;
        const auto parsed = parseRecord ((*records)[index], candidate);
        if (parsed.failed()) { error = parsed.getErrorMessage(); continue; }
        hasValidRecord = true;
        if (! hasLyrics (candidate) || ! matchesRecording (candidate, track)) continue;
        hasMatchingRecord = true;
        const auto albumMatches = track.album.trim().isNotEmpty()
            && normalised (candidate.album) == normalised (track.album);
        const int rank = albumMatches ? 2 : 1;
        if (rank < bestRank) continue;
        if (rank > bestRank)
        {
            match = std::move (candidate);
            bestRank = rank;
            ambiguous = false;
        }
        else if (match && (match->document.instrumental != candidate.document.instrumental
                          || match->rawText != candidate.rawText
                          || std::abs (match->durationSeconds - candidate.durationSeconds) > 2.0))
            ambiguous = true;
    }
    if (hasValidRecord) error.clear();
    return ambiguous ? std::nullopt : match;
}

juce::var storedDocument (const juce::String& text, const LyricsDocument& document)
{
    auto* value = new juce::DynamicObject();
    value->setProperty ("version", 1);
    value->setProperty ("text", text);
    value->setProperty ("instrumental", document.instrumental);
    value->setProperty ("source", document.sourceLabel);
    return juce::var (value);
}

juce::var storedDocument (const LyricsBundle& bundle, const LyricsDocument& document)
{
    auto value = storedDocument (bundle.lyric, document);
    value.getDynamicObject()->setProperty ("version", 2);
    value.getDynamicObject()->setProperty ("tlyric", bundle.tlyric);
    value.getDynamicObject()->setProperty ("rlyric", bundle.rlyric);
    value.getDynamicObject()->setProperty ("lxlyric", bundle.lxlyric);
    return value;
}

juce::String downloadIdentity (const TrackItem& track)
{
    const juce::Array<juce::var> metadata {
        normalised (track.title), normalised (track.artist), normalised (track.album),
        juce::String (track.durationSeconds, 3), juce::var (track.fileModifiedAtMs)
    };
    const auto text = juce::JSON::toString (juce::var (metadata), true);
    return juce::SHA256 (text.toRawUTF8(), text.getNumBytesAsUTF8()).toHexString();
}

juce::Result readDocument (const juce::File& file, LyricsDocument& document,
                           const juce::String& expectedIdentity = {}, int* storedVersion = nullptr,
                           const char* requiredOverride = nullptr)
{
    juce::String text;
    auto result = readText (file, text, maximumStoredBytes);
    if (result.failed()) return result;
    juce::var json;
    result = juce::JSON::parse (text, json);
    const auto version = static_cast<int> (json["version"]);
    if (result.failed() || ! json.isObject() || version < 1 || version > 2)
        return juce::Result::fail ("The saved lyrics file is invalid.");
    if (expectedIdentity.isNotEmpty() && json["lookupIdentity"].toString() != expectedIdentity)
        return juce::Result::fail ("The downloaded lyrics do not match the current track metadata.");
    if (requiredOverride && json["overrideSource"].toString() != requiredOverride)
        return juce::Result::fail ("The saved lyrics belong to another source.");
    if (static_cast<bool> (json["instrumental"])) document.instrumental = true;
    else if ((result = parseLyricsBundle ({ json["text"].toString(), json["tlyric"].toString(),
                                            json["rlyric"].toString(), json["lxlyric"].toString() }, document)).failed()) return result;
    document.sourceLabel = json["source"].toString();
    if (storedVersion) *storedVersion = version;
    return juce::Result::ok();
}
}

struct LyricsService::Impl final : private juce::Timer
{
    struct Lifetime
    {
        std::atomic<bool> alive { true };
        std::atomic<uint64_t> generation { 0 };
    };
    struct Work
    {
        bool persistent = false;
        std::function<void()> run;
    };

    Impl (juce::File directory, HttpGet boundary) : root (std::move (directory)), http (std::move (boundary))
    {
        const auto settings = root.getChildFile ("settings.json");
        if (settings.existsAsFile())
        {
            juce::String text;
            const auto read = readText (settings, text, 4096);
            const auto json = juce::JSON::parse (text);
            online.store (read.wasOk() && json["online"].isBool() && static_cast<bool> (json["online"]));
            if (json["systemSource"].isInt())
            {
                const int source = json["systemSource"];
                if (juce::isPositiveAndBelow (source, static_cast<int> (SystemSource::system) + 1))
                    systemSource = static_cast<SystemSource> (source);
               #if MOONWAKE_DISTRIBUTION_APPSTORE
                if (systemSource.load() == SystemSource::external) systemSource = SystemSource::system;
               #endif
            }
            translationVisible = ! json["translationVisible"].isBool() || static_cast<bool> (json["translationVisible"]);
            romanizationVisible = ! json["romanizationVisible"].isBool() || static_cast<bool> (json["romanizationVisible"]);
            if (json["fontFamily"].isString()) appearance.fontFamily = json["fontFamily"].toString().trim();
            if (json["textScale"].isDouble() || json["textScale"].isInt()) appearance.textScale = static_cast<float> (json["textScale"]);
            if (json["lineSpacingScale"].isDouble() || json["lineSpacingScale"].isInt()) appearance.lineSpacingScale = static_cast<float> (json["lineSpacingScale"]);
            if (json["textSizePoints"].isDouble() || json["textSizePoints"].isInt()) appearance.textSizePoints = static_cast<float> (json["textSizePoints"]);
            if (json["lineGapPoints"].isDouble() || json["lineGapPoints"].isInt()) appearance.lineGapPoints = static_cast<float> (json["lineGapPoints"]);
            if (json["blur"].isInt())
            {
                const int blur = json["blur"];
                if (juce::isPositiveAndBelow (blur, static_cast<int> (LyricsAppearance::Blur::deep) + 1))
                    appearance.blur = static_cast<LyricsAppearance::Blur> (blur);
            }
            appearance = appearance.normalised();
        }
        startTimer (50);
        worker = std::thread ([this] { run(); });
    }

    ~Impl() override
    {
        stopTimer();
        if (sourceFlag) *sourceFlag = true;
        lifetime->alive = false;
        ++lifetime->generation;
        cancelNetwork();
        {
            std::lock_guard lock (mutex);
            stopping = true;
            // Confirmed writes remain queued and are drained before shutdown.
            std::erase_if (queue, [] (const Work& work) { return ! work.persistent; });
        }
        condition.notify_one();
        if (worker.joinable()) worker.join();
    }

    uint64_t nextRequest (const juce::String& readTrackKey = {}, Lookup kind = Lookup::catalogue)
    {
        uint64_t value;
        {
            std::lock_guard lock (mutex);
            if (sourceFlag) *sourceFlag = true;
            sourceFlag.reset();
            currentReadTrackKey = readTrackKey;
            currentReadKind = kind;
            value = ++lifetime->generation;
            std::erase_if (queue, [] (const Work& work) { return ! work.persistent; });
        }
        cancelNetwork();
        return value;
    }

    uint64_t invalidateTrack (const TrackItem& track)
    {
        uint64_t value;
        {
            std::lock_guard lock (mutex);
            if (currentReadTrackKey != LyricsService::trackKey (track))
                return lifetime->generation.load();
            if (sourceFlag) *sourceFlag = true;
            value = ++lifetime->generation;
            std::erase_if (queue, [] (const Work& work) { return ! work.persistent; });
        }
        cancelNetwork();
        return value;
    }

    Cancelled cancelled (uint64_t generation) const
    {
        return [life = lifetime, generation]
        {
            return ! life->alive.load() || life->generation.load() != generation;
        };
    }

    template <typename Callback, typename Result>
    void publish (uint64_t generation, bool persistent, Callback callbackToUse, Result resultToUse)
    {
        if (! callbackToUse) return;
        juce::MessageManager::callAsync ([life = lifetime, generation, persistent,
            callback = std::move (callbackToUse), result = std::move (resultToUse)] () mutable
        {
            if (life->alive.load() && (persistent || life->generation.load() == generation))
                callback (std::move (result));
        });
    }

    void enqueue (bool persistent, std::function<void()> work)
    {
        {
            std::lock_guard lock (mutex);
            queue.push_back ({ persistent, std::move (work) });
        }
        condition.notify_one();
    }

    void run()
    {
        for (;;)
        {
            Work work;
            {
                std::unique_lock lock (mutex);
                condition.wait (lock, [this] { return stopping || ! queue.empty(); });
                if (queue.empty()) return;
                work = std::move (queue.front());
                queue.pop_front();
            }
            work.run();
        }
    }

    juce::File previousQueueFile (const TrackItem& track, const juce::String& suffix) const
    {
        if (! track.source.isRemote()) return {};
        const auto id = track.libraryId.isNotEmpty() ? track.libraryId : track.id;
        if (id.isEmpty()) return {};
        const auto oldIdentity = "library:" + id;
        const auto key = juce::SHA256 (oldIdentity.toRawUTF8(), oldIdentity.getNumBytesAsUTF8()).toHexString();
        return root.getChildFile (key + suffix);
    }

    juce::File file (const TrackItem& track, const juce::String& suffix) const
    {
        const auto target = root.getChildFile (LyricsService::trackKey (track) + suffix);
        if (track.source.isRemote() && ! target.existsAsFile())
        {
            const auto legacy = previousQueueFile (track, suffix);
            if (legacy.existsAsFile() && ! legacy.moveFileTo (target)) return legacy;
        }
        return target;
    }

    double offset (const TrackItem& track, juce::String* error = nullptr) const
    {
        juce::String text;
        const auto target = file (track, ".offset.json");
        if (! target.existsAsFile()) return 0.0;
        const auto read = readText (target, text, 4096);
        const auto saved = juce::JSON::parse (text)["seconds"];
        const auto value = static_cast<double> (saved);
        if (read.failed() || (! saved.isDouble() && ! saved.isInt() && ! saved.isInt64())
            || ! std::isfinite (value) || value < -60.0 || value > 60.0)
        {
            if (error != nullptr) *error = "The saved lyric timing offset is invalid.";
            return 0.0;
        }
        return value;
    }

    void timerCallback() override
    {
        std::shared_ptr<juce::WebInputStream> stream;
        {
            std::lock_guard lock (networkMutex);
            if (network && juce::Time::getMillisecondCounterHiRes() >= deadline) stream = network;
        }
        if (stream) stream->cancel();
    }

    void cancelNetwork()
    {
        std::shared_ptr<juce::WebInputStream> stream;
        {
            std::lock_guard lock (networkMutex);
            stream = network;
        }
        if (stream) stream->cancel();
    }

    HttpResponse request (const juce::URL& url, const Cancelled& isCancelled)
    {
        if (isCancelled()) return {};
        if (http)
        {
            auto response = http (url, isCancelled);
            if (response.body.getNumBytesAsUTF8() > maximumResponseBytes)
                return { 0, {}, "The lyrics response exceeds the size limit." };
            return response;
        }
        auto stream = std::make_shared<juce::WebInputStream> (url, false);
        stream->withConnectionTimeout (networkTimeoutMs).withNumRedirectsToFollow (0)
            .withExtraHeaders ("Accept: application/json\r\nUser-Agent: Moonwake/" + juce::String (MoonwakeIdentity::version)
                               + " (https://github.com/SamKuler/Moonwake)\r\n");
        const auto expires = juce::Time::getMillisecondCounterHiRes() + networkTimeoutMs;
        {
            std::lock_guard lock (networkMutex);
            network = stream;
            deadline = expires;
        }
        struct Listener final : juce::WebInputStream::Listener
        {
            Listener (const Cancelled& check, double time) : cancel (check), expires (time) {}
            bool postDataSendProgress (juce::WebInputStream&, int, int) override
            {
                return ! cancel() && juce::Time::getMillisecondCounterHiRes() < expires;
            }
            Cancelled cancel;
            double expires;
        } listener (isCancelled, expires);
        HttpResponse response;
        if (isCancelled() || ! stream->connect (&listener)) response.error = "Could not connect to the lyrics provider.";
        else
        {
            response.statusCode = stream->getStatusCode();
            if (stream->getTotalLength() > maximumResponseBytes)
                response.error = "The lyrics response exceeds the size limit.";
            else
            {
                juce::MemoryOutputStream body;
                std::array<char, 4096> bytes {};
                while (! stream->isExhausted() && ! stream->isError() && ! isCancelled()
                       && juce::Time::getMillisecondCounterHiRes() < expires)
                {
                    const auto count = stream->read (bytes.data(), static_cast<int> (bytes.size()));
                    if (count <= 0) break;
                    if (body.getDataSize() + static_cast<size_t> (count) > maximumResponseBytes)
                    {
                        response.error = "The lyrics response exceeds the size limit.";
                        break;
                    }
                    body.write (bytes.data(), static_cast<size_t> (count));
                }
                if (stream->isError() || juce::Time::getMillisecondCounterHiRes() >= expires)
                    response.error = "The lyrics request timed out or the connection was interrupted.";
                if (response.error.isEmpty() && ! isCancelled())
                {
                    const auto* data = static_cast<const char*> (body.getData());
                    const auto size = static_cast<int> (body.getDataSize());
                    if (! juce::CharPointer_UTF8::isValidString (data, size)) response.error = "The lyrics response is not valid UTF-8.";
                    else response.body = juce::String::fromUTF8 (data, size);
                }
            }
        }
        stream->cancel();
        {
            std::lock_guard lock (networkMutex);
            if (network == stream) network.reset();
        }
        return response;
    }

    std::shared_ptr<std::atomic_bool> sourceFlag;

    LyricsLoadResult resolve (const TrackItem& track, bool refresh, const Cancelled& isCancelled, Lookup kind,
                             bool allowNetwork = true,
                             const juce::String& sourceIdentity = {}, const SourceLookup& lookup = {},
                             const std::shared_ptr<std::atomic_bool>& sourceCancelled = {},
                             const SourceLookup& systemLookup = {})
    {
        LyricsLoadResult result;
        result.offsetSeconds = offset (track, &result.error);
        const auto externalMedia = kind == Lookup::externalMedia;
        const auto source = externalMedia ? systemSource.load() : SystemSource::automatic;
        if (source == SystemSource::automatic || source == SystemSource::lrclib)
        {
            const auto override = file (track, ".override.json");
            if (override.existsAsFile())
            {
                const auto read = readDocument (override, result.document, {}, nullptr,
                                                source == SystemSource::lrclib ? lrclibOverride : nullptr);
                if (read.wasOk() || source == SystemSource::automatic)
                {
                    result.state = read.wasOk() ? State::ready : State::invalid;
                    if (read.failed()) result.error = read.getErrorMessage();
                    return result;
                }
            }
        }
        if (! externalMedia && track.source.kind != TrackSource::Kind::catalog)
        {
            const auto sidecar = track.file == juce::File {} ? juce::File {} : track.file.withFileExtension ("lrc");
            if (sidecar.existsAsFile())
            {
                juce::String text;
                auto read = readText (sidecar, text, maximumLyricsBytes);
                if (read.wasOk()) read = parseLyrics (text, result.document);
                result.document.sourceLabel = "Local LRC";
                result.state = read.wasOk() ? State::ready : State::invalid;
                if (read.failed()) result.error = read.getErrorMessage();
                return result;
            }
            if (isCancelled()) return result;
            if (const auto text = track.file == juce::File {} ? juce::String {} : readTrackLyricsTag (track.file); text.isNotEmpty())
            {
                const auto read = parseLyrics (text, result.document);
                result.document.sourceLabel = "Embedded lyrics";
                result.state = read.wasOk() ? State::ready : State::invalid;
                if (read.failed()) result.error = read.getErrorMessage();
                return result;
            }
            return resolveLrclib (track, refresh, isCancelled, allowNetwork, result);
        }

        // A miss leaves a prior error available. A successful fallback starts from
        // the track's timing state, independent of errors from earlier providers.
        auto best = result;
        const auto accept = [&] (LyricsLoadResult attempt)
        {
            if (attempt.state != State::notFound || best.state == State::notFound) best = std::move (attempt);
            return best.state == State::ready || isCancelled();
        };
        if (lookup && sourceCancelled && (source == SystemSource::automatic || source == SystemSource::external))
        {
            const auto identity = externalMedia ? sourceIdentity + "|" + downloadIdentity (track) : sourceIdentity;
            if (accept (resolveSource (track, refresh, isCancelled, allowNetwork, identity,
                                       lookup, *sourceCancelled, result, kind))) return best;
        }
        if ((source == SystemSource::automatic || source == SystemSource::lrclib)
            && accept (resolveLrclib (track, refresh, isCancelled, allowNetwork, result))) return best;

        if (externalMedia && (source == SystemSource::system || (source == SystemSource::automatic && systemLookup)))
        {
            if (isCancelled()) return best;
            if (! systemLookup)
            {
                best.error = "System player lyrics are unavailable for this source.";
                return best;
            }
            LyricsBundle bundle;
            auto status = systemLookup (*sourceCancelled, bundle);
            if (isCancelled()) return best;
            if (status.wasOk() && ! hasText (bundle))
            {
                if (best.error.isEmpty()) best.error = "The current player has no lyrics available for this song.";
                return best;
            }
            if (status.wasOk()) status = parseLyricsBundle (bundle, result.document);
            result.state = status.wasOk() ? State::ready : State::invalid;
            if (status.wasOk()) result.document.sourceLabel = "System player";
            else result.error = status.getErrorMessage();
            return result;
        }
        return best;
    }

    LyricsLoadResult resolveSource (const TrackItem& track, bool refresh, const Cancelled& isCancelled, bool allowNetwork,
                                   const juce::String& sourceIdentity, const SourceLookup& lookup,
                                   const std::atomic_bool& sourceCancelled, LyricsLoadResult result, Lookup kind)
    {
        const auto cache = file (track, kind == Lookup::externalMedia ? ".source.cache.json" : ".cache.json");
        LyricsDocument cached;
        int cacheVersion = 0;
        const bool hasCache = cache.existsAsFile()
            && readDocument (cache, cached, sourceIdentity, &cacheVersion).wasOk();
        if (hasCache && ((! refresh && cacheVersion >= 2) || ! online.load() || ! allowNetwork))
        {
            result.document = std::move (cached);
            result.state = State::ready;
            return result;
        }
        if (! online.load() || ! allowNetwork || isCancelled()) return result;
        LyricsBundle bundle;
        auto status = lookup (sourceCancelled, bundle);
        if (isCancelled()) return result;
        if (status.failed())
        {
            result.state = State::networkError;
            result.error = status.getErrorMessage();
        }
        else if (kind == Lookup::externalMedia && ! hasText (bundle))
        {
            result.state = State::notFound;
        }
        else if ((status = parseLyricsBundle (bundle, result.document)).failed())
        {
            result.state = State::invalid;
            result.error = status.getErrorMessage();
        }
        else
        {
            result.document.sourceLabel = "Music source";
            auto value = storedDocument (bundle, result.document);
            value.getDynamicObject()->setProperty ("lookupIdentity", sourceIdentity);
            result.error = writeJson (cache, value).getErrorMessage();
            result.state = State::ready;
            return result;
        }
        if (hasCache)
        {
            result.document = std::move (cached);
            result.state = State::ready;
        }
        return result;
    }

    LyricsLoadResult resolveLrclib (const TrackItem& track, bool refresh, const Cancelled& isCancelled,
                                   bool allowNetwork, LyricsLoadResult result)
    {
        const auto cache = file (track, track.source.kind == TrackSource::Kind::catalog ? ".lrclib.json" : ".cache.json");
        LyricsDocument cached;
        const auto cacheRead = cache.existsAsFile() ? readDocument (cache, cached, downloadIdentity (track)) : juce::Result::fail ("");
        const bool hasCache = cacheRead.wasOk();
        if (hasCache && (! refresh || ! online.load() || ! allowNetwork))
        {
            result.document = std::move (cached);
            result.state = State::ready;
            return result;
        }
        if (! online.load() || ! allowNetwork || isCancelled()) return result;
        if (normalised (track.title).isEmpty() || normalised (track.artist).isEmpty()
            || ! std::isfinite (track.durationSeconds) || track.durationSeconds < 0.0
            || (track.durationSeconds > 0.0 && track.durationSeconds < 1.0)
            || (track.durationSeconds < 1.0 && normalised (track.album).isEmpty()))
            return result;
        const auto saveCandidate = [&] (LyricsSearchResult candidate)
        {
            result.document = std::move (candidate.document);
            result.state = State::ready;
            auto cachedValue = storedDocument (candidate.rawText, result.document);
            cachedValue.getDynamicObject()->setProperty ("lookupIdentity", downloadIdentity (track));
            const auto saved = writeJson (cache, cachedValue);
            if (saved.failed()) result.error = saved.getErrorMessage();
            return result;
        };
        const bool canUseSignature = track.durationSeconds >= 1.0 && track.durationSeconds <= 3600.0;
        bool shouldSearch = ! canUseSignature;
        juce::String signatureError;
        if (canUseSignature)
        {
            auto url = juce::URL ("https://lrclib.net/api/get")
                .withParameter ("track_name", track.title).withParameter ("artist_name", track.artist)
                .withParameter ("duration", juce::String (track.durationSeconds, 3));
            if (track.album.isNotEmpty()) url = url.withParameter ("album_name", track.album);
            const auto response = request (url, isCancelled);
            if (isCancelled()) return result;
            shouldSearch = response.error.isEmpty() && (response.statusCode == 200 || response.statusCode == 404);
            if (! shouldSearch)
            {
                result.state = State::networkError;
                result.error = response.error.isNotEmpty() ? response.error
                    : "The lyrics provider returned HTTP " + juce::String (response.statusCode) + ".";
            }
            else if (response.statusCode == 200)
            {
                LyricsSearchResult candidate;
                const auto parsed = parseRecord (juce::JSON::parse (response.body), candidate);
                if (parsed.failed()) signatureError = parsed.getErrorMessage();
                else if (hasLyrics (candidate) && matchesRecording (candidate, track)
                    && (track.album.trim().isEmpty() || normalised (candidate.album) == normalised (track.album)))
                    return saveCandidate (std::move (candidate));
            }
        }
        if (shouldSearch && ! isCancelled())
        {
            for (const auto& url : searchUrls (track))
            {
                const auto response = request (url, isCancelled);
                if (isCancelled()) return result;
                if (response.error.isNotEmpty() || response.statusCode != 200)
                {
                    result.state = State::networkError;
                    result.error = response.error.isNotEmpty() ? response.error
                        : "The lyrics provider returned HTTP " + juce::String (response.statusCode) + ".";
                }
                else
                {
                    const auto records = juce::JSON::parse (response.body);
                    juce::String searchError;
                    bool hasMatchingRecord = false;
                    if (auto match = selectAutomaticResult (records, track, searchError, hasMatchingRecord))
                        return saveCandidate (std::move (*match));
                    if (searchError.isNotEmpty() || signatureError.isNotEmpty())
                    {
                        result.state = State::invalid;
                        result.error = searchError.isNotEmpty() ? searchError : signatureError;
                    }
                    // A broader query must never bypass conflicting matching recordings.
                    if (hasMatchingRecord) break;
                }
                if (result.state == State::networkError || result.state == State::invalid) break;
            }
        }
        if (hasCache)
        {
            result.document = std::move (cached);
            result.state = State::ready;
        }
        return result;
    }

    LyricsLoadResult saveOverride (const TrackItem& track, const juce::String& text,
                                   const LyricsDocument& document, const char* source)
    {
        auto value = storedDocument (text, document);
        value.getDynamicObject()->setProperty ("overrideSource", source);
        const auto saved = writeJson (file (track, ".override.json"), value);
        if (saved.failed()) return failedImport (track, saved.getErrorMessage());
        LyricsLoadResult result { State::ready, document, 0.0, {} };
        result.offsetSeconds = offset (track, &result.error);
        return result;
    }

    LyricsLoadResult failedImport (const TrackItem& track, const juce::String& error)
    {
        auto result = resolve (track, false, [] { return false; }, lookupForTrack (track), false);
        if (result.state != State::ready) result.state = State::invalid;
        result.error = error;
        return result;
    }

    juce::Result saveSettings (bool onlineValue, bool translationValue, bool romanizationValue,
                               const LyricsAppearance& nextAppearance, SystemSource nextSource)
    {
        auto* value = new juce::DynamicObject();
        value->setProperty ("online", onlineValue);
        value->setProperty ("systemSource", static_cast<int> (nextSource));
        value->setProperty ("translationVisible", translationValue);
        value->setProperty ("romanizationVisible", romanizationValue);
        value->setProperty ("fontFamily", nextAppearance.fontFamily);
        value->setProperty ("textScale", nextAppearance.textScale);
        value->setProperty ("lineSpacingScale", nextAppearance.lineSpacingScale);
        if (nextAppearance.textSizePoints) value->setProperty ("textSizePoints", *nextAppearance.textSizePoints);
        if (nextAppearance.lineGapPoints) value->setProperty ("lineGapPoints", *nextAppearance.lineGapPoints);
        value->setProperty ("blur", static_cast<int> (nextAppearance.blur));
        const auto saved = writeJson (root.getChildFile ("settings.json"), juce::var (value));
        if (saved.wasOk())
        {
            translationVisible = translationValue;
            romanizationVisible = romanizationValue;
            appearance = nextAppearance;
            const auto disabledOnline = online.exchange (onlineValue) && ! onlineValue;
            if (disabledOnline || (nextSource != systemSource.load() && currentReadKind == Lookup::externalMedia))
                nextRequest();
            systemSource = nextSource;
        }
        return saved;
    }

    juce::File root;
    HttpGet http;
    std::shared_ptr<Lifetime> lifetime = std::make_shared<Lifetime>();
    std::atomic<bool> online { true }, translationVisible { true }, romanizationVisible { true };
    std::atomic<SystemSource> systemSource { SystemSource::automatic };
    LyricsAppearance appearance;
    std::mutex mutex, networkMutex;
    std::condition_variable condition;
    std::deque<Work> queue;
    juce::String currentReadTrackKey;
    Lookup currentReadKind = Lookup::catalogue;
    bool stopping = false;
    std::thread worker;
    std::shared_ptr<juce::WebInputStream> network;
    double deadline = 0.0;
};

LyricsService::LyricsService (juce::File cacheRoot, HttpGet http)
    : impl (std::make_unique<Impl> (std::move (cacheRoot), std::move (http))) {}
LyricsService::~LyricsService() = default;

void LyricsService::load (TrackItem trackToUse, LoadCallback callbackToUse, bool refresh)
{
    const auto kind = lookupForTrack (trackToUse);
    const auto generation = impl->nextRequest (trackKey (trackToUse), kind);
    impl->enqueue (false, [state = impl.get(), generation, track = std::move (trackToUse),
                           callback = std::move (callbackToUse), refresh, kind] () mutable
    {
        const auto cancelled = state->cancelled (generation);
        if (! cancelled()) state->publish (generation, false, std::move (callback),
            state->resolve (track, refresh, cancelled, kind));
    });
}

void LyricsService::loadSource (TrackItem requested, juce::String cacheIdentity, std::shared_ptr<std::atomic_bool> flag,
                               SourceLookup sourceLookup, LoadCallback completion, bool refresh, Lookup kind,
                               SourceLookup systemLookup)
{
    kind = lookupForTrack (requested, kind);
    const auto generation = impl->nextRequest (trackKey (requested), kind);
    impl->sourceFlag = flag;
    impl->enqueue (false, [state = impl.get(), generation, track = std::move (requested), identity = std::move (cacheIdentity),
                           flag, lookup = std::move (sourceLookup), callback = std::move (completion), refresh, kind,
                           system = std::move (systemLookup)] () mutable
    {
        const auto cancelled = [stale = state->cancelled (generation), flag] { return *flag || stale(); };
        if (cancelled()) return;
        auto result = state->resolve (track, refresh, cancelled, kind, true, identity, lookup, flag, system);
        state->publish (generation, false, LoadCallback ([flag, cb = std::move (callback)] (LyricsLoadResult value) mutable
            { if (! *flag && cb) cb (std::move (value)); }), std::move (result));
    });
}

void LyricsService::importFile (TrackItem trackToUse, juce::File fileToUse, LoadCallback callbackToUse)
{
    const auto generation = impl->invalidateTrack (trackToUse);
    impl->enqueue (true, [state = impl.get(), generation, track = std::move (trackToUse), lyricsFile = std::move (fileToUse), callback = std::move (callbackToUse)] () mutable
    {
        juce::String text;
        LyricsDocument document;
        auto parsed = readText (lyricsFile, text, maximumLyricsBytes);
        if (parsed.wasOk()) parsed = parseLyrics (text, document);
        document.sourceLabel = "Imported lyrics";
        auto result = parsed.wasOk() ? state->saveOverride (track, text, document, "import")
                                    : state->failedImport (track, parsed.getErrorMessage());
        state->publish (generation, true, std::move (callback), std::move (result));
    });
}

void LyricsService::search (TrackItem trackToUse, juce::String queryToUse, SearchCallback callbackToUse)
{
    const auto kind = lookupForTrack (trackToUse);
    const auto generation = impl->nextRequest (trackKey (trackToUse), kind);
    if (kind == Lookup::externalMedia && getSystemSource() == SystemSource::system)
    {
        impl->publish (generation, false, std::move (callbackToUse),
                       LyricsSearchResponse { {}, "Choose LRCLIB in Lyrics to search online." });
        return;
    }
    impl->enqueue (false, [state = impl.get(), generation, track = std::move (trackToUse), query = std::move (queryToUse), callback = std::move (callbackToUse)] () mutable
    {
        const auto cancelled = state->cancelled (generation);
        if (cancelled()) return;
        const bool metadataQuery = query.trim().isEmpty() || query.trim() == (track.title + " " + track.artist).trim();
        if (query.trim().isEmpty()) query = track.title + " " + track.artist;
        std::vector<juce::URL> urls { juce::URL ("https://lrclib.net/api/search").withParameter ("q", query.substring (0, 512)) };
        if (metadataQuery && track.title.trim().isNotEmpty())
        {
            const auto fallback = searchUrls (track);
            urls.insert (urls.end(), fallback.begin(), fallback.end());
        }
        LyricsSearchResponse result;
        for (const auto& url : urls)
        {
            const auto response = state->request (url, cancelled);
            if (cancelled()) return;
            if (response.error.isNotEmpty()) result.error = response.error;
            else if (response.statusCode != 200) result.error = "Lyrics search failed (HTTP " + juce::String (response.statusCode) + ").";
            else
            {
                const auto json = juce::JSON::parse (response.body);
                if (const auto* records = json.getArray())
                {
                    for (int index = 0; index < juce::jmin (20, records->size()); ++index)
                    {
                        LyricsSearchResult candidate;
                        if (parseRecord ((*records)[index], candidate).wasOk() && hasLyrics (candidate))
                            result.results.push_back (std::move (candidate));
                    }
                }
                else result.error = "The lyrics provider returned an invalid search response.";
            }
            if (result.error.isNotEmpty() || ! result.results.empty()) break;
        }
        state->publish (generation, false, std::move (callback), std::move (result));
    });
}

void LyricsService::chooseResult (TrackItem trackToUse, LyricsSearchResult selectedToUse, LoadCallback callbackToUse)
{
    const auto generation = impl->invalidateTrack (trackToUse);
    impl->enqueue (true, [state = impl.get(), generation, track = std::move (trackToUse), selected = std::move (selectedToUse), callback = std::move (callbackToUse)] () mutable
    {
        LyricsDocument document;
        auto parsed = juce::Result::ok();
        if (selected.document.instrumental) document.instrumental = true;
        else parsed = parseLyrics (selected.rawText, document);
        document.sourceLabel = "LRCLIB (selected)";
        auto result = parsed.wasOk() ? state->saveOverride (track, selected.rawText, document, lrclibOverride)
                                    : state->failedImport (track, parsed.getErrorMessage());
        state->publish (generation, true, std::move (callback), std::move (result));
    });
}

void LyricsService::reset (TrackItem trackToUse, LoadCallback callbackToUse, Lookup kind)
{
    kind = lookupForTrack (trackToUse, kind);
    const auto generation = impl->invalidateTrack (trackToUse);
    impl->enqueue (true, [state = impl.get(), generation, track = std::move (trackToUse), callback = std::move (callbackToUse), kind] () mutable
    {
        juce::String error;
        for (const auto suffix : { ".override.json", ".cache.json", ".lrclib.json", ".source.cache.json" })
        {
            for (const auto& file : { state->file (track, suffix), state->previousQueueFile (track, suffix) })
                if (file.existsAsFile() && ! file.deleteFile()) error = "Could not remove the saved lyrics file.";
        }
        LyricsLoadResult result;
        if (kind == Lookup::externalMedia)
            result.offsetSeconds = state->offset (track, &result.error);
        else
            result = state->resolve (track, false, state->cancelled (generation), kind,
                                     track.source.kind != TrackSource::Kind::catalog);
        if (error.isNotEmpty()) result.error = error;
        state->publish (generation, true, std::move (callback), std::move (result));
    });
}

void LyricsService::cancel() { impl->nextRequest(); }

void LyricsService::setTimingOffset (TrackItem trackToUse, double seconds, SaveCallback callbackToUse)
{
    impl->enqueue (true, [state = impl.get(), track = std::move (trackToUse), seconds, callback = std::move (callbackToUse)] () mutable
    {
        auto result = juce::Result::fail ("Timing offset must be between -60 and 60 seconds.");
        if (std::isfinite (seconds) && seconds >= -60.0 && seconds <= 60.0)
        {
            auto* value = new juce::DynamicObject();
            value->setProperty ("seconds", seconds);
            result = writeJson (state->file (track, ".offset.json"), juce::var (value));
        }
        state->publish (0, true, std::move (callback), std::move (result));
    });
}

bool LyricsService::isOnlineLookupEnabled() const noexcept { return impl->online.load(); }

juce::Result LyricsService::setOnlineLookupEnabled (bool enabled)
{
    return impl->saveSettings (enabled, impl->translationVisible, impl->romanizationVisible, impl->appearance, getSystemSource());
}

LyricsService::SystemSource LyricsService::getSystemSource() const noexcept { return impl->systemSource.load(); }

juce::Result LyricsService::setSystemSource (SystemSource source)
{
    return impl->saveSettings (impl->online, impl->translationVisible, impl->romanizationVisible, impl->appearance, source);
}

bool LyricsService::isTranslationVisible() const noexcept { return impl->translationVisible.load(); }
bool LyricsService::isRomanizationVisible() const noexcept { return impl->romanizationVisible.load(); }
juce::Result LyricsService::setTranslationVisible (bool enabled)
{
    return impl->saveSettings (impl->online, enabled, impl->romanizationVisible, impl->appearance, getSystemSource());
}
juce::Result LyricsService::setRomanizationVisible (bool enabled)
{
    return impl->saveSettings (impl->online, impl->translationVisible, enabled, impl->appearance, getSystemSource());
}

juce::String LyricsService::getFontFamily() const { return impl->appearance.fontFamily; }

juce::Result LyricsService::setFontFamily (juce::String family)
{
    auto next = impl->appearance;
    next.fontFamily = std::move (family);
    return setAppearance (std::move (next));
}

LyricsAppearance LyricsService::getAppearance() const { return impl->appearance; }

juce::Result LyricsService::setAppearance (LyricsAppearance next)
{
    return impl->saveSettings (impl->online, impl->translationVisible, impl->romanizationVisible, next.normalised(), getSystemSource());
}

juce::String LyricsService::trackKey (const TrackItem& track)
{
    const auto identity = track.source.isRemote() ? track.source.identity()
        : track.libraryId.isNotEmpty() ? "library:" + track.libraryId : track.fileIdentity.isNotEmpty() ? "file:" + track.fileIdentity : "path:" + track.file.getFullPathName();
    return juce::SHA256 (identity.toRawUTF8(), identity.getNumBytesAsUTF8()).toHexString();
}
