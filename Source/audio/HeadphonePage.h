#pragma once

#include "HeadphoneFrame.h"
#include "ObjectScene.h"

namespace Spatial
{
// The worker resamples routed output, source channels and optional headphone
// voices on one clock. Only the latter two groups need a separate page.
struct HeadphonePage
{
    static constexpr int maximumVoices = 17;
    static constexpr int planes (int outputs) noexcept
    {
        return outputs + maximumOutputChannels + (outputs == 2 ? maximumVoices : 0);
    }
    struct Step
    {
        std::shared_ptr<const ObjectAudio::HeadphoneFrame> frame;
        int index = 0;
    };

    juce::int64 start;
    OutputLayout layout;
    juce::AudioBuffer<float> pcm;
    std::vector<Step> controls;
    static constexpr int stride = ObjectAudio::HeadphoneFrame::stride;
};
}
