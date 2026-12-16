#pragma once

#include <juce_core/juce_core.h>
#include <vector>

namespace ObjectAudio
{
struct AudioTrack
{
    int index = -1; // Container stream index, including non-audio streams.
    juce::String codec, language, title;
    int channels = 0;
    bool isDefault = false;
    bool operator== (const AudioTrack&) const = default;
};

enum class DecodeMode { automatic, objects, channels };

struct Selection
{
    int stream = -1; // Follow the default supported track.
    DecodeMode mode = DecodeMode::automatic;
    bool operator== (const Selection&) const = default;
};

struct Presentation
{
    Selection selection;
    int selectedStream = -1;
    bool hasObjects = false; // Availability on this stream, even during channel playback.
    std::vector<AudioTrack> tracks;
    bool operator== (const Presentation&) const = default;
};
}
