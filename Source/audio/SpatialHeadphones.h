#pragma once

#include "SpatialBinaural.h"
#include "SpatialMotion.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <span>

namespace Spatial
{
[[nodiscard]] Position relativeToListener (Position, float yaw, float pitch, float roll = 0) noexcept;
// LFE and channels without a known direction have zero distance.
[[nodiscard]] Position speakerPosition (juce::AudioChannelSet::ChannelType) noexcept;

struct Voice
{
    const float* samples;
    float azimuth, elevation;
    bool lfe = false;
};

class Headphones
{
public:
    void prepare (double sampleRate, int maxVoices);
    void reset() noexcept;

    // One stable slot per speaker or object. A null input drains its impulse response.
    // Replaces both output channels, up to Binaural::blockSize frames per call.
    void render (std::span<const Voice>, int count, const Parameters&, float* left, float* right, float roll = 0) noexcept;

private:
    Binaural ears;
    juce::Reverb reflections;
    juce::SmoothedValue<float> room;
    bool initial = true;
};
}
