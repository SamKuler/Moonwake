#include "RemoteAudioInputStream.h"
#include <juce_cryptography/juce_cryptography.h>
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
bool strong (const juce::String& tag)
{
    return tag.length() >= 2 && tag.startsWithChar ('"') && tag.endsWithChar ('"')
        && ! tag.substring (1, tag.length() - 1).containsChar ('"');
}
}
RemoteAudioInputStream::RemoteAudioInputStream (std::shared_ptr<Storage> disk, ResolvedMusicResource r,
    std::shared_ptr<std::atomic_bool> c, RemoteAudioCache::Progress p)
    : storage (std::move (disk)), leaseBudget (storage->limit.load()), resource (std::move (r)), cancelled (std::move (c)), progress (std::move (p)) {}
RemoteAudioInputStream::~RemoteAudioInputStream()
{
    file.reset();
    if (key.isNotEmpty()) storage->unpin (key);
}
bool RemoteAudioInputStream::initialise() { return fetch (0); }

bool RemoteAudioInputStream::fetch (juce::int64 page, bool fullRequest)
{
    const auto start = page * blockSize;
    const auto last = start + blockSize - 1;
    SourceHttpRequest req;
    req.url = resource.url;
    req.headers = resource.headers;
    req.headers.set ("Accept-Encoding", "identity");
    if (! fullRequest)
    {
        req.headers.set ("Range", "bytes=" + juce::String (start) + "-" + juce::String (last));
        if (etag.isNotEmpty()) req.headers.set ("If-Range", etag);
    }
    req.maxResponseBytes = static_cast<size_t> (juce::jmax (leaseBudget, storage->limit.load()));
    req.timeoutMs = 300000;
    req.cancelled = readCancellation;
    const auto tmp = storage->root.getChildFile ("moonwake-audio-" + juce::Uuid().toString() + ".part");
    std::unique_ptr<juce::FileOutputStream> output;
    juce::int64 reserved = 0, received = 0, expected = -1, total = -1;
    bool retryFull = false, whole = false, cached = false;
    juce::ScopeGuard cleanup { [&]
    {
        output.reset();
        storage->discard (tmp, reserved);
    } };
    SourceHttpSink sink;
    sink.begin = [&] (const SourceHttpResponse& response) -> juce::String
    {
        const auto& h = response.headers;
        if (resource.mimeType.isEmpty())
            resource.mimeType = h["Content-Type"].upToFirstOccurrenceOf (";", false, false).trim();
        const auto tag = h["ETag"];
        if (response.status != 206 && response.status != 200)
            return "The audio source returned HTTP " + juce::String (response.status) + ".";
        const auto representation = response.representationUrl.toString (true);
        if (representation.isEmpty() || (endpoint.isNotEmpty() && endpoint != representation))
            return "The remote audio representation changed.";
        if ((etag.isNotEmpty() && etag != tag) || (strong (resource.version) && resource.version != tag))
            return "The remote audio version changed.";
        if (const auto encoding = h["Content-Encoding"]; encoding.isNotEmpty() && ! encoding.equalsIgnoreCase ("identity"))
            return "The audio source returned an unsupported content encoding.";
        const auto declared = number (h["Content-Length"]);
        if (h.containsKey ("Content-Length") && declared < 0) return "Invalid audio response length.";
        whole = response.status == 200;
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
        if (known > 0 && total >= 0 && known != total) return "The remote audio length changed.";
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
            cached = true;
            return "Using verified cached audio.";
        }
        if (expected >= 0 && ! storage->reserve (expected, leaseBudget)) return "Remote audio cache capacity exceeded.";
        reserved = juce::jmax (juce::int64 {}, expected);
        output = tmp.createOutputStream();
        return output ? juce::String() : juce::String ("Could not write the remote audio cache.");
    };
    sink.write = [&] (const void* data, size_t count) -> juce::String
    {
        const auto n = static_cast<juce::int64> (count);
        if (expected >= 0 && n > expected - received) return "Invalid audio response length.";
        if (expected < 0)
        {
            if (! storage->reserve (n, leaseBudget)) return "Remote audio cache capacity exceeded.";
            reserved += n;
        }
        if (! output || ! output->write (data, count)) return "Could not write the remote audio cache.";
        received += n;
        if (progress) progress (received, expected);
        return {};
    };
    auto response = SourceHttp::request (req, cancelled.get(), std::move (sink));
    if (readCancellation && readCancellation->load()) return false;
    if (cached && ! (cancelled && cancelled->load()))
    {
        complete = whole;
        length = whole ? expected : total;
        return true;
    }
    if (retryFull && ! (cancelled && cancelled->load())) return fetch (0, true);
    if (response.error.isEmpty())
    {
        if (! output || received == 0 || (expected >= 0 && received != expected))
            response.error = "The remote audio response was truncated.";
        else
        {
            output->flush();
            if (output->getStatus().failed()) response.error = "Could not flush the remote audio cache.";
            output.reset();
        }
    }
    if (response.error.isEmpty())
    {
        const auto target = storage->root.getChildFile (key + "." + juce::String (whole ? juce::int64 (-1) : page) + ".audio");
        if (storage->publish (tmp, target, received))
        {
            reserved = 0;
            complete = whole;
            length = whole ? received : total;
            return true;
        }
        response.error = "Could not publish the remote audio cache.";
    }
    status->fail (response.error, response.status);
    return false;
}
bool RemoteAudioInputStream::openPage (juce::int64 page)
{
    if (complete) page = -1;
    if (file && currentPage == page) return true;
    auto path = storage->lookup (key, page);
    if (path == juce::File {})
    {
        if (! fetch (page)) return false;
        if (complete) page = -1;
        path = storage->lookup (key, page);
    }
    file = path.createInputStream();
    currentPage = page;
    if (! file) status->fail ("Could not read the remote audio cache.");
    return file != nullptr;
}
bool RemoteAudioInputStream::setPosition (juce::int64 next)
{
    position = juce::jlimit (juce::int64 {}, length, next);
    return position == next;
}
int RemoteAudioInputStream::read (void* destination, int count)
{
    int done = 0;
    while (done < count && position < length && status->getError().isEmpty())
    {
        if (cancelled && cancelled->load()) { status->fail ("Remote playback cancelled."); break; }
        if (readCancellation && readCancellation->load()) break;
        if (! openPage (position / blockSize)) break;
        const auto offset = complete ? position : position % blockSize;
        const auto available = juce::jmin (length - position, complete ? length - position : blockSize - offset);
        const int n = static_cast<int> (juce::jmin (static_cast<juce::int64> (count - done), available));
        if (! file->setPosition (offset) || file->read (static_cast<char*> (destination) + done, n) != n)
        {
            status->fail ("The remote audio cache was truncated.");
            break;
        }
        position += n; done += n;
    }
    return done;
}

int RemoteAudioInputStream::readAt (juce::int64 offset, void* destination, int bytes, const std::atomic_bool* readCancelled)
{
    readCancellation = readCancelled;
    juce::ScopeGuard reset { [&] { readCancellation = nullptr; } };
    if (! setPosition (offset)) return -1;
    const auto count = read (destination, bytes);
    return readCancelled && readCancelled->load() ? -1 : count;
}
