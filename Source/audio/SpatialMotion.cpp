#include "audio/SpatialMotion.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace Spatial
{
namespace
{
constexpr double radians = std::numbers::pi / 180.0;
constexpr double turn = 2 * std::numbers::pi;
constexpr float minDistance = 0.25f, maxDistance = 4.0f;

float wrap (double angle) noexcept
{
    return static_cast<float> (std::remainder (angle, 360.0));
}

double cycle (double value) noexcept
{
    return std::isfinite (value) ? value - std::floor (value) : 0.0;
}

// A left-to-right pass on the near side of the circle returns along the far side.
struct FlyBy
{
    explicit FlyBy (float distance)
    {
        const auto near = std::max (minDistance, distance * .5f);
        const auto far = std::min (maxDistance, distance * 2);
        radius = (far - near) * .5;
        offset = near + radius;
    }

    double entryAngle (double distance) const noexcept
    {
        const double sine = (offset * offset + radius * radius - distance * distance) / (2 * offset * radius);
        return std::asin (std::clamp (sine, -1., 1.));
    }

    Position position (Position base, double angle) const noexcept
    {
        const double side = -radius * std::cos (angle);
        const double forward = offset - radius * std::sin (angle);
        base.azimuth = wrap (base.azimuth + std::atan2 (side, forward) / radians);
        base.distance = static_cast<float> (std::hypot (side, forward));
        return base;
    }

    double radius, offset;
};

float bounded (float value, float low, float high, float fallback) noexcept
{
    return std::isfinite (value) ? std::clamp (value, low, high) : fallback;
}

Position sanitisePosition (Position p) noexcept
{
    return { std::isfinite (p.azimuth) ? wrap (p.azimuth) : 0.0f,
             bounded (p.elevation, -90, 90, 0), bounded (p.distance, minDistance, maxDistance, 1) };
}

Position pathPosition (const Trajectory& s, double phase) noexcept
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

FieldTransform::FieldTransform (const Parameters& settings, double seconds) noexcept : mediaSeconds (seconds)
{
    auto centre = at (settings, seconds);
    const auto yaw = centre.azimuth * radians, pitch = centre.elevation * radians, roll = settings.rotation * radians;
    const double cy = std::cos (yaw), sy = std::sin (yaw), cp = std::cos (pitch), sp = std::sin (pitch);
    const double cr = std::cos (roll), sr = std::sin (roll);
    right = { float (cy * cr - sy * sp * sr), float (cp * sr), float (sy * cr + cy * sp * sr) };
    up = { float (-cy * sr - sy * sp * cr), float (cp * cr), float (-sy * sr + cy * sp * cr) };
    back = { float (-sy * cp), float (-sp), float (cy * cp) };
    // Fly-by and custom paths carry the distance of the forward reference point.
    const float travel = 1.f - centre.distance;
    offset = { settings.offsetX + travel * back.x, settings.offsetY + travel * back.y, settings.offsetZ + travel * back.z };
    neutral = centre == Position {} && juce::exactlyEqual (settings.rotation, 0.f)
           && juce::exactlyEqual (offset.x, 0.f) && juce::exactlyEqual (offset.y, 0.f) && juce::exactlyEqual (offset.z, 0.f);
}

Cartesian FieldTransform::apply (Cartesian p) const noexcept
{
    return { right.x * p.x + up.x * p.y + back.x * p.z + offset.x,
             right.y * p.x + up.y * p.y + back.y * p.z + offset.y,
             right.z * p.x + up.z * p.y + back.z * p.z + offset.z };
}

Cartesian FieldTransform::inverse (Cartesian p) const noexcept
{
    const auto dot = [&] (Cartesian axis)
    {
        return (p.x - offset.x) * axis.x + (p.y - offset.y) * axis.y + (p.z - offset.z) * axis.z;
    };
    return { dot (right), dot (up), dot (back) };
}

Position FieldTransform::project (Position p) const noexcept
{
    return neutral ? p : fromCartesian (apply (toCartesian (p)));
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

void SourcePositions::set (size_t index, std::optional<Trajectory> value)
{
    auto next = tracks ? std::make_shared<Tracks> (*tracks) : std::make_shared<Tracks>();
    (*next)[index] = std::move (value);
    if (std::ranges::any_of (*next, [] (const auto& track) { return track.has_value(); }))
        tracks = std::move (next);
    else
        tracks.reset();
}

Position SourcePositions::resolve (size_t index, Position original, double seconds) const noexcept
{
    if (const auto* track = find (index)) return at (*track, seconds);
    return original;
}

void MotionTarget::write (Settings& settings, const Trajectory& track) const
{
    if (channel < 0) static_cast<Trajectory&> (settings) = track;
    else settings.field (layout).set (static_cast<size_t> (channel), track);
}

bool retirePathEntries (Settings& settings, double seconds)
{
    const auto expired = [seconds] (const Trajectory& t)
    {
        return t.pathEntry >= 0 && (seconds < t.pathEntry || seconds >= t.pathEntry + pathEntryDuration);
    };
    bool changed = expired (settings);
    if (changed) settings.pathEntry = -1;
    for (auto& field : settings.sourcePositions)
    {
        if (field.empty()) continue;
        for (size_t i = 0; i < maximumOutputChannels; ++i)
            if (const auto* track = field.find (i); track && expired (*track))
            {
                auto next = *track;
                next.pathEntry = -1;
                field.set (i, next);
                changed = true;
            }
    }
    return changed;
}

static void sanitiseTrajectory (Trajectory& s) noexcept
{
    if (s.motion < Motion::still || s.motion > Motion::custom) s.motion = Motion::still;
    s.centre = sanitisePosition (s.centre);
    s.period = bounded (s.period, 2, 120, 12);
    s.phaseOffset = s.motion == Motion::still ? 0 : cycle (s.phaseOffset);
    if (s.motion != Motion::custom || ! std::isfinite (s.pathEntry) || s.pathEntry < 0) s.pathEntry = -1;
    s.pathSize = std::clamp (s.pathSize, 0, static_cast<int> (s.path.size()));
    for (int i = 0; i < s.pathSize; ++i)
    {
        auto& point = s.path[static_cast<size_t> (i)];
        point = sanitisePosition (point);
    }
    std::fill (s.path.begin() + s.pathSize, s.path.end(), Position {});
}

Settings sanitise (Settings s)
{
    if (s.mode < Mode::direct || s.mode > Mode::soundfield) s.mode = Mode::direct;
    if (s.renderer < Renderer::automatic || s.renderer > Renderer::native) s.renderer = Renderer::automatic;
    if (s.layout < Layout::source || s.layout > Layout::nineOneFour) s.layout = Layout::source;
    s.yaw = std::isfinite (s.yaw) ? wrap (s.yaw) : 0.f;
    s.pitch = bounded (s.pitch, -90, 90, 0);
    constexpr Parameters defaults;
    s.speakerAngle = bounded (s.speakerAngle, 0, 90, defaults.speakerAngle);
    s.upmixAmount = bounded (s.upmixAmount, 0, 1, defaults.upmixAmount);
    s.upmixCenter = bounded (s.upmixCenter, 0, 1, defaults.upmixCenter);
    s.upmixSurround = bounded (s.upmixSurround, 0, 1, defaults.upmixSurround);
    s.upmixHeight = bounded (s.upmixHeight, 0, 1, defaults.upmixHeight);
    s.upmixAmbience = bounded (s.upmixAmbience, 0, 1, defaults.upmixAmbience);
    for (const auto& output : outputLayouts())
        for (const bool ears : { false, true })
        {
            auto& room = s.map (output.layout, ears);
            if (! room.valid (output.layout, ears)) room = {};
        }
    sanitiseTrajectory (s);
    s.offsetX = bounded (s.offsetX, -2, 2, 0);
    s.offsetY = bounded (s.offsetY, -2, 2, 0);
    s.offsetZ = bounded (s.offsetZ, -2, 2, 0);
    for (const auto& layout : outputLayouts())
    {
        auto& field = s.field (layout.layout);
        if (field.empty()) continue;
        for (int i = 0; i < maximumOutputChannels; ++i)
        {
            const auto index = static_cast<size_t> (i);
            const auto* track = field.find (index);
            if (! track) continue;
            if (i >= layout.channels.size() || layout.channels.getTypeOfChannel (i) == juce::AudioChannelSet::LFE)
            {
                field.set (index, std::nullopt);
                continue;
            }
            auto next = *track;
            sanitiseTrajectory (next);
            if (next != *track) field.set (index, next);
        }
    }
    s.width = bounded (s.width, 0, 180, 60);
    s.rotation = bounded (s.rotation, -180, 180, 0);
    s.room = bounded (s.room, 0, 1, 0);
    return s;
}

Position at (const Trajectory& s, double seconds) noexcept
{
    auto p = s.centre;
    const double phase = cycle (seconds / s.period + s.phaseOffset);
    const double angle = turn * phase;
    switch (s.motion)
    {
        case Motion::still: break;
        case Motion::orbit: p.azimuth = wrap (p.azimuth + 360 * phase); break;
        case Motion::pendulum: p.azimuth = wrap (p.azimuth + 60 * std::sin (angle)); break;
        case Motion::flyBy: return FlyBy (p.distance).position (p, angle);
        case Motion::custom:
        {
            const auto target = pathPosition (s, phase);
            const auto elapsed = seconds - s.pathEntry;
            if (s.pathEntry < 0 || elapsed < 0 || elapsed >= pathEntryDuration) return target;
            const auto t = static_cast<float> (elapsed / pathEntryDuration);
            const auto blend = t * t * (3 - 2 * t);
            return { wrap (p.azimuth + blend * wrap (target.azimuth - p.azimuth)),
                     std::lerp (p.elevation, target.elevation, blend),
                     std::lerp (p.distance, target.distance, blend) };
        }
    }
    return p;
}

void changeMotion (Trajectory& s, Motion motion, double seconds) noexcept
{
    if (s.motion == motion) return;
    s.centre = at (s, seconds);
    s.motion = motion;
    s.pathEntry = -1;
    double phase = 0;
    if (motion == Motion::flyBy)
    {
        const FlyBy pass (s.centre.distance);
        const auto angle = pass.entryAngle (s.centre.distance);
        phase = angle / turn;
        s.centre.azimuth = wrap (s.centre.azimuth - pass.position ({}, angle).azimuth);
    }
    else if (motion == Motion::custom && s.pathSize > 0)
    {
        // Search only on selection. A saved loop need not pass through the current position.
        const auto from = toCartesian (s.centre);
        float best = std::numeric_limits<float>::max();
        const int steps = 16 * s.pathSize;
        for (int i = 0; i < steps; ++i)
        {
            const double candidate = static_cast<double> (i) / steps;
            const auto p = toCartesian (pathPosition (s, candidate));
            const auto x = from.x - p.x, y = from.y - p.y, z = from.z - p.z;
            const auto error = x * x + y * y + z * z;
            if (error < best) { best = error; phase = candidate; }
        }
        s.pathEntry = seconds;
    }
    s.phaseOffset = motion == Motion::still ? 0 : cycle (phase - seconds / s.period);
}

void changePeriod (Trajectory& s, float period, double seconds) noexcept
{
    const auto phase = cycle (seconds / s.period + s.phaseOffset);
    s.period = bounded (period, 2, 120, 12);
    if (s.motion != Motion::still) s.phaseOffset = cycle (phase - seconds / s.period);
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
