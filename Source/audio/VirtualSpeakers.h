#pragma once

#include "OutputLayout.h"
#include "SpatialMotion.h"

#include <vector>

namespace Spatial
{
struct LayoutChoice { Layout choice; OutputLayout target; };
[[nodiscard]] std::span<const LayoutChoice> virtualLayouts() noexcept;
[[nodiscard]] OutputLayout virtualLayout (OutputLayout source, Layout choice) noexcept;

class VirtualSpeakers
{
public:
    void prepare();

    // Returns the separate LFE plane for the ear mix when the virtual layout has no subwoofer.
    [[nodiscard]] const float* route (OutputLayout source, OutputLayout target, const float* const* inputs,
                                      float* const* outputs, int count) const noexcept;

private:
    struct Route { int input, output; float gain; };
    struct Destination
    {
        int channels = 0, lfe = -1;
        std::vector<std::vector<Route>> from;
    };
    std::vector<Destination> destinations;
};
}
