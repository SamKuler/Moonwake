#pragma once

#include "OutputLayout.h"
#include "SpatialMotion.h"
#include <cstdint>
#include <vector>

namespace ObjectAudio
{
enum class NativeFallback { none, isf, unsupportedControls, noDynamicObjects };

// Planes and positions share the trimmed reader clock. A null native mix
// selects the intact speaker render for scenes requiring the OOA room model.
struct HeadphoneFrame
{
    int64_t start = 0;
    OutputLayout layout = OutputLayout::sevenOneFour;
    juce::AudioBuffer<float> speakers, native;
    static constexpr int stride = 32;
    std::vector<std::vector<Spatial::Position>> positions;
    std::vector<bool> lfe;
    NativeFallback fallback = NativeFallback::none;
};
}
