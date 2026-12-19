#pragma once

#include "MusicSourceStore.h"
#include "RemoteAudioCache.h"
#include "TrackSource.h"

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

// Each call owns one short-lived helper. Call from a background worker and keep
// the cancellation flag alive until the method returns and the child is reaped.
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
    MusicSourceJobResult<ImportedMusicSource> inspect (const juce::File&, const std::atomic_bool&) const;
    MusicSourceJobResult<juce::var> invoke (const ImportedMusicSource&, const juce::String& provider,
        const juce::String& action, const juce::var& params, const std::atomic_bool&) const;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    MusicSourceJobResult<juce::var> accountAdapter (const ImportedMusicSource&, const juce::String& provider,
        const juce::var& params, const std::atomic_bool&) const;
   #endif
    MusicSourceJobResult<ResolvedMusicResource> resolve (const ImportedMusicSource&, const TrackSource&,
        const juce::String& quality, const juce::var& publicMusicInfo, const std::atomic_bool&) const;
private:
    juce::File executable;
};
