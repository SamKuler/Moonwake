#pragma once

#include "app/VisualiserOptions.h"

#include <juce_graphics/juce_graphics.h>
#include <algorithm>
#include <cmath>

namespace PlotCameraControls
{
inline void orbit (PlotCamera& camera, const PlotCamera& start, float dx, float dy)
{
    camera.yaw = std::remainder (start.yaw + dx * 0.008f, juce::MathConstants<float>::twoPi);
    camera.pitch = std::clamp (start.pitch - dy * 0.008f, -1.5f, 1.5f);
}

inline void zoom (PlotCamera& camera, float delta)
{
    camera.zoom = std::clamp (camera.zoom * std::exp (delta * 0.6f), 0.4f, 2.5f);
}

struct Rotation
{
    explicit Rotation (PlotCamera camera)
        : yaw (juce::AffineTransform::rotation (camera.yaw)), pitch (juce::AffineTransform::rotation (camera.pitch)) {}

    void apply (float& x, float& y, float& z) const
    {
        yaw.transformPoint (x, z);
        pitch.transformPoint (y, z);
    }
    juce::AffineTransform yaw, pitch;
};
}
