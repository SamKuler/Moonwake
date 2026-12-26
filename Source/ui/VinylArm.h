#pragma once

#include <juce_graphics/juce_graphics.h>
#include "../../Resources/Artwork/Vinyl/TonearmGeometry.h"

namespace VinylArm
{
using Point = juce::Point<float>;
constexpr float diameter = 300.f;
constexpr float scale = 1000.f / diameter;
constexpr float reach = length * scale;
// Shared texture coordinates. The pivot is (0, 0) and the needle is (0, reach).
inline const juce::Rectangle<float> skinBounds { -100, -190, 280, 1000 };

// Use thousandths of a record diameter for the drawing and stroke tessellation.
inline juce::Path tube()
{
    juce::Path path;
    path.startNewSubPath (rear * scale);
    path.lineTo (elbow * scale);
    path.cubicTo (control1 * scale, control2 * scale, socket * scale);
    path.lineTo (0, reach);
    return path;
}

inline void pickup (juce::Path& target, juce::AffineTransform placement)
{
    static const auto mask = []
    {
        auto path = tube();
        const auto head = juce::AffineTransform::rotation (offset).translated (0, reach);
        path.startNewSubPath (Point (0, -64).transformedBy (head));
        path.lineTo (Point (54, -64).transformedBy (head));
        path.lineTo (Point (54, -7).transformedBy (head));
        juce::Path outline;
        juce::PathStrokeType (68, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
            .createStrokedPath (outline, path);
        return outline;
    }();
    target.addPath (mask, placement);
}
}
