#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Spatial
{
class HrtfProfile;
struct HrtfKernel
{
    static constexpr int width = 24, phaseCount = 1024;
    using Bank = std::vector<std::array<float, width>>;
    static Bank create (double inputRate, double outputRate, double gain);
};

class Binaural
{
public:
    static constexpr int blockSize = 128;
    void prepare (double sampleRate, std::size_t voiceCount = 2);
    void reset() noexcept;

    // Add up to blockSize frames. A null input drains the voice's history at its last direction.
    void render (int voice, const float* mono, int count, float azimuth, float elevation,
                 float* left, float* right, const HrtfProfile* = nullptr) noexcept;

private:
    using Filter = std::array<std::vector<float>, 2>;
    struct Voice
    {
        Filter current, target;
        std::vector<float> history;
        float azimuth = 0, elevation = 0;
        std::uint64_t profile = 0;
        int remaining = 0, tailFrames = 0;
    };

    void interpolate (Filter&, float azimuth, float elevation, const HrtfProfile*) const noexcept;

    std::vector<Voice> voices;
    HrtfKernel::Bank phases;
    double sourceStep = 1;
    int fadeFrames = 0;
};
}
