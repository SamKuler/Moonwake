#include "PlayerMusicSources.h"
#include "PlayerController.h"
#include "library/WebDavLibraryImport.h"
#include "lyrics/ExternalLyricsLookup.h"
#include "sources/SourceScriptLimits.h"
#include "sources/WebDavOfflineStore.h"

#include <juce_cryptography/juce_cryptography.h>
#include <condition_variable>
#include <deque>
#include <set>
#include <thread>
#if JUCE_MAC
 #include <fcntl.h>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace
{
using Status = juce::Result;
using Flag = std::shared_ptr<std::atomic_bool>;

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
            condition.wait (lock, [&] { return stopping || pending; });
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

struct PublicInfoCache
{
    struct Entry { juce::String sourceId, digest, identity; juce::var value; size_t bytes; };
    void retain (Entry entry)
    {
        const auto old = std::find_if (entries.begin(), entries.end(), [&] (const auto& e)
            { return e.sourceId == entry.sourceId && e.digest == entry.digest && e.identity == entry.identity; });
        if (old != entries.end()) { bytes -= old->bytes; entries.erase (old); }
        bytes += entry.bytes;
        entries.push_back (std::move (entry));
        while (bytes > 4 * 1024 * 1024 || entries.size() > 512) { bytes -= entries.front().bytes; entries.pop_front(); }
    }
    void remember (const CatalogPage& page)
    {
        const std::lock_guard lock (mutex);
        for (const auto& item : page.items)
            if (! item.publicMusicInfo.isVoid())
                retain ({ page.sourceId, page.digest, item.track.source.identity(), item.publicMusicInfo,
                          juce::JSON::toString (item.publicMusicInfo, true).getNumBytesAsUTF8() });
    }
    void adopt (PublicInfoCache&& staged)
    {
        const std::lock_guard lock (mutex);
        for (auto& entry : staged.entries) retain (std::move (entry));
    }
    juce::var get (const MusicSourceConfiguration& config, const TrackSource& track)
    {
        auto* catalog = OnlineMusicCatalog::selected (config, track.provider, false);
        if (! catalog) return {};
        const std::lock_guard lock (mutex);
        for (const auto& e : entries)
            if (e.sourceId == catalog->id && e.digest == catalog->digest && e.identity == track.identity()) return e.value;
        return {};
    }
    std::mutex mutex;
    std::deque<Entry> entries;
    size_t bytes = 0;
};

Status copyPrivate (const juce::File& source, const juce::File& destination)
{
   #if JUCE_MAC
    const auto root = destination.getParentDirectory();
    if (auto created = root.createDirectory(); created.failed()) return created;
    if (::chmod (root.getFullPathName().toRawUTF8(), 0700)) return Status::fail ("Could not secure the imported scripts directory.");
    const auto in = ::open (source.getFullPathName().toRawUTF8(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (in < 0) return Status::fail ("Could not open the selected script.");
    const juce::ScopeGuard closeInput ([&] { ::close (in); });
    struct stat st {};
    if (fstat (in, &st) || ! S_ISREG (st.st_mode) || st.st_size <= 0 || st.st_size > static_cast<off_t> (sourceScriptLimits::script))
        return Status::fail ("Choose a regular script file up to 2 MiB.");
    const auto out = ::open (destination.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (out < 0) return Status::fail ("Could not create a private script copy.");
    bool complete = false;
    const juce::ScopeGuard closeOutput ([&] { ::close (out); if (! complete) destination.deleteFile(); });
    std::array<char, 32768> buffer;
    off_t total = 0;
    while (total < st.st_size)
    {
        const auto count = ::read (in, buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0 || count > st.st_size - total || ::write (out, buffer.data(), static_cast<size_t> (count)) != count)
            return Status::fail ("Could not copy the complete source script.");
        total += count;
    }
    if (::read (in, buffer.data(), 1) != 0 || fsync (out)) return Status::fail ("Source changed while copying.");
    complete = true;
    return Status::ok();
   #else
    juce::ignoreUnused (source, destination);
    return Status::fail ("Music source scripts require macOS.");
   #endif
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
    if (target == juce::File {}) return Status::fail ("The installed script has an invalid digest.");
    if (! target.exists())
    {
        if (auto copied = copyPrivate (input, target); copied.failed()) return copied;
        created = true;
    }
    if (target.getSize() <= 0 || target.getSize() > static_cast<juce::int64> (sourceScriptLimits::script)
        || juce::SHA256 (target).toHexString() != digest)
    {
        if (created) target.deleteFile();
        return Status::fail ("The source changed after inspection. Inspect it again.");
    }
    return Status::ok();
}

Status draftConnection (const WebDavDraft& draft, const MusicSourceConfiguration& config, WebDavConnection& connection)
{
    connection = { draft.id, draft.name.trim(), draft.baseUrl.trim(), draft.rootPath.trim(), draft.username, {} };
    if (WebDavClient::resourceUrl (connection, {}).isEmpty() || connection.username.containsChar (':'))
        return Status::fail ("Invalid WebDAV server address, root or username.");
    auto previous = byId (config.webDavConnections, draft.id);
    if (draft.id.isNotEmpty() && previous == config.webDavConnections.end()) return Status::fail ("Unknown WebDAV connection.");
    if (connection.username.isNotEmpty())
    {
        if (previous != config.webDavConnections.end() && previous->baseUrl == connection.baseUrl
            && previous->username == connection.username) connection.credentialId = previous->credentialId;
        if (! draft.password && connection.credentialId.isEmpty()) return Status::fail ("Enter a password for this WebDAV server and account.");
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
                    if (auto result = store.save (next); result.failed()) report (result);
                    else { state.configuration = std::move (next); ++state.revision; }
                });
            }), credentials (c ? std::move (c) : std::make_shared<SourceCredentials>())
    {
        state.error = store.load (state.configuration).getErrorMessage();
        if (state.error.isEmpty() && reconcileQualities (state.configuration))
            state.error = store.save (state.configuration).getErrorMessage();
        player.remotePlayback.cacheForMaintenance().setBudget (state.configuration.audioCacheBudget);
        player.remotePlayback.setResolver (resolver());
        if (store.offlineAudioDirectory().isDirectory()) readOfflineIndex (true);
    }
    ~Impl()
    {
        *lifetime = true;
        if (lyricFlag) *lyricFlag = true;
        for (auto* slot : { &foreground, &artwork, &offlineWorker })
        {
            auto worker = std::move (*slot);
            if (! worker) continue;
            worker->stop();
            RemotePlaybackService::retireBackgroundWork ([owner = std::move (worker)] () mutable { owner.reset(); });
        }

    }
    RemotePlaybackService::Resolver resolver() const
    {
        return [config = state.configuration, service = catalog, info = publicInfo]
            (const TrackSource& track, const std::atomic_bool& cancelled, ResolvedMusicResource& out)
        {
            return service.resolve (config, track, info->get (config, track), cancelled, out);
        };
    }
    void updateOfflineView()
    {
        std::map<juce::String, juce::String> accounts;
        for (const auto& connection : state.configuration.webDavConnections)
            accounts.emplace (WebDavOfflineStore::accountKey (connection), connection.name);
        state.offlineRecordings.clear();
        for (const auto& [key, entry] : offlineEntries)
        {
            const auto account = accounts.find (entry.account);
            const bool matchesAccount = account != accounts.end();
            state.offlineRecordings.push_back ({ key,
                matchesAccount ? entry.title : juce::String ("Saved WebDAV recording"),
                matchesAccount ? account->second : juce::String ("Connection unavailable"), entry.bytes });
        }
        std::sort (state.offlineRecordings.begin(), state.offlineRecordings.end(), [] (const auto& a, const auto& b)
        {
            const auto order = a.title.compareNatural (b.title);
            return order == 0 ? a.key < b.key : order < 0;
        });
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
    void readOfflineIndex (bool recover = false)
    {
        offlineJobs().start ([this, archive = WebDavOfflineStore (store), recover] (const Flag& flag)
        {
            const auto status = recover ? archive.recoverInterruptedWrites() : Status::ok();
            auto stored = archive.entries();
            post (flag, [this, entries = std::move (stored), status] () mutable
            {
                assignOfflineEntries (std::move (entries));
                if (status.failed()) state.offlineStatus = status.getErrorMessage();
                updateOfflineView();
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
    void finishOffline (std::vector<WebDavOfflineStore::Entry> entries, juce::String message,
                        bool failed, const OfflineCompletion& completion)
    {
        assignOfflineEntries (std::move (entries));
        state.offlineStatus = std::move (message);
        state.offlineBusy = false;
        state.offlineProgress = -1;
        offlineBinding = {};
        updateOfflineView();
        if (completion) completion (state.offlineStatus, failed);
    }
    void cancelOffline()
    {
        if (! state.offlineBusy || state.offlineProgress < 0) return;
        offlineWorker->cancel();
        auto completed = std::exchange (offlineCompletion, {});
        state.offlineBusy = false;
        state.offlineProgress = -1;
        state.offlineStatus = "Offline download cancelled.";
        offlineBinding = {};
        ++state.revision;
        readOfflineIndex();
        if (completed) completed (state.offlineStatus, false);
    }
    void endForeground()
    {
        if (foreground) foreground->cancel();
        foregroundBinding = {};
        foregroundCatalogue.reset();
        state.busy = false;
        state.searchingQuery.clear();
    }
    void cancel() { endForeground(); ++state.revision; }
    Status report (Status result)
    {
        state.error = result.getErrorMessage();
        ++state.revision;
        return result;
    }
    Flag begin (SourceWorker::Job work, Binding dependency = {}, std::optional<CatalogueOrigin> origin = {})
    {
        state.searchingQuery.clear();
        state.error.clear(); state.message.clear(); state.processed = 0; state.busy = true;
        ++state.revision;
        if (! foreground) foreground = std::make_shared<SourceWorker>();
        foregroundBinding = std::move (dependency);
        foregroundCatalogue = std::move (origin);
        return foreground->start (std::move (work));
    }
    void finish (Status result)
    {
        endForeground();
        report (result);
    }
    void clearCataloguePage()
    {
        state.page.reset();
        history.clear();
        state.canGoBack = false;
        state.artistAlbums.reset();
        artistAlbumCursors.clear();
        state.showingArtistAlbums = false;
        navigationStack.clear();
        forwardStack.clear();
        state.canNavigateBack = false;
        state.canNavigateForward = false;
        state.pageNumber = 1;
        state.searchGroup = 1;
    }
    Status save (MusicSourceConfiguration next, bool playbackChanged = true)
    {
        reconcileQualities (next);
        if (auto result = store.save (next); result.failed()) return report (result);
        if (foregroundBinding && ! foregroundBinding (next)) cancel();
        if (artworkBinding && ! artworkBinding (next))
        {
            artwork->cancel();
            artworkBinding = {};
        }
        if (lyricsBinding && ! lyricsBinding (next))
        {
            *lyricFlag = true;
            lyricsBinding = {};
        }
        if (offlineBinding && ! offlineBinding (next)) cancelOffline();
        auto previous = std::exchange (state.configuration, std::move (next));
        updateOfflineView();
        const auto invalidated = [&] (const juce::String& sourceId, const juce::String& provider, const juce::String& digest)
        {
            const auto installed = byId (state.configuration.importedSources, sourceId);
            const auto choice = preferredCatalog (state.configuration, provider);
            const bool changedCatalog = choice.isNotEmpty() && choice != sourceId && choice != preferredCatalog (previous, provider);
            return installed == state.configuration.importedSources.end() || ! installed->enabled || installed->digest != digest || changedCatalog;
        };
        if (state.page && invalidated (state.page->sourceId, state.page->provider, state.page->digest))
            clearCataloguePage();
        if (state.collections && invalidated (state.collections->sourceId, state.collections->provider, state.collections->digest))
        {
            state.collections.reset(); collectionCursors.clear();
        }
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
                for (const auto playback : { false, true })
                    if (const auto* source = OnlineMusicCatalog::selected (config, provider, playback))
                        ids.add (source->id + "|" + source->digest + "|http=" + (source->allowInsecureHttp ? "1" : "0"));
                    else ids.add ({});
                if (const auto it = config.preferences.find (provider); it != config.preferences.end()) ids.add (it->second.quality);
                return ids;
            };
            player.setRemotePlaybackResolver (resolver(), [&] (const TrackSource& source)
                { return source.kind == TrackSource::Kind::catalog && signature (previous, source.provider) != signature (state.configuration, source.provider); });
        }
        return report (Status::ok());
    }

    Status committedConnection (juce::String message, const juce::String& oldCredential)
    {
        state.message = std::move (message);
        if (oldCredential.isNotEmpty())
            if (auto cleanup = credentials->remove (oldCredential); cleanup.failed())
                state.error = "Could not remove the previous WebDAV credential. " + cleanup.getErrorMessage();
        ++state.revision;
        return Status::ok();
    }

    struct NavigationEntry
    {
        std::shared_ptr<const CatalogPage> page;
        juce::StringArray history;
        std::shared_ptr<const CatalogArtistAlbumsPage> artistAlbums;
        juce::StringArray artistAlbumCursors;
        bool showingArtistAlbums;
        int searchGroup;
    };

    NavigationEntry currentNavigation() const
    {
        return { state.page, history, state.artistAlbums, artistAlbumCursors, state.showingArtistAlbums, state.searchGroup };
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
        history = std::move (entry.history);
        state.canGoBack = ! history.isEmpty();
        state.pageNumber = history.size() + 1;
        state.artistAlbums = std::move (entry.artistAlbums);
        artistAlbumCursors = std::move (entry.artistAlbumCursors);
        state.showingArtistAlbums = entry.showingArtistAlbums;
        state.searchGroup = entry.searchGroup;
        state.canNavigateBack = ! navigationStack.empty();
        state.canNavigateForward = ! forwardStack.empty();
        state.error.clear();
        state.message.clear();
        ++state.revision;
    }

    void fetch (juce::String id, juce::String provider, juce::String action, juce::String input,
                juce::String cursor, juce::StringArray prior, bool pushNavigation = false, int requestedGroup = 0)
    {
        auto installed = byId (state.configuration.importedSources, id);
        if (installed == state.configuration.importedSources.end() || ! OnlineMusicCatalog::supports (*installed, provider, action))
        { finish (Status::fail ("Choose an enabled source with the requested catalogue action.")); return; }
        begin ([this, service = catalog, source = *installed, provider, action, input, cursor, prior, pushNavigation, requestedGroup] (const Flag& flag)
        {
            CatalogPage page;
            auto status = service.page (source, provider, action, input, cursor, *flag, page);
            if (status.wasOk() && page.nextCursor.isNotEmpty() && (page.nextCursor == cursor || prior.contains (page.nextCursor)))
                status = Status::fail ("Catalogue returned a repeated page cursor.");
            post (flag, [this, status, received = std::move (page), prior, pushNavigation, requestedGroup] () mutable
            {
                if (status.wasOk())
                {
                    const auto* current = state.page.get();
                    const bool sameOrigin = current && current->sourceId == received.sourceId
                        && current->provider == received.provider && current->digest == received.digest;
                    const bool sameEntity = sameOrigin && current->action == received.action
                        && current->entityId == received.entityId && received.entityId.isNotEmpty();
                    if (pushNavigation)
                    {
                        forwardStack.clear();
                        if (! sameOrigin)
                            navigationStack.clear();
                        else if (current->action != received.action || current->input != received.input
                                 || current->cursor != received.cursor)
                        {
                            if (navigationStack.size() >= 16) navigationStack.erase (navigationStack.begin());
                            navigationStack.push_back (currentNavigation());
                        }
                    }
                    if (! sameEntity) state.showingArtistAlbums = false;
                    if (! sameOrigin || current->action != received.action || current->input != received.input)
                        state.searchGroup = 1;
                    if (requestedGroup > 0) state.searchGroup = requestedGroup;
                    if (received.action != "artist"
                        || (state.artistAlbums && (state.artistAlbums->sourceId != received.sourceId
                            || state.artistAlbums->provider != received.provider
                            || state.artistAlbums->digest != received.digest
                            || state.artistAlbums->artistId != received.entityId)))
                    {
                        state.artistAlbums.reset();
                        artistAlbumCursors.clear();
                    }
                    publicInfo->remember (received); state.page = std::make_shared<const CatalogPage> (std::move (received));
                    history = prior; state.canGoBack = ! history.isEmpty();
                    state.pageNumber = history.size() + 1;
                    state.canNavigateBack = ! navigationStack.empty();
                    state.canNavigateForward = ! forwardStack.empty();
                }
                finish (status);
            });
        }, sourceBinding (*installed, state.configuration, provider), CatalogueOrigin { id, provider });
    }

    void collectPlaylist (juce::String sourceId, juce::String provider, juce::String input, juce::String savedId,
                          juce::String expectedId, PlaylistCompletion = {});
    PlayerController& player;
    MusicSourceStore store;
    SearchHistory searches { store.searchHistoryFile() };
    MusicSourceRuntime runtime;
    Flag lifetime = std::make_shared<std::atomic_bool> (false);
    OnlineMusicCatalog catalog;
    std::shared_ptr<SourceCredentials> credentials;
    MusicSourceView state;
    juce::StringArray history, collectionCursors, artistAlbumCursors;
    std::vector<NavigationEntry> navigationStack, forwardStack;
    std::shared_ptr<PublicInfoCache> publicInfo = std::make_shared<PublicInfoCache>();
    std::shared_ptr<SourceWorker> foreground, artwork, offlineWorker;
    std::map<juce::String, WebDavOfflineStore::Entry> offlineEntries;
    Binding offlineBinding;
    OfflineCompletion offlineCompletion;
    Flag lyricFlag;
    Binding foregroundBinding, lyricsBinding, artworkBinding;
    std::optional<CatalogueOrigin> foregroundCatalogue;
    std::shared_ptr<CandidateFile> candidate;
};

PlayerMusicSources::PlayerMusicSources (PlayerController& p, MusicSourceStore s, MusicSourceRuntime r, std::shared_ptr<SourceCredentials> c)
    : impl (std::make_unique<Impl> (p, std::move (s), std::move (r), std::move (c))) {}
PlayerMusicSources::~PlayerMusicSources() = default;
const MusicSourceView& PlayerMusicSources::view() const noexcept { return impl->state; }
SearchHistory& PlayerMusicSources::searchHistory() { return impl->searches; }
void PlayerMusicSources::cancel() { impl->cancel(); }

bool PlayerMusicSources::canSaveOffline (const TrackItem& track) const
{
    return track.libraryId.isNotEmpty() && impl->offlineKey (track.source).isNotEmpty();
}

juce::String PlayerMusicSources::savedOfflineKey (const TrackItem& track) const
{
    const auto key = impl->offlineKey (track.source);
    const auto entry = impl->offlineEntries.find (key);
    return entry != impl->offlineEntries.end() && entry->second.matches (track.source) ? key : juce::String {};
}

void PlayerMusicSources::saveOffline (const std::vector<TrackItem>& tracks, OfflineCompletion completion)
{
    if (impl->state.offlineBusy) return;
    struct Selection
    {
        WebDavConnection connection;
        TrackSource source;
        juce::String libraryId, title;
    };
    std::vector<Selection> selection;
    std::set<juce::String> keys;
    std::vector<WebDavConnection> selectedConnections;
    for (const auto& track : tracks)
    {
        const auto* connection = impl->webDavConnection (track.source);
        if (! connection || track.libraryId.isEmpty()) continue;
        auto key = WebDavOfflineStore::trackKey (*connection, track.source);
        if (key.isEmpty() || ! keys.insert (key).second) continue;
        selection.push_back ({ *connection, track.source, track.libraryId, track.title });
        if (byId (selectedConnections, connection->id) == selectedConnections.end()) selectedConnections.push_back (*connection);
    }
    if (selection.empty()) return;
    auto& state = impl->state;
    state.offlineBusy = true;
    state.offlineProgress = 0;
    state.offlineStatus = juce::String::fromUTF8 ("Downloading WebDAV recordings…");
    ++state.revision;
    impl->offlineCompletion = std::move (completion);
    impl->offlineBinding = [connections = std::move (selectedConnections)] (const MusicSourceConfiguration& config)
    {
        return std::all_of (connections.begin(), connections.end(), [&] (const auto& selected)
        {
            const auto live = byId (config.webDavConnections, selected.id);
            return live != config.webDavConnections.end() && sameConnection (selected, *live);
        });
    };
    impl->offlineJobs().start ([this, archive = WebDavOfflineStore (impl->store), credentials = impl->credentials,
                                recordings = std::move (selection)] (const Flag& flag)
    {
        size_t saved = 0, processed = 0;
        juce::String error;
        for (const auto& item : recordings)
        {
            if (*flag) return;
            const auto total = recordings.size();
            const auto subtotal = processed;
            auto progress = [&, subtotal, total, last = uint32_t {}] (juce::int64 bytes, juce::int64 expected) mutable
            {
                const auto now = juce::Time::getMillisecondCounter();
                if (now - last < 150) return;
                last = now;
                post (flag, [this, subtotal, total, bytes, expected]
                {
                    auto& view = impl->state;
                    view.offlineStatus = "Downloading WebDAV recording " + juce::String (subtotal + 1)
                        + " of " + juce::String (total) + juce::String::fromUTF8 (" · ") + juce::File::descriptionOfSizeInBytes (bytes);
                    const double fraction = expected > 0
                        ? juce::jlimit (0.0, 1.0, static_cast<double> (bytes) / static_cast<double> (expected)) : 0.0;
                    view.offlineProgress = (static_cast<double> (subtotal) + fraction) / static_cast<double> (total);
                    ++view.revision;
                });
            };
            auto status = archive.save (item.connection, item.source, item.libraryId, item.title, *credentials, *flag, progress);
            if (status.wasOk()) ++saved;
            else if (error.isEmpty())
                error = item.title.isNotEmpty() ? item.title + juce::String::fromUTF8 (" · ") + status.getErrorMessage()
                                                : status.getErrorMessage();
            ++processed;
        }
        auto stored = archive.entries();
        post (flag, [this, entries = std::move (stored), finished = std::move (recordings), saved, processed, error] () mutable
        {
            impl->resetSavedPreloads ([&] (const auto& source)
            {
                return std::any_of (finished.begin(), finished.end(), [&] (const auto& item)
                    { return item.source.identity() == source.identity(); });
            });
            auto message = juce::String (saved) + " of " + juce::String (processed) + " WebDAV recordings available offline.";
            if (error.isNotEmpty()) message += " " + error;
            impl->finishOffline (std::move (entries), std::move (message), error.isNotEmpty(), std::exchange (impl->offlineCompletion, {}));
        });
    });
}

void PlayerMusicSources::removeOffline (const juce::String& key, OfflineCompletion completion)
{
    if (impl->state.offlineBusy) return;
    impl->state.offlineBusy = true;
    impl->state.offlineStatus = juce::String::fromUTF8 ("Removing offline audio…");
    ++impl->state.revision;
    impl->offlineJobs().start ([this, archive = WebDavOfflineStore (impl->store), key, done = std::move (completion)] (const Flag& flag)
    {
        const auto result = archive.remove (key);
        auto stored = archive.entries();
        post (flag, [this, entries = std::move (stored), result, key, done] () mutable
        {
            impl->resetSavedPreloads ([&] (const auto& source) { return impl->offlineKey (source) == key; });
            impl->finishOffline (std::move (entries), result.wasOk() ? "Offline copy removed." : result.getErrorMessage(),
                                 result.failed(), done);
        });
    });
}

void PlayerMusicSources::cancelOffline() { impl->cancelOffline(); }

bool PlayerMusicSources::canPlayOffline (const juce::String& key) const
{
    if (impl->state.offlineBusy) return false;
    const auto entry = impl->offlineEntries.find (key);
    const auto* track = entry != impl->offlineEntries.end()
        ? impl->player.library.getTrack (entry->second.libraryId) : nullptr;
    return track && track->available && impl->offlineKey (track->source) == key && entry->second.matches (track->source);
}

void PlayerMusicSources::playOffline (const juce::String& key)
{
    if (canPlayOffline (key) && impl->player.playLibraryTracks ({ impl->offlineEntries.at (key).libraryId }))
        impl->state.offlineStatus = juce::String::fromUTF8 ("Preparing offline playback…");
    else impl->state.offlineStatus = "The matching library recording is unavailable.";
    ++impl->state.revision;
}

void PlayerMusicSources::inspect (juce::File file)
{
    impl->candidate.reset();
    impl->state.inspected.reset();
    auto copy = std::make_shared<CandidateFile> (impl->store.scriptsDirectory().getChildFile (juce::Uuid().toString() + ".stage"));
    impl->begin ([this, runtime = impl->runtime, file, copy] (const Flag& flag)
    {
        MusicSourceJobResult<ImportedMusicSource> inspected;
        inspected.status = copyPrivate (file, copy->file);
        if (inspected.status.wasOk()) inspected = runtime.inspect (copy->file, *flag);
        post (flag, [this, copy, result = std::move (inspected)] () mutable
        {
            if (result.status.wasOk()) { impl->candidate = copy; impl->state.inspected = std::move (result.value); }
            impl->finish (result.status);
        });
    });
}

void PlayerMusicSources::discardInspected()
{
    impl->state.inspected.reset();
    impl->candidate.reset();
    impl->state.error.clear();
    impl->state.message.clear();
    ++impl->state.revision;
}

juce::Result PlayerMusicSources::acceptInspected (juce::String replaceId)
{
    if (! impl->state.inspected || ! impl->candidate) return impl->report (Status::fail ("Inspect a script first."));
    auto source = *impl->state.inspected;
    auto next = impl->state.configuration;
    auto old = byId (next.importedSources, replaceId);
    if (replaceId.isNotEmpty() && old == next.importedSources.end()) return impl->report (Status::fail ("Unknown source to update."));
    juce::File obsolete, backup;
    bool createdBackup = false, createdRevision = false;
    if (old != next.importedSources.end())
    {
        if (source.digest == old->digest) return impl->report (Status::fail ("This version is already installed."));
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
    if (source == next.importedSources.end()) return impl->report (Status::fail ("Unknown music source."));
    if (source->enabled == enabled) return Status::ok();
    source->enabled = enabled;
    return impl->save (std::move (next));
}

juce::Result PlayerMusicSources::setAllowInsecureHttp (const juce::String& id, bool allow)
{
    auto next = impl->state.configuration;
    auto source = byId (next.importedSources, id);
    if (source == next.importedSources.end()) return impl->report (Status::fail ("Unknown music source."));
    if (source->allowInsecureHttp == allow) return Status::ok();
    source->allowInsecureHttp = allow;
    return impl->save (std::move (next), source->enabled);
}

void PlayerMusicSources::rollback (const juce::String& id)
{
    auto source = byId (impl->state.configuration.importedSources, id);
    if (source == impl->state.configuration.importedSources.end() || source->rollbackDigest.isEmpty())
    { impl->finish (Status::fail ("No previous source version is available.")); return; }
    const auto previous = ownedFile (impl->store, id, source->rollbackDigest);
    impl->begin ([this, current = *source, previous, runtime = impl->runtime] (const Flag& flag)
    {
        auto inspected = runtime.inspect (previous, *flag);
        if (inspected.value.digest != current.rollbackDigest) inspected.status = Status::fail ("The rollback copy is unavailable or changed.");
        post (flag, [this, current, result = std::move (inspected)] () mutable
        {
            if (result.status.failed()) { impl->finish (result.status); return; }
            auto next = impl->state.configuration;
            result.value.id = current.id; result.value.enabled = current.enabled;
            result.value.allowInsecureHttp = current.allowInsecureHttp;
            *byId (next.importedSources, current.id) = std::move (result.value);
            const auto saved = impl->save (std::move (next), current.enabled);
            impl->finish (saved);
            if (saved.wasOk() && current.scriptFile == ownedFile (impl->store, current.id, current.digest)) current.scriptFile.deleteFile();
        });
    }, sourceBinding (*source, impl->state.configuration));
}

juce::Result PlayerMusicSources::removeSource (const juce::String& id)
{
    auto next = impl->state.configuration;
    auto it = byId (next.importedSources, id);
    if (it == next.importedSources.end()) return impl->report (Status::fail ("Unknown music source."));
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
        return impl->report (Status::fail ("Choose an enabled catalogue source."));
    return impl->save (std::move (next));
}

juce::Result PlayerMusicSources::selectSources (const juce::String& provider, const MusicSourcePreference& choice)
{
    auto next = impl->state.configuration;
    if (! TrackSource::isValidIdentifier (provider)) return impl->report (Status::fail ("Invalid provider ID."));
    const auto previous = next.preferences[provider];
    next.preferences[provider] = choice;
    auto* catalog = OnlineMusicCatalog::selected (next, provider, false);
    auto* playback = OnlineMusicCatalog::selected (next, provider, true);
    const bool playbackChanged = previous.playback != choice.playback || previous.quality != choice.quality;
    const bool catalogueChanged = previous.catalog != choice.catalog;
    if ((catalogueChanged && choice.catalog.isNotEmpty() && ! catalog)
        || (playbackChanged && choice.playback.isNotEmpty() && ! playback)
        || (playbackChanged && choice.quality.isNotEmpty() && (! playback || ! playback->providers.at (provider).qualities.contains (choice.quality))))
        return impl->report (Status::fail ("Choose an enabled source and a declared quality."));
    if (choice.lyrics != previous.lyrics && choice.lyrics.isNotEmpty() && choice.lyrics != MusicSourcePreference::lrclib
        && ! OnlineMusicCatalog::contentSource (next, provider, "lyrics"))
        return impl->report (Status::fail ("Choose an enabled lyrics source for this provider."));
    return impl->save (std::move (next), catalogueChanged || playbackChanged);
}

juce::Result PlayerMusicSources::saveConnection (const WebDavDraft& draft)
{
    auto next = impl->state.configuration;
    WebDavConnection connection;
    if (auto status = draftConnection (draft, next, connection); status.failed()) return impl->report (status);
    if (connection.name.isEmpty()) return impl->report (Status::fail ("Enter a connection name."));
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
    return impl->committedConnection ("WebDAV connection saved.", oldCredential != connection.credentialId ? oldCredential : juce::String {});
}

juce::Result PlayerMusicSources::removeConnection (const juce::String& id)
{
    auto next = impl->state.configuration;
    auto it = byId (next.webDavConnections, id);
    if (it == next.webDavConnections.end()) return impl->report (Status::fail ("Unknown WebDAV connection."));
    auto credential = it->credentialId;
    next.webDavConnections.erase (it);
    auto saved = impl->save (std::move (next), false);
    if (saved.wasOk())
    {
        impl->player.refreshRemoteSources ([&] (const TrackSource& source)
            { return source.kind == TrackSource::Kind::webdav && source.connectionId == id; }, true);
        return impl->committedConnection ("WebDAV connection removed.", credential);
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
    { impl->finish (Status::fail ("Choose a saved WebDAV connection and directory.")); return; }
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
                    impl->state.message = "Found " + juce::String (count) + " tracks.";
                    ++impl->state.revision;
                });
            });
        post (flag, [this, status, directories, target, tracks = std::move (prepared)] () mutable
        {
            impl->state.processed = directories;
            if (status.wasOk()) impl->state.message = impl->player.importPreparedTracks (std::move (tracks), target);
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
    if (! item) { impl->finish (Status::fail ("Choose a supported WebDAV audio file.")); return; }
    impl->endForeground();
    impl->state.message = impl->player.importPreparedTracks ({std::move (*item)}, target);
    impl->report (Status::ok());
}

void PlayerMusicSources::collections (juce::String id, juce::String provider, bool loadMore)
{
    auto installed = byId (impl->state.configuration.importedSources, id);
    if (installed == impl->state.configuration.importedSources.end()
        || ! OnlineMusicCatalog::supports (*installed, provider, "collections")
        || ! OnlineMusicCatalog::supports (*installed, provider, "playlist"))
    { impl->finish (Status::fail ("Choose an enabled source with collection browsing and playlist access.")); return; }
    const auto previous = loadMore ? impl->state.collections : nullptr;
    if (loadMore && (! previous || previous->sourceId != id || previous->provider != provider
        || previous->digest != installed->digest || previous->nextCursor.isEmpty()))
    { impl->finish (Status::fail ("The collection list has no next page.")); return; }
    const auto cursor = previous ? previous->nextCursor : juce::String {};
    const auto prior = previous ? impl->collectionCursors : juce::StringArray {};
    if (! previous) { impl->state.collections.reset(); impl->collectionCursors.clear(); }
    impl->begin ([this, service = impl->catalog, source = *installed, provider, cursor, previous, prior] (const Flag& flag)
    {
        CatalogCollectionPage page;
        auto status = service.collections (source, provider, cursor, *flag, page);
        if (status.wasOk() && page.nextCursor.isNotEmpty() && (page.nextCursor == cursor || prior.contains (page.nextCursor)))
            status = Status::fail ("Catalogue returned a repeated collection cursor.");
        if (status.wasOk() && previous)
        {
            for (const auto& item : page.items)
                if (std::any_of (previous->items.begin(), previous->items.end(), [&] (const auto& old) { return old.id == item.id; }))
                { status = Status::fail ("Catalogue returned a repeated collection ID."); break; }
            if (status.wasOk()) page.items.insert (page.items.begin(), previous->items.begin(), previous->items.end());
        }
        post (flag, [this, status, cursor, prior, received = std::move (page)] () mutable
        {
            if (status.wasOk())
            {
                impl->state.collections = std::make_shared<const CatalogCollectionPage> (std::move (received));
                impl->collectionCursors = prior;
                impl->collectionCursors.add (cursor);
            }
            impl->finish (status);
        });
    }, sourceBinding (*installed, impl->state.configuration, provider), Impl::CatalogueOrigin { id, provider });
}

void PlayerMusicSources::retainCatalogueView (const juce::String& sourceId, const juce::String& provider)
{
    const auto& page = impl->state.page;
    const bool discardPage = page && (page->sourceId != sourceId || page->provider != provider);
    const bool cancelBrowse = impl->foregroundCatalogue && *impl->foregroundCatalogue != Impl::CatalogueOrigin { sourceId, provider };
    if (discardPage) impl->clearCataloguePage();
    if (cancelBrowse) impl->endForeground();
    if (discardPage || cancelBrowse) ++impl->state.revision;
}

void PlayerMusicSources::search (juce::String id, juce::String provider, juce::String input, int group)
{
    impl->fetch (std::move (id), std::move (provider), "search", input, {}, {}, true, juce::jlimit (1, 3, group));
    if (impl->state.busy) impl->state.searchingQuery = std::move (input);
}
void PlayerMusicSources::playlist (juce::String id, juce::String provider, juce::String input)
{
    impl->fetch (std::move (id), std::move (provider), "playlist", std::move (input), {}, {}, true);
}
void PlayerMusicSources::artist (juce::String id, juce::String provider, juce::String artistId)
{
    impl->fetch (std::move (id), std::move (provider), "artist", std::move (artistId), {}, {}, true);
}
void PlayerMusicSources::artistAlbums (juce::String id, juce::String provider, juce::String artistId, bool loadMore)
{
    auto installed = byId (impl->state.configuration.importedSources, id);
    if (installed == impl->state.configuration.importedSources.end()
        || ! OnlineMusicCatalog::supports (*installed, provider, "artist")
        || ! OnlineMusicCatalog::validItemId (artistId))
    { impl->finish (Status::fail ("Choose an enabled source with artist browsing and a valid artist ID.")); return; }
    const auto previous = loadMore ? impl->state.artistAlbums : nullptr;
    if (loadMore && (! previous || previous->sourceId != id || previous->provider != provider
        || previous->digest != installed->digest || previous->artistId != artistId || previous->nextCursor.isEmpty()))
    { impl->finish (Status::fail ("The artist album list has no next page.")); return; }
    const auto cursor = previous ? previous->nextCursor : juce::String {};
    const auto prior = previous ? impl->artistAlbumCursors : juce::StringArray {};
    if (! previous) { impl->state.artistAlbums.reset(); impl->artistAlbumCursors.clear(); }
    impl->begin ([this, service = impl->catalog, source = *installed, provider, artistId, cursor, previous, prior] (const Flag& flag)
    {
        CatalogArtistAlbumsPage page;
        auto status = service.artistAlbums (source, provider, artistId, cursor, *flag, page);
        if (status.wasOk() && page.nextCursor.isNotEmpty() && (page.nextCursor == cursor || prior.contains (page.nextCursor)))
            status = Status::fail ("Catalogue returned a repeated artist album cursor.");
        if (status.wasOk() && previous)
        {
            for (const auto& item : page.items)
                if (std::any_of (previous->items.begin(), previous->items.end(), [&] (const auto& old) { return old.id == item.id; }))
                { status = Status::fail ("Catalogue returned a repeated album ID."); break; }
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
void PlayerMusicSources::navigateBack()
{
    impl->navigate (false);
}
void PlayerMusicSources::navigateForward()
{
    impl->navigate (true);
}
juce::String PlayerMusicSources::navigationTitle (bool forward) const
{
    const auto& stack = forward ? impl->forwardStack : impl->navigationStack;
    if (stack.empty() || ! stack.back().page) return {};
    const auto& page = *stack.back().page;
    return page.action == "search" ? page.input : page.name;
}
void PlayerMusicSources::setSearchGroup (int group)
{
    if (! impl->state.page || impl->state.page->action != "search"
        || group < 1 || group > 3 || impl->state.searchGroup == group) return;
    impl->state.searchGroup = group;
    ++impl->state.revision;
}
void PlayerMusicSources::nextPage()
{
    if (! impl->state.page || impl->state.page->nextCursor.isEmpty()) return;
    const auto& p = *impl->state.page;
    auto history = impl->history;
    history.add (p.cursor);
    impl->fetch (p.sourceId, p.provider, p.action, p.input, p.nextCursor, std::move (history));
}
void PlayerMusicSources::previousPage()
{
    if (! impl->state.page || impl->history.isEmpty()) return;
    auto history = impl->history;
    auto cursor = history[history.size() - 1];
    history.remove (history.size() - 1);
    const auto& p = *impl->state.page;
    impl->fetch (p.sourceId, p.provider, p.action, p.input, cursor, std::move (history));
}
void PlayerMusicSources::details (juce::String id, juce::String provider, juce::StringArray ids)
{
    auto it = byId (impl->state.configuration.importedSources, id);
    if (it == impl->state.configuration.importedSources.end()) { impl->finish (Status::fail ("Unknown catalogue source.")); return; }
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
                impl->publicInfo->remember (received); impl->state.page = std::make_shared<const CatalogPage> (std::move (received));
            }
            impl->finish (status);
        });
    }, sourceBinding (*it, impl->state.configuration, provider), Impl::CatalogueOrigin { id, provider });
}

juce::Result PlayerMusicSources::useTracks (const std::vector<int>& rows, CatalogTrackAction action, juce::String target, int startIndex)
{
    auto& player = impl->player;
    if (! impl->state.page || rows.empty()) return impl->report (Status::fail ("Choose catalogue tracks first."));
    const auto& page = *impl->state.page;
    juce::String targetName;
    if (target.isNotEmpty())
    {
        auto* saved = player.library.getPlaylist (target);
        if (! saved || saved->smartRules) return impl->report (Status::fail ("Choose a saved playlist."));
        targetName = saved->name;
    }
    for (auto row : rows) if (row < 0 || static_cast<size_t> (row) >= page.items.size())
        return impl->report (Status::fail ("Catalogue selection has changed."));
    if (action == CatalogTrackAction::play && ! juce::isPositiveAndBelow (startIndex, static_cast<int> (rows.size())))
        return impl->report (Status::fail ("Choose a track to play."));
    std::vector<juce::String> ids;
    for (auto row : rows)
    {
        auto track = page.items[static_cast<size_t> (row)].track;
        track.inLibrary = action == CatalogTrackAction::library || action == CatalogTrackAction::favourite;
        ids.push_back (player.library.upsertTrack (std::move (track)));
    }
    player.refreshQueueMetadata();
    ++player.stateRevision;
    if (target.isNotEmpty()) player.addTracksToSavedPlaylist (target, ids);
    bool ok = true;
    if (action == CatalogTrackAction::play) ok = player.playLibraryTracks (ids, startIndex);
    else if (action == CatalogTrackAction::enqueue || action == CatalogTrackAction::playNext)
        ok = player.enqueueLibraryTracks (ids, action == CatalogTrackAction::playNext);
    else if (action == CatalogTrackAction::favourite) player.setTrackFavourites (ids, true);
    if (ok)
    {
        const auto count = static_cast<int> (ids.size());
        const auto label = count == 1 ? juce::String ("1 track") : juce::String (count) + " tracks";
        if (target.isNotEmpty())
            impl->state.message = "Added " + label + " to " + (targetName.isNotEmpty() ? targetName : juce::String ("playlist")) + ".";
        else if (action == CatalogTrackAction::library)
            impl->state.message = "Added " + label + " to library.";
        else if (action == CatalogTrackAction::favourite)
            impl->state.message = "Added " + label + " to favourites.";
        else if (action == CatalogTrackAction::playNext)
            impl->state.message = "Queued " + label + " to play next.";
    }
    return impl->report (ok ? Status::ok() : Status::fail (player.getLastStatusMessage()));
}

void PlayerMusicSources::Impl::collectPlaylist (juce::String importedId, juce::String provider, juce::String input, juce::String savedId,
                                                juce::String expectedId, PlaylistCompletion completed)
{
    const auto publish = [this, callback = std::move (completed)] (Status result)
    {
        finish (result);
        if (callback) callback (result.failed() ? result.getErrorMessage() : state.message, result.failed());
    };
    auto installed = byId (state.configuration.importedSources, importedId);
    if (installed == state.configuration.importedSources.end() || ! OnlineMusicCatalog::supports (*installed, provider, "playlist"))
    { publish (Status::fail ("Enable the original playlist source to refresh this playlist.")); return; }
    begin ([this, service = catalog, source = *installed, provider, input, savedId, expectedId, publish] (const Flag& flag)
    {
        std::vector<TrackItem> tracks;
        auto staged = std::make_shared<PublicInfoCache>();
        juce::StringArray cursors;
        juce::String cursor, name, remoteId = expectedId;
        Status status = Status::ok();
        size_t bytes = 0;
        do
        {
            if (*flag) return;
            CatalogPage page;
            status = service.page (source, provider, "playlist", input, cursor, *flag, page);
            if (status.failed()) break;
            if (remoteId.isEmpty()) remoteId = page.playlistId;
            if (remoteId != page.playlistId) { status = Status::fail ("Playlist identity changed during import."); break; }
            if (name.isEmpty()) name = page.name;
            staged->remember (page);
            for (auto& item : page.items)
            {
                const auto& t = item.track;
                bytes += t.title.getNumBytesAsUTF8() + t.artist.getNumBytesAsUTF8() * 2 + t.album.getNumBytesAsUTF8()
                    + t.source.provider.getNumBytesAsUTF8() + t.source.itemId.getNumBytesAsUTF8() + t.id.getNumBytesAsUTF8()
                    + t.artworkUrl.getNumBytesAsUTF8() + t.externalUrl.getNumBytesAsUTF8() + sizeof (TrackItem);
                tracks.push_back (std::move (item.track));
            }
            cursor = page.nextCursor;
            if (bytes > 32 * 1024 * 1024 || cursors.size() >= 200 || (cursor.isNotEmpty() && cursors.contains (cursor)))
            { status = Status::fail ("Playlist import exceeded the page or metadata limits."); break; }
            cursors.add (cursor);
            post (flag, [this, count = tracks.size()] { state.processed = static_cast<int> (count); ++state.revision; });
        } while (cursor.isNotEmpty());
        post (flag, [this, status, sourceId = source.id, provider, remoteId, name, savedId, staged, publish, imported = std::move (tracks)] () mutable
        {
            if (status.failed()) { publish (status); return; }
            auto id = savedId;
            if (id.isEmpty()) id = player.library.createPlaylist (name);
            auto* saved = player.library.getPlaylist (id);
            if (! saved || saved->smartRules || (savedId.isNotEmpty() && (saved->catalogSourceId != sourceId
                || saved->catalogProvider != provider || saved->catalogPlaylistId != remoteId)))
            { publish (Status::fail ("The destination playlist changed.")); return; }
            std::map<juce::String, std::deque<juce::String>> existing;
            for (const auto& entry : saved->entries) existing[entry.trackId].push_back (entry.id);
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
            player.library.setCatalogOrigin (id, sourceId, provider, remoteId);
            publicInfo->adopt (std::move (*staged));
            player.invalidateCollectionUndo ("playlist:" + id);
            player.refreshQueueMetadata();
            ++player.stateRevision;
            state.message = "Imported " + juce::String (static_cast<int> (imported.size())) + " playlist entries.";
            publish (Status::ok());
        });
    }, sourceBinding (*installed, state.configuration));
}

void PlayerMusicSources::importPlaylist (juce::String saved)
{
    if (! impl->state.page || impl->state.page->action != "playlist") { impl->finish (Status::fail ("Open a catalogue playlist first.")); return; }
    const auto& p = *impl->state.page;
    impl->collectPlaylist (p.sourceId, p.provider, p.playlistId, saved, p.playlistId);
}
void PlayerMusicSources::refreshPlaylist (juce::String saved, PlaylistCompletion completed)
{
    auto* p = impl->player.library.getPlaylist (saved);
    if (! p || p->catalogPlaylistId.isEmpty())
    {
        const auto result = Status::fail ("Choose an imported catalogue playlist.");
        impl->finish (result);
        if (completed) completed (result.getErrorMessage(), true);
        return;
    }
    impl->collectPlaylist (p->catalogSourceId, p->catalogProvider, p->catalogPlaylistId, saved, p->catalogPlaylistId, std::move (completed));
}

juce::Result PlayerMusicSources::setAudioCacheBudget (juce::int64 bytes)
{
    auto next = impl->state.configuration;
    next.audioCacheBudget = bytes;
    auto result = impl->save (std::move (next), false);
    if (result.wasOk())
    {
        impl->player.remotePlayback.clearPreloads();
        impl->player.remotePlayback.cacheForMaintenance().setBudget (bytes);
        inspectAudioCache (false, true);
    }
    return result;
}

juce::Result PlayerMusicSources::setAudioCachePolicy (bool cacheCurrentTrack, int preloadTracks)
{
    auto next = impl->state.configuration;
    next.cacheCurrentTrack = cacheCurrentTrack;
    next.preloadTracks = preloadTracks;
    auto result = impl->save (std::move (next), false);
    if (result.wasOk()) impl->player.refreshRemotePreloads();
    return result;
}
juce::String PlayerMusicSources::audioPreloadStatus() const
{
    const auto state = impl->player.remotePlayback.preloadStatus();
    if (state.error.isNotEmpty()) return "Preload: " + state.error;
    return state.total == 0 ? "No audio queued for preloading."
        : juce::String (state.completed) + " of " + juce::String (state.total) + " recordings cached.";
}
void PlayerMusicSources::inspectAudioCache (bool clearUnused, bool restartPreloads)
{
    if (! impl->state.offlineBusy) impl->state.offlineStatus.clear();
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

juce::String PlayerMusicSources::locationDescription (const TrackItem& track) const
{
    const auto& config = impl->state.configuration;
    if (track.source.kind == TrackSource::Kind::webdav)
    {
        const auto connection = byId (config.webDavConnections, track.source.connectionId);
        return (connection != config.webDavConnections.end() ? connection->name : juce::String ("WebDAV"))
            + " / " + track.source.path;
    }
    if (track.source.kind == TrackSource::Kind::catalog)
    {
        const auto* source = OnlineMusicCatalog::selected (config, track.source.provider, false);
        return (source ? source->providers.at (track.source.provider).name : track.source.provider) + " / " + track.source.itemId;
    }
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
                                            LyricsService::LoadCallback callback, bool refresh)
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
    lyrics.loadSource (std::move (track), identity, impl->lyricFlag, std::move (lookup),
                       std::move (callback), refresh, LyricsService::Lookup::externalMedia);
}

void PlayerMusicSources::loadArtwork (TrackItem track, std::function<void (juce::Result, juce::String)> callback)
{
    const auto config = impl->state.configuration;
    if (! impl->artwork) impl->artwork = std::make_shared<SourceWorker>();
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
    impl->artworkBinding = {};
    if (track.artworkCacheKey.isEmpty() || track.artworkCacheKey.startsWith ("source-"))
        impl->artworkBinding = [track, identity] (const MusicSourceConfiguration& next)
            { return contentIdentity (next, track, "artwork") == identity; };
    impl->artwork->start ([this, service = impl->catalog, config, track, key, preview, info = impl->publicInfo,
                           store = impl->player.artworkStore, cb = std::move (callback)] (const Flag& flag)
    {
        auto status = Status::ok();
        auto selected = track.artworkCacheKey;
        if (selected.isEmpty() || selected.startsWith ("source-"))
        {
            selected = key;
            if (preview)
            {
                // Search previews have no library owner. Keep only the active preview between selections.
                for (const auto& old : store.root().findChildFiles (juce::File::findFiles, false, "source-preview-*.png"))
                {
                    const auto digest = old.getFileNameWithoutExtension().fromFirstOccurrenceOf ("source-preview-", false, false);
                    if (digest.length() == 64 && digest.containsOnly ("0123456789abcdef") && old != store.resolve (key) && ! old.deleteFile())
                    { status = Status::fail ("Could not retire the previous artwork preview."); break; }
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
                        status = Status::fail (response.error.isNotEmpty() ? response.error : "Artwork request failed (HTTP " + juce::String (response.status) + ").");
                    else if (! *flag)
                    {
                        juce::String error;
                        selected = store.store (key, response.bytes, error);
                        if (selected.isEmpty()) status = Status::fail (error.isEmpty() ? "Could not cache artwork." : error);
                    }
                }
            }
        }
        post (flag, [this, cb, track, status, selected, preview]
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
            if (cb) cb (status, status.wasOk() ? selected : juce::String {});
        });
    });
}
