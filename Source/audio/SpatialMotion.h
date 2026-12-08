#pragma once

#include "OutputLayout.h"
#include <array>
#include <cstdint>
#include <tuple>

namespace Spatial
{
enum class Renderer { automatic, speakers, native };
// The first four values are part of existing session files.
enum class Layout { source, fiveOne, sevenOneFour, nineOneSix, stereo, twoOne, lcr, quad, fiveZero,
                    fiveOneTwo, fiveOneFour, sixOne, sevenZero, sevenOne, sevenOneTwo, sevenOneSix, nineOneFour };
enum class Input { none, stereo, surround, objects };
enum class Mode { direct, point, pair, virtualStereo };
constexpr bool movable (Mode mode) noexcept { return mode == Mode::point || mode == Mode::pair; }
enum class Motion { still, orbit, flyBy, pendulum, custom };

// Angles are in degrees from straight ahead, positive right and up. Distance is in metres.
struct Position
{
    float azimuth = 0, elevation = 0, distance = 1;

    bool operator== (const Position& p) const noexcept
    {
        return std::tie (azimuth, elevation, distance) == std::tie (p.azimuth, p.elevation, p.distance);
    }
};

// Listener-relative metres, with positive axes pointing right, up and back.
struct Cartesian
{
    float x, y, z;
};

[[nodiscard]] Cartesian toCartesian (Position) noexcept;
[[nodiscard]] Position fromCartesian (Cartesian) noexcept;

struct SpeakerEdit
{
    int16_t azimuth = 0, elevation = 0; // Tenths of a degree
    bool moved = false;
    int8_t feed = 0; // Virtual speaker input: 0 follows the slot, -1 mutes, positive values are one-based.

    bool operator== (const SpeakerEdit&) const = default;
    Position position (Position fallback) const noexcept
    {
        return moved ? Position { azimuth * .1f, elevation * .1f, 1 } : fallback;
    }
    void setPosition (Position) noexcept;
    int input (int slot) const noexcept { return feed == 0 ? slot : feed < 0 ? -1 : feed - 1; }
};

struct SpeakerMap
{
    std::array<SpeakerEdit, maximumOutputChannels> slots {};
    bool operator== (const SpeakerMap&) const = default;
    void assign (int slot, int input) noexcept;
    bool valid (OutputLayout, bool headphones) const;
};

using SpeakerBank = std::array<SpeakerMap, static_cast<size_t> (OutputLayout::dualMono) + 1>;

struct Parameters
{
    Mode mode = Mode::direct;
    bool headphones = false;
    Renderer renderer = Renderer::automatic;
    Layout layout = Layout::source;
    float yaw = 0, pitch = 0;
    float speakerAngle = 30; // Degrees to either side of the fixed front axis.
    Position centre;
    float width = 60, rotation = 0, room = 0, period = 12;
    Motion motion = Motion::still;
    std::array<Position, 32> path {};
    int pathSize = 0;

    bool operator== (const Parameters& s) const noexcept
    {
        return std::tie (mode, headphones, renderer, layout, yaw, pitch, speakerAngle, centre, width, rotation, room, period, motion, pathSize, path)
            == std::tie (s.mode, s.headphones, s.renderer, s.layout, s.yaw, s.pitch, s.speakerAngle, s.centre, s.width, s.rotation, s.room, s.period, s.motion, s.pathSize, s.path);
    }
};

// Only the small parameter block is copied per render span. The active
// layout is read by reference from the same immutable publication.
struct Settings : Parameters
{
    SpeakerBank physical {}, virtualRooms {};
    bool operator== (const Settings&) const = default;
    const SpeakerMap& map (OutputLayout target, bool ears) const noexcept
    {
        return (ears ? virtualRooms : physical)[static_cast<size_t> (target)];
    }
    SpeakerMap& map (OutputLayout target, bool ears) noexcept
    {
        return (ears ? virtualRooms : physical)[static_cast<size_t> (target)];
    }
};

// Sanitise edits once before publishing settings to the audio thread.
[[nodiscard]] Settings sanitise (Settings) noexcept;
[[nodiscard]] Position at (const Parameters&, double seconds) noexcept;
[[nodiscard]] std::array<Position, 2> sources (const Parameters&, Position centre) noexcept;
}
