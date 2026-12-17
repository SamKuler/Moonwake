#pragma once

#include "MonitorMode.h"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <tuple>

namespace Spatial
{
enum class Renderer { automatic, speakers, native };
// The first four values are part of existing session files.
enum class Layout { source, fiveOne, sevenOneFour, nineOneSix, stereo, twoOne, lcr, quad, fiveZero,
                    fiveOneTwo, fiveOneFour, sixOne, sevenZero, sevenOne, sevenOneTwo, sevenOneSix, nineOneFour };
enum class Input { none, stereo, surround, objects, mono };
enum class Mode { direct, point, pair, virtualStereo, soundfield };
constexpr bool movable (Mode mode) noexcept { return mode == Mode::point || mode == Mode::pair; }
constexpr bool canPanSource (Input input, Mode mode) noexcept
{
    return input == Input::mono ? mode == Mode::point
                                : (input == Input::stereo || input == Input::none) && movable (mode);
}
enum class Motion { still, orbit, flyBy, pendulum, custom };
inline constexpr double pathEntryDuration = .25;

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

struct Trajectory
{
    Position centre;
    float period = 12;
    Motion motion = Motion::still;
    double phaseOffset = 0; // Cycles relative to the media clock.
    double pathEntry = -1; // Media time of the approach from centre to a saved loop.
    std::array<Position, 32> path {};
    int pathSize = 0;

    bool operator== (const Trajectory& other) const noexcept
    {
        const auto values = [] (const Trajectory& t)
        {
            return std::tie (t.centre, t.period, t.motion, t.phaseOffset, t.pathEntry, t.path, t.pathSize);
        };
        return values (*this) == values (other);
    }
};

struct Parameters : Trajectory
{
    Mode mode = Mode::direct;
    bool bypassed = false, monitorBypassed = false;
    // Saved legacy preferences. Each render span derives its headphone path from MonitorMode.
    bool headphones = false, pannerHeadphones = false;
    bool stereoHeadphones() const noexcept
    {
        return mode == Mode::virtualStereo || (movable (mode) && pannerHeadphones);
    }
    Mode effectiveMode (MonitorMode monitor) const noexcept
    {
        if (! bypassed && movable (mode)) return mode;
        return monitor == MonitorMode::before && ! monitorBypassed ? Mode::virtualStereo : Mode::direct;
    }
    float offsetX = 0, offsetY = 0, offsetZ = 0;
    bool fieldActive() const noexcept { return mode == Mode::soundfield && ! bypassed; }
    bool upmix = false;
    float upmixAmount = 1, upmixCenter = .8f, upmixSurround = 1, upmixHeight = 1, upmixAmbience = .5f;
    Renderer renderer = Renderer::automatic;
    Layout layout = Layout::source;
    float yaw = 0, pitch = 0;
    float speakerAngle = 30; // Degrees to either side of the fixed front axis.
    float width = 60, rotation = 0, room = 0;

    bool operator== (const Parameters& other) const noexcept
    {
        const auto values = [] (const Parameters& p)
        {
            return std::tie (p.mode, p.headphones, p.bypassed, p.monitorBypassed, p.pannerHeadphones,
                             p.offsetX, p.offsetY, p.offsetZ, p.upmix, p.upmixAmount, p.upmixCenter, p.upmixSurround,
                             p.upmixHeight, p.upmixAmbience, p.renderer, p.layout, p.yaw, p.pitch, p.speakerAngle,
                             static_cast<const Trajectory&> (p), p.width, p.rotation, p.room);
        };
        return values (*this) == values (other);
    }
};

// A rigid transform in listener coordinates. +X right, +Y up, +Z back.
class FieldTransform
{
public:
    FieldTransform (const Parameters&, double seconds) noexcept;
    Cartesian apply (Cartesian) const noexcept;
    Cartesian inverse (Cartesian) const noexcept;
    Position project (Position) const noexcept;
    double time() const noexcept { return mediaSeconds; }
    bool identity() const noexcept { return neutral; }
    static float gain (float distance) noexcept { return 2.f / (1.f + distance); }

private:
    Cartesian right, up, back, offset;
    double mediaSeconds;
    bool neutral;
};

// Copy on edit. Published settings share immutable tracks with the audio thread.
class SourcePositions
{
public:
    bool empty() const noexcept { return ! tracks; }
    const Trajectory* find (size_t index) const noexcept
    {
        return tracks && (*tracks)[index] ? &*(*tracks)[index] : nullptr;
    }
    void set (size_t index, std::optional<Trajectory>);
    Position resolve (size_t index, Position original, double seconds) const noexcept;
    bool operator== (const SourcePositions& other) const noexcept
    {
        return tracks == other.tracks || (tracks && other.tracks && *tracks == *other.tracks);
    }

private:
    using Tracks = std::array<std::optional<Trajectory>, maximumOutputChannels>;
    std::shared_ptr<const Tracks> tracks;
};

class HrtfProfile;

// Only the small parameter block is copied per render span. The active
// layout is read by reference from the same immutable publication.
struct Settings : Parameters
{
    SpeakerBank physical {}, virtualRooms {};
    std::array<SourcePositions, static_cast<size_t> (OutputLayout::dualMono) + 1> sourcePositions;
    const SourcePositions& field (OutputLayout target) const noexcept { return sourcePositions[static_cast<size_t> (target)]; }
    SourcePositions& field (OutputLayout target) noexcept { return sourcePositions[static_cast<size_t> (target)]; }
    juce::String hrtfId;
    std::shared_ptr<const HrtfProfile> hrtf;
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

// A missing channel addresses the whole field or the stereo panner.
struct MotionTarget
{
    OutputLayout layout = OutputLayout::stereo;
    int channel = -1;
    bool before = false;

    bool operator== (const MotionTarget&) const = default;
    Trajectory read (const Settings&) const;
    void write (Settings&, const Trajectory&) const;
};

bool retirePathEntries (Settings&, double seconds);
// Sanitise edits once before publishing settings to the audio thread.
[[nodiscard]] Settings sanitise (Settings);
[[nodiscard]] Position at (const Trajectory&, double seconds) noexcept;
[[nodiscard]] inline Position at (const Parameters& p, double seconds) noexcept
{
    return p.mode == Mode::virtualStereo ? Position {} : at (static_cast<const Trajectory&> (p), seconds);
}
void changeMotion (Trajectory&, Motion, double seconds) noexcept;
void changePeriod (Trajectory&, float period, double seconds) noexcept;
[[nodiscard]] std::array<Position, 2> sources (const Parameters&, Position centre) noexcept;
}
