#pragma once

#include "SpatialMotion.h"
#include "ObjectMix.h"

#include <array>

namespace Spatial
{
class Speakers
{
public:
    void prepare (const juce::AudioChannelSet&);
    void setPositions (const SpeakerMap&) noexcept;
    void reset() noexcept;
    float roomRightMix (size_t channel) const noexcept { return drivers[channel].roomMix; }

    // Add one independent mono source. Angles are in degrees, positive right and up.
    void render (int voice, const float* mono, int count, float azimuth, float elevation,
                 float* const* outputs) noexcept;

private:
    using Gains = std::array<float, maximumOutputChannels>;
    struct Ring
    {
        struct Speaker { size_t output; float azimuth; float weight = 0.0f; };
        struct Pair { size_t left, right; float a, b; };
        std::array<Speaker, maximumOutputChannels> speakers {};
        size_t size = 0;

        bool frontOnly() const noexcept { return size == 0 || speakers[size - 1].azimuth < 90.0f; }
        void preparePole (bool uniform) noexcept;
        Pair pair (float azimuth) const noexcept;
        void distribute (Gains&, float amplitude) const noexcept;
    };

    struct Driver
    {
        Position nominal { 0, 0, 0 };
        Cartesian axis {};
        float roomMix = 0;
    };
    void updateDirections() noexcept;
    Gains distanceGains (Cartesian source) const noexcept;
    Gains gainsFor (float azimuth, float elevation) const noexcept;

    struct Voice
    {
        Gains current {}, target {};
        int remaining = 0;
        bool active = false;
    };
    std::array<Voice, ObjectAudio::ObjectMix::capacity> voices {};
    Ring bed, heights;
    std::array<Driver, maximumOutputChannels> drivers {};
    SpeakerMap edits;
    bool custom = false;
    size_t channels = 0;
};
}
