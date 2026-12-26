#pragma once

#include "sources/SourceHttp.h"
#include <mutex>

// One sequential producer per resolution. Readers share its seekable cache session.
struct ScriptAudioStream
{
    using Write = std::function<juce::String(const void*, size_t)>;
    virtual ~ScriptAudioStream() = default;
    virtual juce::String transfer (const std::atomic_bool& cancelled, const Write&) = 0;
    const juce::String id = juce::Uuid().toString();
    std::atomic_bool retired {};
};

struct ResolvedMusicResource
{
    juce::URL url;
    juce::StringPairArray headers;
    juce::String identity, version, mimeType;
    juce::int64 sizeBytes = -1;
    // Effective playback configuration; supplied by the host, never by source scripts.
    juce::String cacheScope;
    bool allowInsecureHttp = false;
    std::shared_ptr<ScriptAudioStream> stream;
};

class RemoteStreamStatus
{
public:
    enum class Failure { other, authorizationExpired, nonAudio, script };
    explicit RemoteStreamStatus (std::shared_ptr<RemoteStreamStatus> transport = {}) : upstream (std::move (transport)) {}
    [[nodiscard]] juce::String getError() const;
    void fail (juce::String, Failure = Failure::other);
    [[nodiscard]] Failure failure() const;
    bool authorizationExpired() const { return failure() == Failure::authorizationExpired; }
private:
    const std::shared_ptr<RemoteStreamStatus> upstream;
    mutable std::mutex mutex;
    juce::String error;
    Failure reason = Failure::other;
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
    OpenResult open (ResolvedMusicResource, std::shared_ptr<std::atomic_bool> cancelled, Progress = {}, bool background = false);
    using PressureHandler = std::function<void(const juce::String&, const std::atomic_bool&)>;
    void setPressureHandler (PressureHandler);
private:
    friend class RemoteAudioInputStream;
    friend class RemoteAudioDownload;
    struct Storage;
    std::shared_ptr<Storage> storage;
};
