#pragma once

#include "SpatialMotion.h"

namespace Spatial
{
// User measurements share the built-in renderer's time base and fixed convolution budget.
class HrtfProfile
{
public:
    static constexpr int length = 128;
    static constexpr double rate = 44100;
    struct Ear
    {
        float arrival;
        std::int16_t samples[length];
    };
    struct Neighbour
    {
        const Ear* pair;
        size_t swap;
        float weight;
    };

    // The caller publishes settings only after a successful import or selection.
    static juce::Result install (const juce::File& root, const juce::File& source, Settings&);
    static juce::Result restore (const juce::File& root, Settings&);
    static juce::StringArray installed (const juce::File& root);
    static juce::String name (const juce::String& id);

    std::array<Neighbour, 4> neighbours (float azimuth, float elevation) const noexcept;
    std::uint64_t revision() const noexcept { return generation; }

private:
    HrtfProfile() = default;
    static juce::Result load (const juce::File& root, const juce::File& source, bool importing, Settings&);
    juce::Result decode (const juce::MemoryBlock&);
    static constexpr int step = 5, columns = 360 / step, rows = 180 / step + 1;
    struct Pair { Ear ears[2]; };
    std::vector<Pair> measurements;
    std::vector<Cartesian> directions;
    std::array<std::array<std::uint16_t, 4>, rows * columns> grid {};
    std::uint64_t generation = 0;
};
}
