#pragma once
#include "sources/RemoteAudioCache.h"
#include <map>
#include <condition_variable>
#include <thread>
#include <deque>

class RemoteAudioDownload;

struct RemoteAudioCache::Storage
{
    Storage (juce::File directory, juce::int64 quota);
    juce::Result initialise();
    juce::Result inspectUsage (bool clearUnused, const std::atomic_bool&, Usage&);
    // Reservations cover temporary files until publication or abandonment.
    bool reserve (juce::int64 bytes, juce::int64 leaseBudget);
    void discard (const juce::File& temporary, juce::int64 reserved);
    void pin (const juce::String&);
    void unpin (const juce::String&);
    bool publish (const juce::File& temporary, const juce::File& target, juce::int64 bytes);
    juce::File lookup (const juce::String& key, juce::int64 page);

    PressureHandler pressureHandler;
    std::mutex sessionsMutex;
    std::map<juce::String, std::weak_ptr<RemoteAudioDownload>> sessions;
    juce::File root;
    std::atomic<juce::int64> limit;
private:
    bool reclaim (juce::int64 target);
    std::mutex mutex;
    std::map<juce::String, int> pins;
    struct Entry { juce::int64 size; uint64_t access; };
    std::map<juce::File, Entry> entries;
    juce::int64 used = 0;
    uint64_t clock = 0;
    bool initialised = false;
};

class RemoteAudioDownload
{
public:
    using Storage = RemoteAudioCache::Storage;
    static constexpr int blockSize = 256 * 1024;
    RemoteAudioDownload (std::shared_ptr<Storage>, ResolvedMusicResource, bool background);
    ~RemoteAudioDownload();
    bool initialise (const std::atomic_bool*, const RemoteAudioCache::Progress&);
    int readAt (juce::int64, void*, int, const std::atomic_bool*, const std::atomic_bool*, bool background = false, std::shared_ptr<std::atomic_bool> demandOwner = {});
    juce::String preloadError() const;
    void restartPreload();
    bool matchesRequest (const ResolvedMusicResource&) const;
    bool canRetainAfterPlayback() const;
    RemoteAudioCache::Representation representation() const;
    juce::String mimeType() const;
    const std::shared_ptr<RemoteStreamStatus> status = std::make_shared<RemoteStreamStatus>();
private:
    bool fetch (juce::int64 page, bool fullRequest = false);
    bool reserve (juce::int64);
    void run();
    bool stopped (const std::atomic_bool*, const std::atomic_bool*) const;
    std::shared_ptr<Storage> storage;
    const juce::int64 leaseBudget;
    ResolvedMusicResource resource;
    const juce::String requestIdentity;
    std::atomic_bool cancelled {};
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::thread worker;
    struct Demand { juce::int64 page; bool background; std::shared_ptr<std::atomic_bool> owner; };
    std::shared_ptr<std::atomic_bool> activeOwner;
    std::deque<Demand> demanded;
    std::atomic_bool interrupted {};
    bool activeBackground = false, receivingWhole = false, retryable = false;
    juce::int64 activePage = 0;
    juce::String optionalError;
    juce::String key, etag, endpoint;
    juce::int64 length = -1, receivedBytes = 0;
    bool initialised = false, complete = false;
    juce::File growingFile;
};

class RemoteAudioInputStream final : public juce::InputStream
{
public:
    using Storage = RemoteAudioCache::Storage;
    RemoteAudioInputStream (std::shared_ptr<Storage>, ResolvedMusicResource,
                            std::shared_ptr<std::atomic_bool>, RemoteAudioCache::Progress, bool background);
    ~RemoteAudioInputStream() override;
    RemoteAudioCache::Representation representation() const { return download->representation(); }
    juce::String mimeType() const { return download->mimeType(); }
    bool initialise();
    bool isExhausted() override { return (cancelled && cancelled->load()) || position >= getTotalLength() || status->getError().isNotEmpty(); }
    juce::int64 getTotalLength() override { return download->representation().length; }
    juce::int64 getPosition() override { return position; }
    bool setPosition (juce::int64) override;
    int read (void*, int) override;
    int readForPreload (void*, int);
    juce::String preloadError() const { return download->preloadError(); }
    int readAt (juce::int64 offset, void*, int, const std::atomic_bool* readCancelled);
    std::shared_ptr<RemoteStreamStatus> status;
    std::shared_ptr<RemoteAudioDownload> session() const { return download; }
private:
    std::shared_ptr<RemoteAudioDownload> download;
    std::shared_ptr<std::atomic_bool> cancelled;
    RemoteAudioCache::Progress progress;
    juce::int64 position = 0;
};
