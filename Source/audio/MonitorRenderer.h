#pragma once

#include "HeadTracking.h"
#include "MonitorMode.h"
#include <memory>

class AppleSpatialMixer;

// Projects the finished speaker bus onto headphones. Prepare with playback stopped.
class MonitorRenderer
{
public:
    MonitorRenderer();
    ~MonitorRenderer();

    juce::Result prepare (MonitorMode, const juce::AudioChannelSet&, double rate, int maxBlock);
    void reset() noexcept;
    // The caller owns the sanitised, immutable settings snapshot for this block.
    bool process (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& stereo, int count,
                  const Spatial::Settings&, Spatial::HeadPose) noexcept;
    int latencySamples() const noexcept;

private:
    struct BinauralBus;
    std::unique_ptr<BinauralBus> binaural;
    std::unique_ptr<AppleSpatialMixer> apple;
    juce::AudioChannelSet sourceLayout, stereoLayout = juce::AudioChannelSet::stereo();
    juce::AudioBuffer<float> dryStereo;
    juce::SmoothedValue<float> wet;
    bool fresh = true;
};
