#pragma once

#include "MusicSourceRuntime.h"

// Only the host evaluates the field selectors on authorisation responses.
// The extension receives catalogue data in a separate, offline runner.
class MusicAccountAdapter
{
public:
    MusicAccountAdapter (const MusicSourceRuntime&, const ImportedMusicSource&, const juce::String&,
                         const std::atomic_bool&);

    juce::Result loadAuthorization();
    juce::Result prepare (const char* step, const juce::String& secret, SourceHttpRequest&) const;
    juce::Result unpack (const char* step, juce::var& data) const;

    juce::Result request (const juce::String& playlistId, const juce::String& cursor, SourceHttpRequest&,
                          const juce::String& action = {});
    juce::Result map (juce::var& page) const;

private:
    const MusicSourceRuntime& runtime;
    const ImportedMusicSource& source;
    const juce::String& provider;
    const std::atomic_bool& cancelled;
    const MusicSourceAccount& account;
    juce::var authorization, query;
};
