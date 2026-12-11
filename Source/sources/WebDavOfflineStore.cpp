#include "WebDavOfflineStore.h"
#include "audio/ObjectAudioReader.h"
#include "audio/OutputLayout.h"

#include <juce_cryptography/juce_cryptography.h>
#include <charconv>
#include <cmath>
#include <limits>
#include <mutex>
#if JUCE_MAC
 #include <sys/stat.h>
 #include <stdio.h>
#endif

namespace
{
constexpr auto hexDigits = "0123456789abcdef";
constexpr auto extensionCharacters = "0123456789abcdefghijklmnopqrstuvwxyz";
constexpr auto manifestName = "track.json";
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
    return tag.length() >= 2 && tag.startsWithChar ('"') && tag.endsWithChar ('"')
        && ! tag.substring (1, tag.length() - 1).containsAnyOf ("\" \t\r\n");
}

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
    request.timeoutMs = 300000;
    request.maxResponseBytes = std::numeric_limits<size_t>::max();
    request.headers.set ("Accept-Encoding", "identity");
    const bool strongTag = isStrongEntityTag (source.etag);
    if (strongTag) request.headers.set ("If-Match", source.etag);
    if (auto status = WebDavClient::addAuthorization (connection, credentials, request.headers); status.failed())
        return status;

    const auto temporary = root.getChildFile (juce::String (pendingPrefix.data()) + juce::Uuid().toString());
    if (auto status = temporary.createDirectory(); status.failed()) return status;
    const juce::ScopeGuard cleanup { [&] { temporary.deleteRecursively(); } };
#if JUCE_MAC
    if (::chmod (temporary.getFullPathName().toRawUTF8(), S_IRWXU) != 0)
        return juce::Result::fail ("Could not protect the offline audio directory.");
#endif
    const auto fileName = url.getFileName();
    auto extension = fileName.fromLastOccurrenceOf (".", false, true).toLowerCase();
    if (extension.length() > 12 || ! extension.containsOnly (extensionCharacters)) extension.clear();
    const auto audio = audioFile (temporary, extension);
    juce::int64 written = 0, expected = -1, modifiedAtMs = 0;
    juce::String etag;
    {
        juce::FileOutputStream output (audio);
        if (output.failedToOpen()) return output.getStatus();
        const auto response = SourceHttp::request (request, &cancelled, {
            [&] (const SourceHttpResponse& headers) -> juce::String
            {
                if (headers.status == 412) return versionChanged;
                if (headers.status != 200)
                    return "WebDAV download returned HTTP " + juce::String (headers.status) + ".";
                const auto encoding = headers.headers["Content-Encoding"];
                if (encoding.isNotEmpty() && ! encoding.equalsIgnoreCase ("identity"))
                    return "WebDAV returned an encoded audio response.";
                if (headers.headers["Content-Type"].startsWithIgnoreCase ("text/html"))
                    return "WebDAV returned a webpage instead of audio.";
                const auto returnedTag = headers.headers["ETag"];
                const auto returnedDate = WebDavClient::lastModified (headers.headers["Last-Modified"]);
                const bool hasRecordedTag = source.etag.isNotEmpty();
                const bool hasRecordedDate = source.modifiedAtMs > 0;
                if ((hasRecordedTag && returnedTag.isNotEmpty() && source.etag != returnedTag)
                    || (hasRecordedDate && returnedDate > 0 && source.modifiedAtMs != returnedDate))
                    return versionChanged;

                // A 200 response alone cannot prove the server honored If-Match.
                if ((hasRecordedTag && returnedTag.isEmpty()) || (hasRecordedDate && returnedDate == 0 && ! strongTag))
                    return "WebDAV omitted the recording version. Refresh its library entry and retry.";
                etag = returnedTag;
                // A matching strong tag proves the same bytes if the server omits the date.
                modifiedAtMs = returnedDate > 0 ? returnedDate : source.modifiedAtMs;
                if (headers.headers.containsKey ("Content-Length"))
                {
                    expected = contentLength (headers.headers["Content-Length"]);
                    if (expected <= 0) return "WebDAV returned an invalid audio length.";
                }
                if (source.sizeBytes > 0)
                {
                    if (expected > 0 && expected != source.sizeBytes)
                        return versionChanged;
                    expected = source.sizeBytes;
                }
                if (expected <= 0) return "WebDAV omitted the audio length. Refresh its library entry and retry.";
                return {};
            },
            [&] (const void* bytes, size_t count) -> juce::String
            {
                const auto chunkSize = static_cast<juce::int64> (count);
                if (chunkSize > expected - written)
                    return "The WebDAV audio response exceeded its declared length.";
                if (! output.write (bytes, count)) return "Could not write the offline audio.";
                written += chunkSize;
                if (progress) progress (written, expected);
                return {};
            }
        });
        if (response.error.isNotEmpty()) return juce::Result::fail (response.error);
        output.flush();
        if (output.getStatus().failed()) return output.getStatus();
    }
    if (cancelled) return juce::Result::fail ("Offline download cancelled.");
    if (audio.getSize() != written || expected != written)
        return juce::Result::fail ("The WebDAV audio download was incomplete.");

    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        auto opened = ObjectAudio::open (formats, audio, juce::AudioChannelSet::stereo(),
            [&] { return cancelled.load(); });
        if (cancelled) return juce::Result::fail ("Offline download cancelled.");
        const auto& reader = opened.reader;
        if (! reader || reader->lengthInSamples <= 0 || reader->numChannels == 0
            || reader->numChannels > maximumOutputChannels || ! std::isfinite (reader->sampleRate) || reader->sampleRate <= 0)
            return juce::Result::fail ("WebDAV returned an unsupported audio file.");
    }

    auto manifest = std::make_unique<juce::DynamicObject>();
    manifest->setProperty ("account", account);
    manifest->setProperty ("libraryId", libraryId);
    manifest->setProperty ("title", title);
    manifest->setProperty ("extension", extension);
    manifest->setProperty ("bytes", written);
    manifest->setProperty ("etag", etag);
    manifest->setProperty ("modifiedAtMs", modifiedAtMs);
    if (! temporary.getChildFile (manifestName).replaceWithText (juce::JSON::toString (juce::var (manifest.release()))))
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
