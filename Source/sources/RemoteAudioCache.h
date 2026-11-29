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
    void fail (juce::String, int httpStatus = 0);
    bool authorizationExpired() const;
private:
    mutable std::mutex mutex;
    juce::String error;
    int statusCode = 0;
};

class RemoteAudioCache
{
public:
    static constexpr juce::int64 defaultBudget = 2LL * 1024 * 1024 * 1024;
    void setBudget (juce::int64 bytes) const;
    struct Usage { juce::int64 used = 0, limit = 0, cleared = 0; };
    juce::Result inspectUsage (bool clearUnused, const std::atomic_bool&, Usage&) const;
    struct Representation
    {
        juce::String url, strongTag, sourceVersion;
        juce::int64 length = -1;
        bool matches (const Representation&) const;
    };
    struct OpenResult
    {
        std::unique_ptr<juce::InputStream> stream;
        std::shared_ptr<RemoteStreamStatus> status;
        juce::String error;
        Representation representation;
        juce::String mimeType;
    };
    using Progress = std::function<void(juce::int64, juce::int64)>;
    explicit RemoteAudioCache (juce::File directory, juce::int64 limit = defaultBudget);
    OpenResult open (ResolvedMusicResource, std::shared_ptr<std::atomic_bool> cancelled, Progress = {});
private:
    friend class RemoteAudioInputStream;
    struct Storage;
    std::shared_ptr<Storage> storage;
};
