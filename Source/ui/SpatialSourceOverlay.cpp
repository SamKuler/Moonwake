#include "SpatialSourceOverlay.h"

#include <algorithm>
#include <cmath>

namespace
{
using Point = juce::Point<float>;
using Position = SpatialRoom::Position;
using SpatialRoom::Style;
using SpatialRoom::View;
using Spatial::Settings;

// The middle plane leaves equal headroom above and below the listener.
constexpr float middle = (SpatialRoom::ceilingY + SpatialRoom::floorY) * .5f;
constexpr float vertical = SpatialRoom::ceilingY - middle;
constexpr Position origin { 0, middle, 0 };
constexpr float reach = 1.25f;

Position inRoom (Spatial::Position p)
{
    // Compress 0.25–4 m into radii 0.25–1, keeping the near field easy to grab.
    const auto scale = reach / (1 + p.distance);
    const auto v = Spatial::toCartesian (p);
    return { v.x * scale, middle + v.y * scale * vertical, v.z * scale };
}

Spatial::Position onPlane (const View& view, Point cursor, Position anchor)
{
    const auto p = view.onHorizontalPlane (cursor, anchor);
    auto result = Spatial::fromCartesian ({ p.x, (p.y - middle) / vertical, p.z });
    const auto radius = std::clamp (result.distance, .25f, 1.f);
    result.distance = radius / (reach - radius);
    return result;
}

std::array<Point, 2> pairAt (const View& view, const Settings& s, Spatial::Position p)
{
    const auto pair = Spatial::sources (s, p);
    return { view.project (inRoom (pair[0])), view.project (inRoom (pair[1])) };
}

struct Stereo
{
    std::array<Point, 2> sources, labels;
};

Stereo stereo (const View& view, const Settings& s, Spatial::Position p, Point centre)
{
    // Let small widths collapse to a single point while retaining two grab targets.
    const auto pair = pairAt (view, s, p);
    auto labels = pair;
    auto span = pair[1] - pair[0];
    if (span.getDistanceFromOrigin() < .1f)
    {
        auto unfolded = s;
        unfolded.width = 24;
        auto expanded = pairAt (view, unfolded, p);
        span = expanded[1] - expanded[0];
    }
    const auto length = span.getDistanceFromOrigin();
    const auto unit = length > .1f ? span / length : Point (1, 0);
    for (size_t i : { 0u, 1u })
    {
        const auto outward = i == 0 ? -unit : unit;
        const auto offset = pair[i] - centre;
        const float separation = offset.x * outward.x + offset.y * outward.y;
        labels[i] += outward * std::max (16.f, 24.f - separation);
    }
    return { pair, labels };
}

juce::Rectangle<float> dot (Point p, float diameter)
{
    return juce::Rectangle<float> (diameter, diameter).withCentre (p);
}

constexpr float arrowRadius = .46f;

bool hitsListener (Point cursor, const View& view, const Settings& s)
{
    const juce::Line<float> arrow (view.project (SpatialRoom::seat), view.bearing (s.yaw, arrowRadius));
    return view.fieldBounds().toFloat().contains (cursor)
        && (cursor.getDistanceFrom (arrow.getStart()) <= 19 || cursor.getDistanceFrom (arrow.findNearestPointTo (cursor)) <= 8);
}

float draggedElevation (float start, float dy, const View& view)
{
    return std::clamp (start - dy * 270.f / static_cast<float> (view.fieldBounds().getHeight()), -90.f, 90.f);
}

void drawPath (juce::Graphics& g, const View& view, const Style& style, const Settings& s, double seconds)
{
    const auto custom = s.motion == Spatial::Motion::custom;
    const auto point = [&] (double t) { return view.project (inRoom (Spatial::at (s, t))); };
    const auto steps = custom ? s.pathSize * 8 : 96;
    juce::Path path;
    path.startNewSubPath (point (0));
    for (int i = 1; i <= steps; ++i)
        path.lineTo (point (s.period * static_cast<double> (i) / steps));
    g.setColour (style.well.withAlpha (.75f));
    g.strokePath (path, juce::PathStrokeType (4, juce::PathStrokeType::curved));
    g.setColour (style.hold.withAlpha (.59f));
    g.strokePath (path, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved));

    // Sample the playback clock so pauses and seeks move the trail with the sound.
    auto end = point (seconds);
    for (int i = 1; i <= 24; ++i)
    {
        const auto previous = point (seconds - i * static_cast<double> (s.period) / 144);
        const float weight = 1.f - static_cast<float> (i) / 24;
        g.setColour (style.hold.interpolatedWith (style.ink, weight).withAlpha (weight));
        g.drawLine ({ previous, end }, 1.6f + 2.6f * weight);
        end = previous;
    }
    if (custom)
        for (int i = 0; i < s.pathSize; ++i)
        {
            const auto node = dot (view.project (inRoom (s.path[static_cast<size_t> (i)])), 8);
            g.setColour (i == 0 ? style.hold : style.well);
            g.fillEllipse (node);
            g.setColour (i == 0 ? style.ink : style.hold);
            g.drawEllipse (node, 1.4f);
        }
}

void drawPair (juce::Graphics& g, const View& view, const Style& style, const Settings& s,
               Spatial::Position p, Point centre)
{
    const auto [sources, labels] = stereo (view, s, p, centre);
    g.setFont (style.font);
    for (size_t i : { 0u, 1u })
    {
        const auto colour = i == 0 ? style.height : style.bed;
        g.setColour (colour.withAlpha (.80f));
        g.drawLine ({ centre, sources[i] }, 1.6f);
        g.drawLine ({ sources[i], labels[i] });
        g.setColour (style.well);
        g.fillEllipse (dot (sources[i], 11));
        g.setColour (colour);
        g.fillEllipse (dot (sources[i], 8));
        const auto badge = dot (labels[i], 19);
        g.setColour (style.well.interpolatedWith (colour, .12f));
        g.fillEllipse (badge);
        g.setColour (colour);
        g.drawEllipse (badge, 1.5f);
        g.drawText (i == 0 ? "L" : "R", badge, juce::Justification::centred);
    }
}
}

void ListenerOverlay::draw (juce::Graphics& g, const View& view, const Style& style, const Settings& s) const
{
    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (view.fieldBounds());
    const auto head = view.project (SpatialRoom::seat);
    const auto tip = view.bearing (s.yaw, arrowRadius);
    const auto accent = style.bed.interpolatedWith (style.ink, .35f);

    juce::Path wedge;
    wedge.startNewSubPath (head);
    for (int i = -24; i <= 24; i += 4)
        wedge.lineTo (view.bearing (s.yaw + static_cast<float> (i), SpatialRoom::compassRadius));
    wedge.closeSubPath();
    g.setColour (accent.withAlpha (.17f));
    g.fillPath (wedge);
    const juce::Line<float> arrow (head, tip);
    if (arrow.getLength() > 17.f)
    {
        const auto shaft = arrow.withShortenedStart (17);
        const auto size = std::min (1.f, shaft.getLength() / 14.f);
        g.setColour (style.well);
        g.drawArrow (shaft, 4 * size, 15 * size, 14 * size);
        g.setColour (accent);
        g.drawArrow (shaft, 2 * size, 11 * size, 11 * size);
    }

    // Trace elevation separately so a vertical look retains its horizontal bearing.
    const auto v = Spatial::toCartesian ({ s.yaw, s.pitch, arrowRadius });
    const auto gaze = view.project ({ v.x, SpatialRoom::floorY + v.y, v.z });
    if (gaze.getDistanceFrom (tip) > 5)
    {
        g.setColour (style.height);
        g.drawLine ({ tip, gaze }, 1.4f);
        g.fillEllipse (dot (gaze, 6));
    }
}

bool ListenerOverlay::mouseDown (Point cursor, const View& view, const Settings& s)
{
    if (! hitsListener (cursor, view, s)) return false;
    downY = cursor.y;
    startPitch = s.pitch;
    return true;
}

void ListenerOverlay::mouseDrag (Point cursor, const juce::ModifierKeys& mods, const View& view, Settings& s)
{
    if (mods.isShiftDown())
        s.pitch = draggedElevation (startPitch, cursor.y - downY, view);
    else if (cursor.getDistanceFrom (view.project (SpatialRoom::seat)) > 3)
        s.yaw = view.listenerYaw (cursor);
}

bool ListenerOverlay::mouseDoubleClick (Point cursor, const View& view, Settings& s)
{
    if (! hitsListener (cursor, view, s)) return false;
    s.yaw = s.pitch = 0;
    return true;
}

void SpatialSourceOverlay::draw (juce::Graphics& g, const View& view, const Style& style,
                                 const Settings& s, double seconds, bool drawing) const
{
    if (! Spatial::movable (s.mode)) return;
    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (view.fieldBounds());
    const auto p = Spatial::at (s, seconds);
    const auto world = inRoom (p);
    const auto centre = view.project (world);
    const auto foot = view.project ({ world.x, SpatialRoom::floorY, world.z });
    g.setColour (style.hold.withAlpha (.45f));
    g.drawLine ({ view.project (SpatialRoom::seat), foot });
    g.drawEllipse (dot (foot, 7), 1.2f);
    g.drawLine ({ foot, centre }, 1.3f);
    if (s.motion != Spatial::Motion::still && (s.motion != Spatial::Motion::custom || s.pathSize > 1))
        drawPath (g, view, style, s, seconds);
    if (s.mode == Spatial::Mode::pair)
        drawPair (g, view, style, s, p, centre);

    const auto accent = drawing ? style.ink : style.hold;
    g.setColour (style.well);
    g.fillEllipse (dot (centre, 21));
    g.setColour (accent);
    g.drawEllipse (dot (centre, 20), 1.8f);
    g.fillEllipse (dot (centre, 12));
}

bool SpatialSourceOverlay::mouseDown (Point cursor, const juce::ModifierKeys&, const View& view,
                                      Settings& s, double seconds, bool drawing)
{
    grabbed = Handle::none;
    if (! Spatial::movable (s.mode) || ! view.fieldBounds().toFloat().contains (cursor)) return false;
    down = cursor;
    if (drawing)
    {
        grabbed = Handle::stroke;
        stroke.clear();
        stroke.startNewSubPath (cursor);
        return true;
    }

    const auto current = Spatial::at (s, seconds);
    const auto centre = view.project (inRoom (current));
    start = current;
    if (cursor.getDistanceFrom (centre) < 14) grabbed = Handle::centre;
    if (s.mode == Spatial::Mode::pair)
    {
        const auto [pair, labels] = stereo (view, s, current, centre);
        startWidth = s.width;
        for (size_t i : { 0u, 1u })
            if (cursor.getDistanceFrom (labels[i]) < 12
                || (cursor.getDistanceFrom (centre) > 11 && cursor.getDistanceFrom (pair[i]) < 9))
            {
                grabbed = i == 0 ? Handle::left : Handle::right;
                return true;
            }
    }
    // Knots remain editable even when the playhead is parked on one.
    if (s.motion == Spatial::Motion::custom)
    {
        float nearest = 8;
        for (int i = 0; i < s.pathSize; ++i)
        {
            const auto index = static_cast<size_t> (i);
            const auto distance = cursor.getDistanceFrom (view.project (inRoom (s.path[index])));
            if (distance >= nearest) continue;
            nearest = distance;
            grabbed = Handle::knot;
            knot = index;
            start = s.path[index];
        }
    }
    return grabbed != Handle::none;
}

bool SpatialSourceOverlay::mouseDrag (Point cursor, const juce::ModifierKeys& mods, const View& view, Settings& s)
{
    if (grabbed == Handle::none || ! Spatial::movable (s.mode)) return false;
    const auto delta = cursor - down;
    if (grabbed == Handle::stroke)
    {
        if (cursor.getDistanceFrom (stroke.getCurrentPosition()) < 3) return true;
        stroke.lineTo (cursor);
        const auto length = stroke.getLength();
        s.motion = Spatial::Motion::custom;
        s.pathSize = std::clamp (1 + juce::roundToInt (length / 20.f), 2, static_cast<int> (s.path.size()));
        for (int i = 0; i < s.pathSize; ++i)
        {
            const auto t = static_cast<float> (i) / static_cast<float> (s.pathSize - 1);
            s.path[static_cast<size_t> (i)] = onPlane (view, stroke.getPointAlongPath (t * length), origin);
        }
        return true;
    }
    if (grabbed == Handle::left || grabbed == Handle::right)
    {
        // Follow the projected stereo arc, including when the camera looks backwards.
        const auto side = grabbed == Handle::left ? 0u : 1u;
        auto pair = s;
        pair.width = startWidth;
        const auto target = pairAt (view, pair, start)[side] + delta;
        auto closest = delta.getDistanceSquaredFromOrigin();
        s.width = startWidth;
        pair.width = 0;
        auto previous = pairAt (view, pair, start)[side];
        constexpr float step = 3;
        for (pair.width = step; pair.width <= 180; pair.width += step)
        {
            const auto end = pairAt (view, pair, start)[side];
            const juce::Line<float> segment (previous, end);
            const auto t = segment.findNearestProportionalPositionTo (target);
            const auto error = segment.getPointAlongLineProportionally (t).getDistanceSquaredFrom (target);
            previous = end;
            if (error >= closest) continue;
            s.width = pair.width - (1 - t) * step;
            closest = error;
        }
        return true;
    }
    auto position = start;
    if (mods.isShiftDown())
        position.elevation = draggedElevation (start.elevation, delta.y, view);
    else
    {
        const auto anchor = inRoom (start);
        position = onPlane (view, view.project (anchor) + delta, anchor);
    }
    if (grabbed == Handle::knot)
        s.path[knot] = position;
    else
    {
        s.motion = Spatial::Motion::still;
        s.centre = position;
    }
    return true;
}

bool SpatialSourceOverlay::mouseDoubleClick (Point cursor, const View& view, Settings& s, double seconds)
{
    if (! mouseDown (cursor, {}, view, s, seconds, false)) return false;
    if (grabbed == Handle::left || grabbed == Handle::right)
        s.width = Settings {}.width;
    else
    {
        s.motion = Spatial::Motion::still;
        s.centre = {};
        if (s.mode == Spatial::Mode::pair) s.rotation = 0;
    }
    grabbed = Handle::none;
    return true;
}
