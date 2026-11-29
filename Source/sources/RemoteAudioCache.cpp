#include "RemoteAudioInputStream.h"
#include <algorithm>

juce::String RemoteStreamStatus::getError() const
{
    const std::lock_guard lock (mutex);
    return error;
}
bool RemoteStreamStatus::authorizationExpired() const
{
    const std::lock_guard lock (mutex);
    return statusCode == 401 || statusCode == 403;
}
void RemoteStreamStatus::fail (juce::String reason, int httpStatus)
{
    const std::lock_guard lock (mutex);
    if (error.isEmpty())
    {
        error = std::move (reason);
        statusCode = httpStatus;
    }
}

RemoteAudioCache::Storage::Storage (juce::File directory, juce::int64 quota)
    : root (std::move (directory)), limit (quota) {}

juce::Result RemoteAudioCache::Storage::initialise()
{
    const std::lock_guard guard (mutex);
    if (initialised) return juce::Result::ok();
    if (auto r = root.createDirectory(); r.failed()) return juce::Result::fail ("Could not create the audio cache.");
    for (const auto& f : root.findChildFiles (juce::File::findFiles, false))
    {
        const auto name = f.getFileNameWithoutExtension();
        if (f.hasFileExtension ("part") && name.startsWith ("moonwake-audio-"))
        {
            if (f.deleteFile()) continue;
        }
        else
        {
            const auto hash = name.upToFirstOccurrenceOf (".", false, false);
            if (hash.length() != 64 || ! hash.containsOnly ("0123456789abcdef") || ! f.hasFileExtension ("audio"))
                continue;
        }
        const auto size = f.getSize();
        entries[f] = { size, ++clock };
        used += size;
    }
    reclaim (limit);
    initialised = true;
    return juce::Result::ok();
}

bool RemoteAudioCache::Storage::reserve (juce::int64 count, juce::int64 leaseBudget)
{
    const std::lock_guard lock (mutex);
    const auto allowance = juce::jmax (limit.load(), leaseBudget);
    if (count < 0 || count > allowance || ! reclaim (allowance - count)) return false;
    used += count;
    return true;
}

void RemoteAudioCache::setBudget (juce::int64 bytes) const { storage->limit.store (bytes); }

bool RemoteAudioCache::Storage::reclaim (juce::int64 target)
{
    while (used > target)
    {
        auto oldest = entries.end();
        for (auto it = entries.begin(); it != entries.end(); ++it)
            if (! pins.contains (it->first.getFileName().upToFirstOccurrenceOf (".", false, false))
                && (oldest == entries.end() || it->second.access < oldest->second.access))
                oldest = it;
        if (oldest == entries.end() || ! oldest->first.deleteFile()) return false;
        used -= oldest->second.size;
        entries.erase (oldest);
    }
    return true;
}
void RemoteAudioCache::Storage::discard (const juce::File& temporary, juce::int64 reserved)
{
    const std::lock_guard lock (mutex);
    used -= reserved;
    if (! temporary.deleteFile())
    {
        const auto size = temporary.getSize();
        entries[temporary] = { size, ++clock };
        used += size;
    }
}
void RemoteAudioCache::Storage::pin (const juce::String& key)
{
    const std::lock_guard lock (mutex);
    ++pins[key];
}
void RemoteAudioCache::Storage::unpin (const juce::String& key)
{
    const std::lock_guard lock (mutex);
    if (--pins.at (key) == 0)
    {
        pins.erase (key);
        reclaim (limit);
    }
}
juce::File RemoteAudioCache::Storage::lookup (const juce::String& key, juce::int64 page)
{
    const auto path = root.getChildFile (key + "." + juce::String (page) + ".audio");
    const std::lock_guard lock (mutex);
    if (const auto it = entries.find (path); it != entries.end())
    {
        it->second.access = ++clock;
        return path;
    }
    return {};
}
bool RemoteAudioCache::Storage::publish (const juce::File& temporary, const juce::File& target, juce::int64 size)
{
    const std::lock_guard lock (mutex);
    if (auto it = entries.find (target); it != entries.end())
    {
        if (it->second.size != size || ! temporary.deleteFile()) return false;
        used -= size;
        it->second.access = ++clock;
        return true;
    }
    if (! temporary.moveFileTo (target)) return false;
    entries[target] = { size, ++clock };
    return true;
}

bool RemoteAudioCache::Representation::matches (const Representation& other) const
{
    return length > 0 && length == other.length && strongTag.isNotEmpty() && strongTag == other.strongTag
        && sourceVersion == other.sourceVersion && (url == other.url || sourceVersion.isNotEmpty());
}

RemoteAudioCache::RemoteAudioCache (juce::File directory, juce::int64 limit)
    : storage (std::make_shared<Storage> (std::move (directory), limit)) {}

RemoteAudioCache::OpenResult RemoteAudioCache::open (ResolvedMusicResource resource,
    std::shared_ptr<std::atomic_bool> cancel, Progress progress)
{
    if (resource.identity.isEmpty() || ! SourceHttp::isHttpUrl (resource.url))
        return { {}, {}, "Invalid remote audio resource.", {}, {} };
    if (auto r = storage->initialise(); r.failed()) return { {}, {}, r.getErrorMessage(), {}, {} };
    auto input = std::make_unique<RemoteAudioInputStream> (storage, std::move (resource), std::move (cancel), std::move (progress));
    auto status = input->status;
    if (! input->initialise()) return { {}, status, status->getError(), {}, {} };
    auto representation = input->representation();
    auto mime = input->mimeType();
    return { std::move (input), status, {}, std::move (representation), std::move (mime) };
}

juce::Result RemoteAudioCache::inspectUsage (bool clearUnused, const std::atomic_bool& cancelled, Usage& usage) const
{
    if (auto init = storage->initialise(); init.failed()) return init;
    return storage->inspectUsage (clearUnused, cancelled, usage);
}

juce::Result RemoteAudioCache::Storage::inspectUsage (bool clearUnused, const std::atomic_bool& cancelled, Usage& usage)
{
    const std::lock_guard lock (mutex);
    auto status = juce::Result::ok();
    if (! clearUnused) reclaim (limit);
    usage = { used, limit.load(), 0 };
    if (clearUnused)
        for (auto it = entries.begin(); it != entries.end();)
        {
            if (cancelled) return juce::Result::fail ("Cache cleanup cancelled.");
            if (pins.contains (it->first.getFileName().upToFirstOccurrenceOf (".", false, false))) { ++it; continue; }
            if (! it->first.deleteFile()) { status = juce::Result::fail ("Some unused cache files could not be removed."); ++it; continue; }
            used -= it->second.size;
            usage.cleared += it->second.size;
            it = entries.erase (it);
        }
    usage.used = used;
    return status;
}
