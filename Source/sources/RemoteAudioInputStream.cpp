#include "RemoteAudioInputStream.h"
#include "platform/StrictUtf8.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <charconv>

namespace
{
juce::int64 number (const juce::String& text)
{
    juce::int64 value {};
    const auto* first = text.toRawUTF8();
    const auto* last = first + text.getNumBytesAsUTF8();
    const auto [end, error] = std::from_chars (first, last, value);
    return error == std::errc {} && end == last && value >= 0 ? value : -1;
}
juce::String cacheKey (const ResolvedMusicResource& resource, const juce::String& representation, const juce::String& version)
{
    juce::MemoryOutputStream fields;
    fields.writeString (resource.identity);
    fields.writeString (resource.cacheScope);
    fields.writeBool (resource.allowInsecureHttp);
    // A cross-origin redirect drops private headers even when its final URL matches a direct request.
    fields.writeString (resource.url.getScheme().toLowerCase());
    fields.writeString (resource.url.getDomain().toLowerCase());
    fields.writeInt (resource.url.getPort());
    fields.writeString (representation);
    fields.writeString (version);
    fields.writeString (resource.version);
    auto names = resource.headers.getAllKeys();
    names.sort (true);
    for (const auto& name : names)
    {
        fields.writeString (name.toLowerCase());
        fields.writeString (resource.headers[name]);
    }
    return juce::SHA256 (fields.getData(), fields.getDataSize()).toHexString();
}
juce::String requestKey (const ResolvedMusicResource& resource)
{
    if (resource.stream) return cacheKey (resource, resource.stream->id, resource.version);
    return cacheKey (resource, resource.url.toString (true), resource.version + "\n" + juce::String (juce::jmax (juce::int64 {}, resource.sizeBytes)));
}
bool strong (const juce::String& tag)
{
    return tag.length() >= 2 && tag.startsWithChar ('"') && tag.endsWithChar ('"')
        && ! tag.substring (1, tag.length() - 1).containsChar ('"');
}

// Only probe the beginning of a representation. Later ranges may contain tags or embedded artwork.
constexpr size_t probeBytes = 512;
bool isTextResponse (std::string_view bytes)
{
    if (std::any_of (bytes.begin(), bytes.end(), [] (unsigned char c)
        { return c < 0x20 && c != '\t' && c != '\r' && c != '\n' && c != '\f'; }))
        return false;
    // The end of a bounded prefix may split the final UTF-8 character.
    if (bytes.size() == probeBytes && static_cast<unsigned char> (bytes.back()) >= 0x80)
    {
        size_t end = bytes.size() - 1;
        while (end > 0 && (bytes[end] & 0xc0) == 0x80) --end;
        bytes = bytes.substr (0, end);
    }
    return ! bytes.empty() && moonwake::isStrictUtf8 (bytes);
}
}
RemoteAudioDownload::RemoteAudioDownload (std::shared_ptr<Storage> disk, ResolvedMusicResource r, bool background)
    : storage (std::move (disk)), leaseBudget (storage->limit.load()), resource (std::move (r)), requestIdentity (requestKey (resource))
{ activeBackground = background; worker = std::thread ([this] { run(); }); }
RemoteAudioDownload::~RemoteAudioDownload()
{
    { const std::lock_guard lock (mutex); cancelled = true; }
    if (resource.stream) resource.stream->retired = true;
    changed.notify_all();
    if (worker.joinable()) worker.join();
    if (key.isNotEmpty()) storage->unpin (key);
}
RemoteAudioCache::Representation RemoteAudioDownload::representation() const
{
    const std::lock_guard lock (mutex);
    return { endpoint, etag, resource.version, length };
}
juce::String RemoteAudioDownload::mimeType() const
{
    const std::lock_guard lock (mutex);
    return resource.mimeType;
}
bool RemoteAudioDownload::stopped (const std::atomic_bool* owner, const std::atomic_bool* read) const
{
    return cancelled || (owner && owner->load()) || (read && read->load());
}
bool RemoteAudioDownload::initialise (const std::atomic_bool* owner, const RemoteAudioCache::Progress& progress)
{
    std::unique_lock lock (mutex);
    while (! initialised && status->getError().isEmpty() && ! stopped (owner, nullptr))
    {
        changed.wait_for (lock, std::chrono::milliseconds (20));
        if (progress && receivedBytes > 0)
        {
            const auto n = receivedBytes, total = length;
            lock.unlock(); progress (n, total); lock.lock();
        }
    }
    return initialised && status->getError().isEmpty() && ! stopped (owner, nullptr);
}
void RemoteAudioDownload::run()
{
    const bool opened = fetch (0);
    if (resource.stream && ! opened) resource.stream->retired = true;
    changed.notify_all();
    if (resource.stream || (! opened && ! retryable)) return;
    std::unique_lock lock (mutex);
    while (! cancelled)
    {
        if (demanded.empty()) { changed.wait (lock); continue; }
        const auto demand = demanded.front(); demanded.pop_front();
        const auto page = demand.page;
        if (demand.background && (optionalError.isNotEmpty() || (demand.owner && demand.owner->load()))) continue;
        if (complete || storage->lookup (key, page) != juce::File {}) continue;
        activePage = page;
        activeBackground = demand.background;
        activeOwner = demand.owner;
        receivingWhole = false;
        interrupted = false;
        retryable = false;
        lock.unlock();
        const bool ok = fetch (page);
        changed.notify_all();
        lock.lock();
        activeOwner.reset();
        activeBackground = false;
        changed.notify_all();
        if (! ok && ! retryable) break;
    }
}

bool RemoteAudioDownload::reserve (juce::int64 bytes)
{
    const auto allowance = activeBackground ? storage->limit.load() : leaseBudget;
    if (storage->reserve (bytes, allowance)) return true;
    if (activeBackground) return false;
    RemoteAudioCache::PressureHandler handler;
    { const std::lock_guard lock (storage->sessionsMutex); handler = storage->pressureHandler; }
    if (handler) handler (resource.identity, cancelled);
    return ! cancelled && storage->reserve (bytes, allowance);
}

bool RemoteAudioDownload::fetch (juce::int64 page, bool fullRequest)
{
    const auto start = page * blockSize;
    const auto last = start + blockSize - 1;
    const auto tmp = storage->root.getChildFile ("moonwake-audio-" + juce::Uuid().toString() + ".part");
    std::unique_ptr<juce::FileOutputStream> output;
    juce::int64 reserved = 0, received = 0, expected = -1, total = -1;
    bool retryFull = false, whole = false, cached = false, capacityExceeded = false, representationChanged = false;
    auto failure = RemoteStreamStatus::Failure::other;
    const auto rejectDocument = [&]() -> juce::String
    {
        failure = RemoteStreamStatus::Failure::nonAudio;
        return "The playback source returned non-audio content.";
    };
    std::string prefix;
    juce::ScopeGuard cleanup { [&]
    {
        output.reset();
        const std::lock_guard lock (mutex);
        growingFile = juce::File {};
        storage->discard (tmp, reserved);
        changed.notify_all();
    } };
    const auto isDocument = [] (const juce::String& type)
    {
        return type == "text/html" || type == "application/json" || type.endsWith ("+json")
            || type == "text/xml" || type == "application/xml" || type.endsWith ("+xml")
            || type.startsWith ("image/");
    };
    const auto prepareFile = [&]() -> juce::String
    {
        if (expected >= 0 && ! reserve (expected))
        { capacityExceeded = true; return "Remote audio cache capacity exceeded."; }
        reserved = juce::jmax (juce::int64 {}, expected);
        length = whole ? expected : total;
        output = std::make_unique<juce::FileOutputStream> (tmp, 0);
        return output->openedOk() ? juce::String() : juce::String ("Could not write the remote audio cache.");
    };
    const auto beginResponse = [&] (const SourceHttpResponse& response) -> juce::String
    {
        const std::lock_guard lock (mutex);
        const auto& h = response.headers;
        const auto tag = h["ETag"];
        if (response.status != 206 && response.status != 200)
        {
            if (response.status == 401 || response.status == 403)
                failure = RemoteStreamStatus::Failure::authorizationExpired;
            return "The audio source returned HTTP " + juce::String (response.status) + ".";
        }
        const auto type = h["Content-Type"].upToFirstOccurrenceOf (";", false, false).trim().toLowerCase();
        if (isDocument (type)) return rejectDocument();
        if (resource.mimeType.isEmpty()) resource.mimeType = type;
        const auto representation = response.representationUrl.toString (true);
        if (representation.isEmpty() || (endpoint.isNotEmpty() && endpoint != representation))
        { representationChanged = true; return "The remote audio representation changed."; }
        if ((etag.isNotEmpty() && etag != tag) || (strong (resource.version) && resource.version != tag))
        { representationChanged = true; return "The remote audio version changed."; }
        if (const auto encoding = h["Content-Encoding"]; encoding.isNotEmpty() && ! encoding.equalsIgnoreCase ("identity"))
            return "The audio source returned an unsupported content encoding.";
        const auto declared = number (h["Content-Length"]);
        if (h.containsKey ("Content-Length") && declared < 0) return "Invalid audio response length.";
        receivingWhole = whole = response.status == 200;
        if (whole)
            total = expected = declared;
        else
        {
            const auto range = h["Content-Range"];
            if (range.endsWith ("/*") && ! fullRequest && length < 0)
            {
                const auto end = number (range.fromFirstOccurrenceOf ("-", false, false).dropLastCharacters (2));
                if (end >= start && end <= last && range == "bytes " + juce::String (start) + "-" + juce::String (end) + "/*"
                    && (declared < 0 || declared == end - start + 1))
                {
                    retryFull = true;
                    return "Fetching a complete audio representation.";
                }
            }
            total = number (range.fromFirstOccurrenceOf ("/", false, false));
            const auto end = juce::jmin (last, total - 1);
            if (fullRequest || total <= start || range != "bytes " + juce::String (start) + "-" + juce::String (end) + "/" + juce::String (total))
                return "The audio source returned an invalid Content-Range.";
            expected = end - start + 1;
            if (declared >= 0 && expected != declared) return "Invalid audio range length.";
            if (! strong (tag) && expected != total)
            {
                retryFull = true;
                return "Fetching a complete audio representation.";
            }
            whole = expected == total;
        }
        const auto known = length >= 0 ? length : resource.sizeBytes;
        if (known > 0 && total >= 0 && known != total) { representationChanged = true; return "The remote audio length changed."; }
        if (whole && expected < 0) expected = known > 0 ? known : -1;
        if (key.isEmpty())
        {
            etag = strong (tag) ? tag : juce::String();
            const auto version = strong (tag) ? tag : juce::Uuid().toString();
            endpoint = representation;
            key = cacheKey (resource, endpoint, version);
            storage->pin (key);
        }
        const auto existing = storage->lookup (key, whole ? juce::int64 (-1) : page);
        if (strong (tag) && expected >= 0 && existing != juce::File {} && existing.getSize() == expected)
        {
            if (whole || start == 0)
            {
                juce::FileInputStream file (existing);
                char bytes[probeBytes];
                const int size = file.read (bytes, sizeof (bytes));
                if (size > 0 && isTextResponse ({ bytes, static_cast<size_t> (size) })) return rejectDocument();
            }
            cached = true;
            return "Using verified cached audio.";
        }
        return prepareFile();
    };
    const auto write = [&] (const void* data, size_t count) -> juce::String
    {
        const std::lock_guard lock (mutex);
        const auto n = static_cast<juce::int64> (count);
        if (expected >= 0 && n > expected - received)
        {
            if (resource.stream) failure = RemoteStreamStatus::Failure::script;
            return "Invalid audio response length.";
        }
        if ((whole || start == 0) && prefix.size() < probeBytes)
        {
            prefix.append (static_cast<const char*> (data), std::min (count, probeBytes - prefix.size()));
            if ((prefix.size() == probeBytes || received + n == expected) && isTextResponse (prefix)) return rejectDocument();
        }
        if (expected < 0)
        {
            if (! reserve (n)) return "Remote audio cache capacity exceeded.";
            reserved += n;
        }
        if (! output || ! output->write (data, count)) return "Could not write the remote audio cache.";
        received += n;
        // A generator can still fail after yielding its last chunk. Expose EOF
        // only once the helper has confirmed the result and the file is published.
        if (whole && expected > 0 && (! resource.stream || received < expected))
        {
            growingFile = tmp;
            receivedBytes = received;
            initialised = received >= juce::jmin (juce::int64 (blockSize), expected);
            changed.notify_all();
        }
        return {};
    };
    juce::String error;
    if (resource.stream)
    {
        {
            const std::lock_guard lock (mutex);
            receivingWhole = whole = true;
            total = expected = resource.sizeBytes;
            key = requestIdentity;
            storage->pin (key);
            error = isDocument (resource.mimeType.upToFirstOccurrenceOf (";", false, false).trim().toLowerCase())
                ? rejectDocument() : prepareFile();
        }
        if (error.isEmpty())
        {
            bool rejected = false;
            error = resource.stream->transfer (cancelled, [&] (const void* data, size_t count)
            {
                auto message = write (data, count);
                rejected = message.isNotEmpty();
                return message;
            });
            if (error.isNotEmpty() && ! rejected)
                failure = RemoteStreamStatus::Failure::script;
        }
    }
    else
    {
        SourceHttpRequest req;
        req.url = resource.url;
        req.allowInsecureHttp = resource.allowInsecureHttp;
        req.headers = resource.headers;
        req.headers.set ("Accept-Encoding", "identity");
        if (! fullRequest)
        {
            req.headers.set ("Range", "bytes=" + juce::String (start) + "-" + juce::String (last));
            if (etag.isNotEmpty()) req.headers.set ("If-Range", etag);
        }
        req.maxResponseBytes = static_cast<size_t> (juce::jmax (leaseBudget, storage->limit.load()));
        req.timeoutMs = 300000;
        req.cancelled = &interrupted;
        error = SourceHttp::request (req, &cancelled, { beginResponse, write }).error;
    }
    if (interrupted && ! cancelled)
    {
        const std::lock_guard lock (mutex);
        retryable = true;
        return false;
    }
    if (capacityExceeded && activeBackground && initialised)
    {
        const std::lock_guard lock (mutex);
        optionalError = "Cache capacity reached. Playback can continue with on-demand buffering.";
        retryable = true;
        return false;
    }
    if (cached && ! cancelled)
    {
        const std::lock_guard lock (mutex);
        initialised = true;
        complete = whole;
        length = whole ? expected : total;
        return true;
    }
    if (retryFull && ! cancelled) return fetch (0, true);
    if (error.isEmpty())
    {
        if (! output || received == 0 || (expected >= 0 && received != expected))
        {
            if (resource.stream) failure = RemoteStreamStatus::Failure::script;
            error = "The remote audio response was truncated.";
        }
        else if (expected < 0 && prefix.size() < probeBytes && isTextResponse (prefix))
            error = rejectDocument();
        else
        {
            output->flush();
            if (output->getStatus().failed()) error = "Could not flush the remote audio cache.";
            output.reset();
        }
    }
    if (error.isEmpty())
    {
        const std::lock_guard lock (mutex);
        const auto target = storage->root.getChildFile (key + "." + juce::String (whole ? juce::int64 (-1) : page) + ".audio");
        if (storage->publish (tmp, target, received))
        {
            reserved = 0;
            growingFile = juce::File {};
            initialised = true;
            complete = whole;
            length = whole ? received : total;
            return true;
        }
        error = "Could not publish the remote audio cache.";
    }
    if (activeBackground && initialised && ! representationChanged && ! resource.stream)
    {
        const std::lock_guard lock (mutex);
        optionalError = error;
        retryable = true;
    }
    else status->fail (error, failure);
    return false;
}
int RemoteAudioDownload::readAt (juce::int64 offset, void* destination, int count,
                                  const std::atomic_bool* owner, const std::atomic_bool* readCancel, bool background, std::shared_ptr<std::atomic_bool> demandOwner)
{
    std::unique_lock lock (mutex);
    int done = 0;
    while (done < count && offset < length && status->getError().isEmpty() && ! stopped (owner, readCancel)
           && (! background || optionalError.isEmpty()))
    {
        const auto page = offset / blockSize;
        auto path = complete ? storage->lookup (key, -1) : storage->lookup (key, page);
        juce::int64 fileOffset = complete ? offset : offset % blockSize;
        auto available = juce::jmin (length - offset, complete ? length - offset : blockSize - fileOffset);
        if (path == juce::File {} && growingFile != juce::File {} && offset < receivedBytes)
        {
            path = growingFile;
            fileOffset = offset;
            available = juce::jmin (available, receivedBytes - offset);
        }
        if (path == juce::File {})
        {
            // Only the URL transport has a worker that can service range requests.
            if (resource.stream)
            {
                changed.wait_for (lock, std::chrono::milliseconds (20));
                continue;
            }
            const auto pending = std::find_if (demanded.begin(), demanded.end(), [page] (const auto& d) { return d.page == page; });
            if (pending != demanded.end() && ! background) demanded.erase (pending);
            if (! background) demanded.push_front ({ page, false, demandOwner });
            else if (pending == demanded.end()) demanded.push_back ({ page, true, demandOwner });
            if (! background && activeBackground && activePage != page && ! receivingWhole) interrupted = true;
            changed.notify_all();
            changed.wait_for (lock, std::chrono::milliseconds (20));
            continue;
        }
        auto file = path.createInputStream();
        const auto n = static_cast<int> (juce::jmin (juce::int64 (count - done), available));
        if (! file || ! file->setPosition (fileOffset) || file->read (static_cast<char*> (destination) + done, n) != n)
        {
            status->fail ("The remote audio cache was truncated.");
            break;
        }
        done += n; offset += n;
    }
    if (demandOwner && stopped (owner, readCancel))
    {
        std::erase_if (demanded, [&] (const auto& d) { return d.owner == demandOwner; });
        if (activeOwner == demandOwner && ! receivingWhole)
        {
            interrupted = true;
            changed.notify_all();
            while (activeOwner == demandOwner && ! cancelled)
                changed.wait_for (lock, std::chrono::milliseconds (20));
        }
    }
    return done;
}

RemoteAudioInputStream::RemoteAudioInputStream (std::shared_ptr<Storage> storage, ResolvedMusicResource resource,
    std::shared_ptr<std::atomic_bool> cancel, RemoteAudioCache::Progress report, bool background)
    : cancelled (std::move (cancel)), progress (std::move (report))
{
    const auto sessionKey = requestKey (resource);
    std::shared_ptr<RemoteAudioDownload> retired;
    {
        const std::lock_guard lock (storage->sessionsMutex);
        std::erase_if (storage->sessions, [] (const auto& pair) { return pair.second.expired(); });
        download = storage->sessions[sessionKey].lock();
        if (! download || download->status->getError().isNotEmpty())
        {
            retired = std::move (download);
            download = std::make_shared<RemoteAudioDownload> (storage, std::move (resource), background);
            storage->sessions[sessionKey] = download;
        }
    }
    if (background) download->restartPreload();
    status = std::make_shared<RemoteStreamStatus> (download->status);
}
RemoteAudioInputStream::~RemoteAudioInputStream() = default;
bool RemoteAudioInputStream::initialise() { return download->initialise (cancelled.get(), progress); }
bool RemoteAudioInputStream::setPosition (juce::int64 next)
{
    position = juce::jlimit (juce::int64 {}, getTotalLength(), next);
    return position == next;
}
int RemoteAudioInputStream::read (void* destination, int count)
{
    if (status->getError().isNotEmpty()) return 0;
    const auto n = download->readAt (position, destination, count, cancelled.get(), nullptr, false, cancelled);
    position += n;
    return n;
}
int RemoteAudioInputStream::readAt (juce::int64 offset, void* destination, int bytes, const std::atomic_bool* readCancelled)
{
    if (status->getError().isNotEmpty() || ! setPosition (offset)) return -1;
    const auto n = download->readAt (position, destination, bytes, cancelled.get(), readCancelled, false, cancelled);
    position += n;
    return readCancelled && readCancelled->load() ? -1 : n;
}

juce::String RemoteAudioDownload::preloadError() const
{
    const std::lock_guard lock (mutex);
    return optionalError;
}
int RemoteAudioInputStream::readForPreload (void* destination, int count)
{
    const auto n = download->readAt (position, destination, count, cancelled.get(), nullptr, true, cancelled);
    position += n;
    return n;
}

void RemoteAudioDownload::restartPreload()
{
    const std::lock_guard lock (mutex);
    optionalError.clear();
}

bool RemoteAudioDownload::matchesRequest (const ResolvedMusicResource& resourceToMatch) const
{
    return requestIdentity == requestKey (resourceToMatch) && status->getError().isEmpty();
}

bool RemoteAudioDownload::canRetainAfterPlayback() const
{
    const std::lock_guard lock (mutex);
    // Incomplete whole responses need their owner to release the transport.
    return ! receivingWhole || complete;
}
