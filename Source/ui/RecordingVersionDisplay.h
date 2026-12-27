#pragma once

#include <juce_core/juce_core.h>

struct MusicSourceConfiguration;
struct TrackItem;

namespace RecordingVersions
{
[[nodiscard]] juce::String duration (double seconds);
[[nodiscard]] juce::String quality (const TrackItem&, const MusicSourceConfiguration* = nullptr);
[[nodiscard]] juce::String qualityOptions (const TrackItem&, const MusicSourceConfiguration&);
[[nodiscard]] juce::String description (const TrackItem&, const juce::String& sourceName,
                                        const MusicSourceConfiguration* = nullptr);
}
