#include "WebDavOfflineStore.h"
#include "audio/PlaybackFormats.h"
#include "audio/ObjectAudioReader.h"
#include "audio/OutputLayout.h"

#include <juce_cryptography/juce_cryptography.h>
#include <charconv>
#include <cmath>
#include <limits>
#include <mutex>
#if JUCE_MAC
 #include <CommonCrypto/CommonDigest.h>
 #include <sys/stat.h>
 #include <stdio.h>
#endif

namespace
{
constexpr auto hexDigits = "0123456789abcdef";
constexpr auto extensionCharacters = "0123456789abcdefghijklmnopqrstuvwxyz";
constexpr auto manifestName = "track.json";
constexpr auto resumeName = "resume.json";
constexpr auto partialPrefix = "partial-";
constexpr auto versionChanged = "The WebDAV recording changed. Refresh its library entry and retry.";
constexpr std::string_view pendingPrefix = "pending-";
constexpr std::string_view backupPrefix = "backup-";
std::mutex storageMutex;

class SavedAudioStream final : public juce::FileInputStream
{
public:
    SavedAudioStream (const juce::File& path, juce::int64 bytes)
        : FileInputStream (path), length (bytes) {}

    juce::int64 getTotalLength() override { return length; }
    bool isExhausted() override { return getPosition() >= length; }

private:
    const juce::int64 length;
};

bool isKey (const juce::String& key) { return key.length() == 64 && key.containsOnly (hexDigits); }

juce::String digest (const juce::Array<juce::var>& parts)
{
    const auto json = juce::JSON::toString (juce::var (parts), true);
    return juce::SHA256 (json.toRawUTF8(), json.getNumBytesAsUTF8()).toHexString();
}

bool isStrongEntityTag (const juce::String& tag)
{
    if (tag.length() < 2 || ! tag.startsWithChar ('"') || ! tag.endsWithChar ('"')) return false;
    for (const auto c : tag.substring (1, tag.length() - 1))
        if (c < 0x21 || c == '"' || c == 0x7f) return false;
    return true;
}

juce::DynamicObject::Ptr metadata (const WebDavOfflineStore::Entry& item)
{
    juce::DynamicObject::Ptr json = new juce::DynamicObject();
    json->setProperty ("account", item.account);
    json->setProperty ("libraryId", item.libraryId);
    json->setProperty ("title", item.title);
    json->setProperty ("extension", item.extension);
    json->setProperty ("bytes", item.bytes);
    json->setProperty ("etag", item.etag);
    json->setProperty ("modifiedAtMs", item.modifiedAtMs);
    return json;
}

bool writeIndex (const juce::File& file, const juce::DynamicObject::Ptr& index)
{
    const auto text = juce::JSON::toString (juce::var (index.get()), true);
    return text.getNumBytesAsUTF8() <= 64 * 1024 && file.replaceWithText (text);
}

// Keep one incremental digest. Checkpointing a multi-gigabyte recording never rereads its prefix.
#if JUCE_MAC
class PrefixHash
{
public:
    PrefixHash() { CC_SHA256_Init (&state); }
    void add (const void* data, size_t length)
    {
        CC_SHA256_Update (&state, data, static_cast<CC_LONG> (length));
    }
    juce::String checksum() const
    {
        auto copy = state;
        unsigned char bytes[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256_Final (bytes, &copy);
        return juce::String::toHexString (bytes, sizeof bytes, 0);
    }
    bool restore (const juce::File& file, const WebDavOfflineStore::Partial& part, const std::atomic_bool& cancelled)
    {
        juce::FileInputStream input (file);
        if (input.failedToOpen()) return false;
        std::array<char, 64 * 1024> buffer;
        while (input.getPosition() < part.received && ! cancelled)
        {
            const auto remaining = part.received - input.getPosition();
            const auto count = input.read (buffer.data(), static_cast<int> (std::min<juce::int64> (remaining, buffer.size())));
            if (count <= 0) return false;
            add (buffer.data(), static_cast<size_t> (count));
        }
        return ! cancelled && checksum() == part.checksum;
    }
private:
    CC_SHA256_CTX state {};
};
#endif

juce::int64 contentLength (const juce::String& value)
{
    const auto bytes = value.trim().toStdString();
    juce::int64 length = 0;
    const auto parsed = std::from_chars (bytes.data(), bytes.data() + bytes.size(), length);
    return parsed.ec == std::errc {} && parsed.ptr == bytes.data() + bytes.size() && length > 0 ? length : -1;
}
}

bool WebDavOfflineStore::Entry::matches (const TrackSource& source) const
{
    return (source.etag.isEmpty() || source.etag == etag)
        && (source.sizeBytes <= 0 || source.sizeBytes == bytes)
        && (source.modifiedAtMs <= 0 || source.modifiedAtMs == modifiedAtMs);
}

juce::String WebDavOfflineStore::accountKey (const WebDavConnection& connection)
{
    const auto base = WebDavClient::resourceUrl (connection, {}).toString (true);
    if (base.isEmpty() || ! TrackSource::isValidIdentifier (connection.id)) return {};
    const auto slash = base.indexOfChar (base.indexOf ("://") + 3, '/');
    const auto authority = base.substring (0, slash).toLowerCase();
    return digest ({ connection.id, authority + base.substring (slash), connection.username });
}

juce::String WebDavOfflineStore::trackKey (const WebDavConnection& connection, const TrackSource& source)
{
    const auto account = accountKey (connection);
    const auto identity = source.identity();
    if (source.kind != TrackSource::Kind::webdav || source.connectionId != connection.id
        || identity.isEmpty() || account.isEmpty()) return {};
    return digest ({ account, identity });
}

juce::File WebDavOfflineStore::audioFile (const juce::File& directory, const juce::String& extension)
{
    return directory.getChildFile ("audio" + (extension.isNotEmpty() ? "." + extension : juce::String {}));
}

std::optional<WebDavOfflineStore::Entry> WebDavOfflineStore::readEntry (const juce::File& directory) const
{
    const auto manifest = directory.getChildFile (manifestName);
    if (manifest.getSize() > 64 * 1024) return {};
    const auto json = juce::JSON::parse (manifest);
    if (! json.isObject()) return {};
    const auto extension = json["extension"].toString();
    const auto account = json["account"].toString();
    const auto bytes = static_cast<juce::int64> (json["bytes"]);
    if (! isKey (account) || ! extension.containsOnly (extensionCharacters) || bytes <= 0
        || audioFile (directory, extension).getSize() != bytes) return {};
    return Entry { directory.getFileName(), account, json["libraryId"].toString(),
                   json["title"].toString(), extension, json["etag"].toString(),
                   bytes, static_cast<juce::int64> (json["modifiedAtMs"]) };
}

WebDavOfflineStore::Audio WebDavOfflineStore::open (const TrackSource& source) const
{
    if (! root.isDirectory()) return {};
    MusicSourceConfiguration config;
    if (auto status = configuration.load (config); status.failed()) return {};
    const auto connection = std::find_if (config.webDavConnections.begin(), config.webDavConnections.end(),
        [&] (const auto& item) { return item.id == source.connectionId; });
    if (connection == config.webDavConnections.end()) return {};
    const auto key = trackKey (*connection, source);
    if (key.isEmpty()) return {};
    const auto directory = root.getChildFile (key);
    const std::lock_guard lock (storageMutex);
    auto entry = readEntry (directory);
    if (! entry)
    {
        const auto backup = root.getChildFile (juce::String (backupPrefix.data()) + key);
        if (backup.isDirectory() && recoverReplacement (directory, backup))
            entry = readEntry (directory);
    }
    if (! entry || ! entry->matches (source) || entry->account != accountKey (*connection)) return {};
    const auto file = audioFile (directory, entry->extension);
    auto stream = std::make_unique<SavedAudioStream> (file, entry->bytes);
    if (stream->failedToOpen()) return {};
    return { std::move (stream), file.getFullPathName(), entry->bytes };
}

std::vector<WebDavOfflineStore::Entry> WebDavOfflineStore::entries() const
{
    std::vector<Entry> result;
    for (const auto& directory : root.findChildFiles (juce::File::findDirectories, false))
    {
        if (! isKey (directory.getFileName())) continue;
        const std::lock_guard lock (storageMutex);
        if (auto entry = readEntry (directory)) result.push_back (std::move (*entry));
    }
    return result;
}

std::optional<WebDavOfflineStore::Entry> WebDavOfflineStore::entry (const juce::String& key) const
{
    if (! isKey (key)) return {};
    const std::lock_guard lock (storageMutex);
    return readEntry (root.getChildFile (key));
}

std::optional<WebDavOfflineStore::Partial> WebDavOfflineStore::partial (const juce::String& key) const
{
    if (! isKey (key)) return {};
    const auto directory = root.getChildFile (partialPrefix + key);
    const auto manifest = directory.getChildFile (resumeName);
    if (manifest.getSize() > 64 * 1024) return {};
    const auto json = juce::JSON::parse (manifest);
    if (! json.isObject() || json["key"].toString() != key) return {};
    Partial part {
        { key, json["account"].toString(), json["libraryId"].toString(), json["title"].toString(),
          json["extension"].toString(), json["etag"].toString(), static_cast<juce::int64> (json["bytes"]),
          static_cast<juce::int64> (json["modifiedAtMs"]) },
        static_cast<juce::int64> (json["received"]), json["representation"].toString(), json["checksum"].toString()
    };
    const auto& item = part.entry;
    if (! isKey (item.account) || ! isStrongEntityTag (item.etag)
        || ! isKey (part.representation) || ! isKey (part.checksum)
        || part.received <= 0 || part.received >= item.bytes
        || item.extension.length() > 12 || ! item.extension.containsOnly (extensionCharacters)
        || audioFile (directory, item.extension).getSize() < part.received) return {};
    return part;
}

std::vector<WebDavOfflineStore::Partial> WebDavOfflineStore::interrupted() const
{
    std::vector<Partial> result;
    for (const auto& directory : root.findChildFiles (juce::File::findDirectories, false, "partial-*"))
        if (auto part = partial (directory.getFileName().substring (juce::String (partialPrefix).length())))
            result.push_back (std::move (*part));
    return result;
}

juce::Result WebDavOfflineStore::discardPartial (const juce::String& key) const
{
    if (! isKey (key)) return juce::Result::fail ("Invalid offline download.");
    return root.getChildFile (partialPrefix + key).deleteRecursively() ? juce::Result::ok()
        : juce::Result::fail ("Could not discard the interrupted download.");
}

bool WebDavOfflineStore::recoverReplacement (const juce::File& target, const juce::File& backup) const
{
    if (! backup.exists()) return true;
    if (readEntry (target)) return backup.deleteRecursively();
    return (! target.exists() || target.deleteRecursively()) && backup.moveFileTo (target);
}

juce::Result WebDavOfflineStore::recoverInterruptedWrites() const
{
    // The app allows one instance. Run recovery as the offline worker's first job.
    const std::lock_guard lock (storageMutex);
    for (const auto& backup : root.findChildFiles (juce::File::findDirectories, false, "backup-*"))
    {
        const auto key = backup.getFileName().substring (static_cast<int> (backupPrefix.size()));
        if (isKey (key) && ! recoverReplacement (root.getChildFile (key), backup))
            return juce::Result::fail ("Could not recover the previous offline recording.");
    }
    for (const auto& directory : root.findChildFiles (juce::File::findDirectories, false, "partial-*"))
    {
        const auto key = directory.getFileName().substring (juce::String (partialPrefix).length());
        if (isKey (key) && ! partial (key))
            if (auto result = discardPartial (key); result.failed()) return result;
    }
    for (const auto& directory : root.findChildFiles (juce::File::findDirectories, false, "pending-*"))
    {
        const auto suffix = directory.getFileName().substring (static_cast<int> (pendingPrefix.size()));
        if (suffix.length() == 32 && suffix.containsOnly (hexDigits) && ! directory.deleteRecursively())
            return juce::Result::fail ("Could not reclaim an interrupted offline download.");
    }
    return juce::Result::ok();
}

juce::Result WebDavOfflineStore::save (const WebDavConnection& connection, const TrackSource& source,
    const juce::String& libraryId, const juce::String& title, const SourceCredentials& credentials,
    const std::atomic_bool& cancelled, const RemoteAudioCache::Progress& progress) const
{
    const auto key = trackKey (connection, source);
    const auto url = WebDavClient::resourceUrl (connection, source.path);
    if (key.isEmpty() || url.isEmpty()) return juce::Result::fail ("The WebDAV recording has an invalid path.");
    const auto target = root.getChildFile (key);
    const auto backup = root.getChildFile (juce::String (backupPrefix.data()) + key);
    const auto account = accountKey (connection);
    {
        const std::lock_guard lock (storageMutex);
        if (! recoverReplacement (target, backup))
            return juce::Result::fail ("Could not recover the previous offline recording.");
        if (const auto existing = readEntry (target); existing && existing->account == account && existing->matches (source))
            return juce::Result::ok();
    }

    SourceHttpRequest request;
    request.url = url;
    request.timeoutMs = 60000;
    request.timeoutOnInactivity = true;
    request.maxResponseBytes = std::numeric_limits<size_t>::max();
    request.headers.set ("Accept-Encoding", "identity");
    const bool strongTag = isStrongEntityTag (source.etag);
    if (strongTag) request.headers.set ("If-Match", source.etag);
    if (auto status = WebDavClient::addAuthorization (connection, credentials, request.headers); status.failed())
        return status;

    const auto temporary = root.getChildFile (partialPrefix + key);
    const auto resume = temporary.getChildFile (resumeName);
    auto extension = url.getFileName().fromLastOccurrenceOf (".", false, true).toLowerCase();
    if (extension.length() > 12 || ! extension.containsOnly (extensionCharacters)) extension.clear();
    const auto audio = audioFile (temporary, extension);
    auto previous = partial (key);
#if JUCE_MAC
    PrefixHash hash;
    if (previous && (previous->entry.account != account || previous->entry.extension != extension
        || ! previous->entry.matches (source) || ! hash.restore (audio, *previous, cancelled)))
    {
        if (cancelled) return juce::Result::fail ("Offline download cancelled.");
        previous.reset();
    }
#endif
    if (cancelled) return juce::Result::fail ("Offline download cancelled.");
    if (previous)
    {
        request.headers.set ("Range", "bytes=" + juce::String (previous->received) + "-" + juce::String (previous->entry.bytes - 1));
        request.headers.set ("If-Range", previous->entry.etag);
    }
    else if (auto status = discardPartial (key); status.failed()) return status;
    if (auto status = temporary.createDirectory(); status.failed()) return status;
    bool keep = previous.has_value();
    const juce::ScopeGuard cleanup { [&] { if (! keep) temporary.deleteRecursively(); } };
#if JUCE_MAC
    if (::chmod (temporary.getFullPathName().toRawUTF8(), S_IRWXU) != 0)
        return juce::Result::fail ("Could not protect the offline audio directory.");
#endif
    Entry item { key, account, libraryId, title, extension, {} };
    auto& expected = item.bytes;
    juce::int64 written = 0, checkpoint = 0;
    juce::String representation;
    bool resumable = false;
    {
        juce::FileOutputStream output (audio);
        if (output.failedToOpen()) return output.getStatus();
        const auto saveProgress = [&] () -> juce::String
        {
#if JUCE_MAC
            if (! resumable || written == checkpoint || written >= expected) return {};
            output.flush();
            if (output.getStatus().failed() || audio.getSize() != written)
                return "Could not write the offline audio.";
            auto index = metadata (item);
            index->setProperty ("key", key);
            index->setProperty ("received", written);
            index->setProperty ("representation", representation);
            index->setProperty ("checksum", hash.checksum());
            if (! writeIndex (resume, index)) return "Could not save download progress.";
            checkpoint = written;
            keep = true;
#endif
            return {};
        };
        const auto response = SourceHttp::request (request, &cancelled, {
            [&] (const SourceHttpResponse& headers) -> juce::String
            {
                if (headers.status == 412 || headers.status == 416) { keep = false; return versionChanged; }
                const bool append = previous && headers.status == 206;
                if (! append && headers.status != 200)
                    return "WebDAV download returned HTTP " + juce::String (headers.status) + ".";
                // Invalid range responses must never be spliced into this file, even on retry.
                keep = false;
                const auto& h = headers.headers;
                const auto encoding = h["Content-Encoding"];
                if (encoding.isNotEmpty() && ! encoding.equalsIgnoreCase ("identity"))
                    return "WebDAV returned an encoded audio response.";
                if (h["Content-Type"].startsWithIgnoreCase ("text/html") || h["Content-Type"].startsWithIgnoreCase ("multipart/"))
                    return "WebDAV did not return a single audio file.";
                const auto returnedTag = h["ETag"];
                const auto returnedDate = WebDavClient::lastModified (h["Last-Modified"]);
                if ((source.etag.isNotEmpty() && returnedTag.isNotEmpty() && source.etag != returnedTag)
                    || (source.modifiedAtMs > 0 && returnedDate > 0 && source.modifiedAtMs != returnedDate))
                    return versionChanged;
                if ((source.etag.isNotEmpty() && returnedTag.isEmpty())
                    || (source.modifiedAtMs > 0 && returnedDate == 0 && ! strongTag))
                    return "WebDAV omitted the recording version. Refresh its library entry and retry.";
                item.etag = returnedTag;
                item.modifiedAtMs = returnedDate > 0 ? returnedDate : source.modifiedAtMs;
                const auto location = headers.representationUrl.toString (true);
                if (location.isEmpty()) return "WebDAV omitted the audio location.";
                representation = digest ({ location });
                const auto length = contentLength (h["Content-Length"]);
                if (h.containsKey ("Content-Length") && length <= 0)
                    return "WebDAV returned an invalid audio length.";
                if (append)
                {
                    if (previous->entry.etag != returnedTag || previous->representation != representation
                        || (previous->entry.modifiedAtMs > 0 && returnedDate > 0 && previous->entry.modifiedAtMs != returnedDate))
                        return versionChanged;
                    expected = previous->entry.bytes;
                    const auto offset = previous->received;
                    const auto range = "bytes " + juce::String (offset) + "-" + juce::String (expected - 1) + "/" + juce::String (expected);
                    if (! h["Content-Range"].equalsIgnoreCase (range) || (length > 0 && length != expected - offset))
                        return "WebDAV returned an invalid audio range.";
                    written = checkpoint = offset;
                    keep = true;
                }
                else
                {
                    // A server may ignore Range or return a new representation for If-Range.
                    if (h.containsKey ("Content-Range")) return "WebDAV returned an unexpected audio range.";
                    if (source.sizeBytes > 0 && length > 0 && source.sizeBytes != length) return versionChanged;
                    expected = source.sizeBytes > 0 ? source.sizeBytes : length;
                    if (expected <= 0) return "WebDAV omitted the audio length. Refresh its library entry and retry.";
                    if (! resume.deleteFile()) return "Could not reset download progress.";
#if JUCE_MAC
                    hash = PrefixHash {};
#endif
                }
                if (! output.setPosition (written) || output.truncate().failed())
                    return "Could not prepare the offline audio file.";
                resumable = isStrongEntityTag (item.etag);
                if (progress) progress (written, expected);
                return {};
            },
            [&] (const void* bytes, size_t count) -> juce::String
            {
                const auto chunkSize = static_cast<juce::int64> (count);
                if (chunkSize > expected - written)
                {
                    resumable = keep = false;
                    return "The WebDAV audio response exceeded its declared length.";
                }
                if (! output.write (bytes, count)) return "Could not write the offline audio.";
#if JUCE_MAC
                if (resumable) hash.add (bytes, count);
#endif
                written += chunkSize;
                if (progress) progress (written, expected);
                if (resumable && written - checkpoint >= 16 * 1024 * 1024) return saveProgress();
                return {};
            }
        });
        output.flush();
        if (output.getStatus().failed()) return output.getStatus();
        if (auto error = saveProgress(); error.isNotEmpty()) return juce::Result::fail (error);
        if (response.error.isNotEmpty()) return juce::Result::fail (response.error);
    }
    if (cancelled) return juce::Result::fail ("Offline download cancelled.");
    if (audio.getSize() != written || expected != written)
        return juce::Result::fail ("The WebDAV audio download was incomplete.");

    keep = false;
    {
        juce::AudioFormatManager formats;
        registerPlaybackFormats (formats);
        auto opened = ObjectAudio::open (formats, audio, juce::AudioChannelSet::stereo(),
            [&] { return cancelled.load(); });
        if (cancelled) return juce::Result::fail ("Offline download cancelled.");
        const auto& reader = opened.reader;
        if (! reader || reader->lengthInSamples <= 0 || reader->numChannels == 0
            || reader->numChannels > maximumOutputChannels || ! std::isfinite (reader->sampleRate) || reader->sampleRate <= 0)
            return juce::Result::fail ("WebDAV returned an unsupported audio file.");
        juce::AudioBuffer<float> samples (static_cast<int> (reader->numChannels),
                                          static_cast<int> (std::min<juce::int64> (reader->lengthInSamples, 256)));
        if (! reader->read (&samples, 0, samples.getNumSamples(), 0, true, true))
            return juce::Result::fail ("Could not decode the downloaded WebDAV recording.");
    }

    if (! resume.deleteFile() || ! writeIndex (temporary.getChildFile (manifestName), metadata (item)))
        return juce::Result::fail ("Could not write the offline recording index.");
    if (cancelled) return juce::Result::fail ("Offline download cancelled.");

    const std::lock_guard lock (storageMutex);
    if (cancelled) return juce::Result::fail ("Offline download cancelled.");
    if (! target.exists())
        return temporary.moveFileTo (target) ? juce::Result::ok() : juce::Result::fail ("Could not publish the offline recording.");
#if JUCE_MAC
    // Exchange complete entries in one operation. Open readers keep their own file handles.
    if (::renamex_np (temporary.getFullPathName().toRawUTF8(), target.getFullPathName().toRawUTF8(), RENAME_SWAP) == 0)
        return juce::Result::ok();
#endif
    // Keep a recoverable old entry on volumes that cannot exchange directories.
    if (! target.moveFileTo (backup)) return juce::Result::fail ("Could not stage the previous offline recording.");
    if (! temporary.moveFileTo (target))
    {
        if (! recoverReplacement (target, backup))
            return juce::Result::fail ("Could not publish the offline recording. The previous copy is pending recovery.");
        return juce::Result::fail ("Could not publish the offline recording.");
    }
    backup.deleteRecursively();
    return juce::Result::ok();
}

juce::Result WebDavOfflineStore::remove (const juce::String& key) const
{
    if (! isKey (key)) return juce::Result::fail ("Invalid offline recording.");
    const auto directory = root.getChildFile (key);
    const auto backup = root.getChildFile (juce::String (backupPrefix.data()) + key);
    const std::lock_guard lock (storageMutex);
    if (! recoverReplacement (directory, backup))
        return juce::Result::fail ("Could not recover the offline copy for removal.");
    // Unpublish first so new playback preparations cannot open an entry being removed.
    if (! directory.exists()) return juce::Result::ok();
    const auto removed = root.getChildFile (juce::String (pendingPrefix.data()) + juce::Uuid().toString());
    if (! directory.moveFileTo (removed) || ! removed.deleteRecursively())
        return juce::Result::fail ("Could not remove the offline audio.");
    return juce::Result::ok();
}
