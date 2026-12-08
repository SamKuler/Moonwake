#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace Spatial
{
class Binaural
{
public:
    static constexpr int blockSize = 128;
    void prepare (double sampleRate, std::size_t voiceCount = 2);
    void reset() noexcept;

    // Add up to blockSize frames. A null input drains the voice's history at its last direction.
    void render (int voice, const float* mono, int count, float azimuth, float elevation,
                 float* left, float* right) noexcept;

private:
    using Filter = std::array<std::vector<float>, 2>;
    struct Voice
    {
        Filter current, target;
        std::vector<float> history;
        float azimuth = 0, elevation = 0;
        int remaining = 0, tailFrames = 0;
    };

    void interpolate (Filter&, float azimuth, float elevation) const noexcept;

    static constexpr int width = 24, phaseCount = 1024;
    std::vector<Voice> voices;
    std::vector<std::array<float, width>> phases;
    double sourceStep = 1;
    int fadeFrames = 0;
};
}
