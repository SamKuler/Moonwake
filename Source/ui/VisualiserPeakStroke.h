#pragma once

#include <juce_graphics/juce_graphics.h>

namespace VisualiserPeakStroke
{
// Each ink span generates both an intermediate centreline and a filled contour in JUCE.
// This cap leaves room for both paths and their allocation growth within 1 MiB per view.
inline constexpr int maximumDashes = 2048;

inline juce::Path create (const juce::Path& spectrum, float thickness, float dashLength = 3.0f)
{
    juce::Path outline;
    if (dashLength <= 0)
    {
        juce::PathStrokeType (thickness).createStrokedPath (outline, spectrum);
        return outline;
    }
    // JUCE can emit an endpoint contour on an exact cycle boundary. Keep the final ink start
    // strictly inside the budget; integral steps remain exact at the maximum window size.
    const float dash = std::max (dashLength, 1.0f + std::floor (spectrum.getLength() / (2 * maximumDashes)));
    const float pattern[] { dash, dash };
    juce::PathStrokeType (thickness).createDashedStroke (outline, spectrum, pattern, 2);
    return outline;
}
}
