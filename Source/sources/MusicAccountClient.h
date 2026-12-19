#pragma once

#include "MusicSourceRuntime.h"

namespace MusicAccountClient
{
struct Prompt
{
    juce::String url, code;
    int expiresIn = 0;
    juce::String textUrl;
    bool scanned = false;
};

// All operations, including the prompt callback, run on the caller's worker.
// Deadlines are measured in monotonic milliseconds.
struct Transport
{
    std::function<SourceHttpResponse (const SourceHttpRequest&, const std::atomic_bool&)> request;
    std::function<juce::int64()> now;
    std::function<void (juce::int64, const std::atomic_bool&)> waitUntil;
};

const Transport& systemTransport();
[[nodiscard]] juce::Result connect (const ImportedMusicSource&, const juce::String& provider,
                                    const SourceCredentials&, const std::atomic_bool& cancelled,
                                    std::function<void(Prompt)> emit, const Transport& = systemTransport(),
                                    const MusicSourceRuntime& = {});
[[nodiscard]] juce::Result disconnect (const ImportedMusicSource&, const juce::String& provider,
                                       const SourceCredentials&);
[[nodiscard]] juce::Result connected (const ImportedMusicSource&, const juce::String& provider,
                                      const SourceCredentials&, const std::atomic_bool& cancelled, juce::String& binding);
// Empty playlistId reads the account directory. Empty binding adopts the current connection.
// Only a transient failure of the resource GET permits a previously bound view to remain visible.
[[nodiscard]] juce::Result fetch (const ImportedMusicSource&, const juce::String& provider,
                                  const SourceCredentials&, const juce::String& playlistId,
                                  const juce::String& cursor, const std::atomic_bool& cancelled,
                                  juce::var& out, juce::String& binding, const Transport& = systemTransport(),
                                  const MusicSourceRuntime& = {}, const juce::String& action = {},
                                  bool* temporarilyUnavailable = nullptr);
}
