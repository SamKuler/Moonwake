#pragma once

#include "ObjectScene.h"
#include "OutputLayout.h"
#include "SpatialMotion.h"
#include <cstdint>
#include <vector>

namespace ObjectAudio
{
enum class NativeFallback { none, isf, unsupportedControls, noDynamicObjects };

// Planes and positions share the trimmed reader clock. The virtual speaker
// render is only needed for stereo. On physical buses the primary output
// already supplies that reference, so speakers carries just the frame length.
struct HeadphoneFrame
{
    struct Slot
    {
        uint64_t id;
        uint32_t ordinal;
        bool dynamic;
        juce::AudioChannelSet::ChannelType speaker;
    };

    int64_t start = 0;
    OutputLayout layout = OutputLayout::sevenOneFour;
    juce::AudioBuffer<float> speakers, native;
    // Compatibility presentation in canonical speaker order, on the same
    // sample clock as the reconstructed signals. Never mixed into the scene.
    juce::AudioBuffer<float> base;
    OutputLayout baseLayout = OutputLayout::stereo;
    int baseDiscreteChannels = 0;
    std::shared_ptr<const std::vector<BedSignal>> bed;
    static constexpr int stride = 32;
    std::vector<Slot> slots;
    std::vector<std::vector<Spatial::Position>> positions;
    std::vector<bool> lfe;
    NativeFallback fallback = NativeFallback::none;

    void clearVoices()
    {
        native.setSize (0, 0);
        slots.clear();
        positions.clear();
        lfe.clear();
    }
};
}
