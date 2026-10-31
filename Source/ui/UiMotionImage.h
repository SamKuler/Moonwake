#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>

namespace UiMotionImage
{
// A transition bitmap occupies at most 16 MiB, including Retina and fullscreen surfaces.
inline constexpr double maximumPixels = 4194304.0;
inline double pixelScale (const juce::Component& component)
{
    const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (component.getScreenBounds());
    return (display != nullptr ? display->scale : 1.0)
        * juce::Component::getApproximateScaleFactorForComponent (&component);
}
inline float snapshotScale (const juce::Component& component, juce::Rectangle<int> area)
{
    const auto pixels = static_cast<double> (area.getWidth()) * area.getHeight();
    return static_cast<float> (juce::jmin (juce::jmin (2.0, pixelScale (component)),
        std::sqrt (maximumPixels / juce::jmax (1.0, pixels))));
}
inline void buffer (juce::Component& component)
{
    const auto scale = pixelScale (component);
    component.setBufferedToImage (component.getWidth() * static_cast<double> (component.getHeight())
        * scale * scale <= maximumPixels);
}
}
