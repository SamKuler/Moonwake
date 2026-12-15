#pragma once

#include "SpeakerRoomGeometry.h"
#include "audio/SpatialMotion.h"
#include "skin/SpeakerMeterLayout.h"

namespace SpatialRoom
{
inline Cabinet directionalCabinet (Spatial::Position standard, bool fixedRadius = false,
                                   const Spatial::SpeakerEdit& edit = {})
{
    const auto v = Spatial::toCartesian (edit.position (standard));
    // Extend the renderer's bearing to the corresponding room surface.
    // A virtual stereo pair keeps its radius as the included angle changes.
    const float scale = fixedRadius ? 1.f
        : 1.f / std::max ({ std::abs (v.y) / (ceilingY - listener.y),
                            std::abs (v.x) / floorDeck.x, std::abs (v.z) / floorDeck.z,
                            (std::abs (v.x) + std::abs (v.z)) / (floorDeck.x + floorDeck.z - floorDeck.cut) });
    return Cabinet::facingListener ({ v.x * scale, listener.y + v.y * scale, v.z * scale },
                                    standard.elevation > 0 ? Cabinet::Kind::height : Cabinet::Kind::earLevel);
}

inline Cabinet outputCabinet (const SpeakerMeterLayout::Speaker& speaker, bool lfe)
{
    const bool elevated = speaker.bankRow == 1 && ! lfe;
    const auto kind = lfe ? Cabinet::Kind::sub : elevated ? Cabinet::Kind::height : Cabinet::Kind::earLevel;
    const auto y = lfe ? floorY + subSize.y : elevated ? ceilingY : listener.y;
    // The compact map spans the floor. Its height channels occupy the central
    // 40% of the width and 50% of the depth.
    const float x = (speaker.x - .5f) * (elevated ? 5 * heightDeck.x : 2 * floorDeck.x);
    const float z = (speaker.y - .5f) * (elevated ? 4 * heightDeck.z : 2 * floorDeck.z);
    return Cabinet::facingListener ({ x, y, z }, kind);
}
}
