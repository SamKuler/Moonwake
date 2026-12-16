#pragma once

#include "HeadphoneFrame.h"
#include "ObjectScene.h"

namespace Spatial
{
// The worker resamples routed output, reference speakers and independent JOC
// signals on one clock. The callback reads the latter two groups from the page.
struct HeadphonePage
{
    // Up to 16 reconstructed JOC rows and the separately decoded LFE.
    static constexpr int maximumVoices = 17;
    // Multichannel renders already provide the speaker reference in the mix.
    // Stereo reserves separate lanes for the virtual room and the legacy mix.
    static constexpr int baseOffset (int outputs) noexcept
    {
        return outputs == 2 ? outputs + maximumOutputChannels + maximumVoices : outputs;
    }
    static constexpr int planes (int outputs) noexcept
    {
        return outputs + maximumOutputChannels + maximumVoices + (outputs == 2 ? maximumOutputChannels : 0);
    }
    struct Step
    {
        std::shared_ptr<const ObjectAudio::HeadphoneFrame> frame;
        int index = 0;
    };

    juce::int64 start;
    uint64_t token = 0;
    OutputLayout layout;
    juce::AudioBuffer<float> pcm, base;
    OutputLayout baseLayout = OutputLayout::stereo;
    int baseDiscreteChannels = 0;
    std::vector<Step> controls;
    static constexpr int stride = ObjectAudio::HeadphoneFrame::stride;
};
}
