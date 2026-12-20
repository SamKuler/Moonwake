#pragma once

#include "SpatialRoomView.h"
#include "audio/SpatialMotion.h"
#include <juce_gui_basics/juce_gui_basics.h>

class ListenerOverlay
{
public:
    void draw (juce::Graphics&, const SpatialRoom::View&, const SpatialRoom::Style&, const Spatial::Settings&) const;
    bool mouseDown (juce::Point<float>, const SpatialRoom::View&, const Spatial::Settings&);
    void mouseDrag (juce::Point<float>, const juce::ModifierKeys&, const SpatialRoom::View&, Spatial::Settings&);
    bool mouseDoubleClick (juce::Point<float>, const SpatialRoom::View&, Spatial::Settings&);

private:
    float downY = 0, startPitch = 0;
};

class SpatialSourceOverlay
{
public:
    void drawField (juce::Graphics&, const SpatialRoom::View&, const SpatialRoom::Style&,
                    const Spatial::Settings&, double seconds, OutputLayout, int selected, bool before,
                    std::optional<juce::Point<float>> cursor) const;
    int grabChannel (juce::Point<float>, const SpatialRoom::View&, const Spatial::Settings&, double seconds,
                     OutputLayout, bool before);
    void draw (juce::Graphics&, const SpatialRoom::View&, const SpatialRoom::Style&,
               const Spatial::Settings&, double seconds, bool drawing, Spatial::MotionTarget = {}) const;
    bool mouseDown (juce::Point<float>, const juce::ModifierKeys&, const SpatialRoom::View&,
                    Spatial::Settings&, double seconds, bool drawing, Spatial::MotionTarget = {});
    bool mouseDrag (juce::Point<float>, const juce::ModifierKeys&, const SpatialRoom::View&, Spatial::Settings&, double seconds = 0);
    bool mouseDoubleClick (juce::Point<float>, const SpatialRoom::View&, Spatial::Settings&, double seconds);

private:
    enum class Handle { none, centre, left, right, knot, stroke, channel };
    Spatial::MotionTarget dragTarget;
    Handle grabbed = Handle::none;
    juce::Point<float> down;
    Spatial::Position start;
    float startWidth = 0;
    size_t knot = 0;
    juce::Path stroke;
    double strokeStart = 0;
};
