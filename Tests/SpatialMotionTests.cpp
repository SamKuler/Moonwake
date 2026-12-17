#include "audio/SpatialMotion.h"
#include <juce_core/juce_core.h>

#include <cmath>
#include <limits>

namespace
{
using namespace Spatial;

class SpatialMotionTests final : public juce::UnitTest
{
public:
    SpatialMotionTests() : UnitTest ("SpatialPanner motion", "SpatialPanner") {}

    void runTest() override
    {
        beginTest ("Room coordinates round-trip directions and metres");
        expectPosition (fromCartesian ({ 0, 0, -2 }), { 0, 0, 2 });
        expectPosition (fromCartesian ({ 1, 1, 0 }), { 90, 45, std::sqrt (2.0f) });
        expectPosition (fromCartesian ({ 0, 0, 0 }), { 0, 0, 0 });
        const Position rear { -124, -20, 3.2f };
        expectPosition (fromCartesian (toCartesian (rear)), rear);

        beginTest ("Rolling the pair raises the right source at 90 degrees and swaps sides at 180");
        Settings s;
        s.mode = Mode::pair;
        const auto initial = sources (s, {});
        expectPosition (initial[0], { -30, 0, 1 });
        expectPosition (initial[1], { 30, 0, 1 });
        s.rotation = 90;
        const auto vertical = sources (s, {});
        expectPosition (vertical[0], { 0, -30, 1 });
        expectPosition (vertical[1], { 0, 30, 1 });
        s.rotation = 180;
        const auto swapped = sources (s, {});
        expectPosition (swapped[0], initial[1]);
        expectPosition (swapped[1], initial[0]);

        beginTest ("Roll preserves the centre ray, distance and included angle at elevation");
        s.rotation = 50;
        const Position raised { 120, 60, 2 };
        const auto pair = sources (s, raised);
        expect (pair[0].elevation < pair[1].elevation);
        for (const auto point : pair) expectEquals (point.distance, raised.distance);
        const auto left = toCartesian (pair[0]), right = toCartesian (pair[1]);
        const auto sum = fromCartesian ({ left.x + right.x, left.y + right.y, left.z + right.z });
        expectPosition (sum, { 120, 60, 4 * std::cos (juce::MathConstants<float>::pi / 6) });
        expectWithinAbsoluteError (std::hypot (left.x - right.x, left.y - right.y, left.z - right.z), 2.0f, 0.0001f);
        s.width = 0;
        for (const auto point : sources (s, raised)) expectPosition (point, raised);

        beginTest ("Pairs centred on or spanning either pole keep a stable azimuth reference");
        s.width = 180;
        const auto wide = sources (s, { 0, 90, 1 });
        expectPosition (wide[0], { -40, 0, 1 });
        expectPosition (wide[1], { 140, 0, 1 });
        const auto below = sources (s, { 0, -90, 1 });
        expectPosition (below[0], { -140, 0, 1 });
        expectPosition (below[1], { 40, 0, 1 });
        s.rotation = 90;
        const auto poles = sources (s, { 35, 0, 3 });
        expectPosition (poles[0], { 35, -90, 3 });
        expectPosition (poles[1], { 35, 90, 3 });
        s.mode = Mode::point;
        for (const auto point : sources (s, raised)) expectPosition (point, raised);

        beginTest ("Orbit and pendulum follow playback time, including a backward seek");
        s.centre = { 160, 25, 2 };
        s.period = 5.5f;
        expectPosition (at (s, 9), s.centre);
        s.motion = Motion::orbit;
        expectPosition (at (s, 1.375 + 5500), { -110, 25, 2 });
        expectPosition (at (s, 0), s.centre);
        expectPosition (at (s, 1.375), { -110, 25, 2 });
        s.motion = Motion::pendulum;
        expectPosition (at (s, 1.375), { -140, 25, 2 });
        expectPosition (at (s, 4.125), { 100, 25, 2 });

        beginTest ("Fly-by passes from left to right close by and returns at a distance");
        s.motion = Motion::flyBy;
        s.period = 8;
        s.centre = {};
        expect (at (s, 0).azimuth < 0 && at (s, 4).azimuth > 0);
        expectPosition (at (s, 2), { 0, 0, 0.5f });
        expectPosition (at (s, 6), { 0, 0, 2 });
        expectPosition (at (s, 8 - 1.0e-6), at (s, 8 + 1.0e-6));

        beginTest ("Custom motion follows absolute 3D waypoints on the short arc and closes the loop");
        s.motion = Motion::custom;
        expectPosition (at (s, 4), s.centre);
        s.path[0] = { 170, -10, 1 };
        s.pathSize = 1;
        expectPosition (at (s, 3), s.path[0]);
        s.path[1] = { -170, 30, 3 };
        s.pathSize = 2;
        expectPosition (at (s, 2), { 180, 10, 2 });
        expectPosition (at (s, 6), { 180, 10, 2 });
        s.period = 12;
        s.path[2] = { 90, 50, 0.25f };
        s.pathSize = 3;
        expectPosition (at (s, 4), s.path[1]);
        expectPosition (at (s, 8), s.path[2]);
        expectPosition (at (s, 12), s.path[0]);
        Position before, after;
        {
            juce::UnitTestAllocationChecker allocations (*this);
            before = at (s, 11.99);
            after = at (s, 12.01);
        }
        const auto entering = s.path[0].azimuth - before.azimuth;
        const auto leaving = after.azimuth - s.path[0].azimuth;
        expect (entering > 0.01f);
        expectWithinAbsoluteError (entering, leaving, 0.002f);

        beginTest ("Motion changes preserve both sources at the current media time, including near the rear seam");
        for (float distance : { .25f, .7f, 2.14f, 4.f })
        {
            auto moving = s;
            moving.mode = Mode::pair;
            moving.motion = Motion::still;
            moving.centre = { 179.f, 44.f, distance };
            moving.width = 92.6f;
            moving.rotation = -4.3f;
            double time = 197.16;
            for (const auto next : { Motion::flyBy, Motion::orbit, Motion::pendulum, Motion::custom, Motion::still })
            {
                const auto beforePair = sources (moving, at (moving, time));
                changeMotion (moving, next, time);
                moving = sanitise (moving);
                const auto afterPair = sources (moving, at (moving, time));
                for (size_t channel : { 0u, 1u }) expectPosition (afterPair[channel], beforePair[channel]);
                time += 1.34;
                const auto p = at (moving, time);
                changePeriod (moving, moving.period * .75f, time);
                expectPosition (at (moving, time), p);
                expectPosition (at (moving, time + moving.period), p);
                if (next == Motion::still) expectPosition (at (moving, time + .5), moving.centre);
                else expect (at (moving, time + .5) != p);
                time += .5;
            }
            expect (moving.path == s.path);
        }

        beginTest ("Out-of-range edits become stable, finite settings for audio and storage");
        s.period = std::numeric_limits<float>::quiet_NaN();
        s.pathSize = 33;
        s.path.back() = { 195, 120, -2 };
        s = sanitise (s);
        expect (s == sanitise (s));
        expectEquals (s.pathSize, 32);
        expectPosition (at (s, 12 * 31.0 / 32), { -165, 90, 0.25f });
        s.pathSize = 0;
        s.centre = { -185, -120, 5 };
        s = sanitise (s);
        expectPosition (at (s, 1), { 175, -90, 4 });
        expect (s.path == Settings {}.path);
    }

private:
    void expectPosition (Position actual, Position expected)
    {
        expectWithinAbsoluteError (std::remainder (actual.azimuth - expected.azimuth, 360.0f), 0.0f, 0.0001f);
        expectWithinAbsoluteError (actual.elevation, expected.elevation, 0.0001f);
        expectWithinAbsoluteError (actual.distance, expected.distance, 0.0001f);
    }
};

SpatialMotionTests spatialMotionTests;
}
