#include "ui/OutputSpeakerPosition.h"
#include "ui/SpatialRoomView.h"
#include "ui/SpatialSourceOverlay.h"
#include "audio/SpatialHeadphones.h"

#include <array>

namespace
{
class SpatialRoomViewTests final : public juce::UnitTest
{
public:
    SpatialRoomViewTests() : UnitTest ("SpatialRoomView", "ui") {}

    void runTest() override
    {
        using namespace SpatialRoom;
        const juce::Rectangle<int> area (892, 492);
        Style style;
        style.well = juce::Colours::black;
        style.ink = juce::Colours::white;
        style.bed = juce::Colours::seagreen;
        style.height = juce::Colours::skyblue;
        style.bass = juce::Colours::orange;
        const auto channels = toAudioChannelSet (OutputLayout::nineOneSix).getChannelTypes();
        beginTest ("Virtual stereo cabinet bearings follow the rendered sources across the full angle range");
        Spatial::Settings fixed;
        fixed.mode = Spatial::Mode::virtualStereo;
        for (float degrees : { 0.f, 30.f, 47.5f, 90.f })
        {
            fixed.speakerAngle = degrees;
            const auto positions = Spatial::sources (fixed, {});
            for (size_t i : { 0u, 1u })
            {
                const auto p = directionalCabinet (positions[i], true).centre;
                const auto direction = Spatial::fromCartesian ({ p.x, p.y - SpatialRoom::listener.y, p.z });
                expectWithinAbsoluteError (direction.azimuth, i == 0 ? -degrees : degrees, .001f);
                expectWithinAbsoluteError (direction.elevation, 0.f, .001f);
            }
        }
        const SpeakerMeterLayout plan (channels);
        beginTest ("Stereo labels retain their channel and move continuously through a full orbit");
        for (float pitch : { -.02f, home.pitch })
        {
            std::array<Speaker, 2> pair {};
            pair[0] = { directionalCabinet ({ -90, 0 }, true), "L" };
            pair[1] = { directionalCabinet ({ 90, 0 }, true), "R" };
            std::array<juce::Point<float>, 2> last {};
            float largestStep = 0;
            bool reachable = true;
            for (int degree = 0; degree <= 360; ++degree)
            {
                const PlotCamera pose { juce::degreesToRadians (static_cast<float> (degree)), pitch, 1 };
                const View view (area, pose, style.font, pair);
                for (size_t i : { 0u, 1u })
                {
                    const auto box = view.project (pair[i].cabinet.centre);
                    auto hit = juce::Point<float> (box.x, 0);
                    while (hit.y < box.y && view.speakerAt (hit) != static_cast<int> (i)) ++hit.y;
                    reachable &= hit.y < box.y - 30;
                    while (view.speakerAt (hit.translated (-1, 0)) == static_cast<int> (i)) --hit.x;
                    if (degree != 0) largestStep = std::max (largestStep, hit.getDistanceFrom (last[i]));
                    last[i] = hit;
                }
            }
            expect (reachable, "Both badges remain selectable above their cabinets");
            expect (largestStep < 14.f, "Largest movement for a one-degree drag: " + juce::String (largestStep));
        }
        beginTest ("All directional speakers in a virtual 9.1.6 room preserve their HRTF bearing and elevation");
        for (const auto channel : channels)
        {
            if (channel == juce::AudioChannelSet::LFE) continue;
            const auto source = Spatial::speakerPosition (channel);
            const auto cabinet = directionalCabinet (source).centre;
            const auto p = Spatial::fromCartesian ({ cabinet.x, cabinet.y - SpatialRoom::listener.y, cabinet.z });
            expectWithinAbsoluteError (p.azimuth, source.azimuth, .001f);
            expectWithinAbsoluteError (p.elevation, source.elevation, .001f);
        }
        std::array<Speaker, 16> speakers;
        std::array<Level, 16> levels;
        levels.fill ({ -60, -60 });
        for (size_t i = 0; i < speakers.size(); ++i)
        {
            const auto channel = channels[static_cast<int> (i)];
            speakers[i] = { outputCabinet (plan.speakers[i], channel == juce::AudioChannelSet::LFE),
                            juce::AudioChannelSet::getAbbreviatedChannelTypeName (channel) };
        }
        auto render = [&] (const View& view, std::span<const ObjectAudio::Point> points)
        {
            juce::Image image (juce::Image::ARGB, area.getWidth(), area.getHeight(), true);
            juce::Graphics g (image);
            view.draw (g, style, levels, false, points);
            return image;
        };
        const auto differs = [] (const auto& a, const auto& b, juce::Rectangle<int> region)
        {
            for (auto y = region.getY(); y < region.getBottom(); ++y)
                for (auto x = region.getX(); x < region.getRight(); ++x)
                    if (a.getPixelAt (x, y) != b.getPixelAt (x, y)) return true;
            return false;
        };

        beginTest ("Objects and Combined share the entire stage across orbit and stereo output");
        for (const auto pose : { home, PlotCamera { 1.5f, .1f, 1 }, PlotCamera { .1f, -1.4f, 1 } })
        {
            for (auto count : { 2u, 16u })
            {
                const auto inputs = std::span (speakers).first (count);
                const View solo (area, pose, style.font, inputs, Mode::objects);
                const View both (area, pose, style.font, inputs, Mode::combined);
                for (const float x : { 0.f, 1.f })
                    for (const float y : { 0.f, 1.f })
                        for (const float z : { -1.f, 1.f })
                        {
                            const auto corner = objectPosition (x, y, z);
                            expect (area.reduced (12).contains (solo.project (corner).roundToInt()));
                            expectWithinAbsoluteError (solo.project (corner).getDistanceFrom (both.project (corner)),
                                                       0.f, .001f);
                        }
            }
        }

        beginTest ("Object trails clear on a discontinuity and channel levels affect only speaker layers");
        const View solo (area, home, style.font, speakers, Mode::objects);
        const View both (area, home, style.font, speakers, Mode::combined);
        const View bed (area, home, style.font, speakers);
        std::array<ObjectAudio::Point, 1> points {{ { 1, .6f, .3f, .62f, { { .4f, .3f, .62f } } } }};
        const auto tagged = render (solo, points);
        points[0].trail.clear();
        const auto fresh = render (solo, points);
        const auto previous = solo.project (objectPosition (.4f, .3f, .62f)).roundToInt();
        const auto marker = solo.project (objectPosition (.6f, .3f, .62f)).roundToInt();
        const auto at = [] (auto p) { return juce::Rectangle<int> (16, 16).withCentre (p); };
        expect (differs (tagged, fresh, at (previous)));
        expect (! differs (fresh, render (solo, {}), at (previous)));
        expect (differs (fresh, render (solo, {}), at (marker)));
        expect (! differs (render (bed, points), render (bed, {}), area));
        const auto quiet = render (both, points);
        expect (differs (quiet, render (both, {}), at (marker)));
        levels[0] = { -6, -3 };
        expect (differs (quiet, render (both, points), area));
        expect (! differs (fresh, render (solo, points), area));

        beginTest ("Coincident sources remain distinguishable from either single source");
        std::array pair { points[0], ObjectAudio::Point { 2, .6f, .3f, .62f, {}, 1 } };
        const auto group = render (solo, pair);
        expect (differs (group, fresh, at (marker)));
        expect (differs (group, render (solo, std::span (pair).last (1)), at (marker)));

        beginTest ("Dragging the room moves the near side with the pointer and preserves zoom");
        for (const float yaw : { 0.f, juce::MathConstants<float>::pi })
        for (const float pitch : { -.40f, .62f })
        {
            const PlotCamera start { yaw, pitch, 1.2f };
            const auto drag = dragRoom (start, 15, 15);
            const View before (area, start, style.font, {});
            const View after (area, drag, style.font, {});
            const Position nearSide { 0, floorY, std::cos (yaw) };
            const auto delta = (after.project (nearSide) - after.project (seat))
                             - (before.project (nearSide) - before.project (seat));
            expect (delta.x > 0 && delta.y > 0);
            expectEquals (drag.zoom, start.zoom);
        }

        beginTest ("Dragging the listener follows room bearings across camera rotations without editing the stereo pair");
        ListenerOverlay listenerControl;
        Spatial::Settings settings;
        settings.headphones = true;
        settings.mode = Spatial::Mode::pair;
        settings.motion = Spatial::Motion::orbit;
        settings.centre = { 33, 10, 1.25f };
        settings.rotation = 25;
        settings.pitch = 12;
        const auto original = settings;
        for (const auto pose : { home, PlotCamera { 2.5f, -.7f, 1.2f }, PlotCamera { -1.4f, 1.4f, .5f } })
        {
            const View view (area, pose, style.font, speakers, Mode::combined);
            const auto head = view.project (seat);
            const auto right = view.project ({ .75f, floorY, 0 });
            expect (! listenerControl.mouseDown (right, view, settings));
            expect (listenerControl.mouseDown (head, view, settings));
            listenerControl.mouseDrag (right, {}, view, settings);
            expectWithinAbsoluteError (settings.yaw, 90.f, .001f);
            listenerControl.mouseDrag (view.project ({ -.5f, floorY, .5f }), {}, view, settings);
            expectWithinAbsoluteError (settings.yaw, -135.f, .001f);
            listenerControl.mouseDrag (view.project ({ 0, floorY, -.75f }), {}, view, settings);
            expectWithinAbsoluteError (settings.yaw, 0.f, .001f);
            settings.yaw = 0;
            expect (settings == original);
        }

        beginTest ("Compass bearings stay on the floor and track pointer directions on both sides of the horizon");
        for (float pitch : { .06f, .03f, -.02f, -.14f, -.21f })
        {
            const View low (area, { -.08f, pitch, 1.f }, style.font, speakers);
            for (float yaw : { -120.f, -35.f, 0.f, 52.f, 90.f })
            {
                const auto point = Spatial::toCartesian ({ yaw, 0, compassRadius });
                const auto projected = low.project ({ point.x, floorY, point.z });
                expectWithinAbsoluteError (low.bearing (yaw, compassRadius).getDistanceFrom (projected), 0.f, .001f);
                expectWithinAbsoluteError (low.listenerYaw (projected), yaw, .002f);
            }
        }

        beginTest ("A subpixel floor projection retains a usable drag gesture without lifting the compass");
        const View edge (area, { 1.2f, -.08f, .4f }, style.font, speakers, Mode::combined);
        const auto seatPoint = edge.project (seat);
        expect (std::abs (edge.bearing (0, compassRadius).y - seatPoint.y) < 1.f);
        expect (listenerControl.mouseDown (seatPoint, edge, settings));
        listenerControl.mouseDrag (seatPoint.getPointOnCircumference (60.f, 1.2f + juce::degreesToRadians (-65.f)), {}, edge, settings);
        expectWithinAbsoluteError (settings.yaw, -65.f, .001f);

        beginTest ("Shift-drag adjusts only pitch and the listener resets independently of camera and motion");
        const auto head = both.project (seat);
        const auto background = both.project ({ -1, floorY, .5f });
        const juce::ModifierKeys shift (juce::ModifierKeys::shiftModifier);
        settings.yaw = -37;
        expect (listenerControl.mouseDown (head, both, settings));
        listenerControl.mouseDrag (head.translated (50, -82), shift, both, settings);
        expectWithinAbsoluteError (settings.pitch, 57.f, .001f);
        listenerControl.mouseDrag (head.translated (-20, -246), shift, both, settings);
        expectWithinAbsoluteError (settings.pitch, 90.f, .001f);
        listenerControl.mouseDrag (head.translated (70, 246), shift, both, settings);
        expectWithinAbsoluteError (settings.pitch, -90.f, .001f);
        expect (! listenerControl.mouseDoubleClick (background, both, settings));
        expectWithinAbsoluteError (settings.yaw, -37.f, .001f);
        expect (listenerControl.mouseDoubleClick (head, both, settings));
        auto reset = original;
        reset.pitch = 0;
        expect (settings == reset);

        beginTest ("The listener and passing objects both remain visible and the channel meters stay independent");
        const auto scene = [&] (const View& view, std::span<const ObjectAudio::Point> objects)
        {
            juce::Image image (juce::Image::ARGB, area.getWidth(), area.getHeight(), true);
            juce::Graphics g (image);
            view.draw (g, style, levels, false, objects, true);
            listenerControl.draw (g, view, style, settings);
            return image;
        };
        const auto forward = scene (both, {});
        settings.yaw = 90;
        const auto facingRight = scene (both, {});
        const auto tip = both.project ({ .46f, floorY, 0 }).roundToInt();
        expect (differs (forward, facingRight, at (tip)));
        points[0] = { 1, .5f, .5f, -1, {} };
        expect (differs (facingRight, scene (both, points), at (head.roundToInt())));
        const View zoomed ({ 704, 492 }, { juce::MathConstants<float>::halfPi, 0, 2.5f },
                           style.font, speakers, Mode::combined);
        settings.yaw = 0;
        const auto ahead = scene (zoomed, {});
        settings.yaw = 180;
        const auto behind = scene (zoomed, {});
        expect (! zoomed.fieldBounds().contains (zoomed.bearing (0, compassRadius).roundToInt()));
        expect (! differs (ahead, behind, area.withRight (zoomed.fieldBounds().getX())));
        expect (! differs (ahead, behind, area.withLeft (zoomed.fieldBounds().getRight())));

        beginTest ("Source height dragging leaves the listener untouched");
        SpatialSourceOverlay source;
        settings.yaw = 90;
        settings.motion = Spatial::Motion::still;
        settings.centre = {};
        const auto centre = both.project ({ 0, (ceilingY + floorY) * .5f, -.625f });
        expect (! listenerControl.mouseDown (centre, both, settings));
        expect (source.mouseDown (centre, {}, both, settings, 0, false));
        expect (source.mouseDrag (centre.translated (0, -82), shift, both, settings));
        expectWithinAbsoluteError (settings.centre.elevation, 45.f, .001f);
        expectWithinAbsoluteError (settings.yaw, 90.f, .001f);
        expectWithinAbsoluteError (settings.pitch, 0.f, .001f);
    }
};

SpatialRoomViewTests spatialRoomViewTests;
}
