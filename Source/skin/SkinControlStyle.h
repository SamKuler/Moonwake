#pragma once

#include "SkinRenderer.h"

struct SkinResolvedControlStyle
{
    std::optional<juce::Rectangle<float>> iconBounds, trackBounds;
    std::optional<float> thumbRadius, maxWidth, offsetX, offsetY, thickness, minThumbLength;
    std::optional<float> minItemWidth, itemGap;
    std::optional<float> lineGap, padding, followAnchor, followDurationMs, edgeFadeHeight, inactiveBlurRadius;
    std::optional<float> traceWidth;
    std::optional<juce::Colour> gridColour, leftColour, rightColour, energyLow, energyMid, energyHigh;
    std::optional<juce::Colour> selectionColour, selectedTextColour, caretColour;
};

[[nodiscard]] const std::vector<SkinRenderPropertyDescriptor>&
    skinControlStylePropertyDescriptors (SkinRenderTarget);
[[nodiscard]] std::optional<SkinResolvedControlStyle> resolveSkinControlStyle (
    const SkinRenderProgram&, const SkinRenderContext&, SkinValidationReport&);
