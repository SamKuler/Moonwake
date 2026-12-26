#include "SpatialSourceOverlay.h"
#include "audio/SpatialHeadphones.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
using Point = juce::Point<float>;
using Position = SpatialRoom::Position;
using SpatialRoom::Style;
using SpatialRoom::View;
using Spatial::Settings;

constexpr auto origin = SpatialRoom::listener;
constexpr float reach = 1.25f;

Position inRoom (Spatial::Position p)
{
    // Compress 0.25–4 m into radii 0.25–1, keeping the near field easy to grab.
    const auto scale = reach / (1 + p.distance);
    const auto v = Spatial::toCartesian (p);
    return { v.x * scale, origin.y + v.y * scale, v.z * scale };
}

Spatial::Position onPlane (const View& view, Point cursor, Position anchor)
{
    const auto p = view.onHorizontalPlane (cursor, anchor);
    auto result = Spatial::fromCartesian ({ p.x, p.y - origin.y, p.z });
    const auto radius = std::clamp (result.distance, .25f, 1.f);
    result.distance = radius / (reach - radius);
    return result;
}

std::array<Point, 2> pairAt (const View& view, const Spatial::Parameters& s, Spatial::Position p)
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
        Spatial::Parameters unfolded = s;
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
    const juce::Line<float> arrow (view.project (view.reference()), view.bearing (s.yaw, arrowRadius));
    return view.containsOverlayPoint (cursor)
        && (cursor.getDistanceFrom (arrow.getStart()) <= 19 || cursor.getDistanceFrom (arrow.findNearestPointTo (cursor)) <= 8);
}

float draggedElevation (float start, float dy, const View& view)
{
    return std::clamp (start - dy * 270.f / static_cast<float> (view.fieldBounds().getHeight()), -90.f, 90.f);
}

void drawPath (juce::Graphics& g, const View& view, const Style& style, const Spatial::Trajectory& s,
               double seconds, const Spatial::FieldTransform* field = nullptr)
{
    const auto custom = s.motion == Spatial::Motion::custom;
    Spatial::Trajectory loop = s;
    loop.pathEntry = -1;
    loop.phaseOffset = 0;
    const auto project = [&] (Spatial::Position p) { return view.project (inRoom (field ? field->project (p) : p)); };
    const auto point = [&] (double t) { return project (Spatial::at (loop, t)); };
    const auto steps = custom ? s.pathSize * 8 : 96;
    juce::Path path;
    path.startNewSubPath (point (0));
    for (int i = 1; i <= steps; ++i)
        path.lineTo (point (s.period * static_cast<double> (i) / steps));
    const auto& overlay = style.overlay;
    const auto pathColour = overlay.path.value_or (style.hold);
    g.setColour (style.well.withMultipliedAlpha (.75f * pathColour.getFloatAlpha()));
    g.strokePath (path, juce::PathStrokeType (overlay.pathWidth + 2.4f, juce::PathStrokeType::curved));
    g.setColour (pathColour.withMultipliedAlpha (.59f));
    g.strokePath (path, juce::PathStrokeType (overlay.pathWidth, juce::PathStrokeType::curved));

    // Sample the playback clock so pauses and seeks move the trail with the sound.
    loop = s;
    auto end = point (seconds);
    for (int i = 1; i <= 24; ++i)
    {
        const double time = seconds - i * static_cast<double> (s.period) / 144;
        if (custom && s.pathEntry >= 0 && seconds >= s.pathEntry && time < s.pathEntry) break;
        const auto previous = point (time);
        const float weight = 1.f - static_cast<float> (i) / 24;
        g.setColour (pathColour.interpolatedWith (style.ink, weight).withAlpha (weight * pathColour.getFloatAlpha()));
        g.drawLine ({ previous, end }, overlay.pathWidth + 2.6f * weight);
        end = previous;
    }
    if (custom)
        for (int i = 0; i < s.pathSize; ++i)
        {
            const auto node = dot (project (s.path[static_cast<size_t> (i)]), overlay.knotDiameter);
            const auto knot = overlay.knot.value_or (style.hold);
            g.setColour (i == 0 ? knot : style.well);
            style.fillMarker (g, node);
            g.setColour (i == 0 ? style.ink : knot);
            style.outlineMarker (g, node, 1.4f);
        }
}

void drawPair (juce::Graphics& g, const View& view, const Style& style, const Settings& s,
               Spatial::Position p, Point centre)
{
    const auto [sources, labels] = stereo (view, s, p, centre);
    // The centre is the angular bisector, not the midpoint of the projected chord.
    std::array<juce::Path, 2> arcs;
    for (auto& arc : arcs) arc.startNewSubPath (centre);
    Spatial::Parameters sample = s;
    const int segments = juce::jmax (1, static_cast<int> (std::ceil (s.width / 10.f)));
    for (int j = 1; j <= segments; ++j)
    {
        sample.width = s.width * static_cast<float> (j) / static_cast<float> (segments);
        const auto pair = pairAt (view, sample, p);
        for (size_t i : { 0u, 1u }) arcs[i].lineTo (pair[i]);
    }
    g.setFont (style.font);
    for (size_t i : { 0u, 1u })
    {
        const auto colour = i == 0 ? style.overlay.left.value_or (style.height) : style.overlay.right.value_or (style.bed);
        g.setColour (colour.withMultipliedAlpha (.80f));
        g.strokePath (arcs[i], juce::PathStrokeType (1.6f, juce::PathStrokeType::curved));
        g.drawLine ({ sources[i], labels[i] });
        g.setColour (style.well);
        style.fillMarker (g, dot (sources[i], 11));
        g.setColour (colour);
        style.fillMarker (g, dot (sources[i], 8));
        const auto badge = dot (labels[i], 19);
        g.setColour (style.well.interpolatedWith (colour, .12f));
        style.fillMarker (g, badge);
        g.setColour (colour);
        style.outlineMarker (g, badge, 1.5f);
        g.drawText (i == 0 ? "L" : "R", badge, juce::Justification::centred);
    }
}

template <typename Visit>
void visitField (const View& view, const Settings& s, double seconds, OutputLayout layout,
                 bool before, Visit visit)
{
    using Channel = juce::AudioChannelSet;
    const auto channels = toAudioChannelSet (layout);
    const Spatial::FieldTransform transform (s, seconds);
    for (int slot = 0; slot < channels.size(); ++slot)
    {
        const auto type = channels.getTypeOfChannel (slot);
        if (type == Channel::LFE) continue;
        const auto [feed, position] = Spatial::fieldSource (s, layout, slot, Spatial::speakerPosition (type), before, seconds);
        if (feed < 0) continue;
        const auto world = transform.project (position);
        visit (feed, channels.getTypeOfChannel (feed), world, view.project (inRoom (world)));
    }
}
}

void SpatialSourceOverlay::drawField (juce::Graphics& g, const View& view, const Style& style,
                                      const Settings& s, double seconds, OutputLayout layout,
                                      int selected, bool before, std::optional<Point> cursor) const
{
    juce::Graphics::ScopedSaveState state (g);
    view.clipOverlay (g);
    g.setFont (style.font);
    struct Marker
    {
        Point point;
        Spatial::Position world;
        juce::AudioChannelSet::ChannelType type;
        int index;
    };
    std::array<Marker, maximumOutputChannels> markers;
    int count = 0, hovered = -1;
    float nearest = std::numeric_limits<float>::max();
    visitField (view, s, seconds, layout, before, [&] (int index, auto type, Spatial::Position world, Point point)
    {
        markers[static_cast<size_t> (count++)] = { point, world, type, index };
        if (cursor && view.hitsMarker (*cursor, point, 14) && cursor->getDistanceFrom (point) < nearest)
        {
            hovered = index;
            nearest = cursor->getDistanceFrom (point);
        }
    });
    const auto visible = std::span (markers).first (static_cast<size_t> (count));
    for (const auto& m : visible)
    {
        if (m.index != selected) continue;
        auto anchor = inRoom (m.world);
        anchor.y = origin.y;
        g.setColour (style.overlay.active.value_or (style.hold).withMultipliedAlpha (.6f));
        g.drawLine ({ view.project (origin), view.project (anchor) });
        g.drawLine ({ view.project (anchor), m.point });
    }
    // Dense beds retain their exact projected coordinates. Reveal names on hover or selection.
    for (int layer : { 0, 1, 2 })
        for (const auto& m : visible)
        {
            const bool active = m.index == selected;
            const bool hot = m.index == hovered;
            if ((hot ? 2 : active ? 1 : 0) != layer) continue;
            const auto colour = active ? style.overlay.active.value_or (style.hold) : style.overlay.source.value_or (style.height);
            const bool tight = count > 7 || std::ranges::any_of (visible, [&] (const auto& other)
            {
                return m.index != other.index && m.point.getDistanceFrom (other.point) < 28;
            });
            if (tight && ! active && ! hot)
            {
                g.setColour (style.well);
                style.fillMarker (g, dot (m.point, 11));
                g.setColour (colour);
                style.fillMarker (g, dot (m.point, 8));
                continue;
            }
            const auto label = juce::AudioChannelSet::getAbbreviatedChannelTypeName (m.type);
            const auto area = dot (m.point, 21).expanded (static_cast<float> (label.length() - 1) * 3.f, 0);
            g.setColour (style.well.interpolatedWith (colour, .12f));
            const auto radius = 10.5f * style.markerRoundness;
            g.fillRoundedRectangle (area, radius);
            g.setColour (colour);
            g.drawRoundedRectangle (area, radius, active ? style.overlay.activeWidth : 1.2f);
            g.drawText (label, area, juce::Justification::centred);
        }
}

int SpatialSourceOverlay::grabChannel (Point cursor, const View& view, const Settings& s, double seconds,
                                       OutputLayout layout, bool before)
{
    if (! view.containsOverlayPoint (cursor)) return -1;
    float closest = std::numeric_limits<float>::max();
    int channel = -1;
    visitField (view, s, seconds, layout, before, [&] (int index, auto, Spatial::Position world, Point point)
    {
        if (! view.hitsMarker (cursor, point, 14)) return;
        const auto distance = cursor.getDistanceFrom (point);
        if (distance >= closest) return;
        closest = distance;
        start = world;
        channel = index;
    });
    if (channel >= 0)
    {
        dragTarget = { layout, channel, before };
        down = cursor;
        grabbed = Handle::channel;
    }
    return channel;
}

void ListenerOverlay::draw (juce::Graphics& g, const View& view, const Style& style, const Settings& s) const
{
    juce::Graphics::ScopedSaveState state (g);
    view.clipOverlay (g);
    const auto head = view.project (view.reference());
    const auto tip = view.bearing (s.yaw, arrowRadius);
    const auto& overlay = style.overlay;
    const auto accent = overlay.direction.value_or (style.bed.interpolatedWith (style.ink, .35f));

    juce::Path wedge;
    wedge.startNewSubPath (head);
    for (int i = -24; i <= 24; i += 4)
        wedge.lineTo (view.bearing (s.yaw + static_cast<float> (i), SpatialRoom::compassRadius));
    wedge.closeSubPath();
    g.setColour (overlay.cone.value_or (accent.withMultipliedAlpha (.17f)));
    g.fillPath (wedge);
    const juce::Line<float> arrow (head, tip);
    const auto inset = .5f * overlay.listenerDiameter + 1;
    if (arrow.getLength() > inset)
    {
        const auto shaft = arrow.withShortenedStart (inset);
        const auto size = std::min (1.f, shaft.getLength() / 14.f);
        g.setColour (style.well);
        g.drawArrow (shaft, (overlay.directionWidth + 2) * size, 15 * size, 14 * size);
        g.setColour (accent);
        g.drawArrow (shaft, overlay.directionWidth * size, 11 * size, 11 * size);
    }

    // Trace elevation separately so a vertical look retains its horizontal bearing.
    const auto v = Spatial::toCartesian ({ s.yaw, s.pitch, arrowRadius });
    const auto gaze = view.project ({ v.x, view.reference().y + v.y, v.z });
    if (gaze.getDistanceFrom (tip) > 5)
    {
        g.setColour (overlay.elevation.value_or (style.height));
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
    else if (cursor.getDistanceFrom (view.project (view.reference())) > 3)
        s.yaw = view.listenerYaw (cursor);
}

bool ListenerOverlay::mouseDoubleClick (Point cursor, const View& view, Settings& s)
{
    if (! hitsListener (cursor, view, s)) return false;
    s.yaw = s.pitch = 0;
    return true;
}

void SpatialSourceOverlay::draw (juce::Graphics& g, const View& view, const Style& style,
                                 const Settings& s, double seconds, bool drawing, Spatial::MotionTarget selected) const
{
    if (s.mode == Spatial::Mode::soundfield)
    {
        const auto track = selected.read (s);
        if (track.motion != Spatial::Motion::still && (track.motion != Spatial::Motion::custom || track.pathSize > 1))
        {
            juce::Graphics::ScopedSaveState clip (g);
            view.clipOverlay (g);
            const Spatial::FieldTransform field (s, seconds);
            drawPath (g, view, style, track, seconds, selected.channel >= 0 ? &field : nullptr);
        }
        return;
    }
    if (! Spatial::movable (s.mode)) return;
    juce::Graphics::ScopedSaveState state (g);
    view.clipOverlay (g);
    const auto p = Spatial::at (s, seconds);
    const auto world = inRoom (p);
    const auto centre = view.project (world);
    const auto foot = view.project ({ world.x, origin.y, world.z });
    g.setColour (style.grid.projection.value_or (style.overlay.source.value_or (style.hold).withMultipliedAlpha (.45f)));
    g.drawLine ({ view.project (origin), foot });
    if (foot.getDistanceFrom (centre) > 10)
    {
        g.drawEllipse (dot (foot, 7), 1.2f);
        g.drawLine ({ foot, centre }, 1.3f);
    }
    if (s.motion != Spatial::Motion::still && (s.motion != Spatial::Motion::custom || s.pathSize > 1))
        drawPath (g, view, style, s, seconds);
    if (s.mode == Spatial::Mode::pair)
        drawPair (g, view, style, s, p, centre);

    const auto accent = drawing ? style.overlay.editing.value_or (style.ink) : style.overlay.source.value_or (style.hold);
    const auto diameter = style.overlay.sourceDiameter;
    g.setColour (style.well);
    style.fillMarker (g, dot (centre, diameter + 1));
    g.setColour (accent);
    style.outlineMarker (g, dot (centre, diameter), 1.8f);
    style.fillMarker (g, dot (centre, diameter * .6f));
}

bool SpatialSourceOverlay::mouseDown (Point cursor, const juce::ModifierKeys&, const View& view,
                                      Settings& s, double seconds, bool drawing, Spatial::MotionTarget selected)
{
    grabbed = Handle::none;
    dragTarget = selected;
    if ((! Spatial::movable (s.mode) && s.mode != Spatial::Mode::soundfield) || ! view.containsOverlayPoint (cursor)) return false;
    down = cursor;
    if (drawing)
    {
        grabbed = Handle::stroke;
        strokeStart = seconds;
        stroke.clear();
        stroke.startNewSubPath (cursor);
        return true;
    }

    const auto track = selected.read (s);
    const auto current = Spatial::at (track, seconds);
    const auto centre = view.project (inRoom (current));
    start = current;
    if (Spatial::movable (s.mode) && view.hitsMarker (cursor, centre, 14)) grabbed = Handle::centre;
    if (s.mode == Spatial::Mode::pair)
    {
        const auto [pair, labels] = stereo (view, s, current, centre);
        startWidth = s.width;
        for (size_t i : { 0u, 1u })
            if (view.hitsMarker (cursor, labels[i], 12)
                || (! view.hitsMarker (cursor, centre, 11) && view.hitsMarker (cursor, pair[i], 9)))
            {
                grabbed = i == 0 ? Handle::left : Handle::right;
                return true;
            }
    }
    // Knots remain editable even when the playhead is parked on one.
    if (track.motion == Spatial::Motion::custom)
    {
        const Spatial::FieldTransform field (s, seconds);
        float nearest = std::numeric_limits<float>::max();
        for (int i = 0; i < track.pathSize; ++i)
        {
            const auto index = static_cast<size_t> (i);
            const auto world = selected.channel >= 0 ? field.project (track.path[index]) : track.path[index];
            const auto node = view.project (inRoom (world));
            if (! view.hitsMarker (cursor, node, 8)) continue;
            const auto distance = cursor.getDistanceFrom (node);
            if (distance >= nearest) continue;
            nearest = distance;
            grabbed = Handle::knot;
            knot = index;
            start = world;
        }
    }
    return grabbed != Handle::none;
}

bool SpatialSourceOverlay::mouseDrag (Point cursor, const juce::ModifierKeys& mods, const View& view, Settings& s,
                                      double seconds)
{
    if (grabbed == Handle::none || (! Spatial::movable (s.mode) && s.mode != Spatial::Mode::soundfield)) return false;
    const auto delta = cursor - down;
    if (dragTarget.channel >= 0 && s.mode != Spatial::Mode::soundfield) return false;
    const auto local = [&] (Spatial::Position world, double time)
    {
        if (dragTarget.channel < 0) return world;
        return Spatial::fromCartesian (Spatial::FieldTransform (s, time).inverse (Spatial::toCartesian (world)));
    };
    if (grabbed == Handle::stroke)
    {
        if (cursor.getDistanceFrom (stroke.getCurrentPosition()) < 3) return true;
        const auto first = stroke.isEmpty();
        auto track = dragTarget.read (s);
        if (first) Spatial::changeMotion (track, Spatial::Motion::still, strokeStart);
        stroke.lineTo (cursor);
        const auto length = stroke.getLength();
        track.pathSize = std::clamp (1 + juce::roundToInt (length / 20.f), 2, static_cast<int> (track.path.size()));
        for (int i = 0; i < track.pathSize; ++i)
        {
            const auto t = static_cast<float> (i) / static_cast<float> (track.pathSize - 1);
            const auto point = onPlane (view, stroke.getPointAlongPath (t * length), origin);
            track.path[static_cast<size_t> (i)] = local (point, strokeStart);
        }
        if (first) Spatial::changeMotion (track, Spatial::Motion::custom, strokeStart);
        dragTarget.write (s, track);
        return true;
    }
    if (grabbed == Handle::left || grabbed == Handle::right)
    {
        // Follow the projected stereo arc, including when the camera looks backwards.
        const auto side = grabbed == Handle::left ? 0u : 1u;
        Spatial::Parameters pair = s;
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
    auto track = dragTarget.read (s);
    if (grabbed == Handle::knot)
        track.path[knot] = local (position, seconds);
    else
    {
        Spatial::changeMotion (track, Spatial::Motion::still, seconds);
        track.centre = local (position, seconds);
    }
    dragTarget.write (s, track);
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
