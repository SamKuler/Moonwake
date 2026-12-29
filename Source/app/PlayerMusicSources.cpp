#include "i18n/NumberFormat.h"
#include "PlayerMusicSources.h"
#include "i18n/TranslationManager.h"
#include "SystemTrackLyrics.h"
#include "PlayerController.h"
#include "library/LibraryFilter.h"
#include "library/RecordingVersions.h"
#include "library/WebDavLibraryImport.h"
#include "lyrics/ExternalLyricsLookup.h"
#include "sources/SourceScriptLimits.h"
#include "platform/StrictUtf8.h"
#include "sources/WebDavOfflineStore.h"
#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
 #include "sources/MusicAccountClient.h"
 #include "sources/MusicAccountQR.h"
 #include "sources/WebsiteSession.h"
 #include "library/WebsiteTrackPage.h"
#endif

#include <juce_cryptography/juce_cryptography.h>
#include <condition_variable>
#include <deque>
#include <limits>
#include <set>
#include <thread>
#if JUCE_MAC
 #include <fcntl.h>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace
{
using Message = PlayerMusicSources::OfflineMessage;

Message diagnosticText (juce::String text)
{
    if (text.isEmpty()) return {};
    return [raw = std::move (text)] { return I18n::mediaError (raw); };
}

Message keyText (const char* key)
{
    return [key] { return I18n::tr (key); };
}

struct SourceStatus
{
    SourceStatus() = default;
    SourceStatus (const juce::Result& result)
        : okFlag (result.wasOk()), describe (result.wasOk() ? Message {} : diagnosticText (result.getErrorMessage())) {}

    static SourceStatus ok() { return {}; }
    static SourceStatus fail (const char* key) { return fail (keyText (key)); }
    static SourceStatus fail (Message formatter)
    {
        SourceStatus status;
        status.okFlag = false;
        status.describe = std::move (formatter);
        return status;
    }
    static SourceStatus fail (const juce::String& raw) { return fail (diagnosticText (raw)); }

    bool wasOk() const noexcept { return okFlag; }
    bool failed() const noexcept { return ! okFlag; }
    juce::String getErrorMessage() const { return ! okFlag && describe ? describe() : juce::String {}; }
    operator juce::Result() const { return okFlag ? juce::Result::ok() : juce::Result::fail (getErrorMessage()); }

    bool okFlag = true;
    Message describe;
};

using Status = SourceStatus;
using Flag = std::shared_ptr<std::atomic_bool>;
constexpr int collectionPageLimit = 200;
constexpr size_t collectionByteLimit = 32 * 1024 * 1024;

size_t trackBytes (const TrackItem& track)
{
    return sizeof (TrackItem) + track.title.getNumBytesAsUTF8() + track.artist.getNumBytesAsUTF8() * 2
        + track.album.getNumBytesAsUTF8() + track.source.provider.getNumBytesAsUTF8()
        + track.source.itemId.getNumBytesAsUTF8() + track.id.getNumBytesAsUTF8()
        + track.artworkUrl.getNumBytesAsUTF8() + track.externalUrl.getNumBytesAsUTF8();
}

size_t pageBytes (const CatalogPage& page)
{
    size_t bytes = sizeof (CatalogPage) + page.cursor.getNumBytesAsUTF8();
    if (page.orderedTrackIds && page.cursor.isEmpty())
        for (const auto& id : *page.orderedTrackIds) bytes += sizeof (id) + id.getNumBytesAsUTF8();
    for (const auto* summaries : { &page.artistResults, &page.albumResults })
        for (const auto& summary : *summaries)
        {
            bytes += sizeof (summary) + summary.id.getNumBytesAsUTF8() + summary.name.getNumBytesAsUTF8()
                + summary.artworkUrl.getNumBytesAsUTF8();
            for (const auto& artist : summary.artists) bytes += sizeof (artist) + artist.getNumBytesAsUTF8();
        }
    for (const auto& item : page.items)
    {
        bytes += trackBytes (item.track) + item.publicInfoBytes + sizeof (CatalogTrack) - sizeof (TrackItem);
        for (const auto& artist : item.artistRefs)
            bytes += sizeof (CatalogEntityRef) + artist.id.getNumBytesAsUTF8() + artist.name.getNumBytesAsUTF8();
        if (item.albumRef)
            bytes += item.albumRef->id.getNumBytesAsUTF8() + item.albumRef->name.getNumBytesAsUTF8();
    }
    return bytes;
}

void appendResults (std::vector<CatalogAlbumSummary>& current, std::vector<CatalogAlbumSummary>& incoming)
{
    if (incoming.empty()) return;
    std::set<juce::String> seen;
    for (const auto& entry : current) seen.insert (entry.id);
    for (auto& entry : incoming)
        if (seen.insert (entry.id).second) current.push_back (std::move (entry));
}

void appendPageData (CatalogPage& destination, CatalogPage page)
{
    destination.nextCursor = std::move (page.nextCursor);
    if (page.total) destination.total = page.total;
    destination.artistResultsProvided |= page.artistResultsProvided;
    destination.albumResultsProvided |= page.albumResultsProvided;
    appendResults (destination.artistResults, page.artistResults);
    appendResults (destination.albumResults, page.albumResults);
    destination.items.insert (destination.items.end(), std::make_move_iterator (page.items.begin()),
                              std::make_move_iterator (page.items.end()));
}

template <class Records>
auto byId (Records& records, const juce::String& id)
{
    return std::find_if (records.begin(), records.end(), [&] (const auto& record) { return record.id == id; });
}

class SourceWorker
{
public:
    using Job = std::function<void (const Flag&)>;
    SourceWorker() : thread ([this] { run(); }) {}
    Flag start (Job job)
    {
        std::lock_guard lock (mutex);
        if (token) *token = true;
        token = std::make_shared<std::atomic_bool> (false);
        pending = std::move (job);
        condition.notify_one();
        return token;
    }
    // Revoking a grant must finish even if the next browse replaces the
    // foreground request. Serialize it after any in-flight token write.
    void cleanup (std::function<void()> task)
    {
        std::lock_guard lock (mutex);
        cleanups.push_back (std::move (task));
        condition.notify_one();
    }
    bool isPending (const std::shared_ptr<const std::atomic_bool>& request)
    {
        std::lock_guard lock (mutex);
        return token && token == request && ! *token;
    }
    void cancel()
    {
        std::lock_guard lock (mutex);
        if (token) *token = true;
        pending = {};
    }
    void stop()
    {
        std::lock_guard lock (mutex);
        if (token) *token = true;
        pending = {};
        stopping = true;
        condition.notify_one();
    }
    ~SourceWorker() { stop(); thread.join(); }
private:
    void run()
    {
        std::unique_lock lock (mutex);
        for (;;)
        {
            condition.wait (lock, [&] { return stopping || pending || ! cleanups.empty(); });
            if (! cleanups.empty())
            {
                auto task = std::move (cleanups.front());
                cleanups.pop_front();
                lock.unlock();
                task();
                lock.lock();
                continue;
            }
            if (stopping) return;
            auto job = std::exchange (pending, {});
            auto cancelFlag = token;
            lock.unlock();
            job (cancelFlag);
            lock.lock();
        }
    }
    std::mutex mutex;
    std::condition_variable condition;
    Flag token;
    Job pending;
    std::deque<std::function<void()>> cleanups;
    bool stopping = false;
    std::thread thread;
};

template <class F> void post (const Flag& flag, F callback)
{
    if (! *flag) juce::MessageManager::callAsync ([flag, cb = std::move (callback)] () mutable
    {
        if (! *flag) cb();
    });
}

#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
struct AccountFeed
{
    const char *action, *id, *name;
};

constexpr AccountFeed accountFeeds[] {
    { "liked", "mw.account.liked", "Liked songs" },
    { "daily", "mw.account.daily", "Daily picks" },
    { "recommendations", "mw.account.recommendations", "Recommendations" }
};

Status addAccountFeeds (CatalogCollectionPage& page, const juce::StringArray& capabilities, bool firstPage)
{
    for (const auto& item : page.items)
        if (item.id.startsWith ("mw.account."))
            return Status::fail ("library.reservedPlaylistId");

    auto insertAt = page.items.begin();
    for (const auto& feed : accountFeeds)
    {
        if (! capabilities.contains (feed.action)) continue;
        if (firstPage)
            insertAt = page.items.insert (insertAt, CatalogCollection { feed.id, feed.name, "playlist", {}, {}, "Personal" }) + 1;
        if (page.total)
        {
            if (*page.total == std::numeric_limits<juce::int64>::max())
                return Status::fail ("library.invalidAccountPlaylistCountMessage");
            ++*page.total;
        }
    }
    return Status::ok();
}

juce::String profileName (const juce::var& profile)
{
    const auto valid = [] (const juce::var& field)
    {
        return field.isString() && field.toString().length() <= 256 && field.toString().containsNonWhitespaceChars()
            && ! field.toString().containsAnyOf ("\r\n\t");
    };
    if (! valid (profile["name"]) || ! valid (profile["id"])) return {};
    return profile["name"].toString().trim();
}
#endif

// Workers capture the services they need. A pending operation can outlive the
// controller while cancellation and network teardown finish.
struct CatalogueReader
{
    OnlineMusicCatalog catalogue;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    std::shared_ptr<SourceCredentials> credentials;
    std::shared_ptr<const MusicAccountClient::Transport> transport;
    MusicSourceRuntime runtime;

    const MusicAccountClient::Transport& accountTransport() const
    {
        return transport ? *transport : MusicAccountClient::systemTransport();
    }
   #endif

    Status artistByName (const ImportedMusicSource& source, const juce::String& provider,
                         const juce::String& name, const juce::String& trackId, const std::atomic_bool& cancelled,
                         CatalogPage& result, const juce::String& binding) const
    {
        const auto supports = [&] (const char* action) { return OnlineMusicCatalog::supports (source, provider, action); };
        const auto open = [&] (const juce::String& id)
        {
            return page (source, provider, "artist", id, {}, cancelled, result, binding);
        };
        const auto matches = [&] (const auto& artist) { return artist.name.trim().equalsIgnoreCase (name); };
        const auto choose = [&] (std::vector<CatalogAlbumSummary> artists)
        {
            result.sourceId = source.id;
            result.digest = source.digest;
            result.provider = provider;
            result.accountBinding = binding;
            result.action = "artistChoices";
            result.input = trackId.isEmpty() ? name : trackId;
            result.name = name;
            result.searchGroup = 2;
            result.artistResultsProvided = true;
            result.artistResults = std::move (artists);
            return Status::ok();
        };
        if (supports ("artist") && trackId.isNotEmpty() && supports ("details"))
        {
            std::vector<CatalogTrack> tracks;
            if (catalogue.details (source, provider, { trackId }, cancelled, tracks).wasOk() && ! cancelled)
            {
                // A single display credit may expand to several distinct people on the recording.
                std::vector<CatalogAlbumSummary> credits;
                juce::StringArray ids;
                for (const auto& track : tracks)
                    for (const auto& ref : track.artistRefs)
                        if (ids.addIfNotAlreadyThere (ref.id))
                        {
                            auto& credit = credits.emplace_back();
                            credit.name = ref.name;
                            credit.id = ref.id;
                        }
                const auto exact = std::count_if (credits.begin(), credits.end(), matches);
                if (exact == 1) return open (std::find_if (credits.begin(), credits.end(), matches)->id);
                if (exact > 1) std::erase_if (credits, [&] (const auto& artist) { return ! matches (artist); });
                if (credits.size() > 1) return choose (std::move (credits));
            }
        }
        if (! supports ("search")) return Status::fail ("library.artistNameUnsupported");
        if (supports ("artist") && ! cancelled)
        {
            CatalogPage candidates;
            if (catalogue.page (source, provider, "search", name, {}, cancelled, candidates, 2).wasOk() && ! cancelled)
            {
                auto& artists = candidates.artistResults;
                std::erase_if (artists, [&] (const auto& artist) { return ! matches (artist); });
                if (artists.size() == 1) return open (artists.front().id);
                if (artists.size() > 1) return choose (std::move (artists));
            }
        }
        if (cancelled) return Status::fail ("library.artistLookupCancelledMessage");
        return page (source, provider, "artistTracks", name, {}, cancelled, result, binding);
    }

    Status page (const ImportedMusicSource& source, const juce::String& provider, const juce::String& action,
                 const juce::String& input, const juce::String& cursor, const std::atomic_bool& cancelled,
                 CatalogPage& result, juce::String binding, int searchGroup = 1, const CatalogPage* snapshot = nullptr) const
    {
        if (snapshot && snapshot->orderedTrackIds)
        {
            const auto offset = cursor.getIntValue();
            if (snapshot->sourceId != source.id || snapshot->digest != source.digest || snapshot->provider != provider
                || snapshot->accountBinding != binding || snapshot->input != input || action != "playlist"
                || ! juce::isPositiveAndBelow (offset, snapshot->orderedTrackIds->size())
                || (cursor.isNotEmpty() && cursor != juce::String (offset)))
                return Status::fail ("library.reopenChangedPlaylist");
            result.sourceId = source.id;
            result.digest = source.digest;
            result.provider = provider;
            result.accountBinding = binding;
            result.action = action;
            result.input = input;
            result.cursor = cursor;
            result.playlistId = result.entityId = snapshot->playlistId;
            result.name = snapshot->name;
            result.artworkUrl = snapshot->artworkUrl;
            result.description = snapshot->description;
            result.orderedTrackIds = snapshot->orderedTrackIds;
            return catalogue.playlistTracks (source, provider, *result.orderedTrackIds, offset, cancelled, result);
        }
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (action == "playlist" && source.providers.contains (provider))
        {
            const auto& account = source.providers.at (provider).account;
            if (account.usesWebsite() && (binding.isNotEmpty() || input == "web.daily" || input == "web.liked"))
                return WebsiteTrackPage::load (catalogue, source, provider, input, cursor, binding, cancelled, result);
        }
       #endif
        // The search cursor belongs to the source. Filter credits on every page, including appended pages.
        if (action == "artistTracks")
        {
            if (auto status = catalogue.page (source, provider, "search", input, cursor, cancelled, result, 1); status.failed())
                return status;
            const auto matches = [&] (const juce::String& name) { return name.trim().equalsIgnoreCase (input); };
            std::erase_if (result.items, [&] (const CatalogTrack& item)
            {
                return std::none_of (item.track.artists.begin(), item.track.artists.end(), matches)
                    && std::none_of (item.artistRefs.begin(), item.artistRefs.end(), [&] (const auto& ref) { return matches (ref.name); });
            });
            result.action = action;
            result.name = input;
            result.accountBinding = binding;
            result.total.reset();
            return Status::ok();
        }
        if (binding.isEmpty() || action == "artist" || action == "album")
        {
            // An account playlist can link to public catalogue pages. Keep its
            // navigation scope local, outside the catalogue request.
            auto status = catalogue.page (source, provider, action, input, cursor, cancelled, result, searchGroup);
            if (status.wasOk()) result.accountBinding = binding;
            return status;
        }
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (action != "playlist" || ! OnlineMusicCatalog::validItemId (input))
            return Status::fail ("library.chooseAPlaylistFromThisAccountMessage");
        const AccountFeed* feed = nullptr;
        if (source.providers.contains (provider) && ! source.providers.at (provider).account.capabilities.isEmpty()
            && input.startsWith ("mw.account."))
        {
            for (const auto& candidate : accountFeeds)
                if (input == candidate.id) feed = &candidate;
            if (! feed) return Status::fail ("library.unknownAccountFeedMessage");
        }
        juce::var response;
        auto loaded = MusicAccountClient::fetch (source, provider, *credentials, feed ? juce::String {} : input,
                                                  cursor, cancelled, response, binding, accountTransport(), runtime,
                                                  feed ? feed->action : "");
        if (loaded.failed()) return loaded;
        if (feed != nullptr)
        {
            auto* page = response.getDynamicObject();
            if (! page) return Status::fail ("library.invalidAccountFeedMessage");
            page->setProperty ("id", feed->id);
            page->setProperty ("name", feed->name);
        }
        if (auto parsed = OnlineMusicCatalog::parsePage (provider, action, response, 50, result); parsed.failed()) return parsed;
        if (result.playlistId != input) return Status::fail ("library.differentPlaylistReceived");
        result.sourceId = source.id;
        result.digest = source.digest;
        result.input = input;
        result.cursor = cursor;
        result.accountBinding = binding;
        return Status::ok();
       #else
        return Status::fail ("library.theAccountSourceIsUnavailableMessage");
       #endif
    }

    Status nextPage (const ImportedMusicSource& source, const CatalogPage& previous,
                     const juce::StringArray& visited, const std::atomic_bool& cancelled, CatalogPage& result) const
    {
        auto status = page (source, previous.provider, previous.action, previous.input, previous.nextCursor,
                            cancelled, result, previous.accountBinding, previous.searchGroup, &previous);
        if (status.failed()) return status;
        if (result.entityId != previous.entityId)
            status = Status::fail ("library.theCollectionChangedWhileLoadingMessage");
        else if (result.nextCursor.isNotEmpty()
                 && (result.nextCursor == previous.nextCursor || visited.contains (result.nextCursor)))
            status = Status::fail ("library.repeatedPageCursor");
        if (status.failed()) catalogue.invalidate (source.id, previous.provider);
        return status;
    }

    Status directory (const ImportedMusicSource& source, const juce::String& provider, const juce::String& cursor,
                      const std::atomic_bool& cancelled, CatalogCollectionPage& result,
                      bool personal, juce::String binding) const
    {
        if (! personal) return catalogue.collections (source, provider, cursor, cancelled, result);
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        juce::var response;
        bool unavailable = false;
        const auto loaded = MusicAccountClient::fetch (source, provider, *credentials, {}, cursor, cancelled, response, binding,
                                                       accountTransport(), runtime, {}, &unavailable);
        if (loaded.failed())
        {
            // A temporary directory outage need not block independent feeds.
            if (! unavailable || cursor.isNotEmpty()
                || MusicAccountClient::connected (source, provider, *credentials, cancelled, binding).failed())
                return loaded;
            result = {};
            result.provider = provider;
            result.accountWarning = I18n::tr ("library.playlistRefreshHint");
        }
        else if (auto parsed = OnlineMusicCatalog::parseCollections (provider, response, 50, result); parsed.failed())
            return parsed;
        const auto& capabilities = source.providers.at (provider).account.capabilities;
        if (! capabilities.isEmpty())
        {
            if (auto added = addAccountFeeds (result, capabilities, cursor.isEmpty()); added.failed()) return added;
            if (loaded.wasOk() && cursor.isEmpty() && capabilities.contains ("account"))
            {
                juce::var profile;
                const auto fetched = MusicAccountClient::fetch (source, provider, *credentials, {}, {}, cancelled,
                                                                profile, binding, accountTransport(), runtime, "account");
                if (fetched.wasOk()) result.accountName = profileName (profile);
                if (result.accountName.isEmpty()) result.accountWarning = I18n::tr ("library.accountNameUnavailableMessage");
            }
        }
        result.sourceId = source.id;
        result.digest = source.digest;
        result.cursor = cursor;
        result.personal = true;
        result.accountBinding = binding;
        return Status::ok();
       #else
        juce::ignoreUnused (binding);
        return Status::fail ("library.theAccountSourceIsUnavailableMessage");
       #endif
    }
};

struct PublicInfoCache
{
    struct Entry { juce::String sourceId, digest, identity; juce::var value; size_t bytes; };
    // A playlist-only source may require these fields at resolve time and have no details action.
    struct QueueInfo
    {
        juce::String sourceId, digest;
        std::map<juce::String, juce::var> values;
    };
    void retain (Entry entry)
    {
        const auto old = std::find_if (entries.begin(), entries.end(), [&] (const auto& e)
            { return e.sourceId == entry.sourceId && e.digest == entry.digest && e.identity == entry.identity; });
        if (old != entries.end()) { bytes -= old->bytes; entries.erase (old); }
        bytes += entry.bytes;
        entries.push_back (std::move (entry));
        while (bytes > 4 * 1024 * 1024 || entries.size() > 512) { bytes -= entries.front().bytes; entries.pop_front(); }
    }
    void rememberTrack (const CatalogPage& page, const CatalogTrack& item)
    {
        if (item.publicMusicInfo.isVoid()) return;
        const std::lock_guard lock (mutex);
        retain ({ page.sourceId, page.digest, item.track.source.identity(), item.publicMusicInfo, item.publicInfoBytes });
    }
    void remember (const CatalogPage& page, size_t first = 0)
    {
        for (size_t i = first; i < page.items.size(); ++i) rememberTrack (page, page.items[i]);
    }
    void adopt (PublicInfoCache&& staged)
    {
        const std::lock_guard lock (mutex);
        for (auto& entry : staged.entries) retain (std::move (entry));
    }
    void extendQueue (const CatalogPage& page, size_t first)
    {
        const std::lock_guard lock (mutex);
        if (queue.sourceId != page.sourceId || queue.digest != page.digest) return;
        for (size_t i = first; i < page.items.size(); ++i)
        {
            const auto& item = page.items[i];
            if (! item.publicMusicInfo.isVoid()) queue.values[item.track.source.identity()] = item.publicMusicInfo;
        }
    }
    void replaceQueue (QueueInfo incoming)
    {
        const std::lock_guard lock (mutex);
        std::swap (queue, incoming);
        std::erase_if (entries, [&] (const Entry& entry)
        {
            if (entry.sourceId != queue.sourceId || entry.digest != queue.digest || ! queue.values.contains (entry.identity))
                return false;
            bytes -= entry.bytes;
            return true;
        });
    }
    juce::var get (const MusicSourceConfiguration& config, const TrackSource& track)
    {
        auto* catalog = OnlineMusicCatalog::selected (config, track.provider, false);
        if (! catalog) return {};
        const auto identity = track.identity();
        const std::lock_guard lock (mutex);
        for (const auto& e : entries)
            if (e.sourceId == catalog->id && e.digest == catalog->digest && e.identity == identity) return e.value;
        if (queue.sourceId == catalog->id && queue.digest == catalog->digest)
            if (const auto match = queue.values.find (identity); match != queue.values.end()) return match->second;
        return {};
    }
    std::mutex mutex;
    std::deque<Entry> entries;
    QueueInfo queue;
    size_t bytes = 0;
};

#if JUCE_MAC
template <typename Writer>
Status writePrivate (const juce::File& destination, Writer writeBytes)
{
    const auto root = destination.getParentDirectory();
    if (auto created = root.createDirectory(); created.failed()) return created;
    if (::chmod (root.getFullPathName().toRawUTF8(), 0700)) return Status::fail ("library.scriptDirectoryAccessFailure");
    const auto out = ::open (destination.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (out < 0) return Status::fail ("library.couldNotCreateAPrivateScriptCopyMessage");
    bool complete = false;
    const juce::ScopeGuard closeOutput ([&] { ::close (out); if (! complete) destination.deleteFile(); });
    if (auto written = writeBytes (out); written.failed()) return written;
    if (fsync (out)) return Status::fail ("library.savePrivateScript");
    complete = true;
    return Status::ok();
}
#endif

Status copyPrivate (const juce::File& source, const juce::File& destination)
{
   #if JUCE_MAC
    const auto in = ::open (source.getFullPathName().toRawUTF8(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (in < 0) return Status::fail ("library.couldNotOpenTheSelectedScriptMessage");
    const juce::ScopeGuard closeInput ([&] { ::close (in); });
    struct stat st {};
    if (fstat (in, &st) || ! S_ISREG (st.st_mode) || st.st_size <= 0 || st.st_size > static_cast<off_t> (sourceScriptLimits::script))
        return Status::fail ("library.chooseARegularScriptFileUpTo2Message");
    return writePrivate (destination, [&] (int out)
    {
        std::array<char, 32768> buffer;
        off_t total = 0;
        while (total < st.st_size)
        {
            const auto count = ::read (in, buffer.data(), buffer.size());
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0 || count > st.st_size - total || ::write (out, buffer.data(), static_cast<size_t> (count)) != count)
                return Status::fail ("library.incompleteScriptCopy");
            total += count;
        }
        return ::read (in, buffer.data(), 1) == 0 ? Status::ok() : Status::fail ("library.sourceChangedWhileCopyingMessage");
    });
   #else
    juce::ignoreUnused (source, destination);
    return Status::fail ("library.musicSourceScriptsRequireMacOSMessage");
   #endif
}

Status downloadScript (const juce::String& address, juce::MemoryBlock& bytes, const std::atomic_bool& cancelled,
                       const PlayerMusicSources::ScriptTransport& transport)
{
    SourceHttpRequest request;
    request.url = juce::URL::createWithoutParsing (address);
    if (! address.startsWithIgnoreCase ("https://") || ! SourceHttp::isHttpUrl (request.url))
        return Status::fail ("library.enterDirectScript");
    request.maxResponseBytes = sourceScriptLimits::script;
    auto response = transport ? transport (request, cancelled) : SourceHttp::request (request, &cancelled);
    if (cancelled) return Status::fail ("library.downloadCancelled");
    if (response.error.isNotEmpty()) return Status::fail ("library.downloadScriptFailed");
    if (response.status != 200)
        return Status::fail ([code = response.status] { return I18n::tr ("library.scriptHttp") + juce::String (code) + ")."; });
    if (response.headers["Content-Type"].startsWithIgnoreCase ("text/html"))
        return Status::fail ("library.scriptWebPage");
    bytes = std::move (response.bytes);
    if (bytes.isEmpty() || bytes.getSize() > sourceScriptLimits::script)
        return Status::fail ("library.scriptSize");
    return Status::ok();
}

struct CandidateFile
{
    explicit CandidateFile (juce::File f) : file (std::move (f)) {}
    ~CandidateFile() { if (file != juce::File {}) file.deleteFile(); }
    juce::File file;
};

juce::File ownedFile (const MusicSourceStore& store, const juce::String& id, const juce::String& digest)
{
    if (! TrackSource::isValidIdentifier (id) || digest.length() != 64 || ! digest.containsOnly ("0123456789abcdef")) return {};
    return store.scriptsDirectory().getChildFile (id + "-" + digest + ".js");
}

Status installRevision (const juce::File& input, const juce::File& target, const juce::String& digest, bool& created)
{
    if (target == juce::File {}) return Status::fail ("library.invalidDigest");
    if (! target.exists())
    {
        if (auto copied = copyPrivate (input, target); copied.failed()) return copied;
        created = true;
    }
    if (target.getSize() <= 0 || target.getSize() > static_cast<juce::int64> (sourceScriptLimits::script)
        || juce::SHA256 (target).toHexString() != digest)
    {
        if (created) target.deleteFile();
        return Status::fail ("library.inspectSourceAgain");
    }
    return Status::ok();
}

Status draftConnection (const WebDavDraft& draft, const MusicSourceConfiguration& config, WebDavConnection& connection)
{
    connection = { draft.id, draft.name.trim(), draft.baseUrl.trim(), draft.rootPath.trim(), draft.username, {} };
    if (WebDavClient::resourceUrl (connection, {}).isEmpty() || connection.username.containsChar (':'))
        return Status::fail ("library.webDavAddressInvalid");
    auto previous = byId (config.webDavConnections, draft.id);
    if (draft.id.isNotEmpty() && previous == config.webDavConnections.end()) return Status::fail ("library.unknownWebDAVConnectionMessage");
    if (connection.username.isNotEmpty())
    {
        if (previous != config.webDavConnections.end() && previous->baseUrl == connection.baseUrl
            && previous->username == connection.username) connection.credentialId = previous->credentialId;
        if (! draft.password && connection.credentialId.isEmpty()) return Status::fail ("library.webDavPasswordRequired");
    }
    return Status::ok();
}

bool sameConnection (const WebDavConnection& a, const WebDavConnection& b)
{
    return a.id == b.id && a.baseUrl == b.baseUrl && a.rootPath == b.rootPath
        && a.username == b.username && a.credentialId == b.credentialId;
}

using Binding = std::function<bool (const MusicSourceConfiguration&)>;

Binding connectionBinding (const MusicSourceConfiguration& config, const juce::String& id)
{
    const auto original = byId (config.webDavConnections, id);
    if (original == config.webDavConnections.end()) return {};
    return [bound = *original] (const MusicSourceConfiguration& current)
    {
        const auto entry = byId (current.webDavConnections, bound.id);
        return entry != current.webDavConnections.end() && sameConnection (*entry, bound);
    };
}

juce::String preferredCatalog (const MusicSourceConfiguration& config, const juce::String& provider)
{
    auto p = config.preferences.find (provider);
    return p == config.preferences.end() ? juce::String {} : p->second.catalog;
}

Binding sourceBinding (const ImportedMusicSource& source, const MusicSourceConfiguration& config, const juce::String& provider = {})
{
    return [id = source.id, digest = source.digest, enabled = source.enabled, allowHttp = source.allowInsecureHttp, rollback = source.rollbackDigest,
            provider, preference = preferredCatalog (config, provider)] (const MusicSourceConfiguration& current)
    {
        const auto entry = byId (current.importedSources, id);
        const auto choice = preferredCatalog (current, provider);
        return entry != current.importedSources.end() && entry->digest == digest && entry->enabled == enabled
            && entry->allowInsecureHttp == allowHttp && entry->rollbackDigest == rollback && (choice.isEmpty() || choice == id || choice == preference);
    };
}

juce::String contentIdentity (const MusicSourceConfiguration& config, const TrackItem& track, const juce::String& action)
{
    auto* source = OnlineMusicCatalog::contentSource (config, track.source.provider, action);
    if (action == "artwork" && track.artworkUrl.isNotEmpty()) source = OnlineMusicCatalog::selected (config, track.source.provider, false);
    auto id = track.source.identity() + "|" + action + "|"
        + (source ? source->id + "|" + source->digest + "|http=" + (source->allowInsecureHttp ? "1" : "0") : juce::String {});
    if (action == "artwork") id += "|" + track.artworkUrl;
    // Search, playlist and details can each supply publicMusicInfo to an independent action source.
    if (source && (action != "artwork" || track.artworkUrl.isEmpty()))
        if (const auto* catalog = OnlineMusicCatalog::selected (config, track.source.provider, false);
            catalog && catalog != source)
            id += "|" + catalog->id + "|" + catalog->digest + "|http=" + (catalog->allowInsecureHttp ? "1" : "0");
    return juce::SHA256 (id.toRawUTF8(), id.getNumBytesAsUTF8()).toHexString();
}

bool reconcileQualities (MusicSourceConfiguration& config)
{
    bool changed = false;
    for (auto& [provider, choice] : config.preferences)
    {
        if (choice.quality.isEmpty()) continue;
        const auto source = byId (config.importedSources, choice.playback);
        const auto* owner = source != config.importedSources.end() ? &*source : OnlineMusicCatalog::selected (config, provider, true);
        if (! owner) continue;
        const auto capabilities = owner->providers.find (provider);
        if (capabilities == owner->providers.end() || ! capabilities->second.qualities.contains (choice.quality))
        {
            choice.quality.clear();
            changed = true;
        }
    }
    return changed;
}
}

struct PlayerMusicSources::Impl
{
    using CatalogueOrigin = std::pair<juce::String, juce::String>;

    Impl (PlayerController& p, MusicSourceStore s, MusicSourceRuntime r, std::shared_ptr<SourceCredentials> c)
        : player (p), store (std::move (s)), runtime (std::move (r)), catalog (runtime,
            [this, cancelled = lifetime] (const ImportedMusicSource& source, const juce::String& log, const juce::String& url)
            {
                post (cancelled, [this, id = source.id, digest = source.digest, log, url]
                {
                    auto next = state.configuration;
                    auto entry = byId (next.importedSources, id);
                    if (entry == next.importedSources.end() || ! entry->enabled || entry->digest != digest
                        || (entry->updateLog == log && entry->updateUrl == url)) return;
                    entry->updateLog = log;
                    entry->updateUrl = url;
                    // A notification leaves catalogue, playback and foreground job bindings intact.
                    if (configurationResult (store.save (next, &configRevision)).wasOk())
                        state.configuration = std::move (next);
                    ++state.revision;
                });
            }), credentials (c ? std::move (c) : std::make_shared<SourceCredentials>())
    {
        setError (configurationResult (loadConfiguration (false)).describe);
        if (state.error.isEmpty() && reconcileQualities (state.configuration))
            setError (configurationResult (store.save (state.configuration, &configRevision)).describe);
        player.remotePlayback.cacheForMaintenance().setBudget (state.configuration.audioCacheBudget);
        player.remotePlayback.setPlaybackSources (playbackSources());
        if (store.offlineAudioDirectory().isDirectory()) readOfflineIndex();
    }
    ~Impl()
    {
        *lifetime = true;
        if (lyricFlag) *lyricFlag = true;
        if (offlineStop) *offlineStop = true;
        const auto retire = [] (std::shared_ptr<SourceWorker> worker)
        {
            if (! worker) return;
            worker->stop();
            RemotePlaybackService::retireBackgroundWork ([owner = std::move (worker)] () mutable { owner.reset(); });
        };
        for (auto* slot : { &foreground, &artwork, &artworkAhead, &offlineWorker, &queueWorker, &updateWorker })
            retire (std::move (*slot));
        for (auto& search : searches)
            for (auto& worker : search.workers) retire (std::move (worker));
    }
    RemotePlaybackService::PlaybackSources playbackSources() const
    {
        return [config = std::make_shared<const MusicSourceConfiguration> (state.configuration), service = catalog, info = publicInfo]
            (const juce::String& provider)
        {
            std::vector<RemotePlaybackService::PlaybackSource> resolvers;
            for (const auto* source : OnlineMusicCatalog::playbackSources (*config, provider))
                resolvers.emplace_back (source->name, [config, service, info, source]
                    (const TrackSource& track, const std::atomic_bool& cancelled, ResolvedMusicResource& out)
                    {
                        return service.resolve (*config, track, info->get (*config, track), cancelled, out, source);
                    });
            return resolvers;
        };
    }
    using DownloadState = OfflineRecording::State;
    // Keep the original counts and diagnostics, but never a completed task,
    // its credentials or its completion callback, for subsequent relabelling.
    OfflineMessage offlineStatusText;
    I18n::Language offlineStatusLanguage = I18n::currentLanguage();
    void refreshOfflineStatus()
    {
        state.offlineStatus = offlineStatusText ? offlineStatusText() : juce::String {};
        offlineStatusLanguage = I18n::currentLanguage();
    }
    void setOfflineStatus (OfflineMessage text)
    {
        offlineStatusText = std::move (text);
        refreshOfflineStatus();
    }
    OfflineMessage errorText, configurationErrorText, messageText, appendErrorText, collectionAppendErrorText;
    std::map<juce::String, OfflineMessage> updateErrorTexts;
    I18n::Language viewTextLanguage = I18n::currentLanguage();
    void setError (OfflineMessage text)
    {
        errorText = std::move (text);
        state.error = errorText ? errorText() : juce::String {};
    }
    void clearError()
    {
        errorText = {};
        state.error.clear();
    }
    void setMessage (OfflineMessage text)
    {
        messageText = std::move (text);
        state.message = messageText ? messageText() : juce::String {};
    }
    void clearMessage()
    {
        messageText = {};
        state.message.clear();
    }
    void setAppendError (OfflineMessage text)
    {
        appendErrorText = std::move (text);
        state.appendError = appendErrorText ? appendErrorText() : juce::String {};
    }
    void clearAppendError()
    {
        appendErrorText = {};
        state.appendError.clear();
    }
    void setCollectionAppendError (OfflineMessage text)
    {
        collectionAppendErrorText = std::move (text);
        state.collectionAppendError = collectionAppendErrorText ? collectionAppendErrorText() : juce::String {};
    }
    void clearCollectionAppendError()
    {
        collectionAppendErrorText = {};
        state.collectionAppendError.clear();
    }
    void setUpdateError (const juce::String& id, OfflineMessage text)
    {
        auto rendered = text ? text() : juce::String {};
        if (rendered.isEmpty())
        {
            updateErrorTexts.erase (id);
            state.updateErrors.erase (id);
            return;
        }
        updateErrorTexts[id] = std::move (text);
        state.updateErrors[id] = std::move (rendered);
    }
    void eraseUpdateError (const juce::String& id)
    {
        updateErrorTexts.erase (id);
        state.updateErrors.erase (id);
    }
    void refreshViewTexts()
    {
        state.configurationError = configurationErrorText ? configurationErrorText() : juce::String {};
        state.error = errorText ? errorText() : juce::String {};
        state.message = messageText ? messageText() : juce::String {};
        state.appendError = appendErrorText ? appendErrorText() : juce::String {};
        state.collectionAppendError = collectionAppendErrorText ? collectionAppendErrorText() : juce::String {};
        for (const auto& [id, describe] : updateErrorTexts)
            if (describe) state.updateErrors[id] = describe();
        viewTextLanguage = I18n::currentLanguage();
    }
    struct OfflineBatch
    {
        size_t total = 0, saved = 0, cancelled = 0, failed = 0;
        juce::String error;
        DownloadCompletion done;
    };
    struct OfflineTask
    {
        OfflineRecording row;
        juce::String account, libraryId;
        TrackSource source;
        WebDavConnection connection;
        std::shared_ptr<OfflineBatch> batch;
    };
    // Only missing accounts use translated row text. Keep real names and
    // recording titles verbatim, even when they happen to match a placeholder.
    std::optional<I18n::Language> offlinePlaceholderLanguage;
    void renderOfflineRows()
    {
        offlinePlaceholderLanguage.reset();
        std::map<juce::String, juce::String> accounts;
        for (const auto& connection : state.configuration.webDavConnections)
            accounts.emplace (WebDavOfflineStore::accountKey (connection), connection.name);
        state.offlineDownloads.clear();
        const auto display = [&] (const OfflineTask& task)
        {
            auto row = task.row;
            const auto account = accounts.find (task.account);
            if (account != accounts.end()) row.connection = account->second;
            else
            {
                offlinePlaceholderLanguage = I18n::currentLanguage();
                row.title = I18n::tr ("library.webdavDownload");
                row.connection = I18n::tr ("library.connectionUnavailable");
                row.error.clear();
            }
            state.offlineDownloads.push_back (std::move (row));
        };
        for (const auto& task : offlineQueue) display (task);
        for (const auto& [key, task] : stoppedDownloads) display (task);
        state.offlineRecordings.clear();
        for (const auto& [key, entry] : offlineEntries)
        {
            const auto account = accounts.find (entry.account);
            const bool matchesAccount = account != accounts.end();
            if (! matchesAccount) offlinePlaceholderLanguage = I18n::currentLanguage();
            state.offlineRecordings.push_back ({ key,
                matchesAccount ? entry.title : I18n::tr ("library.savedWebDAVRecording"),
                matchesAccount ? account->second : I18n::tr ("library.connectionUnavailable"), entry.bytes });
        }
        std::sort (state.offlineRecordings.begin(), state.offlineRecordings.end(), [] (const auto& a, const auto& b)
        {
            const auto order = a.title.compareNatural (b.title);
            return order == 0 ? a.key < b.key : order < 0;
        });
    }
    void updateOfflineView()
    {
        renderOfflineRows();
        ++state.revision;
    }
    void assignOfflineEntries (std::vector<WebDavOfflineStore::Entry> entries)
    {
        offlineEntries.clear();
        for (auto& entry : entries)
        {
            const auto key = entry.key;
            offlineEntries.emplace (key, std::move (entry));
        }
    }
    SourceWorker& offlineJobs()
    {
        if (! offlineWorker) offlineWorker = std::make_shared<SourceWorker>();
        return *offlineWorker;
    }
    void readOfflineIndex()
    {
        state.offlineBusy = true;
        offlineJobs().start ([this, archive = WebDavOfflineStore (store)] (const Flag& flag)
        {
            const auto status = archive.recoverInterruptedWrites();
            auto stored = archive.entries();
            post (flag, [this, entries = std::move (stored), interrupted = archive.interrupted(), status] () mutable
            {
                assignOfflineEntries (std::move (entries));
                for (const auto& part : interrupted)
                {
                    const auto& item = part.entry;
                    if (queuedKeys.contains (item.key)) continue;
                    auto& task = stoppedDownloads[item.key];
                    task.row = { item.key, item.title, {}, item.bytes, DownloadState::cancelled, part.received };
                    task.libraryId = item.libraryId;
                    task.account = item.account;
                }
                state.offlineBusy = false;
                if (status.failed()) setOfflineStatus ([error = status.getErrorMessage()] { return I18n::mediaError (error); });
                advanceOfflineQueue();
            });
        });
    }
    const WebDavConnection* webDavConnection (const TrackSource& source) const
    {
        if (source.kind != TrackSource::Kind::webdav) return nullptr;
        const auto& connections = state.configuration.webDavConnections;
        const auto connection = byId (connections, source.connectionId);
        return connection != connections.end() ? &*connection : nullptr;
    }
    juce::String sourceName (const TrackItem& track, juce::String* sourceId = nullptr) const
    {
        const auto& reference = track.source;
        if (reference.kind == TrackSource::Kind::webdav)
        {
            if (sourceId) *sourceId = reference.connectionId;
            const auto* connection = webDavConnection (reference);
            return connection ? "WebDAV / " + connection->name : "WebDAV";
        }
        if (reference.kind == TrackSource::Kind::catalog)
        {
            const auto* source = OnlineMusicCatalog::selected (state.configuration, reference.provider, false);
            if (sourceId && source) *sourceId = source->id;
            return source ? source->providers.at (reference.provider).name : reference.provider;
        }
        return I18n::tr ("studio.local");
    }
    juce::String offlineKey (const TrackSource& source) const
    {
        const auto* connection = webDavConnection (source);
        return connection ? WebDavOfflineStore::trackKey (*connection, source) : juce::String {};
    }
    void resetSavedPreloads (const std::function<bool (const TrackSource&)>& affected)
    {
        player.remotePlayback.clearPreloads (affected);
        player.preloadPlanKey.clear();
        player.refreshRemotePreloads();
    }
    void completeDownload (OfflineTask task, DownloadState result, const juce::String& error = {})
    {
        const auto batch = std::move (task.batch);
        const auto key = task.row.key;
        queuedKeys.erase (key);
        if (result == DownloadState::saved) ++batch->saved;
        else
        {
            if (result == DownloadState::cancelled) ++batch->cancelled;
            else
            {
                ++batch->failed;
                if (batch->error.isEmpty()) batch->error = error;
            }
            task.row.state = result;
            task.row.error = error;
            stoppedDownloads[key] = std::move (task);
        }
        if (batch->saved + batch->cancelled + batch->failed != batch->total) return;
        const auto summary = [saved = batch->saved, total = batch->total, cancelled = batch->cancelled, reason = batch->error]
        {
            auto message = I18n::format ("library.offlineProgress",
                {{ "saved", juce::String (saved) }, { "total", juce::String (total) }});
            if (cancelled > 0)
                message += " " + I18n::format (cancelled == 1 ? "library.downloadCancelledOne" : "library.downloadsCancelled",
                                               {{ "count", juce::String (cancelled) }});
            if (reason.isNotEmpty()) message += " " + I18n::mediaError (reason);
            return message;
        };
        setOfflineStatus (summary);
        if (batch->done)
            post (lifetime, [done = std::move (batch->done), summary, failed = batch->failed != 0] { done (summary, failed); });
    }
    void downloadProgress (juce::int64 received, juce::int64 total)
    {
        auto& task = offlineQueue.front();
        auto& row = state.offlineDownloads.front();
        row.received = task.row.received = received;
        row.bytes = task.row.bytes = total;
        const double fraction = total > 0 ? static_cast<double> (received) / static_cast<double> (total) : 0;
        const auto& batch = *task.batch;
        const auto completed = batch.saved + batch.failed + batch.cancelled;
        state.offlineProgress = (static_cast<double> (completed) + fraction) / static_cast<double> (batch.total);
        if (row.state == DownloadState::cancelling)
            setOfflineStatus ([] { return I18n::tr ("library.cancellingAction"); });
        else
            setOfflineStatus ([completed, tracks = batch.total, received, total, queued = offlineQueue.size() - 1, title = row.title]
            {
                const auto separator = juce::String::fromUTF8 (" · ");
                return I18n::tr ("library.downloadingPrefix") + juce::String (completed + 1) + "/" + juce::String (tracks)
                    + separator + I18n::fileSize (received)
                    + (total > 0 ? " / " + I18n::fileSize (total) : juce::String {})
                    + separator + juce::String (queued) + I18n::tr ("library.queuedSuffix") + separator + title;
            });
        ++state.revision;
    }
    void advanceOfflineQueue()
    {
        if (state.offlineBusy || offlineQueue.empty())
        {
            updateOfflineView();
            if (offlineStop) downloadProgress (offlineQueue.front().row.received, offlineQueue.front().row.bytes);
            return;
        }
        auto& task = offlineQueue.front();
        state.offlineBusy = true;
        task.row.state = DownloadState::downloading;
        offlineStop = std::make_shared<std::atomic_bool> (false);
        updateOfflineView();
        downloadProgress (task.row.received, task.row.bytes);
        // The worker token guards callback lifetime. User cancellation still needs a completion
        // so the next item starts only after the previous file has been closed.
        offlineJobs().start ([this, archive = WebDavOfflineStore (store), auth = credentials,
                              stop = offlineStop, item = task] (const Flag& flag)
        {
            auto progress = [&, last = uint32_t {}] (juce::int64 bytes, juce::int64 expected) mutable
            {
                const auto now = juce::Time::getMillisecondCounter();
                if (last != 0 && now - last < 150 && bytes != expected) return;
                if (bytes > 0) last = now;
                post (flag, [this, stop, bytes, expected]
                {
                    if (! *stop) downloadProgress (bytes, expected);
                });
            };
            const auto result = archive.save (item.connection, item.source, item.libraryId, item.row.title, *auth, *stop, progress);
            const auto saved = archive.entry (item.row.key);
            const auto part = result.failed() ? archive.partial (item.row.key) : std::nullopt;
            post (flag, [this, result, saved, part]
            {
                auto done = std::move (offlineQueue.front());
                offlineQueue.pop_front();
                const auto cancelled = offlineStop->load();
                offlineStop.reset();
                state.offlineBusy = false;
                state.offlineProgress = -1;
                if (saved) offlineEntries[done.row.key] = *saved;
                if (result.wasOk())
                {
                    resetSavedPreloads ([&] (const auto& source) { return done.source.identity() == source.identity(); });
                    completeDownload (std::move (done), DownloadState::saved);
                }
                else
                {
                    done.row.received = part ? part->received : 0;
                    completeDownload (std::move (done), cancelled ? DownloadState::cancelled : DownloadState::failed,
                                      cancelled ? juce::String {} : result.getErrorMessage());
                }
                advanceOfflineQueue();
            });
        });
    }
    void cancelOffline (const juce::String& key, const MusicSourceConfiguration* changed = nullptr)
    {
        for (auto it = offlineQueue.begin(); it != offlineQueue.end();)
        {
            if (key.isNotEmpty() && it->row.key != key) { ++it; continue; }
            if (changed)
            {
                const auto current = byId (changed->webDavConnections, it->connection.id);
                if (current != changed->webDavConnections.end() && sameConnection (*current, it->connection)) { ++it; continue; }
            }
            if (it == offlineQueue.begin() && offlineStop)
            {
                *offlineStop = true;
                it->row.state = DownloadState::cancelling;
                ++it;
            }
            else
            {
                auto cancelled = std::move (*it);
                it = offlineQueue.erase (it);
                completeDownload (std::move (cancelled), DownloadState::cancelled);
            }
        }
        advanceOfflineQueue();
    }
    void endForeground()
    {
        if (foreground) foreground->cancel();
        state.accountPrompt.reset();
        accountPending = false;
        playbackBeforeCollection.reset();
        foregroundBinding = {};
        foregroundCatalogue.reset();
        pendingPage.reset();
        state.busy = false;
        state.appending = state.appendingCollections = false;
        state.searchingQuery.clear();
    }
    void cancel()
    {
        if (playbackBeforeCollection) setError (keyText ("library.collectionPlaybackCancelledMessage"));
        endForeground();
        ++state.revision;
    }
    Status report (Status result)
    {
        setError (result.describe);
        ++state.revision;
        return result;
    }
    SourceWorker& foregroundWorker()
    {
        if (! foreground) foreground = std::make_shared<SourceWorker>();
        return *foreground;
    }
    Flag startRequest (SourceWorker::Job work, Binding dependency, std::optional<CatalogueOrigin> origin)
    {
        ++state.revision;
        state.appendingCollections = false;
        foregroundBinding = std::move (dependency);
        foregroundCatalogue = std::move (origin);
        pendingPage.reset();
        return foregroundWorker().start (std::move (work));
    }
    Flag begin (SourceWorker::Job work, Binding dependency = {}, std::optional<CatalogueOrigin> origin = {})
    {
        accountPending = false;
        playbackBeforeCollection.reset();
        state.accountPrompt.reset();
        state.searchingQuery.clear();
        clearError(); clearMessage(); state.processed = 0; state.busy = true;
        state.appending = false;
        return startRequest (std::move (work), std::move (dependency), std::move (origin));
    }
    void finish (Status result)
    {
        endForeground();
        report (result);
    }
    void clearCataloguePage()
    {
        if (state.appending) endForeground();
        if (state.page) ++state.navigationBranch;
        state.page.reset();
        resetPagination ({});
        state.artistAlbums.reset();
        artistAlbumCursors.clear();
        state.showingArtistAlbums = false;
        navigationStack.clear();
        forwardStack.clear();
        state.canNavigateBack = false;
        state.canNavigateForward = false;
        state.searchGroup = 1;
    }
    void resetCollections()
    {
        if (state.appendingCollections) endForeground();
        clearCollectionAppendError();
        state.collections.reset();
        collectionCursors.clear();
    }
    void setDirectory (const juce::String& id = {}, const juce::String& provider = {}, bool reset = false)
    {
        if (! reset && state.accountSourceId == id && state.accountProvider == provider) return;
        clearCataloguePage();
        resetCollections();
        state.accountSourceId = id;
        state.accountProvider = provider;
        state.accountPrompt.reset();
    }

   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    CatalogueReader reader() const { return { catalog, credentials, accountTransport, runtime }; }

    void forgetAccount (const ImportedMusicSource& source, const juce::String& provider, bool explicitRequest)
    {
        auto result = std::make_shared<Status> (Status::ok());
        if (explicitRequest) endForeground();
        foregroundWorker().cleanup ([this, source, provider, auth = credentials, alive = lifetime, result, explicitRequest]
        {
            *result = MusicAccountClient::disconnect (source, provider, *auth);
            if (result->failed() && ! explicitRequest)
                post (alive, [this, result] { report (*result); });
        });
        if (explicitRequest)
        {
            begin ([this, result] (const Flag& flag)
            {
                post (flag, [this, result]
                {
                    if (result->wasOk()) setMessage (keyText ("library.accountDisconnectedMessage"));
                    finish (*result);
                });
            }, sourceBinding (source, state.configuration, provider), CatalogueOrigin { source.id, provider });
            accountPending = true;
        }
    }
   #else
    CatalogueReader reader() const { return { catalog }; }
   #endif
    // A successful foreground task (including cache measurement) cannot resolve
    // a configuration error. Background saves must also preserve that task's result.
    Status configurationResult (Status result)
    {
        if (state.error == state.configurationError) clearError();
        configurationErrorText = result.describe;
        state.configurationError = result.getErrorMessage();
        return result;
    }

    Status loadConfiguration (bool requireExisting)
    {
        MusicSourceConfiguration loaded;
        MusicSourceStore::Revision revision;
        if (auto result = store.load (loaded, &revision); result.failed()) return result;
        if (requireExisting && revision.digest.isEmpty()) return Status::fail ("library.configChanged");
        if constexpr (! MusicSourceRuntime::available)
        {
            loaded.importedSources.clear();
            loaded.preferences.clear();
        }
        state.configuration = std::move (loaded);
        configRevision = std::move (revision);
        return Status::ok();
    }

    Status saveCacheSettings (auto edit)
    {
        // A cache edit can be replayed on a restored file. Never replay account,
        // connection or extension edits prepared against an unavailable configuration.
        if (! configRevision.loaded)
        {
            if (auto result = configurationResult (loadConfiguration (true)); result.failed()) return report (result);
            player.remotePlayback.cacheForMaintenance().setBudget (state.configuration.audioCacheBudget);
            player.remotePlayback.setPlaybackSources (playbackSources());
            updateOfflineView();
        }
        auto next = state.configuration;
        edit (next);
        return save (std::move (next), false);
    }

    Status save (MusicSourceConfiguration next, bool playbackChanged = true)
    {
        if (playbackChanged) reconcileQualities (next);
        if constexpr (MusicSourceRuntime::available)
        {
            if (auto result = configurationResult (store.save (next, &configRevision)); result.failed()) return report (result);
        }
        else
        {
            // Keep another edition's inactive source records when updating WebDAV and cache settings.
            MusicSourceConfiguration previous;
            MusicSourceStore::Revision previousRevision;
            if (auto result = store.load (previous, &previousRevision); result.failed()) return report (configurationResult (result));
            if (previousRevision != configRevision) return report (configurationResult (Status::fail ("library.configChanged")));
            auto persisted = next;
            persisted.importedSources = std::move (previous.importedSources);
            persisted.preferences = std::move (previous.preferences);
            if (auto result = configurationResult (store.save (persisted, &configRevision)); result.failed()) return report (result);
        }
        if (foregroundBinding && ! foregroundBinding (next)) cancel();
        if (continuation && ! continuation->binding (next)) stopContinuation();
        if (artworkBinding && ! artworkBinding (next))
        {
            artwork->cancel();
            artworkBinding = {};
        }
        if (artworkAheadBinding && ! artworkAheadBinding (next))
        {
            artworkAhead->cancel();
            loadingCoverId.clear();
            loadingCoverKey.clear();
            artworkAheadBinding = {};
            promotedCover = {};
            player.preloadPlanKey.clear();
        }
        if (lyricsBinding && ! lyricsBinding (next))
        {
            *lyricFlag = true;
            lyricsBinding = {};
        }
        if (! offlineQueue.empty()) cancelOffline ({}, &next);
        auto previous = std::exchange (state.configuration, std::move (next));
        if (playbackChanged || ! std::equal (
            previous.webDavConnections.begin(), previous.webDavConnections.end(),
            state.configuration.webDavConnections.begin(), state.configuration.webDavConnections.end(),
            [] (const auto& a, const auto& b) { return a.name == b.name && sameConnection (a, b); }))
            // A newly enabled extension only receives queries submitted after the change.
            for (auto& search : searches)
                if (search.view.query.isNotEmpty()) searchLibrary (search, search.view.query);
        updateOfflineView();
        const auto invalidated = [&] (const juce::String& sourceId, const juce::String& provider, const juce::String& digest)
        {
            const auto installed = byId (state.configuration.importedSources, sourceId);
            const auto choice = preferredCatalog (state.configuration, provider);
            const bool changedCatalog = choice.isNotEmpty() && choice != sourceId && choice != preferredCatalog (previous, provider);
            return installed == state.configuration.importedSources.end() || ! installed->enabled || installed->digest != digest || changedCatalog;
        };
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        for (const auto& old : previous.importedSources)
        {
            if (state.accountSourceId == old.id && invalidated (old.id, state.accountProvider, old.digest))
                setDirectory();
            const auto replacement = byId (state.configuration.importedSources, old.id);
            for (const auto& [provider, details] : old.providers)
            {
                const auto& profile = details.account.website.profileID;
                const bool keepRevision = replacement != state.configuration.importedSources.end() && replacement->digest == old.digest;
                if (! keepRevision || (old.enabled && ! replacement->enabled)
                    || replacement->allowInsecureHttp != old.allowInsecureHttp
                    || ! replacement->providers.contains (provider) || replacement->providers.at (provider).account != details.account)
                    catalog.invalidate (old.id, provider);
                if (profile.isNotEmpty() && (! keepRevision || ! replacement->providers.contains (provider)
                    || replacement->providers.at (provider).account.website.profileID != profile))
                {
                    juce::StringArray previews;
                    for (const auto& item : details.account.website.saved)
                        previews.add (ArtworkStore::playlistCoverKey (profile, item.id));
                    foregroundWorker().cleanup ([covers = player.artworkStore, keys = std::move (previews)]
                    {
                        for (const auto& key : keys) static_cast<void> (covers.remove (key));
                    });
                    WebsiteSession::remove (profile, [this, alive = lifetime] (Status removed)
                    {
                        if (removed.failed()) post (alive, [this, removed] { report (removed); });
                    });
                }
                if (! keepRevision && ! details.account.usesWebsite() && details.hasValidAccount (old.protocol))
                    forgetAccount (old, provider, false);
            }
        }
       #endif
        if (state.page && invalidated (state.page->sourceId, state.page->provider, state.page->digest))
            clearCataloguePage();
        if (state.collections && invalidated (state.collections->sourceId, state.collections->provider, state.collections->digest))
            resetCollections();
        if (state.artistAlbums && invalidated (state.artistAlbums->sourceId, state.artistAlbums->provider, state.artistAlbums->digest))
        {
            state.artistAlbums.reset(); artistAlbumCursors.clear();
        }
        const auto invalidEntry = [&] (NavigationEntry& entry)
        {
            if (entry.artistAlbums && invalidated (entry.artistAlbums->sourceId, entry.artistAlbums->provider, entry.artistAlbums->digest))
            {
                entry.artistAlbums.reset();
                entry.artistAlbumCursors.clear();
            }
            return entry.page && invalidated (entry.page->sourceId, entry.page->provider, entry.page->digest);
        };
        std::erase_if (navigationStack, invalidEntry);
        std::erase_if (forwardStack, invalidEntry);
        state.canNavigateBack = ! navigationStack.empty();
        state.canNavigateForward = ! forwardStack.empty();
        if (state.browsedConnectionId.isNotEmpty())
        {
            const auto old = byId (previous.webDavConnections, state.browsedConnectionId);
            const auto current = byId (state.configuration.webDavConnections, state.browsedConnectionId);
            if (current == state.configuration.webDavConnections.end() || old == previous.webDavConnections.end()
                || ! sameConnection (*old, *current))
            { state.entries.clear(); state.browsedConnectionId.clear(); state.directory.clear(); }
        }
        if (playbackChanged)
        {
            const auto signature = [] (const MusicSourceConfiguration& config, const juce::String& provider)
            {
                juce::StringArray ids;
                const auto append = [&] (const ImportedMusicSource* source)
                {
                    ids.add (source ? source->id + "|" + source->digest + "|http=" + (source->allowInsecureHttp ? "1" : "0")
                                    : juce::String {});
                };
                append (OnlineMusicCatalog::selected (config, provider, false));
                for (const auto* source : OnlineMusicCatalog::playbackSources (config, provider)) append (source);
                if (const auto it = config.preferences.find (provider); it != config.preferences.end()) ids.add (it->second.quality);
                return ids;
            };
            player.remotePlayback.setPlaybackSources (playbackSources());
            player.refreshRemoteSources ([&] (const TrackSource& source)
                { return source.kind == TrackSource::Kind::catalog && signature (previous, source.provider) != signature (state.configuration, source.provider); }, true);
        }
        return report (Status::ok());
    }

    Status committedConnection (OfflineMessage message, const juce::String& oldCredential)
    {
        setMessage (std::move (message));
        if (oldCredential.isNotEmpty())
            if (auto cleanup = credentials->remove (oldCredential); cleanup.failed())
                setError ([reason = cleanup.getErrorMessage()]
                {
                    return I18n::format ("library.webDavCredentialRemovalError",
                                         {{ "reason", I18n::mediaError (reason) }});
                });
        ++state.revision;
        return Status::ok();
    }

    struct Pagination
    {
        struct Start { juce::String cursor; int firstRow; };
        juce::StringArray history;
        std::vector<Start> appended;
        size_t bytes = 0;
    };

    void resetPagination (Pagination pages)
    {
        pagination = std::move (pages);
        state.canGoBack = ! pagination.history.isEmpty();
        state.pageNumber = pagination.history.size() + 1;
        clearAppendError();
        state.appendLimitReached = false;
        ++state.pageGeneration;
    }

    juce::StringArray cursorsThroughPage() const
    {
        auto cursors = pagination.history;
        cursors.add (state.page->cursor);
        for (const auto& start : pagination.appended) cursors.add (start.cursor);
        return cursors;
    }

    struct NavigationEntry
    {
        std::shared_ptr<const CatalogPage> page;
        Pagination pagination;
        OfflineMessage appendError;
        bool appendLimitReached;
        std::shared_ptr<const CatalogArtistAlbumsPage> artistAlbums;
        juce::StringArray artistAlbumCursors;
        bool showingArtistAlbums;
        int searchGroup;
    };

    NavigationEntry currentNavigation() const
    {
        return { state.page, pagination, appendErrorText, state.appendLimitReached, state.artistAlbums,
                 artistAlbumCursors, state.showingArtistAlbums, state.searchGroup };
    }

    void navigate (bool forward)
    {
        auto& from = forward ? forwardStack : navigationStack;
        auto& to = forward ? navigationStack : forwardStack;
        if (from.empty()) return;
        endForeground();
        to.push_back (currentNavigation());
        auto entry = std::move (from.back());
        from.pop_back();
        state.page = std::move (entry.page);
        resetPagination (std::move (entry.pagination));
        setAppendError (std::move (entry.appendError));
        state.appendLimitReached = entry.appendLimitReached;
        state.artistAlbums = std::move (entry.artistAlbums);
        artistAlbumCursors = std::move (entry.artistAlbumCursors);
        state.showingArtistAlbums = entry.showingArtistAlbums;
        state.searchGroup = entry.searchGroup;
        state.canNavigateBack = ! navigationStack.empty();
        state.canNavigateForward = ! forwardStack.empty();
        clearError();
        clearMessage();
        ++state.revision;
    }

    void presentPage (CatalogPage received, juce::StringArray prior, bool pushNavigation)
    {
        const auto* current = state.page.get();
        const bool sameOrigin = current && current->sameOrigin (received);
        const bool sameEntity = sameOrigin && current->action == received.action
            && current->entityId == received.entityId && received.entityId.isNotEmpty();
        if (sameEntity && ! received.cursor.isEmpty())
            received.firstTrackIndex = current->nextCursor == received.cursor
                ? current->firstTrackIndex + static_cast<int> (current->items.size())
                : juce::jmax (0, current->firstTrackIndex - static_cast<int> (received.items.size()));
        if (pushNavigation && (! current || ! current->sameDestination (received)))
        {
            ++state.navigationBranch;
            forwardStack.clear();
            if (! sameOrigin)
                navigationStack.clear();
            else
            {
                if (navigationStack.size() >= 16) navigationStack.erase (navigationStack.begin());
                navigationStack.push_back (currentNavigation());
            }
        }
        if (! sameEntity) state.showingArtistAlbums = false;
        if (pushNavigation) state.searchGroup = received.searchGroup;
        if (received.action != "artist"
            || (state.artistAlbums && (state.artistAlbums->sourceId != received.sourceId
                || state.artistAlbums->provider != received.provider
                || state.artistAlbums->digest != received.digest
                || state.artistAlbums->artistId != received.entityId)))
        {
            state.artistAlbums.reset();
            artistAlbumCursors.clear();
        }
        received.visit = std::make_shared<CatalogPage::Visit>();
        state.page = std::make_shared<const CatalogPage> (std::move (received));
        resetPagination ({ std::move (prior), {}, 0 });
        state.canNavigateBack = ! navigationStack.empty();
        state.canNavigateForward = ! forwardStack.empty();
    }

    struct PageRequest
    {
        juce::String source, provider, action, input, cursor, account, artistTrack;
        int group;
        bool operator== (const PageRequest&) const = default;
    };
    std::optional<PageRequest> pendingPage;

    void fetch (juce::String id, juce::String provider, juce::String action, juce::String input,
                juce::String cursor, juce::StringArray prior, bool pushNavigation = false, int requestedGroup = 1,
                juce::String accountBinding = {}, juce::String artistTrackId = {})
    {
        auto installed = byId (state.configuration.importedSources, id);
        const bool lookup = action == "lookupArtist";
        if (installed == state.configuration.importedSources.end()
            || (! lookup && ! OnlineMusicCatalog::supports (*installed, provider, action == "artistTracks" ? "search" : action)))
        { finish (Status::fail ("library.catalogueActionRequired")); return; }
        if ((action == "album" || action == "artist") && state.page && state.page->sourceId == id
            && state.page->provider == provider && state.page->digest == installed->digest)
            accountBinding = state.page->accountBinding;
        PageRequest request { id, provider, action, input, cursor, accountBinding, artistTrackId, requestedGroup };
        if (pendingPage == request) return;
        begin ([this, service = reader(), source = *installed, provider, action, input, cursor, prior, pushNavigation,
                requestedGroup, accountBinding, lookup, artistTrackId, previous = pushNavigation ? nullptr : state.page] (const Flag& flag)
        {
            CatalogPage page;
            auto status = lookup ? service.artistByName (source, provider, input, artistTrackId, *flag, page, accountBinding)
                                 : service.page (source, provider, action, input, cursor, *flag, page, accountBinding, requestedGroup, previous.get());
            if (status.wasOk() && page.nextCursor.isNotEmpty() && (page.nextCursor == cursor || prior.contains (page.nextCursor)))
                status = Status::fail ("library.repeatedPageCursor");
            post (flag, [this, status, received = std::move (page), prior, pushNavigation] () mutable
            {
                if (status.wasOk())
                {
                    publicInfo->remember (received);
                    presentPage (std::move (received), std::move (prior), pushNavigation);
                }
                finish (status);
            });
        }, sourceBinding (*installed, state.configuration, provider), CatalogueOrigin { id, provider });
        pendingPage = std::move (request);
    }

    struct Collection
    {
        juce::String sourceId, provider, entityId, accountBinding;
    };
    struct CollectionStart
    {
        bool shuffled;
        int row;
        int earlyRow = -1;
        juce::String earlyId;
        bool randomStart() const { return shuffled && row < 0; }
    };
    struct PlaybackContext
    {
        juce::String loadedId, inputId;
        TransportIntent intent;
        bool shuffled, systemPlayback;
        std::vector<juce::String> occurrences;
        bool operator== (const PlaybackContext&) const = default;
    };
    PlaybackContext playbackContext() const
    {
        PlaybackContext context { player.getLoadedTrackId(), player.selectedAudioInput.id,
                                  player.playbackCoordinator.getIntent(), player.playlist.isShuffleEnabled(),
                                  player.isSystemPlaybackEnabled(), {} };
        context.occurrences.reserve (player.playlist.getTracks().size());
        for (const auto& track : player.playlist.getTracks()) context.occurrences.push_back (track.id);
        return context;
    }
    void collectPlaylist (Collection, juce::String savedId, PlaylistCompletion = {}, std::optional<CollectionStart> = {},
                          bool keepLocalCopy = false);
    PlayerController& player;
    MusicSourceStore store;
    SearchHistory searchHistory { store.searchHistoryFile() };
    MusicSourceRuntime runtime;
    Flag lifetime = std::make_shared<std::atomic_bool> (false);
    OnlineMusicCatalog catalog;
    std::shared_ptr<SourceCredentials> credentials;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    std::shared_ptr<const MusicAccountClient::Transport> accountTransport;
   #endif
    MusicSourceView state;
    MusicSourceStore::Revision configRevision;
    Pagination pagination;
    juce::StringArray collectionCursors, artistAlbumCursors;
    std::vector<NavigationEntry> navigationStack, forwardStack;
    std::shared_ptr<PublicInfoCache> publicInfo = std::make_shared<PublicInfoCache>();
    std::shared_ptr<SourceWorker> foreground, artwork, artworkAhead, offlineWorker, queueWorker;
    struct SearchSession
    {
        explicit SearchSession (SearchSurface id) : surface (id) {}
        SearchSurface surface;
        GlobalSearchView view;
        std::vector<OfflineMessage> sourceErrors;
        I18n::Language errorLanguage = I18n::currentLanguage();
        std::array<std::shared_ptr<SourceWorker>, sourceScriptLimits::helperJobs> workers;
        size_t indexedCount = 0, bytes = 0;
        uint64_t indexedRevision = 0;
        std::map<juce::String, size_t> indexedCatalogRows;
    };
    SearchSession searches[2] { SearchSession (SearchSurface::page), SearchSession (SearchSurface::quick) };
    SearchSession& searchFor (SearchSurface surface) noexcept { return searches[static_cast<size_t> (surface)]; }
    LibraryFilter searchFilter;
    void searchLibrary (SearchSession&, juce::String query);
    void receiveSearchPage (SearchSession&, size_t index, const Status&, CatalogPage);
    Status useCatalogTracks (const CatalogPage&, const std::vector<int>&, CatalogTrackAction, const juce::String&, int);
    Status useLibraryTracks (const std::vector<juce::String>&, CatalogTrackAction, const juce::String&, int);
    std::vector<QueuedArtwork> preparedCovers;
    std::deque<TrackItem> coverQueue;
    juce::String loadingCoverId, loadingCoverKey;
    std::function<void (Status, juce::String)> promotedCover;
    struct Continuation
    {
        std::shared_ptr<const CatalogPage> page;
        juce::StringArray cursors;
        size_t bytes = 0;
        int count = 0;
        juce::String last;
        Binding binding;
        bool loading = false, failed = false;
        // An out-of-page first track stays at the tail until its original position arrives.
        int earlyRow = -1;
    };
    std::optional<Continuation> continuation;
    bool appendingToQueue = false;

    void stopAccountContinuation (const juce::String& id, const juce::String& provider)
    {
        catalog.invalidate (id, provider);
        if (continuation && continuation->page->sourceId == id && continuation->page->provider == provider
            && continuation->page->accountBinding.isNotEmpty())
            stopContinuation();
    }
    void stopContinuation()
    {
        if (continuation && continuation->loading) queueWorker->cancel();
        continuation.reset();
    }
    bool sameQueue() const
    {
        const auto& tracks = player.playlist.getTracks();
        return continuation && player.playlist.size() == continuation->count
            && ! tracks.empty() && tracks.back().id == continuation->last;
    }
    void followCollection (std::shared_ptr<const CatalogPage> page, juce::StringArray cursors, size_t bytes, int earlyRow = -1)
    {
        if (page->nextCursor.isEmpty() || cursors.size() >= collectionPageLimit || bytes >= collectionByteLimit) return;
        const auto& config = state.configuration;
        const auto installed = byId (config.importedSources, page->sourceId);
        if (installed == config.importedSources.end()) return;
        const auto& queue = player.playlist;
        continuation = Continuation { page, std::move (cursors), bytes, queue.size(), queue.getTracks().back().id,
            sourceBinding (*installed, config, page->provider) };
        continuation->earlyRow = earlyRow;
        continuation->failed = page == state.page && state.appendError.isNotEmpty();
    }
    void extendPage (bool detached);
    void appendToQueue (std::shared_ptr<const CatalogPage>, size_t bytes);

    std::map<juce::String, WebDavOfflineStore::Entry> offlineEntries;
    std::deque<OfflineTask> offlineQueue;
    std::set<juce::String> queuedKeys;
    std::map<juce::String, OfflineTask> stoppedDownloads;
    Flag offlineStop;
    Flag lyricFlag;
    Binding foregroundBinding, lyricsBinding, artworkBinding, artworkAheadBinding;
    std::optional<CatalogueOrigin> foregroundCatalogue;
    std::optional<PlaybackContext> playbackBeforeCollection;
    bool accountPending = false;
    std::shared_ptr<CandidateFile> candidate;
    void inspectScript (std::function<Status (const juce::File&, const std::atomic_bool&)> stage, juce::String link = {});
    std::shared_ptr<SourceWorker> updateWorker;
    void checkUpdates (juce::String requested, ScriptTransport);
    void forgetUpdateCheck (const juce::String& id)
    {
        eraseUpdateError (id);
        if (state.checkingUpdateId != id) return;
        updateWorker->cancel();
        state.checkingUpdateId.clear();
    }
};

PlayerMusicSources::PlayerMusicSources (PlayerController& p, MusicSourceStore s, MusicSourceRuntime r, std::shared_ptr<SourceCredentials> c)
    : impl (std::make_unique<Impl> (p, std::move (s), std::move (r), std::move (c))) {}
#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
PlayerMusicSources::PlayerMusicSources (PlayerController& p, MusicSourceStore s, MusicSourceRuntime r, std::shared_ptr<SourceCredentials> c,
                                      std::shared_ptr<const MusicAccountClient::Transport> transport)
    : PlayerMusicSources (p, std::move (s), std::move (r), std::move (c))
{
    impl->accountTransport = std::move (transport);
}
#endif
PlayerMusicSources::~PlayerMusicSources() = default;
const MusicSourceView& PlayerMusicSources::view() const
{
    const auto language = I18n::currentLanguage();
    if (impl->offlinePlaceholderLanguage && *impl->offlinePlaceholderLanguage != language) impl->renderOfflineRows();
    if (impl->offlineStatusLanguage != language) impl->refreshOfflineStatus();
    if (impl->viewTextLanguage != language) impl->refreshViewTexts();
    return impl->state;
}
PlayerMusicSources::OfflineMessage PlayerMusicSources::feedbackFormatter() const
{
    // The panel reads persistent configuration errors directly from the live view.
    if (impl->errorText && impl->state.error == impl->state.configurationError) return {};
    return impl->errorText ? impl->errorText : impl->messageText;
}
SearchHistory& PlayerMusicSources::searchHistory() { return impl->searchHistory; }
void PlayerMusicSources::cancel() { impl->cancel(); }

bool PlayerMusicSources::canSaveOffline (const TrackItem& track) const
{
    const auto key = impl->offlineKey (track.source);
    return track.libraryId.isNotEmpty() && key.isNotEmpty() && ! impl->queuedKeys.contains (key);
}

juce::String PlayerMusicSources::savedOfflineKey (const TrackItem& track) const
{
    const auto key = impl->offlineKey (track.source);
    const auto entry = impl->offlineEntries.find (key);
    return entry != impl->offlineEntries.end() && entry->second.matches (track.source) ? key : juce::String {};
}

PlayerMusicSources::OfflineMessage PlayerMusicSources::saveOffline (const std::vector<TrackItem>& tracks, DownloadCompletion completion)
{
    auto batch = std::make_shared<Impl::OfflineBatch>();
    batch->done = std::move (completion);
    for (const auto& track : tracks)
    {
        const auto* connection = impl->webDavConnection (track.source);
        if (! connection || track.libraryId.isEmpty()) continue;
        const auto key = WebDavOfflineStore::trackKey (*connection, track.source);
        const auto saved = impl->offlineEntries.find (key);
        if (saved != impl->offlineEntries.end() && saved->second.matches (track.source)) continue;
        if (key.isEmpty() || ! impl->queuedKeys.insert (key).second) continue;
        const auto stopped = impl->stoppedDownloads.find (key);
        const auto received = stopped != impl->stoppedDownloads.end()
            && (track.source.sizeBytes <= 0 || track.source.sizeBytes == stopped->second.row.bytes)
            ? stopped->second.row.received : 0;
        impl->stoppedDownloads.erase (key);
        OfflineRecording row { key, track.title, {}, track.source.sizeBytes, Impl::DownloadState::queued, received };
        impl->offlineQueue.push_back ({ row, WebDavOfflineStore::accountKey (*connection),
                                        track.libraryId, track.source, *connection, batch });
        ++batch->total;
    }
    if (batch->total == 0)
    {
        if (batch->done) batch->done ([] { return I18n::tr ("library.noNewWebDAVRecordingsToQueueMessage"); }, false);
        return {};
    }
    impl->advanceOfflineQueue();
    return impl->state.offlineProgress >= 0 ? impl->offlineStatusText : OfflineMessage {};
}

void PlayerMusicSources::retryOffline (const juce::String& key)
{
    const auto found = impl->stoppedDownloads.find (key);
    if (found == impl->stoppedDownloads.end()) return;
    const auto& task = found->second;
    TrackItem track;
    if (const auto* current = impl->player.library.getTrack (task.libraryId)) track = *current;
    else { track.source = task.source; track.title = task.row.title; }
    if (impl->offlineKey (track.source) != key)
    {
        impl->setOfflineStatus ([] { return I18n::tr ("library.restoreBeforeRetry"); });
        ++impl->state.revision;
        return;
    }
    track.libraryId = task.libraryId;
    saveOffline ({ track });
}

void PlayerMusicSources::discardOfflineDownload (const juce::String& key)
{
    if (impl->state.offlineBusy || ! impl->stoppedDownloads.contains (key)) return;
    impl->state.offlineBusy = true;
    ++impl->state.revision;
    impl->offlineJobs().start ([this, archive = WebDavOfflineStore (impl->store), key] (const Flag& flag)
    {
        const auto result = archive.discardPartial (key);
        post (flag, [this, result, key]
        {
            if (result.wasOk()) impl->stoppedDownloads.erase (key);
            impl->setOfflineStatus ([result]
            {
                return result.wasOk() ? I18n::tr ("library.downloadDiscardedMessage") : I18n::mediaError (result.getErrorMessage());
            });
            impl->state.offlineBusy = false;
            impl->advanceOfflineQueue();
        });
    });
}

void PlayerMusicSources::removeOffline (const juce::String& key, OfflineCompletion completion)
{
    if (impl->state.offlineBusy) return;
    impl->state.offlineBusy = true;
    impl->setOfflineStatus ([] { return I18n::tr ("library.removingOfflineAudioAction"); });
    ++impl->state.revision;
    impl->offlineJobs().start ([this, archive = WebDavOfflineStore (impl->store), key, done = std::move (completion)] (const Flag& flag)
    {
        const auto result = archive.remove (key);
        auto stored = archive.entries();
        post (flag, [this, entries = std::move (stored), result, key, done] () mutable
        {
            impl->resetSavedPreloads ([&] (const auto& source) { return impl->offlineKey (source) == key; });
            impl->assignOfflineEntries (std::move (entries));
            const auto message = [result]
            {
                return result.wasOk() ? I18n::tr ("library.offlineCopyRemovedMessage") : I18n::mediaError (result.getErrorMessage());
            };
            impl->setOfflineStatus (message);
            impl->state.offlineBusy = false;
            impl->advanceOfflineQueue();
            if (done) done (message(), result.failed());
        });
    });
}

void PlayerMusicSources::cancelOffline (const juce::String& key) { impl->cancelOffline (key); }

bool PlayerMusicSources::canPlayOffline (const juce::String& key) const
{
    if (impl->state.offlineBusy && ! impl->offlineStop) return false;
    const auto entry = impl->offlineEntries.find (key);
    const auto* track = entry != impl->offlineEntries.end()
        ? impl->player.library.getTrack (entry->second.libraryId) : nullptr;
    return track && track->available && impl->offlineKey (track->source) == key && entry->second.matches (track->source);
}

void PlayerMusicSources::playOffline (const juce::String& key)
{
    if (canPlayOffline (key) && impl->player.playLibraryTracks ({ impl->offlineEntries.at (key).libraryId }))
        impl->setOfflineStatus ([] { return I18n::tr ("library.preparingOfflinePlaybackAction"); });
    else impl->setOfflineStatus ([] { return I18n::tr ("library.libraryRecordingMissing"); });
    ++impl->state.revision;
}

void PlayerMusicSources::inspect (juce::File file)
{
    impl->inspectScript ([input = std::move (file)] (const juce::File& destination, const std::atomic_bool&)
        { return copyPrivate (input, destination); });
}

void PlayerMusicSources::inspectUrl (juce::String address, ScriptTransport transport)
{
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    const auto url = address.trim();
    impl->inspectScript ([url, fetch = std::move (transport)] (const juce::File& destination, const std::atomic_bool& cancelled)
    {
        juce::MemoryBlock bytes;
        if (auto status = downloadScript (url, bytes, cancelled, fetch); status.failed()) return status;
        return writePrivate (destination, [&] (int out)
        {
            return ::write (out, bytes.getData(), bytes.getSize()) == static_cast<ssize_t> (bytes.getSize())
                ? Status::ok() : Status::fail ("library.saveDownload");
        });
    }, ImportedMusicSource::canRememberScriptUrl (url) ? url : juce::String {});
   #else
    juce::ignoreUnused (address, transport);
    impl->report (Status::fail ("library.scriptsUnsupported"));
   #endif
}

void PlayerMusicSources::Impl::inspectScript (std::function<Status (const juce::File&, const std::atomic_bool&)> stage,
                                              juce::String link)
{
    if constexpr (! MusicSourceRuntime::available)
    {
        report (Status::fail ("library.scriptsUnsupported"));
        return;
    }
    candidate.reset();
    state.inspected.reset();
    auto copy = std::make_shared<CandidateFile> (store.scriptsDirectory().getChildFile (juce::Uuid().toString() + ".stage"));
    begin ([this, inspector = runtime, prepare = std::move (stage), copy, link] (const Flag& flag)
    {
        auto status = prepare (copy->file, *flag);
        if (*flag) return;
        ImportedMusicSource value;
        if (status.wasOk())
        {
            auto inspected = inspector.inspect (copy->file, *flag);
            status = inspected.status;
            value = std::move (inspected.value);
            value.scriptUrl = link;
        }
        post (flag, [this, copy, outcome = std::move (status), inspected = std::move (value)] () mutable
        {
            if (outcome.wasOk()) { candidate = copy; state.inspected = std::move (inspected); }
            finish (outcome);
        });
    });
}

void PlayerMusicSources::discardInspected()
{
    impl->state.inspected.reset();
    impl->candidate.reset();
    impl->clearError();
    impl->clearMessage();
    ++impl->state.revision;
}

void PlayerMusicSources::checkForSourceUpdates (ScriptTransport transport)
{
    impl->checkUpdates ({}, std::move (transport));
}

void PlayerMusicSources::checkSourceUpdate (const juce::String& id, ScriptTransport transport)
{
    if (id.isNotEmpty()) impl->checkUpdates (id, std::move (transport));
}

void PlayerMusicSources::Impl::checkUpdates (juce::String requested, ScriptTransport transport)
{
    const bool automatic = requested.isEmpty();
    const auto& sources = state.configuration.importedSources;
    if (automatic)
    {
        if (state.checkingUpdateId.isNotEmpty()) return;
        const auto now = juce::Time::currentTimeMillis();
        const auto due = std::find_if (sources.begin(), sources.end(), [now] (const auto& source)
        {
            const auto last = source.lastUpdateCheckMs;
            return source.automaticUpdates && source.scriptUrl.isNotEmpty()
                && (last <= 0 || last > now || now - last >= 24 * 60 * 60 * 1000);
        });
        if (due == sources.end()) return;
        requested = due->id;
    }
    const auto source = byId (sources, requested);
    if (source == sources.end() || state.checkingUpdateId == requested) return;
    ++state.revision;
    if (source->scriptUrl.isEmpty())
    {
        setUpdateError (requested, keyText ("library.linkForUpdatesHint"));
        return;
    }

    // A manual request takes priority over scheduled work without touching catalogue or audio jobs.
    if (! updateWorker) updateWorker = std::make_shared<SourceWorker>();
    state.checkingUpdateId = requested;
    eraseUpdateError (requested);
    updateWorker->start ([this, id = requested, url = source->scriptUrl, digest = source->digest, automatic,
                          fetch = std::move (transport)] (const Flag& flag)
    {
        juce::MemoryBlock bytes;
        auto status = downloadScript (url, bytes, *flag, fetch);
        if (*flag) return;
        if (status.wasOk() && ! moonwake::isStrictUtf8 ({ static_cast<const char*> (bytes.getData()), bytes.getSize() }))
            status = Status::fail ("library.downloadEncoding");
        const bool changed = status.wasOk() && juce::SHA256 (bytes.getData(), bytes.getSize()).toHexString() != digest;
        post (flag, [this, id, url, digest, automatic, fetch, status, changed]
        {
            state.checkingUpdateId.clear();
            ++state.revision;
            auto& installed = state.configuration.importedSources;
            const auto current = byId (installed, id);
            if (current != installed.end() && current->scriptUrl == url && current->digest == digest
                && (! automatic || current->automaticUpdates))
            {
                auto next = state.configuration;
                auto& updated = next.importedSources[static_cast<size_t> (current - installed.begin())];
                updated.lastUpdateCheckMs = juce::Time::currentTimeMillis();
                if (status.wasOk()) updated.updateAvailable = changed;
                else setUpdateError (id, status.describe);
                if (auto result = configurationResult (store.save (next, &configRevision)); result.failed())
                {
                    setUpdateError (id, result.describe);
                    return; // The unchanged timestamp would immediately schedule another check.
                }
                current->lastUpdateCheckMs = updated.lastUpdateCheckMs;
                current->updateAvailable = updated.updateAvailable;
            }
            if (automatic) checkUpdates ({}, fetch);
        });
    });
}

juce::Result PlayerMusicSources::setAutomaticUpdates (const juce::String& id, bool enabled)
{
    auto next = impl->state.configuration;
    const auto source = byId (next.importedSources, id);
    if (source == next.importedSources.end() || source->scriptUrl.isEmpty())
        return impl->report (Status::fail ("library.linkScriptFirst"));
    source->automaticUpdates = enabled;
    return impl->save (std::move (next), false);
}

juce::Result PlayerMusicSources::acceptInspected (juce::String replaceId)
{
    if (! impl->state.inspected || ! impl->candidate) return impl->report (Status::fail ("library.inspectAScriptFirstMessage"));
    auto source = *impl->state.inspected;
    auto next = impl->state.configuration;
    auto old = byId (next.importedSources, replaceId);
    if (replaceId.isNotEmpty() && old == next.importedSources.end()) return impl->report (Status::fail ("library.unknownSourceToUpdateMessage"));
    if (source.scriptUrl.isNotEmpty())
    {
        source.automaticUpdates = old == next.importedSources.end() || old->scriptUrl.isEmpty() || old->automaticUpdates;
        source.lastUpdateCheckMs = juce::Time::currentTimeMillis();
    }
    juce::File obsolete, backup;
    bool createdBackup = false, createdRevision = false;
    if (old != next.importedSources.end())
    {
        if (source.digest == old->digest)
        {
            if (source.scriptUrl.isEmpty()) return impl->report (Status::fail ("library.thisVersionIsAlreadyInstalledMessage"));
            old->scriptUrl = source.scriptUrl;
            old->automaticUpdates = source.automaticUpdates;
            old->lastUpdateCheckMs = source.lastUpdateCheckMs;
            old->updateAvailable = false;
            auto result = impl->save (std::move (next), false);
            if (result.wasOk())
            {
                impl->forgetUpdateCheck (replaceId);
                discardInspected();
            }
            return result;
        }
        source.id = old->id;
        source.enabled = old->enabled;
        source.allowInsecureHttp = old->allowInsecureHttp;
        backup = ownedFile (impl->store, old->id, old->digest);
        if (auto kept = installRevision (old->scriptFile, backup, old->digest, createdBackup); kept.failed()) return impl->report (kept);
        source.rollbackDigest = old->digest;
        obsolete = ownedFile (impl->store, old->id, old->rollbackDigest);
    }
    else source.id = juce::Uuid().toString();
    source.scriptFile = ownedFile (impl->store, source.id, source.digest);
    if (auto copied = installRevision (impl->candidate->file, source.scriptFile, source.digest, createdRevision); copied.failed())
    {
        if (createdBackup) backup.deleteFile();
        return impl->report (copied);
    }
    if (old != next.importedSources.end()) *old = source;
    else next.importedSources.push_back (source);
    auto result = impl->save (std::move (next), source.enabled);
    if (result.wasOk())
    {
        impl->forgetUpdateCheck (source.id);
        if (obsolete != juce::File {} && obsolete != source.scriptFile) obsolete.deleteFile();
        impl->state.inspected.reset(); impl->candidate.reset();
    }
    else
    {
        if (createdRevision) source.scriptFile.deleteFile();
        if (createdBackup) backup.deleteFile();
    }
    return result;
}

juce::Result PlayerMusicSources::setEnabled (const juce::String& id, bool enabled)
{
    auto next = impl->state.configuration;
    auto source = byId (next.importedSources, id);
    if (source == next.importedSources.end()) return impl->report (Status::fail ("library.unknownMusicSourceMessage"));
    if (source->enabled == enabled) return Status::ok();
    source->enabled = enabled;
    return impl->save (std::move (next));
}

juce::Result PlayerMusicSources::setAllowInsecureHttp (const juce::String& id, bool allow)
{
    auto next = impl->state.configuration;
    auto source = byId (next.importedSources, id);
    if (source == next.importedSources.end()) return impl->report (Status::fail ("library.unknownMusicSourceMessage"));
    if (source->allowInsecureHttp == allow) return Status::ok();
    source->allowInsecureHttp = allow;
    return impl->save (std::move (next), source->enabled);
}

void PlayerMusicSources::rollback (const juce::String& id)
{
    auto source = byId (impl->state.configuration.importedSources, id);
    if (source == impl->state.configuration.importedSources.end() || source->rollbackDigest.isEmpty())
    { impl->finish (Status::fail ("library.noRollbackVersion")); return; }
    const auto previous = ownedFile (impl->store, id, source->rollbackDigest);
    impl->begin ([this, current = *source, previous, runtime = impl->runtime] (const Flag& flag)
    {
        auto inspected = runtime.inspect (previous, *flag);
        Status status = inspected.status;
        if (inspected.value.digest != current.rollbackDigest) status = Status::fail ("library.rollbackUnavailable");
        post (flag, [this, current, outcome = std::move (status), value = std::move (inspected.value)] () mutable
        {
            if (outcome.failed()) { impl->finish (outcome); return; }
            auto next = impl->state.configuration;
            value.id = current.id; value.enabled = current.enabled;
            value.allowInsecureHttp = current.allowInsecureHttp;
            value.scriptUrl = current.scriptUrl;
            value.automaticUpdates = current.automaticUpdates;
            value.lastUpdateCheckMs = current.lastUpdateCheckMs;
            value.updateAvailable = current.scriptUrl.isNotEmpty() && ! current.updateAvailable;
            *byId (next.importedSources, current.id) = std::move (value);
            const auto saved = impl->save (std::move (next), current.enabled);
            if (saved.wasOk()) impl->forgetUpdateCheck (current.id);
            impl->finish (saved);
            if (saved.wasOk() && current.scriptFile == ownedFile (impl->store, current.id, current.digest)) current.scriptFile.deleteFile();
        });
    }, sourceBinding (*source, impl->state.configuration));
}

juce::Result PlayerMusicSources::removeSource (const juce::String& id)
{
    auto next = impl->state.configuration;
    auto it = byId (next.importedSources, id);
    if (it == next.importedSources.end()) return impl->report (Status::fail ("library.unknownMusicSourceMessage"));
    const auto source = *it;
    next.importedSources.erase (it);
    for (auto& [provider, p] : next.preferences)
    {
        if (p.catalog == id) p.catalog.clear();
        if (p.playback == id) { p.playback.clear(); p.quality.clear(); }
        if (p.lyrics == id) p.lyrics.clear();
    }
    auto saved = impl->save (std::move (next), source.enabled);
    if (saved.wasOk())
    {
        impl->forgetUpdateCheck (source.id);
        if (source.scriptFile == ownedFile (impl->store, id, source.digest)) source.scriptFile.deleteFile();
        if (auto backup = ownedFile (impl->store, id, source.rollbackDigest); backup != juce::File {}) backup.deleteFile();
    }
    return saved;
}

juce::Result PlayerMusicSources::selectCatalogue (const juce::String& provider, const juce::String& sourceId)
{
    auto next = impl->state.configuration;
    next.preferences[provider].catalog = sourceId;
    if (! OnlineMusicCatalog::selected (next, provider, false))
        return impl->report (Status::fail ("library.chooseAnEnabledCatalogueSourceMessage"));
    return impl->save (std::move (next));
}

juce::Result PlayerMusicSources::selectSources (const juce::String& provider, const MusicSourcePreference& choice)
{
    auto next = impl->state.configuration;
    if (! TrackSource::isValidIdentifier (provider)) return impl->report (Status::fail ("library.invalidProviderIDMessage"));
    const auto previous = next.preferences[provider];
    next.preferences[provider] = choice;
    auto* catalog = OnlineMusicCatalog::selected (next, provider, false);
    auto* playback = OnlineMusicCatalog::selected (next, provider, true);
    const bool playbackChanged = previous.playback != choice.playback || previous.quality != choice.quality;
    const bool catalogueChanged = previous.catalog != choice.catalog;
    if ((catalogueChanged && choice.catalog.isNotEmpty() && ! catalog)
        || (playbackChanged && choice.playback.isNotEmpty() && ! playback)
        || (playbackChanged && choice.quality.isNotEmpty() && (! playback || ! playback->providers.at (provider).qualities.contains (choice.quality))))
        return impl->report (Status::fail ("library.qualityRequired"));
    if (choice.lyrics != previous.lyrics && choice.lyrics.isNotEmpty() && choice.lyrics != MusicSourcePreference::lrclib
        && ! OnlineMusicCatalog::contentSource (next, provider, "lyrics"))
        return impl->report (Status::fail ("library.lyricsSourceRequired"));
    return impl->save (std::move (next), catalogueChanged || playbackChanged);
}

juce::Result PlayerMusicSources::saveConnection (const WebDavDraft& draft)
{
    auto next = impl->state.configuration;
    WebDavConnection connection;
    if (auto status = draftConnection (draft, next, connection); status.failed()) return impl->report (status);
    if (connection.name.isEmpty()) return impl->report (Status::fail ("library.enterAConnectionNameMessage"));
    auto it = byId (next.webDavConnections, draft.id);
    const auto oldCredential = it == next.webDavConnections.end() ? juce::String {} : it->credentialId;
    const auto previous = it == next.webDavConnections.end() ? std::optional<WebDavConnection> {} : std::optional (*it);
    if (connection.id.isEmpty()) connection.id = juce::Uuid().toString();
    auto& credentials = *impl->credentials;
    bool wroteCredential = false;
    if (connection.username.isNotEmpty() && draft.password)
    {
        connection.credentialId = juce::Uuid().toString();
        auto written = credentials.write (connection.credentialId, *draft.password);
        if (written.failed()) return impl->report (written);
        wroteCredential = true;
    }
    if (it == next.webDavConnections.end()) next.webDavConnections.push_back (connection);
    else *it = connection;
    auto saved = impl->save (std::move (next), false);
    if (saved.failed())
    {
        if (wroteCredential) static_cast<void> (credentials.remove (connection.credentialId));
        return saved;
    }
    if (previous && ! sameConnection (*previous, connection))
        impl->player.refreshRemoteSources ([&] (const TrackSource& source)
            { return source.kind == TrackSource::Kind::webdav && source.connectionId == connection.id; },
            WebDavOfflineStore::accountKey (*previous) != WebDavOfflineStore::accountKey (connection));
    return impl->committedConnection (keyText ("library.webdavConnectionSavedMessage"), oldCredential != connection.credentialId ? oldCredential : juce::String {});
}

juce::Result PlayerMusicSources::removeConnection (const juce::String& id)
{
    auto next = impl->state.configuration;
    auto it = byId (next.webDavConnections, id);
    if (it == next.webDavConnections.end()) return impl->report (Status::fail ("library.unknownWebDAVConnectionMessage"));
    auto credential = it->credentialId;
    next.webDavConnections.erase (it);
    auto saved = impl->save (std::move (next), false);
    if (saved.wasOk())
    {
        impl->player.refreshRemoteSources ([&] (const TrackSource& source)
            { return source.kind == TrackSource::Kind::webdav && source.connectionId == id; }, true);
        return impl->committedConnection (keyText ("library.webdavConnectionRemovedMessage"), credential);
    }
    return saved;
}

PlayerMusicSources::BrowseRequest PlayerMusicSources::browse (WebDavDraft draft, juce::String directory)
{
    impl->state.entries.clear();
    impl->state.directory.clear();
    impl->state.browsedConnectionId.clear();
    WebDavConnection connection;
    if (auto status = draftConnection (draft, impl->state.configuration, connection); status.failed())
    { impl->finish (status); return {}; }
    const auto saved = byId (impl->state.configuration.webDavConnections, draft.id);
    const bool importable = saved != impl->state.configuration.webDavConnections.end() && sameConnection (*saved, connection)
        && (draft.username.isEmpty() || ! draft.password);
    BrowseRequest request;
    request.token = impl->begin ([this, connection, directory, importable, password = std::move (draft.password)] (const Flag& flag)
    {
        auto response = WebDavClient::list (connection, directory, SourceCredentials {}, flag.get(), password);
        post (flag, [this, directory, id = importable ? connection.id : juce::String {}, listing = std::move (response)] () mutable
        {
            impl->state.entries = std::move (listing.entries);
            impl->state.browsedConnectionId = listing.error.isEmpty() ? id : juce::String {};
            impl->state.directory = directory;
            impl->finish (listing.error.isEmpty() ? Status::ok() : Status::fail (listing.error));
        });
    }, connectionBinding (impl->state.configuration, connection.id));
    return request;
}

bool PlayerMusicSources::isBrowsePending (const BrowseRequest& request) const
{
    return impl->foreground && impl->foreground->isPending (request.token.lock());
}

void PlayerMusicSources::cancelBrowse (const BrowseRequest& request)
{
    if (isBrowsePending (request)) impl->cancel();
}

void PlayerMusicSources::importDirectory (juce::String id, juce::String directory, juce::String target)
{
    auto it = byId (impl->state.configuration.webDavConnections, id);
    auto root = WebDavClient::normaliseRelativePath (directory);
    const auto& view = impl->state;
    const bool listed = root && (*root == view.directory || std::any_of (view.entries.begin(), view.entries.end(),
        [&] (const auto& entry) { return entry.directory && entry.path == *root; }));
    if (it == view.configuration.webDavConnections.end() || id != view.browsedConnectionId || ! listed)
    { impl->finish (Status::fail ("library.webDavLocationRequired")); return; }
    impl->begin ([this, connection = *it, rootPath = *root, target] (const Flag& flag)
    {
        std::vector<TrackMetadataResult> prepared;
        int directories = 0;
        auto progressQueued = std::make_shared<std::atomic_bool> (false);
        auto status = WebDavLibraryImport::discover (connection, rootPath, *flag, prepared, directories,
            [this, flag, progressQueued] (int folders, int count)
            {
                if (progressQueued->exchange (true)) return;
                post (flag, [this, folders, count, progressQueued]
                {
                    *progressQueued = false;
                    impl->state.processed = folders;
                    impl->setMessage ([count]
                    {
                        return I18n::format (count == 1 ? "library.foundTrackOne" : "library.foundTracks",
                                             {{ "count", juce::String (count) }});
                    });
                    ++impl->state.revision;
                });
            });
        post (flag, [this, status, directories, target, tracks = std::move (prepared)] () mutable
        {
            impl->state.processed = directories;
            if (status.wasOk())
            {
                const auto count = static_cast<int> (tracks.size());
                const auto summary = impl->player.importPreparedTracks (std::move (tracks), target);
                if (summary == I18n::format (count == 1 ? "library.importedTrackOne" : "library.importedTracks",
                                             {{ "count", juce::String (count) }}))
                    impl->setMessage ([count]
                    {
                        return I18n::format (count == 1 ? "library.importedTrackOne" : "library.importedTracks",
                                             {{ "count", juce::String (count) }});
                    });
                else
                    impl->setMessage (diagnosticText (summary));
            }
            impl->finish (status);
        });
    }, connectionBinding (impl->state.configuration, id));
}

void PlayerMusicSources::importFile (const juce::String& id, const WebDavEntry& entry, juce::String target)
{
    auto it = byId (impl->state.configuration.webDavConnections, id);
    const auto& view = impl->state;
    auto listed = std::find_if (view.entries.begin(), view.entries.end(), [&] (const auto& row) { return row.path == entry.path; });
    auto item = it != view.configuration.webDavConnections.end() && id == view.browsedConnectionId && listed != view.entries.end()
        ? WebDavLibraryImport::prepareFile (*it, *listed) : std::nullopt;
    if (! item) { impl->finish (Status::fail ("library.chooseASupportedWebDAVAudioFileMessage")); return; }
    impl->endForeground();
    const auto summary = impl->player.importPreparedTracks ({ std::move (*item) }, target);
    if (summary == I18n::format ("library.importedTrackOne", {{ "count", "1" }}))
        impl->setMessage ([] { return I18n::format ("library.importedTrackOne", {{ "count", "1" }}); });
    else
        impl->setMessage (diagnosticText (summary));
    impl->report (Status::ok());
}

void PlayerMusicSources::collections (juce::String id, juce::String provider, bool loadMore)
{
    loadCollections (std::move (id), std::move (provider), loadMore, false);
}

void PlayerMusicSources::refreshCollections (juce::String id, juce::String provider)
{
    impl->catalog.invalidate (id, provider);
    collections (std::move (id), std::move (provider));
}

void PlayerMusicSources::accountPlaylists (juce::String id, juce::String provider, bool loadMore)
{
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    const auto& installed = impl->state.configuration.importedSources;
    const auto source = byId (installed, id);
    if (source != installed.end() && OnlineMusicCatalog::supports (*source, provider, "collections")
        && source->providers.at (provider).account.usesWebsite())
    {
        impl->setDirectory (id, provider, true);
        const auto& saved = source->providers.at (provider).account.website.saved;
        if (! saved.empty())
        {
            auto page = std::make_shared<CatalogCollectionPage>();
            page->sourceId = id;
            page->provider = provider;
            page->digest = source->digest;
            page->personal = true;
            page->accountBinding = source->providers.at (provider).account.website.profileID;
            for (const auto& item : saved)
                page->items.push_back ({ item.id, item.name, "playlist", {}, item.previewArtworkUrl, item.category,
                                         ArtworkStore::playlistCoverKey (page->accountBinding, item.id) });
            page->total = static_cast<juce::int64> (page->items.size());
            impl->state.collections = std::move (page);
        }
        impl->clearMessage();
        impl->finish (Status::ok());
        return;
    }
   #endif
    loadCollections (std::move (id), std::move (provider), loadMore, true);
}

bool PlayerMusicSources::accountRequestPending() const { return impl->accountPending; }

void PlayerMusicSources::loadCollections (juce::String id, juce::String provider, bool loadMore, bool personal)
{
    const auto& view = impl->state;
    if (loadMore && (view.busy || view.appending || view.appendingCollections)) return;
    auto installed = byId (impl->state.configuration.importedSources, id);
    if (installed == impl->state.configuration.importedSources.end()
        || ! OnlineMusicCatalog::supports (*installed, provider, "collections")
        || ! OnlineMusicCatalog::supports (*installed, provider, "playlist"))
    { impl->finish (Status::fail ("library.collectionSourceRequired")); return; }
    if (personal && installed->providers.at (provider).account.serviceUrl.isEmpty())
    { impl->finish (Status::fail ("library.publicPlaylistsOnly")); return; }
    const auto previous = loadMore ? impl->state.collections : nullptr;
    if (loadMore && (! previous || previous->sourceId != id || previous->provider != provider
        || previous->personal != personal || previous->digest != installed->digest || previous->nextCursor.isEmpty()))
    { impl->finish (Status::fail ("library.theCollectionListHasNoNextPageMessage")); return; }
    if (personal) impl->setDirectory (id, provider);
    else impl->setDirectory();
    const auto priorBinding = personal && impl->state.collections ? impl->state.collections->accountBinding : juce::String {};
    const auto cursor = previous ? previous->nextCursor : juce::String {};
    const auto prior = previous ? impl->collectionCursors : juce::StringArray {};
    // Refresh an existing public directory in place. An account or origin change still clears it immediately.
    if (! previous && (personal || ! view.collections || view.collections->sourceId != id
                       || view.collections->provider != provider || view.collections->digest != installed->digest))
        impl->resetCollections();
    auto load = [this, service = impl->reader(), source = *installed, provider, cursor, previous, prior, personal, priorBinding] (const Flag& flag)
    {
        CatalogCollectionPage page;
        auto status = service.directory (source, provider, cursor, *flag, page, personal,
                                         previous ? previous->accountBinding : juce::String {});
        if (*flag) return;
        if (status.wasOk() && page.nextCursor.isNotEmpty() && (page.nextCursor == cursor || prior.contains (page.nextCursor)))
            status = Status::fail ("library.repeatedCollectionCursor");
        if (status.wasOk() && previous)
        {
            page.accountName = previous->accountName;
            page.accountWarning = previous->accountWarning;
            for (const auto& item : page.items)
                if (std::any_of (previous->items.begin(), previous->items.end(), [&] (const auto& old) { return old.id == item.id; }))
                { status = Status::fail ("library.repeatedCollectionId"); break; }
            if (status.wasOk()) page.items.insert (page.items.begin(), previous->items.begin(), previous->items.end());
        }
        post (flag, [this, status, cursor, prior, personal, priorBinding, received = std::move (page)] () mutable
        {
            if (personal && cursor.isEmpty() && (status.failed() || priorBinding != received.accountBinding))
                impl->clearCataloguePage();
            if (status.wasOk())
            {
                impl->state.collections = std::make_shared<const CatalogCollectionPage> (std::move (received));
                impl->clearCollectionAppendError();
                impl->collectionCursors = prior;
                impl->collectionCursors.add (cursor);
            }
            if (cursor.isEmpty()) impl->finish (status);
            else
            {
                impl->endForeground();
                impl->setCollectionAppendError (status.describe);
                ++impl->state.revision;
            }
        });
    };
    const auto binding = sourceBinding (*installed, impl->state.configuration, provider);
    const Impl::CatalogueOrigin origin { id, provider };
    if (previous)
    {
        // Use the cancellable catalogue worker without disabling the visible rows.
        impl->clearCollectionAppendError();
        impl->startRequest (std::move (load), binding, origin);
        impl->state.appendingCollections = true;
    }
    else
    {
        impl->begin (std::move (load), binding, origin);
        impl->accountPending = personal;
    }
}

void PlayerMusicSources::accountPlaylist (juce::String id, juce::String provider, juce::String playlistId)
{
    const auto directory = impl->state.collections;
    if (! directory || ! directory->personal || directory->sourceId != id || directory->provider != provider
        || std::none_of (directory->items.begin(), directory->items.end(), [&] (const auto& row) { return row.id == playlistId; }))
    { impl->finish (Status::fail ("library.choosePersonalPlaylist")); return; }
    const auto& installed = impl->state.configuration.importedSources;
    const auto source = byId (installed, id);
    if (source == installed.end() || source->digest != directory->digest || ! source->providers.contains (provider)
        || (source->providers.at (provider).account.usesWebsite()
                ? source->providers.at (provider).account.website.profileID != directory->accountBinding
                : directory->accountBinding.isEmpty()))
    { impl->finish (Status::fail ("library.reopenPersonalPlaylists")); return; }
    impl->fetch (id, provider, "playlist", playlistId, {}, {}, true, 0, directory->accountBinding);
}

#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
juce::Result PlayerMusicSources::saveWebsitePlaylists (const juce::String& id, const juce::String& provider,
                                                       const juce::String& digest, WebsitePlaylists::Items items, juce::String profileID)
{
    auto next = impl->state.configuration;
    const auto source = byId (next.importedSources, id);
    if (source == next.importedSources.end() || source->digest != digest || ! source->enabled
        || ! source->providers.contains (provider) || ! source->providers.at (provider).account.usesWebsite()
        || impl->state.accountSourceId != id || impl->state.accountProvider != provider)
        return impl->report (Status::fail ("library.personalCatalogueChanged"));
    auto& web = source->providers.at (provider).account.website;
    auto& saved = web.saved;
    if (items.empty())
    {
        saved.clear();
        web.profileID.clear();
    }
    else if (profileID.isNotEmpty() && profileID != web.profileID)
    {
        web.profileID = profileID;
        saved = std::move (items);
    }
    else
    {
        for (auto& item : items)
        {
            auto existing = byId (saved, item.id);
            if (existing != saved.end())
            {
                existing->name = std::move (item.name);
                if (item.previewArtworkUrl.isNotEmpty()) existing->previewArtworkUrl = std::move (item.previewArtworkUrl);
                if (item.category.isNotEmpty()) existing->category = std::move (item.category);
                if (! item.tracks.isEmpty()) existing->tracks = std::move (item.tracks);
            }
            else saved.push_back (std::move (item));
        }
    }
    if (auto result = impl->save (std::move (next), false); result.failed()) return result;
    impl->stopAccountContinuation (id, provider);
    accountPlaylists (id, provider);
    return Status::ok();
}

void PlayerMusicSources::connectAccount (juce::String id, juce::String provider)
{
    const auto& config = impl->state.configuration;
    auto installed = byId (config.importedSources, id);
    if (installed == config.importedSources.end() || ! OnlineMusicCatalog::supports (*installed, provider, "collections")
        || installed->providers.at (provider).account.serviceUrl.isEmpty() || installed->providers.at (provider).account.usesWebsite())
    { impl->finish (Status::fail ("library.enabledAccountSourceRequired")); return; }
    impl->stopAccountContinuation (id, provider);
    impl->setDirectory (id, provider, true);
    impl->begin ([this, source = *installed, id, provider, auth = impl->credentials, transport = impl->accountTransport,
                  runtime = impl->runtime] (const Flag& flag)
    {
        auto status = MusicAccountClient::connect (source, provider, *auth, *flag,
            [this, flag, id, provider] (const MusicAccountClient::Prompt& challenge)
            {
                MusicAccountPrompt prompt { id, provider, challenge.textUrl, challenge.code, challenge.expiresIn,
                                            MusicAccountQR::render (challenge.url), challenge.scanned };
                post (flag, [this, display = std::move (prompt)] () mutable
                {
                    impl->state.accountPrompt = std::move (display);
                    ++impl->state.revision;
                });
            }, transport ? *transport : MusicAccountClient::systemTransport(), runtime);
        post (flag, [this, id, provider, status]
        {
            if (status.failed()) impl->finish (status);
            else accountPlaylists (id, provider);
        });
    }, sourceBinding (*installed, config, provider), Impl::CatalogueOrigin { id, provider });
    impl->accountPending = true;
}

void PlayerMusicSources::disconnectAccount (juce::String id, juce::String provider)
{
    const auto& config = impl->state.configuration;
    auto installed = byId (config.importedSources, id);
    if (installed == config.importedSources.end() || ! installed->providers.contains (provider)
        || installed->providers.at (provider).account.serviceUrl.isEmpty())
    { impl->finish (Status::fail ("library.chooseASourceWithAccountAccessMessage")); return; }
    if (installed->providers.at (provider).account.usesWebsite())
    {
        const auto digest = installed->digest;
        (void) saveWebsitePlaylists (id, provider, digest, {});
        return;
    }
    impl->stopAccountContinuation (id, provider);
    impl->setDirectory (id, provider, true);
    impl->forgetAccount (*installed, provider, true);
}
#endif

void PlayerMusicSources::retainCatalogueView (const juce::String& sourceId, const juce::String& provider)
{
    const auto& page = impl->state.page;
    const bool discardPage = page && (page->sourceId != sourceId || page->provider != provider);
    const bool cancelBrowse = impl->foregroundCatalogue && *impl->foregroundCatalogue != Impl::CatalogueOrigin { sourceId, provider };
    const bool discardAccount = impl->state.accountSourceId.isNotEmpty()
        && (impl->state.accountSourceId != sourceId || impl->state.accountProvider != provider);
    if (discardAccount) impl->setDirectory();
    else if (discardPage) impl->clearCataloguePage();
    if (cancelBrowse) impl->endForeground();
    if (discardPage || discardAccount || cancelBrowse) ++impl->state.revision;
}

void PlayerMusicSources::search (juce::String id, juce::String provider, juce::String input, int group)
{
    impl->fetch (std::move (id), std::move (provider), "search", input, {}, {}, true, juce::jlimit (0, 3, group));
    if (impl->state.busy) impl->state.searchingQuery = std::move (input);
}

const GlobalSearchView& PlayerMusicSources::globalSearchView (SearchSurface surface) const noexcept
{
    auto& session = impl->searchFor (surface);
    const auto language = I18n::currentLanguage();
    if (session.errorLanguage != language)
    {
        for (size_t i = 0; i < session.view.sources.size() && i < session.sourceErrors.size(); ++i)
            if (session.sourceErrors[i]) session.view.sources[i].error = session.sourceErrors[i]();
        session.errorLanguage = language;
    }
    return session.view;
}

void PlayerMusicSources::cancelGlobalSearch (SearchSurface surface)
{
    impl->searchLibrary (impl->searchFor (surface), {});
}

void PlayerMusicSources::refreshSearchPlaybackMode()
{
    const auto systemPlayback = impl->player.isSystemPlaybackEnabled();
    for (auto& search : impl->searches)
        for (auto& hit : search.view.results)
        {
            if (! hit.track.cueRange) continue;
            const auto* saved = impl->player.getLibrary().getTrack (hit.track.libraryId);
            hit.track.available = saved && RecordingVersions::canPlay (*saved, &impl->state.configuration, systemPlayback);
            ++search.view.revision;
        }
}

void PlayerMusicSources::Impl::searchLibrary (SearchSession& session, juce::String query)
{
    for (auto& worker : session.workers)
        if (worker) worker->cancel();
    auto& global = session.view;
    global.query = std::move (query);
    global.sources.clear();
    session.sourceErrors.clear();
    session.errorLanguage = I18n::currentLanguage();
    global.results.clear();
    global.generation = ++global.revision;
    session.bytes = session.indexedCount = 0;
    session.indexedCatalogRows.clear();
    session.indexedRevision = player.getStateRevision();
    if (global.query.isEmpty()) return;

    const auto& config = state.configuration;
    const auto& tracks = player.getLibrary().getTracks();
    searchFilter.setQuery (global.query);
    searchFilter.rebuild (tracks);
    for (int row = 0; row < searchFilter.visibleCount(); ++row)
    {
        const auto& track = tracks[static_cast<size_t> (searchFilter.playlistIndexForRow (row))];
        if (! track.inLibrary) continue;
        auto& result = global.results.emplace_back();
        result.surface = session.surface;
        result.generation = global.generation;
        result.track = track;
        result.track.libraryId = track.id;
        result.track.available = RecordingVersions::canPlay (track, &config, player.isSystemPlaybackEnabled());
        result.sourceName = sourceName (track, &result.sourceId);
        result.provider = track.source.provider;
        if (track.source.kind == TrackSource::Kind::catalog)
            session.indexedCatalogRows.emplace (track.source.identity(), global.results.size() - 1);
    }
    session.indexedCount = global.results.size();
}

void PlayerMusicSources::globalSearch (juce::String query, bool includeOnline, SearchSurface surface)
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + sourceScriptLimits::searchTimeout;
    query = query.trim();
    auto& session = impl->searchFor (surface);
    auto& view = session.view;
    if (view.query != query || ! view.sources.empty() || session.indexedRevision != impl->player.getStateRevision())
        impl->searchLibrary (session, query);
    if (! includeOnline || query.isEmpty()) return;

    struct Batch
    {
        struct Request { size_t index; std::shared_ptr<const ImportedMusicSource> source; juce::String provider; };
        std::vector<Request> requests;
        std::atomic<size_t> next { 0 };
    };
    auto batch = std::make_shared<Batch>();
    const auto& config = impl->state.configuration;
    std::set<juce::String> seen;
    for (const auto& source : config.importedSources)
    {
        std::shared_ptr<const ImportedMusicSource> snapshot;
        for (const auto& [provider, info] : source.providers)
        {
            if (! OnlineMusicCatalog::supports (source, provider, "search")) continue;
            const auto* selected = OnlineMusicCatalog::selected (config, provider, false);
            if ((selected && selected != &source) || ! seen.insert (provider).second) continue;
            if (! selected)
            {
                session.sourceErrors.push_back (keyText ("library.chooseCatalogFirst"));
                view.sources.push_back ({ {}, provider, info.name, session.sourceErrors.back()() });
                continue;
            }
            if (! snapshot) snapshot = std::make_shared<const ImportedMusicSource> (source);
            batch->requests.push_back ({ view.sources.size(), snapshot, provider });
            session.sourceErrors.push_back ({});
            view.sources.push_back ({ source.id, provider, info.name, {}, true });
        }
    }
    ++view.revision;
    // The runner shares its helper slots with playback and browsing. Let the next
    // free worker take a provider, so a slow response only occupies one slot.
    for (size_t i = 0; i < std::min (batch->requests.size(), session.workers.size()); ++i)
    {
        auto& worker = session.workers[i];
        if (! worker) worker = std::make_shared<SourceWorker>();
        worker->start ([this, surface, batch, service = impl->catalog, query, deadline] (const Flag& flag)
        {
            while (! *flag)
            {
                const auto next = batch->next.fetch_add (1);
                if (next >= batch->requests.size()) return;
                const auto& request = batch->requests[next];
                CatalogPage page;
                const auto until = std::min (deadline, Clock::now() + sourceScriptLimits::searchProviderTimeout);
                auto status = service.page (*request.source, request.provider, "search", query, {}, *flag, page, 1, until);
                post (flag, [this, surface, index = request.index, status, received = std::move (page)] () mutable
                {
                    impl->receiveSearchPage (impl->searchFor (surface), index, status, std::move (received));
                });
            }
        });
    }
}

void PlayerMusicSources::Impl::receiveSearchPage (SearchSession& session, size_t index, const Status& status, CatalogPage received)
{
    auto& global = session.view;
    auto& origin = global.sources[index];
    origin.loading = false;
    ++global.revision;
    if (status.failed())
    {
        session.sourceErrors[index] = status.describe;
        origin.error = status.getErrorMessage();
        return;
    }
    const auto bytes = pageBytes (received);
    if (session.bytes + bytes > collectionByteLimit)
    {
        session.sourceErrors[index] = keyText ("library.searchTooLarge");
        origin.error = session.sourceErrors[index]();
        return;
    }
    session.bytes += bytes;
    const auto page = std::make_shared<const CatalogPage> (std::move (received));
    const bool playable = OnlineMusicCatalog::canPlay (state.configuration, origin.provider);
    auto& hits = global.results;
    const auto first = hits.size();
    std::set<juce::String> seen;
    for (size_t row = 0; row < page->items.size(); ++row)
    {
        const auto& track = page->items[row].track;
        if (! seen.insert (track.source.itemId).second) continue;
        ++origin.count;
        const auto saved = session.indexedCatalogRows.find (track.source.identity());
        auto& hit = saved != session.indexedCatalogRows.end() ? hits[saved->second] : hits.emplace_back();
        hit.page = page;
        hit.row = static_cast<int> (row);
        hit.sourceOrder = index;
        if (saved != session.indexedCatalogRows.end()) continue;
        hit.surface = session.surface;
        hit.generation = global.generation;
        hit.track = track;
        hit.track.inLibrary = false;
        // Fuzzy catalogue matches can refer to a saved song outside the text filter.
        if (const auto* known = player.getLibrary().findTrackBySource (track.source))
        {
            hit.track.id = hit.track.libraryId = known->id;
            hit.track.inLibrary = known->inLibrary;
            hit.track.artworkCacheKey = known->artworkCacheKey;
            retainLibraryMetadata (hit.track, *known);
            if (known->inspectedPresentation)
            {
                hit.track.formatName = known->formatName;
                hit.track.sampleRate = known->sampleRate;
                hit.track.channelCount = known->channelCount;
                hit.track.bitDepth = known->bitDepth;
                hit.track.bitrateKbps = known->bitrateKbps;
                hit.track.inspectedPresentation = true;
            }
        }
        hit.track.available = playable;
        hit.sourceId = origin.sourceId;
        hit.provider = origin.provider;
        hit.sourceName = origin.sourceName;
    }
    // Preserve the indexed prefix, then interleave equal ranks in configured order.
    std::inplace_merge (hits.begin() + static_cast<ptrdiff_t> (session.indexedCount),
                        hits.begin() + static_cast<ptrdiff_t> (first), hits.end(),
                        [] (const auto& a, const auto& b)
                        { return std::tie (a.row, a.sourceOrder) < std::tie (b.row, b.sourceOrder); });
}

void PlayerMusicSources::playlist (juce::String id, juce::String provider, juce::String input)
{
    impl->fetch (std::move (id), std::move (provider), "playlist", std::move (input), {}, {}, true);
}
void PlayerMusicSources::artist (juce::String id, juce::String provider, juce::String artistId)
{
    impl->fetch (std::move (id), std::move (provider), "artist", std::move (artistId), {}, {}, true);
}
void PlayerMusicSources::artistByName (juce::String artistName, juce::String trackId)
{
    const auto current = impl->state.page;
    if (! current || impl->state.busy) return;
    impl->fetch (current->sourceId, current->provider, "lookupArtist", artistName.trim(), {}, {}, true,
                 1, current->accountBinding, std::move (trackId));
}
void PlayerMusicSources::artistAlbums (juce::String id, juce::String provider, juce::String artistId, bool loadMore)
{
    auto installed = byId (impl->state.configuration.importedSources, id);
    if (installed == impl->state.configuration.importedSources.end()
        || ! OnlineMusicCatalog::supports (*installed, provider, "artist")
        || ! OnlineMusicCatalog::validItemId (artistId))
    { impl->finish (Status::fail ("library.artistIdRequired")); return; }
    const auto previous = loadMore ? impl->state.artistAlbums : nullptr;
    if (loadMore && (! previous || previous->sourceId != id || previous->provider != provider
        || previous->digest != installed->digest || previous->artistId != artistId || previous->nextCursor.isEmpty()))
    { impl->finish (Status::fail ("library.theArtistAlbumListHasNoNextPageMessage")); return; }
    const auto cursor = previous ? previous->nextCursor : juce::String {};
    const auto prior = previous ? impl->artistAlbumCursors : juce::StringArray {};
    if (! previous) { impl->state.artistAlbums.reset(); impl->artistAlbumCursors.clear(); }
    impl->begin ([this, service = impl->catalog, source = *installed, provider, artistId, cursor, previous, prior] (const Flag& flag)
    {
        CatalogArtistAlbumsPage page;
        auto status = service.artistAlbums (source, provider, artistId, cursor, *flag, page);
        if (status.wasOk() && page.nextCursor.isNotEmpty() && (page.nextCursor == cursor || prior.contains (page.nextCursor)))
            status = Status::fail ("library.repeatedArtistAlbumCursor");
        if (status.wasOk() && previous)
        {
            for (const auto& item : page.items)
                if (std::any_of (previous->items.begin(), previous->items.end(), [&] (const auto& old) { return old.id == item.id; }))
                { status = Status::fail ("library.repeatedAlbumId"); break; }
            if (status.wasOk()) page.items.insert (page.items.begin(), previous->items.begin(), previous->items.end());
        }
        post (flag, [this, status, cursor, prior, received = std::move (page)] () mutable
        {
            if (status.wasOk())
            {
                impl->state.artistAlbums = std::make_shared<const CatalogArtistAlbumsPage> (std::move (received));
                impl->artistAlbumCursors = prior;
                impl->artistAlbumCursors.add (cursor);
            }
            impl->finish (status);
        });
    }, sourceBinding (*installed, impl->state.configuration, provider), Impl::CatalogueOrigin { id, provider });
}
void PlayerMusicSources::setShowingArtistAlbums (bool albums)
{
    auto& state = impl->state;
    if (state.busy || ! state.page || state.page->action != "artist" || state.showingArtistAlbums == albums) return;
    state.showingArtistAlbums = albums;
    ++state.revision;
}
void PlayerMusicSources::album (juce::String id, juce::String provider, juce::String albumId)
{
    impl->fetch (std::move (id), std::move (provider), "album", std::move (albumId), {}, {}, true);
}
void PlayerMusicSources::resetCatalogueHistory (bool keepBack)
{
    if (impl->forwardStack.empty() && (keepBack || impl->navigationStack.empty())) return;
    if (! keepBack) impl->navigationStack.clear();
    impl->forwardStack.clear();
    impl->state.canNavigateBack = ! impl->navigationStack.empty();
    impl->state.canNavigateForward = false;
    ++impl->state.revision;
}
void PlayerMusicSources::navigateBack()
{
    impl->navigate (false);
}
void PlayerMusicSources::navigateForward()
{
    impl->navigate (true);
}
juce::String PlayerMusicSources::collectionTitle (const MusicSourceConfiguration& config, const juce::String& sourceId,
    const juce::String& provider, const juce::String& id, const juce::String& fallback, bool personal)
{
    // Legacy website snapshots can have no profile ID. WebsiteTrackPage still reserves these two feed IDs.
    if (! personal && id != "web.liked" && id != "web.daily") return fallback;
    const auto source = byId (config.importedSources, sourceId);
    if (source == config.importedSources.end() || ! source->providers.contains (provider)) return fallback;
    const auto& account = source->providers.at (provider).account;
    if (account.usesWebsite())
    {
        if (! personal && std::none_of (account.website.saved.begin(), account.website.saved.end(),
            [&] (const auto& item) { return item.id == id && ! item.tracks.isEmpty(); })) return fallback;
        if (id == "web.liked" && account.website.likedPage.isNotEmpty()) return I18n::tr ("library.likedSongs");
        if (id == "web.daily" && account.website.dailyPage.isNotEmpty()) return I18n::tr ("library.dailyPicks");
        return fallback;
    }
    if (id == "mw.account.liked" && account.capabilities.contains ("liked")) return I18n::tr ("library.likedSongs");
    if (id == "mw.account.daily" && account.capabilities.contains ("daily")) return I18n::tr ("library.dailyPicks");
    if (id == "mw.account.recommendations" && account.capabilities.contains ("recommendations")) return I18n::tr ("library.recommendations");
    return fallback;
}

juce::String PlayerMusicSources::navigationTitle (bool forward) const
{
    const auto& stack = forward ? impl->forwardStack : impl->navigationStack;
    if (stack.empty() || ! stack.back().page) return {};
    const auto& page = *stack.back().page;
    if (page.action == "playlist")
        return collectionTitle (impl->state.configuration, page.sourceId, page.provider, page.playlistId, page.name,
                                page.accountBinding.isNotEmpty());
    return page.action == "search" ? page.input : page.name;
}
void PlayerMusicSources::setSearchGroup (int group)
{
    if (! impl->state.page || impl->state.page->action != "search"
        || group < 0 || group > 3 || impl->state.searchGroup == group) return;
    impl->state.searchGroup = group;
    ++impl->state.revision;
}

void PlayerMusicSources::appendPage (bool retry)
{
    auto& state = impl->state;
    const auto previous = state.page;
    if (! previous || previous->nextCursor.isEmpty() || state.busy || state.appending || state.appendLimitReached
        || (! retry && state.appendError.isNotEmpty())) return;

    if (retry && state.appendError.isNotEmpty()) impl->clearError();
    impl->extendPage (false);
}

bool PlayerMusicSources::hasPlaybackContinuation() const
{
    return impl->appendingToQueue || (impl->sameQueue() && ! impl->continuation->failed);
}

void PlayerMusicSources::continuePlaybackQueue()
{
    auto& next = impl->continuation;
    if (! next) return;
    if (! impl->sameQueue()) { impl->stopContinuation(); return; }
    if (next->loading || impl->playbackBeforeCollection
        || impl->player.playbackCoordinator.getIntent() != TransportIntent::playing) return;
    if (next->failed) return; // An explicit Retry in the catalogue can resume this queue.
    if (next->page == impl->state.page) appendPage();
    else impl->extendPage (true);
}

void PlayerMusicSources::Impl::appendToQueue (std::shared_ptr<const CatalogPage> page, size_t bytes)
{
    if (! sameQueue()) { stopContinuation(); return; }
    // Synchronisation during enqueue must keep the transport alive without requesting the same page twice.
    const juce::ScopedValueSetter<bool> appending (appendingToQueue, true);
    auto next = std::move (*continuation);
    continuation.reset();
    const auto first = next.page->items.size();
    next.cursors.add (next.page->nextCursor);
    next.bytes = bytes;
    next.page = std::move (page);
    next.loading = next.failed = false;
    if (next.page->items.size() > first)
    {
        publicInfo->extendQueue (*next.page, first);
        // Match the occurrence by position. Two entries may refer to the same recording.
        std::vector<juce::String> before, after;
        for (size_t i = first; i < next.page->items.size(); ++i)
        {
            if (static_cast<int> (i) == next.earlyRow) continue;
            auto track = next.page->items[i].track;
            track.inLibrary = false;
            auto& ids = static_cast<int> (i) < next.earlyRow ? before : after;
            ids.push_back (player.library.upsertTrack (std::move (track)));
        }
        if ((! before.empty() && ! player.insertLibraryTracks (before, static_cast<int> (first)))
            || (! after.empty() && ! player.enqueueLibraryTracks (after, false)))
        { report (Status::fail (player.getLastStatusMessage())); return; }
        next.count = player.playlist.size();
        next.last = player.playlist.getTracks().back().id;
    }
    if (next.page->nextCursor.isNotEmpty() && next.cursors.size() < collectionPageLimit && bytes < collectionByteLimit)
        continuation = std::move (next);
}

void PlayerMusicSources::Impl::extendPage (bool detached)
{
    const auto previous = detached ? continuation->page : state.page;
    const auto source = byId (state.configuration.importedSources, previous->sourceId);
    if (source == state.configuration.importedSources.end()) return;
    if (! detached && continuation && continuation->page == previous && continuation->loading) return;
    auto work = [this, service = reader(), installed = *source, previous, detached,
                 prior = detached ? continuation->cursors : cursorsThroughPage(),
                 retained = detached ? continuation->bytes : pagination.bytes] (const Flag& flag)
    {
        CatalogPage page;
        auto status = service.nextPage (installed, *previous, prior, *flag, page);
        if (*flag) return;
        std::shared_ptr<CatalogPage> merged;
        size_t bytes = 0;
        if (status.wasOk())
        {
            bytes = (retained == 0 ? pageBytes (*previous) : retained) + pageBytes (page);
            if (bytes <= collectionByteLimit)
            {
                // Build an immutable snapshot on the worker while existing rows remain in use.
                merged = std::make_shared<CatalogPage> (*previous);
                appendPageData (*merged, std::move (page));
            }
        }
        post (flag, [this, previous, detached, status, bytes, snapshot = std::move (merged)] () mutable
        {
            if (! detached) endForeground();
            const auto publish = [&] (auto& owner, Pagination& pages)
            {
                if (snapshot)
                {
                    pages.appended.push_back ({ previous->nextCursor, static_cast<int> (previous->items.size()) });
                    pages.bytes = bytes;
                    owner.page = snapshot;
                }
                owner.appendLimitReached = owner.page->nextCursor.isNotEmpty()
                    && (bytes >= collectionByteLimit || pages.appended.size() + 1 >= collectionPageLimit);
            };
            if (state.page == previous)
            {
                if (snapshot) publicInfo->remember (*snapshot, previous->items.size());
                publish (state, pagination);
                setAppendError (status.describe);
                ++state.revision;
            }
            else if (detached)
            {
                // Back/Forward should restore the same continuation that is driving the queue.
                for (auto* stack : { &navigationStack, &forwardStack })
                    for (auto& entry : *stack)
                        if (entry.page == previous)
                        {
                            publish (entry, entry.pagination);
                            entry.appendError = status.describe;
                        }
            }
            if (! continuation || continuation->page != previous) return;
            if (snapshot) appendToQueue (std::move (snapshot), bytes);
            else if (sameQueue() && status.failed())
            {
                continuation->loading = false;
                continuation->failed = true;
                if (detached)
                {
                    player.setRemoteError (status.getErrorMessage(), status.describe);
                    ++player.stateRevision;
                }
            }
            else stopContinuation();
        });
    };
    if (detached)
    {
        if (! queueWorker) queueWorker = std::make_shared<SourceWorker>();
        continuation->loading = true;
        queueWorker->start (std::move (work));
        return;
    }
    clearAppendError();
    state.appending = true;
    startRequest (std::move (work), sourceBinding (*source, state.configuration, previous->provider),
                  CatalogueOrigin { previous->sourceId, previous->provider });
}

void PlayerMusicSources::nextPage()
{
    if (! impl->state.page || impl->state.page->nextCursor.isEmpty()) return;
    const auto& p = *impl->state.page;
    impl->fetch (p.sourceId, p.provider, p.action, p.input, p.nextCursor, impl->cursorsThroughPage(), false, p.searchGroup, p.accountBinding);
}
void PlayerMusicSources::previousPage()
{
    if (! impl->state.page || impl->pagination.history.isEmpty()) return;
    auto history = impl->pagination.history;
    auto cursor = history[history.size() - 1];
    history.remove (history.size() - 1);
    const auto& p = *impl->state.page;
    impl->fetch (p.sourceId, p.provider, p.action, p.input, cursor, std::move (history), false, p.searchGroup, p.accountBinding);
}
void PlayerMusicSources::details (juce::String id, juce::String provider, juce::StringArray ids)
{
    auto it = byId (impl->state.configuration.importedSources, id);
    if (it == impl->state.configuration.importedSources.end()) { impl->finish (Status::fail ("library.unknownCatalogueSourceMessage")); return; }
    impl->begin ([this, service = impl->catalog, source = *it, provider, ids] (const Flag& flag)
    {
        CatalogPage page;
        page.sourceId = source.id; page.digest = source.digest; page.provider = provider; page.action = "details";
        auto status = service.details (source, provider, ids, *flag, page.items);
        post (flag, [this, status, received = std::move (page)] () mutable
        {
            if (status.wasOk())
            {
                impl->clearCataloguePage();
                impl->publicInfo->remember (received);
                received.visit = std::make_shared<CatalogPage::Visit>();
                impl->state.page = std::make_shared<const CatalogPage> (std::move (received));
            }
            impl->finish (status);
        });
    }, sourceBinding (*it, impl->state.configuration, provider), Impl::CatalogueOrigin { id, provider });
}

juce::Result PlayerMusicSources::useTracks (const std::vector<int>& rows, CatalogTrackAction action, juce::String target, int startIndex)
{
    if (! impl->state.page || rows.empty()) return impl->report (Status::fail ("library.chooseCatalogueTracksFirstMessage"));
    return impl->report (impl->useCatalogTracks (*impl->state.page, rows, action, target, startIndex));
}

juce::Result PlayerMusicSources::useSearchResult (const GlobalSearchResult& selected, CatalogTrackAction action,
                                                  juce::String target, OfflineMessage* describeError)
{
    const auto complete = [&] (Status status) -> juce::Result
    {
        if (describeError) *describeError = status.failed() ? status.describe : OfflineMessage {};
        return status;
    };
    auto& current = impl->searchFor (selected.surface).view;
    const auto hit = std::find_if (current.results.begin(), current.results.end(), [&] (const auto& row)
        { return selected.generation == row.generation && selected.track.id == row.track.id; });
    if (hit == current.results.end()) return complete (Status::fail ("library.resultsChanged"));
    const auto* saved = hit->page ? nullptr : impl->player.getLibrary().getTrack (hit->track.libraryId);
    if (! hit->page && (! saved || ! saved->inLibrary)) return complete (Status::fail ("library.songRemoved"));
    if (action == CatalogTrackAction::play || action == CatalogTrackAction::playNext || action == CatalogTrackAction::enqueue)
    {
        const auto& track = saved ? *saved : hit->page->items[static_cast<size_t> (hit->row)].track;
        if (! RecordingVersions::canPlay (track, &impl->state.configuration, impl->player.isSystemPlaybackEnabled()))
            return complete (Status::fail ("library.versionUnavailable"));
    }
    if (hit->page)
    {
        const auto status = impl->useCatalogTracks (*hit->page, { hit->row }, action, target, 0);
        if (status.wasOk() && ! hit->track.inLibrary && (action == CatalogTrackAction::library || action == CatalogTrackAction::favourite))
        {
            hit->track.inLibrary = true;
            hit->track.libraryId = impl->player.getLibrary().findTrackBySource (hit->track.source)->id;
            ++current.revision;
        }
        return complete (status);
    }
    return complete (impl->useLibraryTracks ({ saved->id }, action, target, 0));
}

Status PlayerMusicSources::Impl::useCatalogTracks (const CatalogPage& page, const std::vector<int>& rows,
                                                   CatalogTrackAction action, const juce::String& target, int startIndex)
{
    if (target.isNotEmpty())
    {
        auto* saved = player.library.getPlaylist (target);
        if (! saved || saved->smartRules) return Status::fail ("library.chooseASavedPlaylistMessage");
    }
    for (auto row : rows) if (row < 0 || static_cast<size_t> (row) >= page.items.size())
        return Status::fail ("library.catalogueSelectionHasChangedMessage");
    if (action == CatalogTrackAction::play && ! juce::isPositiveAndBelow (startIndex, static_cast<int> (rows.size())))
        return Status::fail ("library.chooseATrackToPlayMessage");
    std::vector<juce::String> ids;
    PublicInfoCache::QueueInfo queueInfo { page.sourceId, page.digest, {} };
    for (auto row : rows)
    {
        const auto& item = page.items[static_cast<size_t> (row)];
        auto track = item.track;
        if (action != CatalogTrackAction::play)
            publicInfo->rememberTrack (page, item);
        else if (! item.publicMusicInfo.isVoid())
            queueInfo.values[track.source.identity()] = item.publicMusicInfo;
        track.inLibrary = action == CatalogTrackAction::library || action == CatalogTrackAction::favourite;
        ids.push_back (player.library.upsertTrack (std::move (track)));
    }
    player.refreshQueueMetadata();
    ++player.stateRevision;
    if (action == CatalogTrackAction::play) publicInfo->replaceQueue (std::move (queueInfo));
    return useLibraryTracks (ids, action, target, startIndex);
}

Status PlayerMusicSources::Impl::useLibraryTracks (const std::vector<juce::String>& ids,
                                                   CatalogTrackAction action, const juce::String& target, int startIndex)
{
    if (target.isNotEmpty() && ! player.addTracksToSavedPlaylist (target, ids))
        return Status::fail (player.getLastStatusMessage());
    bool ok = true;
    if (action == CatalogTrackAction::play)
    {
        stopContinuation();
        ok = player.playLibraryTracks (ids, startIndex);
    }
    else if (action == CatalogTrackAction::enqueue || action == CatalogTrackAction::playNext)
        ok = player.enqueueLibraryTracks (ids, action == CatalogTrackAction::playNext);
    else if (action == CatalogTrackAction::favourite) ok = player.setTrackFavourites (ids, true);
    return ok ? Status::ok() : Status::fail (player.getLastStatusMessage());
}

void PlayerMusicSources::Impl::collectPlaylist (Collection collection, juce::String savedId, PlaylistCompletion completed,
                                                std::optional<CollectionStart> play, bool keepLocalCopy)
{
    const auto publish = [this, callback = std::move (completed)] (Status result, const juce::String& message = {})
    {
        finish (result);
        if (callback) callback (result.failed() ? result.getErrorMessage() : message, result.failed());
    };
    // Explicit updates read a fresh playlist. Playback and new imports use the open snapshot.
    const auto displayed = play || savedId.isEmpty() ? state.page : nullptr;
    const bool reuse = displayed && displayed->cursor.isEmpty();
    const auto action = displayed ? displayed->action : juce::String ("playlist");
    const auto provider = collection.provider;
    auto installed = byId (state.configuration.importedSources, collection.sourceId);
    if (installed == state.configuration.importedSources.end() || ! OnlineMusicCatalog::supports (*installed, provider, action))
    { publish (Status::fail ("library.originalSourceDisabled")); return; }
    const auto* target = savedId.isNotEmpty() ? player.library.getPlaylist (savedId) : nullptr;
    const auto original = target ? std::make_shared<const std::vector<PlaylistEntry>> (target->entries) : nullptr;
    if (savedId.isNotEmpty()) catalog.invalidate (collection.sourceId, provider);
    const auto input = displayed ? displayed->input : collection.entityId;
    const auto origin = play ? std::optional (CatalogueOrigin { installed->id, provider }) : std::nullopt;
    // Validate the exact occurrence on its original page even when earlier pages have different lengths.
    Pagination::Start selected {};
    if (play && play->row >= 0)
    {
        selected = { displayed->cursor, 0 };
        for (const auto& start : pagination.appended)
            if (start.firstRow <= play->row) selected = start;
    }
    begin ([this, service = reader(), source = *installed, provider, action, input, savedId, remoteId = collection.entityId,
            accountBinding = collection.accountBinding, publish, play, displayed, selected, reuse, original, keepLocalCopy,
            prior = reuse ? cursorsThroughPage() : juce::StringArray {}] (const Flag& flag)
    {
        auto staged = std::make_shared<PublicInfoCache>();
        staged->queue.sourceId = source.id;
        staged->queue.digest = source.digest;
        const CatalogPage* current = reuse ? displayed.get() : nullptr;
        std::shared_ptr<CatalogPage> extended;
        auto cursors = prior;
        std::vector<Pagination::Start> added;
        int startIndex = -1;
        size_t bytes = current ? pageBytes (*current) : 0;
        Status status = Status::ok();
        std::vector<CatalogTrack> early;
        if (play && play->earlyId.isNotEmpty())
        {
            status = service.catalogue.details (source, provider, { play->earlyId }, *flag, early, OnlineMusicCatalog::DetailPurpose::playback);
            if (status.wasOk() && early.empty()) status = Status::fail ("library.trackUnavailable");
        }
        while (status.wasOk() && early.empty() && (! current || current->nextCursor.isNotEmpty()))
        {
            if (*flag) return;
            const auto cursor = current ? current->nextCursor : juce::String {};
            if (cursors.size() >= collectionPageLimit || cursors.contains (cursor))
            { status = Status::fail ("library.collectionLimitExceeded"); break; }
            cursors.add (cursor);
            CatalogPage page;
            if (current) status = service.nextPage (source, *current, cursors, *flag, page);
            else
            {
                status = service.page (source, provider, action, input, cursor, *flag, page, accountBinding, 1, displayed.get());
                if (status.wasOk() && remoteId != page.entityId)
                    status = Status::fail ("library.theCollectionChangedWhileLoadingMessage");
            }
            if (status.failed()) break;
            const size_t first = current ? current->items.size() : 0;
            if (play && play->row >= 0 && cursor == selected.cursor)
            {
                const auto row = static_cast<size_t> (play->row - selected.firstRow);
                if (row >= page.items.size()
                    || page.items[row].track.source.itemId != displayed->items[static_cast<size_t> (play->row)].track.source.itemId)
                { status = Status::fail ("library.reopenSelectedTrack"); break; }
                startIndex = static_cast<int> (first + row);
            }
            const auto nextBytes = bytes + pageBytes (page);
            if (nextBytes > collectionByteLimit)
            { status = Status::fail ("library.collectionLimitExceeded"); break; }
            bytes = nextBytes;
            if (! current) extended = std::make_shared<CatalogPage> (std::move (page));
            else
            {
                if (! extended) extended = std::make_shared<CatalogPage> (*current);
                added.push_back ({ cursor, static_cast<int> (first) });
                appendPageData (*extended, std::move (page));
            }
            current = extended.get();
            post (flag, [this, count = current->items.size()] { state.processed = static_cast<int> (count); ++state.revision; });
            if (play && ! play->randomStart() && ! current->items.empty() && (play->row < 0 || startIndex >= 0)) break;
        }
        if (*flag) return;
        std::vector<TrackItem> tracks;
        if (status.wasOk())
        {
            if (! play) staged->remember (*current);
            tracks.reserve (current->items.size() + early.size());
            const auto stage = [&] (const CatalogTrack& item)
            {
                if (play && ! item.publicMusicInfo.isVoid())
                    staged->queue.values[item.track.source.identity()] = item.publicMusicInfo;
                tracks.push_back (item.track);
            };
            for (const auto& item : current->items) stage (item);
            if (! early.empty())
            {
                startIndex = static_cast<int> (tracks.size());
                stage (early.front());
            }
        }
        post (flag, [this, status, sourceId = source.id, provider, remoteId, name = current ? current->name : juce::String {},
                     savedId, staged, publish, accountBinding, original, keepLocalCopy,
                     imported = std::move (tracks), play, startIndex, displayed,
                     extended, starts = std::move (added), bytes, reuse, visited = std::move (cursors)] () mutable
        {
            if (reuse && state.page == displayed && (! play || play->earlyId.isEmpty()))
            {
                if (extended)
                {
                    pagination.appended.insert (pagination.appended.end(), starts.begin(), starts.end());
                    pagination.bytes = bytes;
                    state.page = extended;
                }
                setAppendError (status.describe);
                state.appendLimitReached = state.page->nextCursor.isNotEmpty()
                    && (bytes >= collectionByteLimit || pagination.appended.size() + 1 >= collectionPageLimit);
            }
            if (status.failed()) { publish (status); return; }
            state.processed = static_cast<int> (imported.size());
            if (play)
            {
                if (imported.empty()) { publish (Status::fail ("library.thisCollectionHasNoTracksMessage")); return; }
                if (play->row >= 0 && startIndex < 0)
                { publish (Status::fail ("library.reopenSelectedPage")); return; }
                if (! OnlineMusicCatalog::canPlay (state.configuration, provider))
                {
                    publish (Status::fail ([provider] { return I18n::format ("library.chooseProviderPlayback", {{ "provider", provider }}); }));
                    return;
                }
                if (playbackBeforeCollection != playbackContext())
                { publish (Status::fail ("library.playbackChangedWhileLoading")); return; }
                if (startIndex < 0)
                    startIndex = play->shuffled ? juce::Random::getSystemRandom().nextInt (static_cast<int> (imported.size())) : 0;
                std::vector<juce::String> ids;
                ids.reserve (imported.size());
                for (auto& track : imported)
                {
                    track.inLibrary = false;
                    ids.push_back (player.library.upsertTrack (std::move (track)));
                }
                stopContinuation();
                publicInfo->replaceQueue (std::move (staged->queue));
                player.setShuffleEnabled (play->shuffled);
                if (! player.playLibraryTracks (ids, startIndex))
                { publish (Status::fail (player.getLastStatusMessage())); return; }
                followCollection (extended ? extended : displayed, std::move (visited), bytes, play->earlyRow);
                publish (Status::ok());
                return;
            }
            auto id = savedId;
            if (id.isEmpty())
                id = player.library.createPlaylist (PlayerMusicSources::collectionTitle (state.configuration, sourceId,
                    provider, remoteId, name, accountBinding.isNotEmpty()));
            auto* saved = player.library.getPlaylist (id);
            if (! saved || saved->smartRules || (savedId.isNotEmpty() && (saved->catalogSourceId != sourceId
                || saved->catalogProvider != provider || saved->catalogPlaylistId != remoteId
                || saved->catalogAccountBinding != accountBinding || ! original || saved->entries != *original)))
            { publish (Status::fail ("library.theDestinationPlaylistChangedMessage")); return; }
            std::map<juce::String, std::deque<juce::String>> existing;
            for (const auto& entry : saved->entries) existing[entry.trackId].push_back (entry.id);
            // A backup must never become another target for a later catalogue refresh.
            if (keepLocalCopy && savedId.isNotEmpty())
            {
                std::set<juce::String> names;
                for (const auto& list : player.library.getPlaylists()) names.insert (list.displayName());
                const auto base = saved->displayName() + I18n::tr ("library.copySuffix");
                auto copyName = base;
                for (int number = 2; names.contains (copyName); ++number) copyName = base + " " + juce::String (number);
                const auto copy = player.library.duplicatePlaylist (id, copyName);
                if (copy.isEmpty() || ! player.library.setCatalogOrigin (copy, {}, {}, {}))
                { publish (Status::fail ("library.theDestinationPlaylistChangedMessage")); return; }
            }
            std::vector<PlaylistEntry> entries;
            for (auto& track : imported)
            {
                auto trackId = player.library.upsertTrack (std::move (track));
                PlaylistEntry entry;
                entry.trackId = trackId;
                auto& occurrences = existing[trackId];
                if (! occurrences.empty()) { entry.id = occurrences.front(); occurrences.pop_front(); }
                entries.push_back (std::move (entry));
            }
            player.library.replacePlaylistEntries (id, std::move (entries));
            player.library.setCatalogOrigin (id, sourceId, provider, remoteId, accountBinding);
            publicInfo->adopt (std::move (*staged));
            player.invalidateCollectionUndo ("playlist:" + id);
            player.refreshQueueMetadata();
            ++player.stateRevision;
            publish (Status::ok(), savedId.isEmpty() ? I18n::tr ("library.playlistSaved") : I18n::tr ("library.playlistUpdated"));
        });
    }, sourceBinding (*installed, state.configuration, play ? provider : juce::String {}), origin);
    if (play) playbackBeforeCollection = playbackContext();
}

void PlayerMusicSources::playCollection (bool shuffled, int startRow)
{
    const auto& page = impl->state.page;
    if (! page || (page->action != "playlist" && page->action != "album"))
    { impl->finish (Status::fail ("library.openAPlaylistOrAlbumFirstMessage")); return; }
    if (startRow < -1 || startRow >= static_cast<int> (page->items.size()))
    { impl->finish (Status::fail ("library.chooseATrackOnThisPageMessage")); return; }
    if (! OnlineMusicCatalog::canPlay (impl->state.configuration, page->provider))
    {
        impl->finish (Status::fail ([provider = page->provider]
        {
            return I18n::format ("library.chooseProviderPlayback", {{ "provider", provider }});
        }));
        return;
    }
    Impl::CollectionStart start { shuffled, startRow, -1, {} };
    if (start.randomStart() && page->cursor.isEmpty() && page->nextCursor.isNotEmpty())
    {
        const auto* order = page->orderedTrackIds.get();
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (! order && page->accountBinding.isNotEmpty() && page->action == "playlist")
        {
            const auto& installed = impl->state.configuration.importedSources;
            const auto source = byId (installed, page->sourceId);
            if (source != installed.end()) order = WebsiteTrackPage::orderFor (*source, *page);
        }
       #endif
        if (order)
        {
            const auto selected = juce::Random::getSystemRandom().nextInt (order->size());
            if (selected < static_cast<int> (page->items.size()))
                start.row = selected;
            else
            {
                start.earlyRow = selected;
                start.earlyId = (*order)[selected];
            }
        }
    }
    if (page->cursor.isEmpty() && ! page->items.empty() && (! start.randomStart() || page->nextCursor.isEmpty()))
    {
        const auto displayed = page;
        std::vector<int> rows;
        rows.reserve (displayed->items.size());
        for (size_t i = 0; i < displayed->items.size(); ++i) rows.push_back (static_cast<int> (i));
        const int index = start.row >= 0 ? start.row
            : shuffled ? juce::Random::getSystemRandom().nextInt (static_cast<int> (rows.size())) : 0;
        impl->stopContinuation();
        impl->player.setShuffleEnabled (shuffled);
        if (useTracks (rows, CatalogTrackAction::play, {}, index).failed()) return;
        impl->followCollection (displayed, impl->cursorsThroughPage(), impl->pagination.bytes);
        return;
    }
    impl->collectPlaylist ({ page->sourceId, page->provider, page->entityId, page->accountBinding },
                           {}, {}, start);
}

void PlayerMusicSources::importPlaylist (juce::String saved, PlaylistCompletion completed, bool keepLocalCopy)
{
    if (! impl->state.page || impl->state.page->action != "playlist")
    {
        const auto result = Status::fail ("library.openACataloguePlaylistFirstMessage");
        impl->finish (result);
        if (completed) completed (result.getErrorMessage(), true);
        return;
    }
    const auto& p = *impl->state.page;
    impl->collectPlaylist ({ p.sourceId, p.provider, p.playlistId, p.accountBinding }, saved, std::move (completed), {}, keepLocalCopy);
}
void PlayerMusicSources::refreshPlaylist (juce::String saved, PlaylistCompletion completed, bool keepLocalCopy)
{
    auto* p = impl->player.library.getPlaylist (saved);
    if (! p || p->catalogPlaylistId.isEmpty())
    {
        const auto result = Status::fail ("library.importedListRequired");
        impl->finish (result);
        if (completed) completed (result.getErrorMessage(), true);
        return;
    }
    impl->collectPlaylist ({ p->catalogSourceId, p->catalogProvider, p->catalogPlaylistId, p->catalogAccountBinding },
                           saved, std::move (completed), {}, keepLocalCopy);
}

juce::Result PlayerMusicSources::setAudioCacheBudget (juce::int64 bytes)
{
    auto result = impl->saveCacheSettings ([bytes] (auto& next) { next.audioCacheBudget = bytes; });
    if (result.wasOk())
    {
        impl->player.remotePlayback.clearPreloads();
        impl->player.remotePlayback.cacheForMaintenance().setBudget (bytes);
        inspectAudioCache (false, true);
    }
    return result;
}

juce::Result PlayerMusicSources::setArtworkCacheBudget (juce::int64 bytes)
{
    auto result = impl->saveCacheSettings ([bytes] (auto& next) { next.artworkCacheBudget = bytes; });
    if (result.wasOk()) impl->player.inspectArtworkCache (ArtworkStore::Action::trim, {});
    return result;
}

void PlayerMusicSources::inspectArtworkCache (ArtworkStore::Action action, std::function<void (ArtworkStore::Usage)> callback)
{
    if (action == ArtworkStore::Action::clearCache)
    {
        if (impl->artwork) impl->artwork->cancel();
        impl->artworkBinding = {};
        preloadArtwork ({}, {});
    }
    impl->player.inspectArtworkCache (action, std::move (callback));
}

juce::Result PlayerMusicSources::setAudioCachePolicy (std::optional<bool> cacheCurrentTrack, std::optional<int> preloadTracks)
{
    auto result = impl->saveCacheSettings ([cacheCurrentTrack, preloadTracks] (auto& next)
    {
        if (cacheCurrentTrack) next.cacheCurrentTrack = *cacheCurrentTrack;
        if (preloadTracks) next.preloadTracks = *preloadTracks;
    });
    if (result.wasOk()) impl->player.refreshRemotePreloads();
    return result;
}
juce::String PlayerMusicSources::audioPreloadStatus() const
{
    const auto state = impl->player.remotePlayback.preloadStatus();
    if (state.error.isNotEmpty()) return I18n::tr ("library.preloadPrefix") + I18n::mediaError (state.error);
    return state.total == 0 ? I18n::tr ("library.noAudioQueuedForPreloadingMessage")
        : I18n::format ("library.preloadProgress", { { "completed", juce::String (state.completed) }, { "total", juce::String (state.total) } });
}
void PlayerMusicSources::inspectAudioCache (bool clearUnused, bool restartPreloads)
{
    if (! impl->state.offlineBusy) impl->setOfflineStatus ({});
    if (clearUnused) impl->player.remotePlayback.clearPreloads();
    impl->begin ([this, cache = impl->player.remotePlayback.cacheForMaintenance(),
                  cleanup = impl->player.remotePlayback.preloadCleanup(), clearUnused, restartPreloads] (const Flag& flag)
    {
        if (clearUnused || restartPreloads) cleanup (*flag);
        RemoteAudioCache::Usage usage;
        auto status = cache.inspectUsage (clearUnused, *flag, usage);
        post (flag, [this, usage, status, restartPreloads]
        {
            impl->state.cacheUsage = usage; impl->finish (status);
            if (restartPreloads) { impl->player.preloadPlanKey.clear(); impl->player.refreshRemotePreloads(); }
        });
    });
}

juce::String PlayerMusicSources::sourceName (const TrackItem& track) const { return impl->sourceName (track); }

juce::String PlayerMusicSources::locationDescription (const TrackItem& track) const
{
    if (track.source.kind == TrackSource::Kind::webdav)
    {
        const auto* connection = impl->webDavConnection (track.source);
        return (connection ? connection->name : juce::String ("WebDAV")) + " / " + track.source.path;
    }
    if (track.source.kind == TrackSource::Kind::catalog)
        return sourceName (track) + " / " + track.source.itemId;
    return track.file.getFullPathName();
}

juce::String PlayerMusicSources::contentKey (const TrackItem& track, const juce::String& action) const
{
    if (action == "artwork")
        if (const auto* saved = impl->player.library.findTrackBySource (track.source))
            if (saved->artworkCacheKey.isNotEmpty() && ! saved->artworkCacheKey.startsWith ("source-"))
                return saved->artworkCacheKey;
    return contentIdentity (impl->state.configuration, track, action);
}

double PlayerMusicSources::lyricsDuration (const TrackItem& track) const
{
    if (track.durationSeconds > 0.0 || ! track.source.isRemote() || track.id != impl->player.getLoadedTrackId())
        return track.durationSeconds;
    return impl->player.getLengthInSeconds();
}

void PlayerMusicSources::loadLyrics (LyricsService& lyrics, TrackItem track, LyricsService::LoadCallback callback, bool refresh)
{
    track.durationSeconds = lyricsDuration (track);
    if (impl->lyricFlag) *impl->lyricFlag = true;
    impl->lyricsBinding = {};
    if (track.source.isRemote())
        if (const auto* saved = impl->player.library.findTrackBySource (track.source)) track.libraryId = saved->id;
    if (track.source.kind != TrackSource::Kind::catalog) { lyrics.load (std::move (track), std::move (callback), refresh); return; }
    impl->lyricFlag = std::make_shared<std::atomic_bool> (false);
    auto config = impl->state.configuration;
    const auto cacheId = contentIdentity (config, track, "lyrics");
    impl->lyricsBinding = [track, cacheId] (const MusicSourceConfiguration& next)
        { return contentIdentity (next, track, "lyrics") == cacheId; };
    LyricsService::SourceLookup lookup;
    if (OnlineMusicCatalog::contentSource (config, track.source.provider, "lyrics"))
    {
        lookup = [service = impl->catalog, sourceConfig = std::move (config), source = track.source, info = impl->publicInfo]
            (const auto& flag, LyricsBundle& bundle)
        {
            juce::var value;
            auto result = service.content (sourceConfig, source, "lyrics", info->get (sourceConfig, source), flag, value);
            if (result.wasOk()) bundle = { value["lyric"].toString(), value["tlyric"].toString(),
                                           value["rlyric"].toString(), value["lxlyric"].toString() };
            return result;
        };
    }
    lyrics.loadSource (std::move (track), cacheId, impl->lyricFlag, std::move (lookup), std::move (callback), refresh);
}

juce::String PlayerMusicSources::externalLyricsKey() const
{
    return externalLyricsCacheIdentity (impl->state.configuration);
}

void PlayerMusicSources::loadExternalLyrics (LyricsService& lyrics, TrackItem track,
                                            LyricsService::LoadCallback callback, bool refresh,
                                            const juce::String& playerBundle)
{
    if (impl->lyricFlag) *impl->lyricFlag = true;
    impl->lyricFlag = std::make_shared<std::atomic_bool> (false);
    auto configuration = impl->state.configuration;
    const auto identity = externalLyricsCacheIdentity (configuration);
    impl->lyricsBinding = [identity] (const MusicSourceConfiguration& next)
        { return externalLyricsCacheIdentity (next) == identity; };
    auto lookup = [catalogue = impl->catalog, sourceConfiguration = std::move (configuration), requested = track]
        (const std::atomic_bool& cancelled, LyricsBundle& output)
        { return findExternalSourceLyrics (sourceConfiguration, catalogue, requested, cancelled, output); };
    LyricsService::SourceLookup playerLyrics;
    if (playerBundle.isNotEmpty())
        playerLyrics = [playerBundle, requested = track] (const std::atomic_bool& cancelled, LyricsBundle& output)
        {
            auto result = SystemTrackLyrics::read (playerBundle, requested, [&] { return cancelled.load(); });
            if (result.status == SystemTrackLyrics::Status::found) output.lyric = std::move (result.text);
            else if (result.status != SystemTrackLyrics::Status::noLyrics)
                return juce::Result::fail (result.description());
            return juce::Result::ok();
        };
    lyrics.loadSource (std::move (track), identity, impl->lyricFlag, std::move (lookup),
                       std::move (callback), refresh, LyricsService::Lookup::externalMedia, std::move (playerLyrics));
}

const std::vector<PlayerMusicSources::QueuedArtwork>& PlayerMusicSources::queuedArtwork() const
{
    return impl->preparedCovers;
}

void PlayerMusicSources::preloadArtwork (const std::vector<TrackItem>& upcoming, const juce::String& current)
{
    auto previous = std::move (impl->preparedCovers);
    impl->preparedCovers.clear();
    impl->coverQueue.clear();
    bool keepLoading = impl->loadingCoverId == current;
    for (const auto& track : upcoming)
    {
        if (track.source.kind != TrackSource::Kind::catalog || (track.artworkCacheKey.isNotEmpty()
            && ! track.artworkCacheKey.startsWith ("source-")))
        {
            if (track.artworkCacheKey.isNotEmpty())
                impl->preparedCovers.push_back ({ track.id, impl->player.resolveArtworkFile (track.artworkCacheKey) });
            continue;
        }
        if (track.artworkUrl.isEmpty() && ! OnlineMusicCatalog::contentSource (impl->state.configuration, track.source.provider, "artwork"))
            continue;
        const auto key = contentKey (track, "artwork");
        auto& slot = impl->preparedCovers.emplace_back (QueuedArtwork { track.id, {} });
        if (track.id == impl->loadingCoverId && key == impl->loadingCoverKey)
        {
            keepLoading = true;
            continue;
        }
        const auto existing = byId (previous, track.id);
        if (existing != previous.end() && existing->file == impl->player.resolveArtworkFile ("source-" + key))
            slot.file = existing->file;
        else impl->coverQueue.push_back (track);
    }
    if (! keepLoading && impl->loadingCoverId.isNotEmpty())
    {
        impl->artworkAhead->cancel();
        impl->loadingCoverId.clear();
        impl->loadingCoverKey.clear();
        impl->promotedCover = {};
        impl->artworkAheadBinding = {};
    }
    prepareNextArtwork();
}

void PlayerMusicSources::prepareNextArtwork()
{
    if (impl->loadingCoverId.isNotEmpty() || impl->coverQueue.empty()) return;
    auto track = std::move (impl->coverQueue.front());
    impl->coverQueue.pop_front();
    impl->loadingCoverId = track.id;
    impl->loadingCoverKey = contentKey (track, "artwork");
    requestArtwork (std::move (track), [this] (Status result, juce::String key)
    {
        if (result.wasOk() && key.isNotEmpty())
            if (auto slot = byId (impl->preparedCovers, impl->loadingCoverId); slot != impl->preparedCovers.end())
                slot->file = impl->player.resolveArtworkFile (key);
        impl->loadingCoverId.clear();
        impl->loadingCoverKey.clear();
        impl->artworkAheadBinding = {};
        if (auto cb = std::exchange (impl->promotedCover, {})) cb (result, key);
        prepareNextArtwork();
    }, true);
}

PlayerMusicSources::ArtworkReference PlayerMusicSources::loadArtwork (
    TrackItem track, std::function<void (juce::Result, juce::String)> callback)
{
    impl->promotedCover = {};
    if (impl->loadingCoverId == track.id && impl->loadingCoverKey == contentKey (track, "artwork"))
    {
        if (impl->artwork) impl->artwork->cancel();
        impl->artworkBinding = {};
        impl->promotedCover = std::move (callback);
        return { "source-" + impl->loadingCoverKey, track.artworkUrl };
    }
    std::erase_if (impl->coverQueue, [&] (const auto& item) { return item.id == track.id; });
    return requestArtwork (std::move (track), std::move (callback), false);
}

PlayerMusicSources::ArtworkReference PlayerMusicSources::requestArtwork (
    TrackItem track, std::function<void (juce::Result, juce::String)> callback, bool background)
{
    const auto config = impl->state.configuration;
    auto& worker = background ? impl->artworkAhead : impl->artwork;
    auto& binding = background ? impl->artworkAheadBinding : impl->artworkBinding;
    if (! worker) worker = std::make_shared<SourceWorker>();
    const auto* saved = track.source.isRemote() ? impl->player.library.findTrackBySource (track.source)
        : impl->player.library.getTrack (track.libraryId.isNotEmpty() ? track.libraryId : track.id);
    const bool preview = saved == nullptr;
    if (saved)
    {
        track.libraryId = saved->id;
        track.artworkCacheKey = saved->artworkCacheKey;
        if (track.artworkUrl.isEmpty()) track.artworkUrl = saved->artworkUrl;
    }
    const auto identity = contentIdentity (config, track, "artwork");
    const auto key = (preview ? "source-preview-" : "source-") + identity;
    const bool automatic = track.artworkCacheKey.isEmpty() || track.artworkCacheKey.startsWith ("source-");
    binding = {};
    if (automatic)
        binding = [track, identity] (const MusicSourceConfiguration& next)
            { return contentIdentity (next, track, "artwork") == identity; };
    worker->start ([this, service = impl->catalog, config, track, key, preview, automatic, info = impl->publicInfo,
                           store = impl->player.artworkStore, cb = std::move (callback)] (const Flag& flag)
    {
        auto status = Status::ok();
        auto selected = track.artworkCacheKey;
        bool stored = false;
        if (automatic)
        {
            selected = key;
            if (preview)
            {
                // Search previews have no library owner. Keep only the active preview between selections.
                for (const auto& old : store.root().findChildFiles (juce::File::findFiles, false, "source-preview-*.png"))
                {
                    const auto digest = old.getFileNameWithoutExtension().fromFirstOccurrenceOf ("source-preview-", false, false);
                    if ( digest.length() == 64 && digest.containsOnly ("0123456789abcdef") && old != store.resolve (key)
                        && ! store.remove (old.getFileNameWithoutExtension()))
                    { status = Status::fail ("library.artworkPreviewRetirementFailure"); break; }
                }
            }
            if (status.wasOk() && ! store.hasReadableHeader (key))
            {
                auto url = track.artworkUrl;
                if (url.isEmpty())
                {
                    juce::var value;
                    status = service.content (config, track.source, "artwork", info->get (config, track.source), *flag, value);
                    if (status.wasOk()) url = value["url"].toString();
                }
                if (url.isEmpty()) selected.clear();
                else if (status.wasOk() && ! *flag)
                {
                    SourceHttpRequest request;
                    request.url = juce::URL::createWithoutParsing (url);
                    auto response = SourceHttp::request (request, flag.get());
                    if (response.status == 404 || response.status == 410)
                        selected.clear();
                    else if (response.error.isNotEmpty() || response.status != 200)
                        status = response.error.isNotEmpty() ? Status::fail (response.error)
                            : Status::fail ([code = response.status] { return I18n::format ("library.artworkHttpFailure", {{ "status", juce::String (code) }}); });
                    else if (! *flag)
                    {
                        juce::String error;
                        selected = store.store (key, response.bytes, error);
                        stored = selected.isNotEmpty();
                        if (selected.isEmpty()) status = error.isEmpty() ? Status::fail ("library.couldNotCacheArtworkMessage") : Status::fail (error);
                    }
                }
            }
        }
        post (flag, [this, cb, track, status, selected, preview, stored]
        {
            const auto id = track.libraryId.isNotEmpty() ? track.libraryId : track.id;
            if (! preview)
                if (const auto* latest = impl->player.library.getTrack (id); latest && latest->source.identity() == track.source.identity()
                    && latest->artworkCacheKey.isNotEmpty() && ! latest->artworkCacheKey.startsWith ("source-"))
                {
                    if (cb) cb (Status::ok(), latest->artworkCacheKey);
                    return;
                }
            if (status.wasOk() && ! preview)
                if (auto* canonical = impl->player.library.getTrack (id); canonical && canonical->source.identity() == track.source.identity()
                    && canonical->artworkCacheKey != selected && (canonical->artworkCacheKey.isEmpty() || canonical->artworkCacheKey.startsWith ("source-")))
                {
                    auto updated = *canonical;
                    auto old = updated.artworkCacheKey;
                    updated.artworkCacheKey = selected;
                    impl->player.library.replaceTrack (id, std::move (updated));
                    impl->player.refreshQueueMetadata();
                    ++impl->player.stateRevision;
                    impl->player.discardUnreferencedArtwork ({old});
                }
            if (stored && impl->state.configuration.artworkCacheBudget > 0)
                impl->player.inspectArtworkCache (ArtworkStore::Action::trim, {});
            if (cb) cb (status, status.wasOk() ? selected : juce::String {});
        });
    });
    return automatic ? ArtworkReference { key, track.artworkUrl } : ArtworkReference { track.artworkCacheKey, {} };
}
