#pragma once

#include "sources/SourceHttp.h"
#include <mutex>

struct ResolvedMusicResource
{
    juce::URL url;
    juce::StringPairArray headers;
    juce::String identity, version, mimeType;
    juce::int64 sizeBytes = -1;
};

class RemoteStreamStatus
{
public:
    [[nodiscard]] juce::String getError() const;
    void fail (juce::String);
private:
    mutable std::mutex mutex;
    juce::String error;
};

class RemoteAudioCache
{
public:
    struct Usage { juce::int64 used = 0, limit = 0, cleared = 0; };
    juce::Result inspectUsage (bool clearUnused, const std::atomic_bool&, Usage&) const;
    struct OpenResult
    {
        std::unique_ptr<juce::InputStream> stream;
        std::shared_ptr<RemoteStreamStatus> status;
        juce::String error;
    };
    using Progress = std::function<void(juce::int64, juce::int64)>;
    explicit RemoteAudioCache (juce::File directory, juce::int64 limit = 2LL * 1024 * 1024 * 1024);
    OpenResult open (ResolvedMusicResource, std::shared_ptr<std::atomic_bool> cancelled, Progress = {});
private:
    friend class RemoteAudioInputStream;
    struct Storage;
    std::shared_ptr<Storage> storage;
};
