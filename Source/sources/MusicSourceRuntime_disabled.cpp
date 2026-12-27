#include "MusicSourceRuntime.h"

namespace
{
const auto unavailable = juce::Result::fail ("This edition cannot use script-based music sources.");
}

MusicSourceRuntime::MusicSourceRuntime() = default;
MusicSourceRuntime::MusicSourceRuntime (juce::File) {}

MusicSourceJobResult<ImportedMusicSource> MusicSourceRuntime::inspect (const juce::File&, const std::atomic_bool&) const
{
    return { {}, unavailable, {}, {} };
}

MusicSourceJobResult<juce::var> MusicSourceRuntime::invoke (const ImportedMusicSource&, const juce::String&,
    const juce::String&, const juce::var&, const std::atomic_bool&) const
{
    return { {}, unavailable, {}, {} };
}

MusicSourceJobResult<juce::var> MusicSourceRuntime::invoke (const ImportedMusicSource&, const juce::String&,
    const juce::String&, const juce::var&, const sourceScriptResult::Job&) const
{
    return { {}, unavailable, {}, {} };
}

MusicSourceJobResult<ResolvedMusicResource> MusicSourceRuntime::resolve (const ImportedMusicSource&, const TrackSource&,
    const juce::String&, const juce::var&, const std::atomic_bool&) const
{
    return { {}, unavailable, {}, {} };
}
