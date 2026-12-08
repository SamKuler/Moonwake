#include "audio/SpatialMotion.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Spatial
{
namespace
{
constexpr double radians = std::numbers::pi / 180.0;
constexpr float minDistance = 0.25f, maxDistance = 4.0f;

float wrap (double angle) noexcept
{
    return static_cast<float> (std::remainder (angle, 360.0));
}

float bounded (float value, float low, float high, float fallback) noexcept
{
    return std::isfinite (value) ? std::clamp (value, low, high) : fallback;
}

Position sanitisePosition (Position p) noexcept
{
    return { std::isfinite (p.azimuth) ? wrap (p.azimuth) : 0.0f,
             bounded (p.elevation, -90, 90, 0), bounded (p.distance, minDistance, maxDistance, 1) };
}

Position pathPosition (const Parameters& s, double phase) noexcept
{
    if (s.pathSize <= 0) return s.centre;
    const auto count = static_cast<size_t> (s.pathSize);
    const double step = phase * s.pathSize;
    const auto i = static_cast<size_t> (step) % count;
    const auto& previous = s.path[(i + count - 1) % count];
    const auto& start = s.path[i];
    const auto& end = s.path[(i + 1) % count];
    const auto& next = s.path[(i + 2) % count];

    // Equal-time monotone cubic segments share tangents at every knot, including the seam.
    const double t = step - std::floor (step);
    const auto interpolate = [t] (double origin, double before, double delta, double after)
    {
        const auto slope = [] (double a, double b) { return a * b > 0 ? 2 * a * b / (a + b) : 0.0; };
        return static_cast<float> (origin + t * t * (3 - 2 * t) * delta
                                 + t * (1 - t) * ((1 - t) * slope (before, delta) - t * slope (delta, after)));
    };
    const auto linearAxis = [&] (float Position::* axis)
    {
        return interpolate (start.*axis, start.*axis - previous.*axis, end.*axis - start.*axis, next.*axis - end.*axis);
    };
    const auto angle = interpolate (start.azimuth, wrap (start.azimuth - previous.azimuth),
                                    wrap (end.azimuth - start.azimuth), wrap (next.azimuth - end.azimuth));
    return { wrap (angle), linearAxis (&Position::elevation), linearAxis (&Position::distance) };
}
}

Cartesian toCartesian (Position p) noexcept
{
    const double az = p.azimuth * radians, el = p.elevation * radians;
    const auto planar = p.distance * std::cos (el);
    return { static_cast<float> (planar * std::sin (az)), static_cast<float> (p.distance * std::sin (el)),
             static_cast<float> (-planar * std::cos (az)) };
}

Position fromCartesian (Cartesian p) noexcept
{
    const auto planar = std::hypot (p.x, p.z);
    return { planar > 0 ? static_cast<float> (std::atan2 (p.x, -p.z) / radians) : 0.0f,
             static_cast<float> (std::atan2 (p.y, planar) / radians), std::hypot (planar, p.y) };
}

void SpeakerEdit::setPosition (Position point) noexcept
{
    azimuth = static_cast<int16_t> (std::lround (bounded (point.azimuth, -180, 180, 0) * 10));
    elevation = static_cast<int16_t> (std::lround (bounded (point.elevation, -90, 90, 0) * 10));
    moved = true;
}

void SpeakerMap::assign (int slot, int input) noexcept
{
    // Choosing an occupied feed swaps the two speakers without losing a channel.
    const auto write = [&] (int index, int from)
    {
        slots[static_cast<size_t> (index)].feed = static_cast<int8_t> (from == index ? 0 : from < 0 ? -1 : from + 1);
    };
    if (input >= 0)
        for (int i = 0; i < maximumOutputChannels; ++i)
            if (i != slot && slots[static_cast<size_t> (i)].input (i) == input)
            {
                write (i, slots[static_cast<size_t> (slot)].input (slot));
                break;
            }
    write (slot, input);
}

bool SpeakerMap::valid (OutputLayout layout, bool ears) const
{
    if (*this == SpeakerMap {}) return true;
    const auto channels = toAudioChannelSet (layout);
    const int lfe = channels.getChannelIndexForType (juce::AudioChannelSet::LFE);
    std::array<bool, maximumOutputChannels> used {};
    for (int i = 0; i < maximumOutputChannels; ++i)
    {
        const auto& edit = slots[static_cast<size_t> (i)];
        if (i >= channels.size())
        {
            if (edit != SpeakerEdit {}) return false;
            continue;
        }
        if (std::abs (edit.azimuth) > 1800 || std::abs (edit.elevation) > 900
            || (i == lfe && edit.moved) || (! ears && edit.feed != 0)
            || edit.feed < -1 || edit.feed > channels.size()) return false;
        const int source = edit.input (i);
        if (source < 0) continue;
        if ((i == lfe) != (source == lfe) || std::exchange (used[static_cast<size_t> (source)], true)) return false;
    }
    return true;
}

Settings sanitise (Settings s) noexcept
{
    if (s.mode < Mode::direct || s.mode > Mode::virtualStereo) s.mode = Mode::direct;
    if (s.motion < Motion::still || s.motion > Motion::custom) s.motion = Motion::still;
    if (s.renderer < Renderer::automatic || s.renderer > Renderer::native) s.renderer = Renderer::automatic;
    if (s.layout < Layout::source || s.layout > Layout::nineOneFour) s.layout = Layout::source;
    s.yaw = std::isfinite (s.yaw) ? wrap (s.yaw) : 0.f;
    s.pitch = bounded (s.pitch, -90, 90, 0);
    s.speakerAngle = bounded (s.speakerAngle, 0, 90, Settings {}.speakerAngle);
    for (const auto& output : outputLayouts())
        for (const bool ears : { false, true })
        {
            auto& room = s.map (output.layout, ears);
            if (! room.valid (output.layout, ears)) room = {};
        }
    s.centre = sanitisePosition (s.centre);
    s.width = bounded (s.width, 0, 180, 60);
    s.rotation = bounded (s.rotation, -180, 180, 0);
    s.room = bounded (s.room, 0, 1, 0);
    s.period = bounded (s.period, 2, 120, 12);
    s.pathSize = std::clamp (s.pathSize, 0, static_cast<int> (s.path.size()));
    for (int i = 0; i < s.pathSize; ++i)
    {
        auto& point = s.path[static_cast<size_t> (i)];
        point = sanitisePosition (point);
    }
    std::fill (s.path.begin() + s.pathSize, s.path.end(), Position {});
    return s;
}

Position at (const Parameters& s, double seconds) noexcept
{
    if (s.mode == Mode::virtualStereo) return {};
    auto p = s.centre;
    const double cycles = seconds / s.period;
    const double phase = std::isfinite (cycles) ? cycles - std::floor (cycles) : 0.0;
    const double angle = 2 * std::numbers::pi * phase;
    switch (s.motion)
    {
        case Motion::still: break;
        case Motion::orbit: p.azimuth = wrap (p.azimuth + 360 * phase); break;
        case Motion::pendulum: p.azimuth = wrap (p.azimuth + 60 * std::sin (angle)); break;
        case Motion::flyBy:
        {
            // A left-to-right pass on the near side of a circle returns along the far side.
            const auto closest = std::max (minDistance, p.distance * 0.5f);
            const auto farthest = std::min (maxDistance, p.distance * 2);
            const auto radius = (farthest - closest) * 0.5f;
            const auto side = -radius * std::cos (angle);
            const auto forward = closest + radius * (1 - std::sin (angle));
            p.azimuth = wrap (p.azimuth + std::atan2 (side, forward) / radians);
            p.distance = static_cast<float> (std::hypot (side, forward));
            break;
        }
        case Motion::custom: return pathPosition (s, phase);
    }
    return p;
}

std::array<Position, 2> sources (const Parameters& s, Position centre) noexcept
{
    if (s.mode == Mode::virtualStereo)
        return { Position { -s.speakerAngle, 0 }, Position { s.speakerAngle, 0 } };
    if (s.mode != Mode::pair) return { centre, centre };

    // Roll in the plane perpendicular to the centre ray, then tilt and yaw the pair.
    const auto half = s.width * 0.5 * radians;
    const auto roll = s.rotation * radians;
    const auto el = centre.elevation * radians;
    const auto right = std::sin (half) * std::cos (roll);
    const auto up = std::sin (half) * std::sin (roll);
    const auto forward = std::cos (half);
    const auto source = [&] (double side) -> Position
    {
        const auto depth = forward * std::cos (el) - side * up * std::sin (el);
        const auto height = forward * std::sin (el) + side * up * std::cos (el);
        const auto planar = std::hypot (right, depth);
        // At either pole the horizontal components contain only round-off.
        const auto offset = planar > 1.0e-12 ? std::atan2 (side * right, depth) / radians : 0.0;
        return { wrap (centre.azimuth + offset), static_cast<float> (std::atan2 (height, planar) / radians),
                 centre.distance };
    };
    return { source (-1), source (1) };
}
}
