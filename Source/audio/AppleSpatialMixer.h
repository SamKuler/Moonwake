#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

class AppleSpatialMixer
{
public:
    AppleSpatialMixer();
    ~AppleSpatialMixer();

    [[nodiscard]] static bool available() noexcept;
    [[nodiscard]] juce::Result prepare (const juce::AudioChannelSet& layout, double sampleRate, int maxBlock,
                                        float lfeInputGain = 1.0f);
    void reset() noexcept;

    // The input planes follow JUCE channel order. Positive angles in degrees turn
    // the listener right, tilt the head up and lower the right ear, respectively.
    [[nodiscard]] bool process (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& stereo,
                                int count, float yaw, float pitch, float roll) noexcept;
    [[nodiscard]] int latencySamples() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
