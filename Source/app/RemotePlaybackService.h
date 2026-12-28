#pragma once
#include <optional>
#include "audio/SystemMediaSource.h"
#include "audio/ChannelMappedAudioSource.h"
#include "sources/RemoteAudioCache.h"
#include "sources/TrackSource.h"
#include "sources/MusicSourceStore.h"

class RemotePlaybackService
{
public:
    // Resolver captures own their dependencies until a cancelled background call returns.
    using Resolver = std::function<juce::Result(const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)>;
    struct PlaybackSource
    {
        juce::String name;
        Resolver resolve;
    };
    using PlaybackSources = std::function<std::vector<PlaybackSource>(const juce::String& provider)>;
    using ErrorText = std::function<juce::String()>;
    struct Update
    {
        bool finished = false;
        double fraction = -1, seconds = 0;
        juce::String error;
        // Retain only the failure details for notices that outlive a language switch.
        ErrorText describeError {};
    };
    using Callback = std::function<void(Update)>;
    explicit RemotePlaybackService (juce::File cacheRoot = {}, MusicSourceStore = {});
    static constexpr int maximumActiveReaders = 3;
    ~RemotePlaybackService();
    // Call after closing the playback owners; completion runs on the still-active message thread.
    static void retireBackgroundWork (std::function<void()>);
    static void afterPendingCleanup (std::function<void()>);
    // WebDAV always uses the configured connection. Imported sources resolve through this callback.
    void setResolver (Resolver);
    void setPlaybackSources (PlaybackSources);
    PreparedAudioFactory reference (const TrackSource&, PreparedAudioFormat known = {},
                                    std::function<std::optional<PreparedAudioFormat>()>* observed = nullptr);
    // The returned lease keeps the prepared PCM alive until the engine adopts it.
    std::shared_ptr<PreparedAudioReader> prepare (const TrackSource&, double position, bool ratio, Callback,
                                                  juce::AudioChannelSet layout = juce::AudioChannelSet::stereo(),
                                                  PreparedAudioFormat expected = {});
    // Remote original media only; local files go directly to the platform player.
    SystemMediaFactory systemReference (const TrackSource&);
    RemoteAudioCache cacheForMaintenance() const;
    void cancelAll (const TrackSource* preserveAddress = nullptr);
    struct PreloadStatus { int completed = 0, total = 0; juce::String error; };
    void setPreloadTargets (std::vector<TrackSource>);
    void clearPreloads (const std::function<bool(const TrackSource&)>& affected = {});
    std::function<void(const std::atomic_bool&)> preloadCleanup() const;
    PreloadStatus preloadStatus() const;
private:
    struct Worker;
    std::shared_ptr<Worker> worker;
};
