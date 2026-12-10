#pragma once

#include "OutputLayout.h"

// Called on the playback thread at the device rate, before gain and spatial
// processing. The first layout-sized group of planes is valid for this call.
struct PlaybackInputTap
{
    virtual ~PlaybackInputTap() = default;
    virtual void inputTrackChanged() noexcept {}
    virtual void pushInput (const juce::AudioBuffer<float>&, int start, int count, OutputLayout layout) noexcept = 0;
    virtual void pushDiscreteInput (const juce::AudioBuffer<float>&, int, int, int) noexcept {}
};
