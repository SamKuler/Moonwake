#pragma once
#include "sources/RemoteAudioCache.h"
#include <map>

struct RemoteAudioCache::Storage
{
    Storage (juce::File directory, juce::int64 quota);
    juce::Result initialise();
    juce::Result inspectUsage (bool clearUnused, const std::atomic_bool&, Usage&);
    // Reservations cover temporary files until publication or abandonment.
    bool reserve (juce::int64 bytes);
    void discard (const juce::File& temporary, juce::int64 reserved);
    void pin (const juce::String&);
    void unpin (const juce::String&);
    bool publish (const juce::File& temporary, const juce::File& target, juce::int64 bytes);
    juce::File lookup (const juce::String& key, juce::int64 page);

    juce::File root;
    const juce::int64 limit;
private:
    std::mutex mutex;
    std::map<juce::String, int> pins;
    struct Entry { juce::int64 size; uint64_t access; };
    std::map<juce::File, Entry> entries;
    juce::int64 used = 0;
    uint64_t clock = 0;
    bool initialised = false;
};

class RemoteAudioInputStream final : public juce::InputStream
{
public:
    using Storage = RemoteAudioCache::Storage;
    RemoteAudioInputStream (std::shared_ptr<Storage>, ResolvedMusicResource,
                            std::shared_ptr<std::atomic_bool>, RemoteAudioCache::Progress);
    ~RemoteAudioInputStream() override;
    bool initialise();
    bool isExhausted() override { return position >= length || status->getError().isNotEmpty(); }
    juce::int64 getTotalLength() override { return length; }
    juce::int64 getPosition() override { return position; }
    bool setPosition (juce::int64) override;
    int read (void*, int) override;
    const std::shared_ptr<RemoteStreamStatus> status = std::make_shared<RemoteStreamStatus>();
private:
    static constexpr int blockSize = 256 * 1024;
    bool fetch (juce::int64 page, bool fullRequest = false);
    bool openPage (juce::int64 page);
    std::shared_ptr<Storage> storage;
    ResolvedMusicResource resource;
    std::shared_ptr<std::atomic_bool> cancelled;
    RemoteAudioCache::Progress progress;
    juce::String key, etag, endpoint;
    juce::int64 length = -1, position = 0, currentPage = -2;
    bool complete = false;
    std::unique_ptr<juce::FileInputStream> file;
};
