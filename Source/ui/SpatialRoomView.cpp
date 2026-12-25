#include "SpatialRoomView.h"
#include "JuceSkinAdapter.h"

#include <algorithm>
#include <cmath>

namespace SpatialRoom
{
Style mixerStyle (const JuceSkinAdapter& skin, const juce::Component& mixer, juce::TextButton& button)
{
    constexpr auto target = SkinRenderTarget::channelMixer;
    const auto token = [&] (const char* id, juce::Colour fallback)
    {
        return skin.colourTokenFor (mixer, target, id, fallback);
    };
    const auto name = skin.slotTextStyleFor (mixer, target, "strip.name", {});
    const auto gain = skin.slotTextStyleFor (mixer, target, "strip.gain", {});
    const auto peak = skin.slotTextStyleFor (mixer, target, "strip.peak", {});
    const auto action = skin.textStyleFor (button, SkinRenderTarget::textButton, {});
    Style style;
    style.ink = name ? name->colour : mixer.findColour (juce::Label::textColourId);
    style.muted = peak ? peak->colour : style.ink.withMultipliedAlpha (.72f);
    style.font = action ? action->font : button.getLookAndFeel().getTextButtonFont (button, button.getHeight());
    style.heading = style.title = name ? name->font : style.font;
    style.gain = gain ? gain->font : style.font;
    style.peak = peak ? peak->font : style.font;
    const bool light = style.ink.getPerceivedBrightness() < .5f;
    style.well = token (light ? "colors.listening.strip.display" : "colors.studio.strip.display",
                        token ("colors.console.ledWell", mixer.findColour (juce::ResizableWindow::backgroundColourId)));
    style.surface = token (light ? "colors.listening.strip.surface" : "colors.studio.strip.surface",
                           style.well.interpolatedWith (style.ink, .06f));
    style.bed = token (light ? "colors.console.eqLightPeak2" : "colors.console.ledNominal", style.ink);
    style.height = token (light ? "colors.console.eqLightPeak3" : "colors.console.meterHeight", style.ink);
    style.bass = token (light ? "colors.console.eqLightPeak1" : "colors.console.ledWarn", style.ink);
    style.hold = token (light ? "colors.listening.noticeAlert" : "colors.console.ledHold", style.bass);
    style.clip = token (light ? "colors.console.eqLightLowShelf" : "colors.console.ledClip", style.bass);
    return style;
}

namespace
{
using Point = juce::Point<float>;
using Rect = juce::Rectangle<float>;
constexpr float listenerDiameter = 32.f;

juce::Path polygon (const View& view, std::initializer_list<Position> vertices)
{
    juce::Path path;
    auto it = vertices.begin();
    path.startNewSubPath (view.project (*it++));
    while (it != vertices.end()) path.lineTo (view.project (*it++));
    path.closeSubPath();
    return path;
}

juce::Path ring (const View& view, Position p, float radius, Position u = { 1, 0, 0 }, Position v = { 0, 0, 1 })
{
    juce::Path path;
    for (int i = 0; i < 72; ++i)
    {
        const auto a = static_cast<float> (i) * juce::MathConstants<float>::twoPi / 72;
        const auto x = radius * std::sin (a), y = radius * std::cos (a);
        const auto point = view.project ({ p.x + x * u.x + y * v.x,
                                           p.y + x * u.y + y * v.y,
                                           p.z + x * u.z + y * v.z });
        if (i == 0) path.startNewSubPath (point);
        else path.lineTo (point);
    }
    path.closeSubPath();
    return path;
}

juce::Path outline (const View& view, Deck deck)
{
    const auto [x, y, z, cut] = deck;
    return polygon (view, {{-x+cut,y,-z}, {x-cut,y,-z}, {x,y,-z+cut}, {x,y,z-cut},
                          {x-cut,y,z}, {-x+cut,y,z}, {-x,y,z-cut}, {-x,y,-z+cut}});
}

void drawDeck (juce::Graphics& g, const View& view, Deck deck, juce::Colour colour)
{
    const bool upper = deck.y > 0;
    const auto edge = outline (view, deck);
    const auto x = deck.x, y = deck.y, z = deck.z;
    g.setColour (colour.withAlpha (upper ? 0.068f : 0.045f));
    g.fillPath (edge);
    g.setColour (colour.withAlpha (upper ? 0.49f : 0.34f));
    g.strokePath (edge, juce::PathStrokeType (1.15f));
    {
        juce::Graphics::ScopedSaveState grid (g);
        g.reduceClipRegion (edge);
        const auto divisions = upper ? 4 : 8;
        for (int i = 1; i < divisions; ++i)
        {
            const float t = 2.0f * static_cast<float> (i) / static_cast<float> (divisions) - 1.0f;
            g.setColour (colour.withAlpha (i == divisions / 2 ? 0.23f : 0.13f));
            g.drawLine ({ view.project ({ x*t, y, -z }), view.project ({ x*t, y, z }) }, 0.85f);
            g.drawLine ({ view.project ({ -x, y, z*t }), view.project ({ x, y, z*t }) }, 0.85f);
        }
    }
}

void drawListener (juce::Graphics& g, const View& view, const Style& style, bool interactive)
{
    const auto basePoint = view.reference();
    g.setColour (style.bed.withAlpha (0.17f));
    for (float radius : { compassRadius, 0.86f })
        g.strokePath (ring (view, basePoint, radius), juce::PathStrokeType (1.0f));
    if (interactive)
    {
        // Keep the front reference on the compass plane behind moving sources.
        for (int i = 0; i < 12; ++i)
        {
            const auto yaw = 30.f * static_cast<float> (i);
            g.setColour (style.ink.withAlpha (i % 3 == 0 ? .70f : .35f));
            g.drawLine ({ view.bearing (yaw, compassRadius), view.bearing (yaw, i % 3 == 0 ? .59f : .56f) }, 1.4f);
        }
        const auto front = Rect (16, 16).withCentre (view.bearing (0, .70f));
        if (front.getCentre().getDistanceFrom (view.project (basePoint)) < 42) return;
        g.setColour (style.well.withAlpha (.87f));
        g.fillEllipse (front);
        g.setFont (style.font);
        g.setColour (style.ink);
        g.drawText ("F", front, juce::Justification::centred);
        return;
    }
    const auto base = ring (view, basePoint, 0.16f);
    g.setColour (style.well);
    g.fillPath (base);
    g.setColour (style.ink.withAlpha (0.6f));
    g.strokePath (base, juce::PathStrokeType (1.4f));
    g.setColour (style.ink);
    const auto y = basePoint.y;
    g.fillPath (polygon (view, {{0,y,-.12f}, {.075f,y,.083f}, {0,y,.047f}, {-.075f,y,.083f}}));
}

void drawHeadphones (juce::Graphics& g, const View& view, const Style& style)
{
    const auto head = view.project (view.reference());
    const auto disc = Rect (listenerDiameter, listenerDiameter).withCentre (head);
    g.setColour (style.well.interpolatedWith (style.bed, .08f));
    g.fillEllipse (disc);
    g.setColour (style.bed.interpolatedWith (style.ink, .35f));
    g.drawEllipse (disc, 1.6f);
    juce::Path band;
    band.addCentredArc (head.x, head.y, 7.5f, 7.5f, 0, -juce::MathConstants<float>::halfPi,
                        juce::MathConstants<float>::halfPi, true);
    g.setColour (style.ink);
    g.strokePath (band, juce::PathStrokeType (1.8f));
    for (auto side : { -1.f, 1.f })
        g.fillRoundedRectangle (Rect (4, 8).withCentre (head.translated (side * 6.5f, 3)), 1.5f);
}

constexpr Deck roomFloor { floorDeck.x, floorY, floorDeck.z, 0 };
constexpr Deck roomCeiling { floorDeck.x, ceilingY, floorDeck.z, 0 };
constexpr Deck pannerPlane { floorDeck.x, listener.y, floorDeck.z, 0 };

void drawVolume (juce::Graphics& g, const View& view, const Style& style)
{
    g.setColour (style.height.withAlpha (.20f));
    g.strokePath (outline (view, roomCeiling), juce::PathStrokeType (1.0f));
    g.setColour (style.height.withAlpha (.15f));
    for (float x : { 0.f, 1.f })
        for (float y : { 0.f, 1.f })
            g.drawLine ({ view.project (objectPosition (x, y, 1)), view.project (objectPosition (x, y, -1)) });
}

float normalise (float db)
{
    return juce::jlimit (0.0f, 1.0f, (db + 60) / 60);
}

std::array<Point, 8> cabinetCorners (const View& view, const Cabinet& box)
{
    const auto size = box.halfSize;
    const auto project = [&] (float x, float y, float z)
    {
        return view.project (box.point (x * size.x, y * size.y, z * size.z));
    };
    // Both planes start at bottom left. The narrower rear shows orientation in plan view.
    return { project (-1, -1, 1), project (1, -1, 1), project (1, 1, 1), project (-1, 1, 1),
             project (-.76f, -.87f, -1), project (.76f, -.87f, -1),
             project (.76f, .87f, -1), project (-.76f, .87f, -1) };
}

Rect cornerBounds (const std::array<Point, 8>& corners)
{
    return Rect::findAreaContainingPoints (corners.data(), static_cast<int> (corners.size()));
}
}

juce::Colour View::PlacedSpeaker::tint (const Style& style) const
{
    if (speaker.selected) return style.hold;
    const auto kind = speaker.cabinet.kind;
    return kind == Cabinet::Kind::height ? style.height : kind == Cabinet::Kind::sub ? style.bass : style.bed;
}

int View::speakerAt (Point cursor) const
{
    for (const auto& s : speakers)
        if (s.tag.contains (cursor)) return static_cast<int> (s.channel);
    for (auto it = speakers.rbegin(); it != speakers.rend(); ++it)
        if (it->box.expanded (4).contains (cursor)) return static_cast<int> (it->channel);
    return -1;
}

void View::PlacedSpeaker::drawCabinet (juce::Graphics& g, const View& view, const Style& style, Level reading) const
{
    const auto& boxShape = speaker.cabinet;
    const auto size = boxShape.halfSize;
    const bool sub = boxShape.kind == Cabinet::Kind::sub;
    const auto colour = reading.signal (tint (style), style);
    const float level = normalise (reading.db);
    const auto line = colour.withAlpha (.48f + .52f * level);
    const auto edge = colour.withAlpha (.39f + .22f * level);
    const auto& [a, b, c, d, e, f, j, k] = corners;

    // A side starts with its front edge. Only visible sides carry a bright rim.
    enum class Face { side, front, back };
    const auto panel = [&] (Point p, Point q, Point r, Point t, Face face)
    {
        if ((q.x - p.x) * (r.y - p.y) >= (q.y - p.y) * (r.x - p.x)) return false;
        juce::Path path;
        path.startNewSubPath (p);
        path.lineTo (q);
        path.lineTo (r);
        path.lineTo (t);
        path.closeSubPath();
        const bool front = face == Face::front;
        const auto rounded = path.createPathWithRoundedCorners (front ? 3.0f : 1.6f);
        g.setColour (style.well.interpolatedWith (colour, front ? .10f + .14f * level : .045f + .06f * level));
        g.fillPath (rounded);
        g.setColour (front ? line : edge);
        g.strokePath (rounded, juce::PathStrokeType (front ? 1.45f : 1.05f, juce::PathStrokeType::curved));
        if (face == Face::side)
        {
            g.setColour (line);
            g.drawLine ({ p, q }, 1.6f);
        }
        return true;
    };
    panel (a, d, k, e, Face::side);
    panel (c, b, f, j, Face::side);
    panel (d, c, j, k, Face::side);
    panel (b, a, e, f, Face::side);
    panel (f, e, k, j, Face::back);
    if (! panel (a, b, c, d, Face::front)) return;

    const float radius = size.x * (sub ? .60f : .55f);
    const auto ringCentre = boxShape.point (0, sub ? 0.0f : -.27f * size.y, size.z);
    g.setColour (line);
    g.strokePath (ring (view, ringCentre, radius, boxShape.right, boxShape.up), juce::PathStrokeType (1.35f));
    if (! sub)
        g.fillEllipse (Rect (3, 3).withCentre (view.project (boxShape.point (0, .46f * size.y, size.z))));
}

void View::placeLabels()
{
    const auto area = bounds.toFloat().reduced (10);
    if (speakers.size() == 2)
    {
        // Anchor by channel even as the cabinets exchange depth during an orbit.
        if (usesSideColumns (mode, speakers.size()))
        {
            const auto width = bounds.toFloat().getX() + meterInset - area.getX();
            for (auto& s : speakers)
            {
                const auto x = s.channel == 0 ? area.getX() : area.getRight() - width;
                const float baseline = s.box.getCentreY() - 14.5f;
                float y = baseline;
                // Both cabinets can pass behind either meter when the camera orbits.
                for (const auto& cabinet : speakers)
                {
                    const auto gap = std::max (cabinet.box.getX() - (x + width), x - cabinet.box.getRight());
                    const auto t = std::clamp (1.f - gap / 64.f, 0.f, 1.f);
                    y = std::min (y, std::lerp (baseline, cabinet.box.getY() - 36.f, t * t * (3 - 2 * t)));
                }
                s.tag = Rect (x, std::clamp (y, area.getY(), area.getBottom() - 29.f), width, 29);
            }
            return;
        }
        const auto width = juce::GlyphArrangement::getStringWidth (font, juce::String::fromUTF8 ("R  +180.0°")) + 64.f;
        const auto centreX = [&] (const PlacedSpeaker& s)
        {
            return std::clamp (s.box.getCentreX(), area.getX() + width * .5f, area.getRight() - width * .5f);
        };
        // Lift one tag progressively before their horizontal spans meet. A common
        // baseline avoids flipping between the sides and top of a cabinet.
        const auto separation = std::abs (centreX (speakers[0]) - centreX (speakers[1]));
        const auto t = std::clamp ((width + 8.f - separation) / 64.f + 1.f, 0.f, 1.f);
        const auto lift = 36.f * t * t * (3.f - 2.f * t);
        const auto top = std::min ({ speakers[0].box.getY(), speakers[1].box.getY(), project (seat).y - 19.f });
        const auto row = std::max (area.getY() + lift, top - 40.f);
        for (auto& s : speakers)
            s.tag = Rect (centreX (s) - width * .5f, row - (s.channel == 0 ? lift : 0.f), width, 29.f);
        return;
    }
    // Keep the listening area clear. When a turn crowds one side, move the
    // innermost labels to the opposite edge before stacking each column.
    std::vector<PlacedSpeaker*> visible;
    visible.reserve (speakers.size());
    for (auto& s : speakers)
        if (bounds.toFloat().intersects (s.box)) visible.push_back (&s);

    constexpr float height = 29.f, gap = 6.f;
    const int count = static_cast<int> (visible.size());
    const int capacity = std::max ((count + 1) / 2, static_cast<int> ((area.getHeight() + gap) / (height + gap)));
    const auto byX = [] (const PlacedSpeaker* s) { return s->box.getCentreX(); };
    std::ranges::sort (visible, {}, byX);
    const int onLeft = static_cast<int> (std::ranges::lower_bound (visible, area.getCentreX(), {}, byX) - visible.begin());
    const auto split = static_cast<size_t> (std::clamp (onLeft, count - capacity, capacity));
    const auto stack = [&] (std::span<PlacedSpeaker*> column, float x)
    {
        std::ranges::sort (column, {}, [] (const PlacedSpeaker* s) { return s->box.getCentreY(); });
        auto bottom = area.getBottom();
        for (auto it = column.rbegin(); it != column.rend(); ++it)
        {
            auto& s = **it;
            s.tag = Rect (x, std::min (s.box.getCentreY() - height * .5f, bottom - height), meterInset - 10, height);
            bottom = s.tag.getY() - gap;
        }
        auto top = area.getY();
        for (auto* s : column)
        {
            s->tag.setY (std::max (s->tag.getY(), top));
            top = s->tag.getBottom() + gap;
        }
    };
    stack (std::span (visible).first (split), area.getX());
    stack (std::span (visible).subspan (split), bounds.toFloat().getRight() - meterInset);
}

Position View::viewPoint (Position p) const
{
    rotation.apply (p.x, p.y, p.z);
    return p;
}

float View::depth (Position p) const { return viewPoint (p).z; }

juce::Point<float> View::project (Position world) const
{
    const auto v = viewPoint (world);
    return centre + juce::Point<float> { v.x, -v.y } * (scale / (1.0f - v.z / focalLength));
}

juce::Point<float> View::bearing (float yawDegrees, float radius) const
{
    const auto p = Point().getPointOnCircumference (radius, juce::degreesToRadians (yawDegrees));
    return project ({ p.x, reference().y, p.y });
}

float View::listenerYaw (Point cursor) const
{
    const auto origin = reference();
    auto offset = cursor - project (origin);
    // Perspective scales both coordinates of a ray from the seat equally
    // after foreshortening its depth axis. Undo only that axis for the angle.
    const auto distance = 1 - depth (origin) / focalLength;
    const auto tilt = planeTilt (origin.y) / distance;
    // When the projected radius is below one pixel, drag in plan coordinates.
    if (std::abs (tilt) * compassRadius * scale / distance >= 1.f)
        offset.y /= tilt;
    return juce::radiansToDegrees (Point().getAngleToPoint (offset.transformedBy (rotation.yaw.inverted())));
}

View::View (juce::Rectangle<int> area, PlotCamera pose, const juce::Font& face, std::span<const Speaker> inputs, Mode next)
    : bounds (area), overlay (area), rotation (pose), camera (pose), font (face), mode (next)
{
    auto extent = outline (*this, mode == Mode::panner ? pannerPlane : floorDeck).getBounds();
    for (const auto& input : inputs)
    {
        if (input.cabinet.kind == Cabinet::Kind::height)
        {
            heights = true;
            overhead.x = std::max (overhead.x, std::abs (input.cabinet.centre.x));
            overhead.z = std::max (overhead.z, std::abs (input.cabinet.centre.z));
        }
        extent = extent.getUnion (cornerBounds (cabinetCorners (*this, input.cabinet)));
    }
    if (heights) extent = extent.getUnion (outline (*this, overhead).getBounds());
    const auto region = area.toFloat();
    auto content = region.reduced (region.getWidth() * .09f, region.getHeight() * .065f);
    if (mode == Mode::panner)
    {
        // Source motion is a unit sphere about the listener. Fit its perspective
        // silhouette so changing elevation never shifts the camera during a drag.
        const auto eye = viewPoint (listener);
        const float distance = focalLength - eye.z;
        const float tangentSquared = distance * distance - 1.f;
        const float factor = focalLength / tangentSquared;
        const Point origin { eye.x * distance * factor, -eye.y * distance * factor };
        const float width = 2.f * factor * std::sqrt (tangentSquared + eye.x * eye.x);
        const float height = 2.f * factor * std::sqrt (tangentSquared + eye.y * eye.y);
        extent = extent.getUnion (Rect (width, height).withCentre (origin));
    }
    else if (mode != Mode::speakers)
    {
        extent = extent.getUnion (outline (*this, roomCeiling).getBounds());
        extent = extent.getUnion (outline (*this, roomFloor).getBounds());
    }
    if (usesSideColumns (mode, inputs.size()))
        content = content.withSizeKeepingCentre (region.getWidth() - 2 * (meterInset + 14), content.getHeight());
    scale = std::min (content.getWidth() / extent.getWidth(), content.getHeight() / extent.getHeight());
    // Magnify about the listener so a side view cannot push the controls off screen.
    const auto pivot = project (reference());
    centre = content.getCentre() - extent.getCentre() * scale;
    centre += pivot * (1.f - camera.zoom);
    scale *= camera.zoom;

    if (mode == Mode::objects) return;
    speakers.reserve (inputs.size());
    for (size_t i = 0; i < inputs.size(); ++i)
    {
        const auto& cabinet = inputs[i].cabinet;
        const auto corners = cabinetCorners (*this, cabinet);
        speakers.push_back ({ inputs[i], i, depth (cabinet.centre), corners, cornerBounds (corners), {} });
    }
    std::sort (speakers.begin(), speakers.end(), [] (const auto& a, const auto& b) { return a.depth < b.depth; });
    placeLabels();
    // Leave the grid and objects visible behind the meters. Only the actual
    // meter rectangles occlude the interactive overlays drawn afterwards.
    for (const auto& s : speakers)
        if (! s.tag.isEmpty()) overlay.subtract (s.tag.getSmallestIntegerContainer());
}

bool View::matches (juce::Rectangle<int> area, PlotCamera pose, const juce::Font& face, Mode next) const
{
    return bounds == area && camera == pose && font == face && mode == next;
}

void View::drawObjects (juce::Graphics& g, const Style& style, std::span<const ObjectAudio::Point> objects) const
{
    if (objects.empty()) return;
    struct Marker
    {
        Point origin;
        juce::Colour colour;
        uint32_t number;
        float space;
        int count = 1;
    };
    std::vector<Marker> markers;
    markers.reserve (objects.size());
    const float density = std::min (1.f, std::sqrt (12.f / static_cast<float> (objects.size())));
    for (const auto& object : objects)
    {
        const auto colour = objectColour (style, object.id);
        const auto location = objectPosition (object.x, object.y, object.z);
        const auto current = project (location);
        const Position foot { location.x, floorY, location.z };
        g.setColour (colour.withAlpha (.36f * density));
        g.drawLine ({ current, project (foot) });
        g.strokePath (ring (*this, foot, .037f), juce::PathStrokeType (1.1f));
        auto end = current;
        float opacity = .68f * density;
        for (auto it = object.trail.rbegin(); it != object.trail.rend(); ++it)
        {
            const auto start = project (objectPosition (it->x, it->y, it->z));
            g.setColour (colour.withAlpha (opacity));
            g.drawLine ({ start, end }, 1.8f);
            g.fillEllipse (Rect (3.5f, 3.5f).withCentre (start));
            end = start;
            opacity *= .72f;
        }

        // Keep the projected coordinates. Converging objects lose their numbers
        // before their markers touch; coincident positions share a count.
        float space = 16.f;
        for (auto& marker : markers)
        {
            const auto halfDistance = current.getDistanceFrom (marker.origin) * .5f;
            if (halfDistance < 3.f)
            {
                ++marker.count;
                space = 0;
                break;
            }
            space = std::min (space, halfDistance);
            marker.space = std::min (marker.space, halfDistance);
        }
        if (space > 0)
            markers.push_back ({ current, colour, object.ordinal + 1, space });
    }
    // Keep every marker on top of the trails, including when paths cross.
    g.setFont (font);
    for (const auto& marker : markers)
    {
        const bool group = marker.count > 1;
        const bool numbered = (objects.size() <= 16 || group) && marker.space >= 12.f;
        const auto size = numbered ? (marker.number >= 100 || group ? 14.f : 11.f) : 3.5f + 5.f * density;
        const float radius = std::min (size, marker.space - 1);
        const auto circle = Rect (radius * 2, radius * 2).withCentre (marker.origin);
        g.setColour (style.well.withAlpha (.91f));
        g.fillEllipse (circle.expanded (2));
        g.setColour (group ? style.ink : marker.colour);
        g.drawEllipse (circle, 1.7f);
        if (numbered)
        {
            g.setColour (style.ink);
            g.drawText (group ? juce::String::fromUTF8 ("×") + juce::String (marker.count) : juce::String (marker.number),
                        circle, juce::Justification::centred);
        }
        else
            g.fillEllipse (circle.reduced (radius * .55f));
    }
}

void View::draw (juce::Graphics& g, const Style& style, std::span<const Level> levels, bool showTruePeak,
                 std::span<const ObjectAudio::Point> objects, bool interactiveListener) const
{
    jassert (mode == Mode::objects || levels.size() == speakers.size());
    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (bounds);
    g.setColour (style.well);
    g.fillRect (bounds);
    if (mode == Mode::objects || mode == Mode::combined) drawVolume (g, *this, style);
    drawDeck (g, *this, mode == Mode::panner ? pannerPlane : mode == Mode::speakers ? floorDeck : roomFloor, style.bed);
    drawListener (g, *this, style, interactiveListener);

    if (heights && mode != Mode::objects)
    {
        for (const auto& s : speakers)
        {
            const auto& cabinet = s.speaker.cabinet;
            if (cabinet.kind != Cabinet::Kind::height) continue;
            const Position foot { cabinet.centre.x, reference().y, cabinet.centre.z };
            g.setColour (style.height.withAlpha (.35f));
            g.drawLine ({ project (cabinet.centre), project (foot) }, 1.0f);
            g.fillPath (ring (*this, foot, .033f));
        }
        drawDeck (g, *this, overhead, style.height);
    }
    if (interactiveListener && mode == Mode::speakers && speakers.size() == 2)
    {
        for (const auto& s : speakers)
        {
            const auto point = s.speaker.cabinet.centre;
            const auto foot = project ({ point.x, floorY, point.z });
            g.setColour ((s.channel == 0 ? style.height : style.bed).withAlpha (.55f));
            g.drawLine ({ project (seat), foot }, 1.4f);
        }
    }
    for (const auto& s : speakers)
    {
        if (s.tag.isEmpty()) continue;
        const auto middle = s.box.getCentre();
        g.setColour (s.tint (style).withAlpha (usesSideColumns (mode, speakers.size()) ? .35f : .55f));
        g.drawLine ({ middle, s.tag.getConstrainedPoint (middle) }, 1.0f);
    }
    for (const auto& s : speakers)
        s.drawCabinet (g, *this, style, levels[s.channel]);
    if (interactiveListener) drawHeadphones (g, *this, style);
    if (mode != Mode::speakers) drawObjects (g, style, objects);
    for (const auto& s : speakers)
    {
        const auto reading = levels[s.channel];
        auto label = s.tag;
        if (label.isEmpty()) continue;
        g.setColour (s.speaker.selected ? style.surface.interpolatedWith (style.hold, .12f) : style.surface);
        g.fillRoundedRectangle (label, 3);
        label.reduce (7, 0);
        auto track = label.removeFromBottom (7).withHeight (2.5f);
        g.setColour (style.ink.withAlpha (0.15f));
        g.fillRoundedRectangle (track, 1.25f);
        g.setColour (reading.signal (s.tint (style), style));
        g.fillRoundedRectangle (track.withWidth (track.getWidth() * normalise (reading.db)), 1.25f);
        if (showTruePeak && reading.peakDb > -60.0f)
        {
            const auto x = track.getX() + track.getWidth() * normalise (reading.peakDb);
            g.setColour (reading.peakDb > 0 ? style.clip : style.hold);
            g.fillRect (x - .75f, track.getY() - 1.0f, 1.5f, 4.5f);
        }
        g.setColour (s.tint (style));
        g.setFont (font);
        g.drawText (s.speaker.label, label, juce::Justification::centredLeft);
        g.setColour (reading.peakDb > 0 ? style.clip : style.ink);
        g.setFont (style.peak);
        g.drawText (reading.db <= -60 ? juce::String::fromUTF8 ("−∞") : juce::String (reading.db, 1),
                    label, juce::Justification::centredRight);
    }
}
}
