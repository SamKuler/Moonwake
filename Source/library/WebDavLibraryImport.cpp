#include "WebDavLibraryImport.h"

#include <deque>

std::optional<TrackMetadataResult> WebDavLibraryImport::prepareFile (const WebDavConnection& connection, const WebDavEntry& file)
{
    const auto extension = file.displayName.fromLastOccurrenceOf (".", true, false);
    if (file.directory || file.path.isEmpty() || ! WebDavClient::normaliseRelativePath (file.path)
        || ! LibraryImportService::isSupportedAudioExtension (extension)) return {};
    TrackMetadataResult item;
    item.ok = true;
    auto& track = item.track;
    track.source.kind = TrackSource::Kind::webdav;
    track.source.connectionId = connection.id;
    track.source.path = file.path;
    track.source.etag = file.etag;
    track.source.sizeBytes = file.sizeBytes;
    track.source.modifiedAtMs = file.modifiedAtMs;
    track.title = file.displayName.upToLastOccurrenceOf (".", false, false);
    track.formatName = extension.substring (1).toUpperCase();
    return item;
}

juce::Result WebDavLibraryImport::discover (const WebDavConnection& connection, const juce::String& root,
    const std::atomic_bool& cancelled, std::vector<TrackMetadataResult>& tracks, int& directories,
    const std::function<void (int, int)>& progress)
{
    const LibraryDiscoveryLimits limits;
    std::deque<std::pair<juce::String, int>> pending { { root, 0 } };
    size_t metadataBytes = 0;
    int entries = 0;
    auto lastUpdate = juce::Time::getMillisecondCounter();
    while (! pending.empty() && ! cancelled)
    {
        auto [path, depth] = std::move (pending.front());
        pending.pop_front();
        auto listing = WebDavClient::list (connection, path, SourceCredentials {}, &cancelled);
        if (listing.error.isNotEmpty()) return juce::Result::fail (listing.error);
        ++directories;
        for (const auto& entry : listing.entries)
        {
            if (cancelled) return juce::Result::fail ("WebDAV import cancelled.");
            metadataBytes += entry.path.getNumBytesAsUTF8() + entry.displayName.getNumBytesAsUTF8() + entry.etag.getNumBytesAsUTF8();
            if (metadataBytes > 32 * 1024 * 1024 || entry.path.length() > 16384 || ++entries > limits.maximumEntries
                || (entry.directory && depth >= limits.maximumDepth))
                return juce::Result::fail ("The WebDAV tree exceeds the discovery limit.");
            if (entry.directory) pending.emplace_back (entry.path, depth + 1);
            else if (auto metadata = prepareFile (connection, entry))
            {
                if (tracks.size() >= static_cast<size_t> (limits.maximumFiles))
                    return juce::Result::fail ("The WebDAV tree exceeds the audio file limit.");
                tracks.push_back (std::move (*metadata));
            }
        }
        const auto now = juce::Time::getMillisecondCounter();
        if (now - lastUpdate >= 100)
        {
            progress (directories, static_cast<int> (tracks.size()));
            lastUpdate = now;
        }
    }
    return cancelled ? juce::Result::fail ("WebDAV import cancelled.") : juce::Result::ok();
}
