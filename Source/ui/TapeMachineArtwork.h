#pragma once

#include <juce_graphics/juce_graphics.h>

class TapeMachineArtwork
{
public:
    TapeMachineArtwork() = default;

    struct Frame
    {
        double progress = 0.0;
        double supplyAngle = 0.0, takeupAngle = 0.0;
        // Angles are radians; travel is tape length divided by the machine width.
        double travel = 0.0;
        double positionSeconds = 0.0;
        float engagement = 0.0f;
        bool hasPosition = false, playing = false;
    };

    void draw (juce::Graphics&, juce::Rectangle<float>, const Frame&);
    [[nodiscard]] static double tapeRadius (double progress, bool supply);

};
