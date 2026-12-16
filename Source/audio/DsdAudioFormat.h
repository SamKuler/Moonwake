#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <span>

namespace Dsd
{
void registerFormat (juce::AudioFormatManager&);
int pcmSampleRate (int dsdRate) noexcept;
int sourceRate (const juce::AudioFormatReader&) noexcept;
juce::int64 dopFrameCount (const juce::AudioFormatReader&) noexcept;
std::unique_ptr<juce::InputStream> id3Stream (std::unique_ptr<juce::InputStream>);

struct DopTarget
{
    juce::AudioChannelSet layout;
    int carrierRate = 0;
    bool confirmedDopDevice = false;
    bool exclusive = false;
    bool bitPerfectInteger24 = false;
    bool bypassAllProcessing = false;
    bool unityGain = false;
};

// Blocking, worker-only read. Each word contains 24 right-aligned bits.
// A dedicated integer transport must discard the entire block on failure.
[[nodiscard]] bool readDop24 (juce::AudioFormatReader&, const DopTarget&, juce::int64 firstCarrierFrame,
                              std::span<uint32_t> interleavedWords);
}
