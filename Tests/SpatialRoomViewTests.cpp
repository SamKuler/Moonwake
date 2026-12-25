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

        beginTest ("All 9.1.6 meters fit at the edges of the smallest Studio scene throughout a turn");
        for (auto mode : { Mode::speakers, Mode::combined, Mode::panner })
        {
            for (int degrees = 0; degrees < 360; degrees += 15)
            {
                const View view ({ 526, 336 }, { juce::degreesToRadians (static_cast<float> (degrees)), home.pitch, 1.f },
                                 style.font, speakers, mode);
                std::array<int, 16> reachable {};
                for (float x : { 50.f, 476.f })
                    for (int y = 0; y < 336; ++y)
                    {
                        const auto id = view.speakerAt ({ x, static_cast<float> (y) });
                        if (id >= 0) ++reachable.at (static_cast<size_t> (id));
                    }
                expect (std::ranges::all_of (reachable, [] (int pixels) { return pixels == 29; }),
                        "Missing or clipped meter at " + juce::String (degrees) + " degrees");
            }
        }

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
        expect (zoomed.containsOverlayPoint (zoomed.project (seat)));
        settings.yaw = 0;
        const auto ahead = scene (zoomed, {});
        settings.yaw = 180;
        const auto behind = scene (zoomed, {});
        expect (differs (ahead, behind, zoomed.fieldBounds()));
        expect (! differs (ahead, behind, area.withLeft (zoomed.fieldBounds().getRight())));

        beginTest ("Zoomed room spans the side columns except at the actual meter badges");
        const std::array stereoSpeakers { Speaker { directionalCabinet ({ -30, 0 }), "L" },
                                          Speaker { directionalCabinet ({ 30, 0 }), "R" } };
        const View wide ({ 704, 492 }, { -.5f, .68f, 2.5f }, style.font, stereoSpeakers, Mode::panner);
        juce::Image grid (juce::Image::ARGB, area.getWidth(), area.getHeight(), true);
        juce::Graphics gridGraphics (grid);
        wide.draw (gridGraphics, style, std::span (levels).first (2), false);
        for (const int x : { 54, 650 })
        {
            int visibleGrid = 0, protectedPixels = 0;
            for (int y = 0; y < 492; ++y)
            {
                const juce::Point<float> cursor (static_cast<float> (x), static_cast<float> (y));
                if (! wide.containsOverlayPoint (cursor))
                    ++protectedPixels;
                else if (grid.getPixelAt (x, y) != style.well)
                    ++visibleGrid;
            }
            expect (visibleGrid > 40);
            expect (protectedPixels >= 29 && protectedPixels <= 30);
        }
        expect (grid.getPixelAt (714, 250).isTransparent());

        beginTest ("Stereo meter badges clear the near cabinet on both sides of the zoomed room");
        for (const float yaw : { -1.14f, 1.14f })
        {
            const View close ({ 714, 500 }, { yaw, home.pitch, 1.91f }, style.font, stereoSpeakers, Mode::panner);
            const auto point = close.project (stereoSpeakers[yaw < 0 ? 0u : 1u].cabinet.centre);
            expect (close.fieldBounds().contains (point.roundToInt()));
            expect (close.containsOverlayPoint (point));
        }

        beginTest ("The full panner orbit remains reachable after fitting to a wide scene");
        for (auto pose : { home, PlotCamera { 1.4f, .1f, 1.f }, PlotCamera { -2.8f, -1.2f, 1.f } })
        {
            const View field ({ 862, 356 }, pose, style.font, stereoSpeakers, Mode::panner);
            const auto safe = field.fieldBounds().reduced (12);
            bool reachable = true;
            for (int altitude = -90; altitude <= 90; altitude += 5)
                for (int az = 0; az < 360; az += 10)
                {
                    const auto p = Spatial::toCartesian ({ static_cast<float> (az), static_cast<float> (altitude), 1.f });
                    const auto dot = field.project ({ p.x, listener.y + p.y, p.z });
                    reachable &= safe.contains (dot.roundToInt()) && field.containsOverlayPoint (dot);
                }
            expect (reachable, "The source must clear the scene edges and meter badges");
        }

        beginTest ("Panner dots follow the ear-level speaker bearings across camera rotations");
        SpatialSourceOverlay source;
        style.hold = juce::Colours::gold;
        Spatial::Settings scenePair;
        scenePair.mode = Spatial::Mode::pair;
        for (auto pose : { home, PlotCamera { -.6f, 1.25f, .85f }, PlotCamera { 2.8f, -.6f, 1.1f } })
        {
            const View field (area, pose, style.font, {}, Mode::panner);
            const auto centre = field.project ({ 0, listener.y, -.625f });
            const auto headPosition = field.project (listener);
            expect (listenerControl.mouseDown (headPosition, field, scenePair));
            listenerControl.mouseDrag (field.project ({ 1, listener.y, 0 }), {}, field, scenePair);
            expectWithinAbsoluteError (scenePair.yaw, 90.f, .001f);
            juce::Image image (juce::Image::ARGB, area.getWidth(), area.getHeight(), true);
            juce::Graphics g (image);
            source.draw (g, field, style, scenePair, 0, false);
            expect (image.getPixelAt (centre.roundToInt().x, centre.roundToInt().y) == style.hold);
            for (int side : { -1, 1 })
            {
                const auto cabinet = directionalCabinet ({ static_cast<float> (side * 30), 0 }).centre;
                const auto direction = field.project (cabinet) - headPosition;
                const auto mark = field.project ({ static_cast<float> (side) * .3125f, listener.y,
                                                  -.625f * std::sqrt (.75f) });
                const auto offset = mark - headPosition;
                expectWithinAbsoluteError (direction.x * offset.y - direction.y * offset.x, 0.f, .02f);
                const auto pixel = mark.roundToInt();
                expect (image.getPixelAt (pixel.x, pixel.y) == (side < 0 ? style.height : style.bed));
                auto edit = scenePair;
                expect (source.mouseDown (mark, {}, field, edit, 0, false));
                const auto target = field.project ({ static_cast<float> (side) * .625f * std::sqrt (.5f),
                                                    listener.y, -.625f * std::sqrt (.5f) });
                expect (source.mouseDrag (target, {}, field, edit));
                expectWithinAbsoluteError (edit.width, 90.f, .01f);
            }
        }

        beginTest ("Drawing and dragging preserve signed elevation, bearing and distance from the listener");
        for (auto pose : { home, PlotCamera { 2.2f, -.82f, .85f } })
        {
            const View field (area, pose, style.font, {}, Mode::panner);
            for (float sign : { -1.f, 1.f })
            {
                Spatial::Settings point;
                point.mode = Spatial::Mode::point;
                point.centre = { 0, sign * 30, 1 };
                const auto y = listener.y + sign * .3125f;
                const auto start = field.project ({ 0, y, -.625f * std::sqrt (.75f) });
                const auto end = field.project ({ .625f * std::sqrt (.75f), y, 0 });
                expect (source.mouseDown (start, {}, field, point, 0, false));
                expect (source.mouseDrag (end, {}, field, point));
                expectWithinAbsoluteError (point.centre.azimuth, 90.f, .001f);
                expectWithinAbsoluteError (point.centre.elevation, sign * 30, .001f);
                expectWithinAbsoluteError (point.centre.distance, 1.f, .001f);
            }
        }

        beginTest ("Dragging the rotated centre edits the original source without moving either speaker map");
        {
            const View field (area, home, style.font, {}, Mode::panner);
            Spatial::Settings rotated;
            rotated.mode = Spatial::Mode::soundfield;
            rotated.centre.azimuth = 90;
            const auto centre = field.project ({ .625f, listener.y, 0 });
            expectEquals (source.grabChannel (centre, field, rotated, 0, OutputLayout::fiveOne, false), 2);
            expect (source.mouseDrag (field.project ({ 0, listener.y, -.625f }), {}, field, rotated));
            const auto edited = Spatial::MotionTarget { OutputLayout::fiveOne, 2 }.read (rotated).centre;
            expectWithinAbsoluteError (edited.azimuth, -90.f, .001f);
            expectWithinAbsoluteError (edited.distance, 1.f, .001f);
            expect (rotated.physical == Spatial::SpeakerBank {} && rotated.virtualRooms == Spatial::SpeakerBank {});
        }

        beginTest ("A channel path is drawn and edited inside a moving field without changing the field path");
        {
            const View field (area, home, style.font, {}, Mode::panner);
            Spatial::Settings state;
            state.mode = Spatial::Mode::soundfield;
            state.motion = Spatial::Motion::orbit;
            state.period = 4;
            const auto initial = state;
            const Spatial::MotionTarget target { OutputLayout::fiveOne, 2 };
            const auto side = field.project ({ .625f, listener.y, 0 });
            const auto front = field.project ({ 0, listener.y, -.625f });
            expect (source.mouseDown (side, {}, field, state, 1., true, target));
            expect (source.mouseDrag (front, {}, field, state, 1.));
            auto path = target.read (state);
            expect (path.motion == Spatial::Motion::custom && path.pathSize >= 2);
            expectWithinAbsoluteError (path.path[0].azimuth, 0.f, .01f);
            if (path.pathSize > 0)
                expectWithinAbsoluteError (path.path[static_cast<size_t> (path.pathSize - 1)].azimuth, -90.f, .01f);
            expect (source.mouseDown (side, {}, field, state, 1., false, target));
            expect (source.mouseDrag (side.translated (0, -30), juce::ModifierKeys::shiftModifier, field, state, 1.));
            path = target.read (state);
            expect (path.path[0].elevation > 1.f && path.motion == Spatial::Motion::custom);
            expect (static_cast<const Spatial::Parameters&> (state) == static_cast<const Spatial::Parameters&> (initial));
            expect (initial.field (target.layout).empty());
        }

        beginTest ("Source height dragging leaves the listener untouched");
        const View panner (area, home, style.font, {}, Mode::panner);
        settings.yaw = 90;
        settings.motion = Spatial::Motion::still;
        settings.centre = {};
        const auto centre = panner.project ({ 0, listener.y, -.625f });
        expect (! listenerControl.mouseDown (centre, panner, settings));
        expect (source.mouseDown (centre, {}, panner, settings, 0, false));
        expect (source.mouseDrag (centre.translated (0, -82), shift, panner, settings));
        expectWithinAbsoluteError (settings.centre.elevation, 45.f, .001f);
        expectWithinAbsoluteError (settings.yaw, 90.f, .001f);
        expectWithinAbsoluteError (settings.pitch, 0.f, .001f);
    }
};

SpatialRoomViewTests spatialRoomViewTests;
}
