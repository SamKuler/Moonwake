#pragma once

#include <cmath>

namespace SpatialRoom
{
// Room coordinates increase to the right, up and towards the rear. Units are schematic.
struct Position
{
    float x, y, z;
};

constexpr float floorY = -0.53f, ceilingY = 0.76f;
constexpr Position earLevelSize { 0.080f, 0.111f, 0.055f };
constexpr Position heightSize { 0.068f, 0.094f, 0.047f };
constexpr Position subSize { 0.101f, 0.093f, 0.070f };
constexpr Position listener { 0, floorY + earLevelSize.y, 0 };

struct Deck
{
    float x, y, z, cut;
};
constexpr Deck floorDeck { 1.72f, floorY, 1.10f, 0.42f };
constexpr Deck heightDeck { 0.66f, ceilingY, 0.66f, 0.0f };

// OAMD X goes left to right, Y front to rear, and Z rises from the listener's ears.
constexpr Position objectPosition (float x, float y, float z)
{
    const float span = z < 0 ? listener.y - floorY : ceilingY - listener.y;
    return { (x * 2 - 1) * floorDeck.x, listener.y + z * span, (y * 2 - 1) * floorDeck.z };
}

struct Cabinet
{
    Position centre, halfSize;
    Position right, up, front;
    enum class Kind { earLevel, height, sub };
    Kind kind;

    // Local Z is the direction of the baffle. The vertical axis tilts with the
    // cabinet, so height speakers point down without rolling onto their sides.
    static Cabinet facingListener (Position centre, Kind kind)
    {
        const auto size = kind == Kind::sub ? subSize : kind == Kind::height ? heightSize : earLevelSize;
        const float planar = std::hypot (centre.x, centre.z);
        const float vertical = kind == Kind::sub ? 0.0f : listener.y - centre.y;
        const float length = std::hypot (planar, vertical);
        const Position right { -centre.z / planar, 0, centre.x / planar };
        const Position front { -centre.x / length, vertical / length, -centre.z / length };
        const Position up { front.y * right.z, planar / length, -front.y * right.x };
        return { centre, size, right, up, front, kind };
    }

    Position point (float x, float y, float z) const
    {
        return { centre.x + x * right.x + y * up.x + z * front.x,
                 centre.y + x * right.y + y * up.y + z * front.y,
                 centre.z + x * right.z + y * up.z + z * front.z };
    }
};
}
