#pragma once

#include "audio/AudioPresentation.h"
#include "audio/ObjectScene.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>

namespace ObjectAudio
{
inline constexpr const char* loudnessReference = "OpenObjectAudio/0.3.0/room-v1/stereo";

struct Opened
{
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::String error;
    bool objectScene = false;
    int sourceChannels = 0;
    juce::String programme;
    std::shared_ptr<SceneTimeline> timeline;
    bool hasVideo = false;
    Presentation presentation;
};

// Inspects seekable input on a worker. Ordinary formats use the supplied JUCE manager.
Opened open (juce::AudioFormatManager&, std::unique_ptr<juce::InputStream>,
             const juce::AudioChannelSet& target, std::function<bool()> cancelled = {},
             std::function<void (juce::String)> reportError = {}, bool requireScene = false, Selection selection = {});
Opened open (juce::AudioFormatManager&, const juce::File&,
             const juce::AudioChannelSet& target, std::function<bool()> cancelled = {},
             std::function<void (juce::String)> reportError = {}, bool requireScene = false, Selection selection = {});
bool requiresProbe (const juce::File&);
bool needsPreparation (const juce::File&, const juce::String& formatName, bool inspectedPresentation);
juce::String unpreparedSourceError (const juce::File&);
}
