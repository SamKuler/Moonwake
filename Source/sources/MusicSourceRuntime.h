#pragma once

#include "MusicSourceStore.h"
#include "RemoteAudioCache.h"
#include "TrackSource.h"
#include <chrono>

namespace sourceScriptResult { struct Job; }

template <typename T>
struct MusicSourceJobResult
{
    T value {};
    juce::Result status = juce::Result::ok();
    juce::String updateLog, updateUrl;
    juce::int64 peakResidentBytes = 0, peakPhysicalFootprintBytes = 0;
    size_t responseBytes = 0;
    int retryAfterSeconds = 0;
};

// Call from a background worker. For a streamed result the cache takes over
// cancellation of the helper when resolve returns.
class MusicSourceRuntime
{
public:
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    static constexpr bool available = true;
   #else
    static constexpr bool available = false;
   #endif
    MusicSourceRuntime();
    explicit MusicSourceRuntime (juce::File runner);
    using SearchDeadline = std::optional<std::chrono::steady_clock::time_point>;
    MusicSourceJobResult<ImportedMusicSource> inspect (const juce::File&, const std::atomic_bool&) const;
    MusicSourceJobResult<juce::var> invoke (const ImportedMusicSource&, const juce::String& provider,
        const juce::String& action, const juce::var& params, const std::atomic_bool&) const;
    MusicSourceJobResult<juce::var> invoke (const ImportedMusicSource&, const juce::String& provider,
        const juce::String& action, const juce::var& params, const sourceScriptResult::Job&) const;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    MusicSourceJobResult<juce::var> accountAdapter (const ImportedMusicSource&, const juce::String& provider,
        const juce::var& params, const std::atomic_bool&) const;
   #endif
    MusicSourceJobResult<ResolvedMusicResource> resolve (const ImportedMusicSource&, const TrackSource&,
        const juce::String& quality, const juce::var& publicMusicInfo, const std::atomic_bool&) const;
private:
    juce::File executable;
};
