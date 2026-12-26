#pragma once

#include "JuceSkinAdapter.h"

// JUCE starts its slider gesture on press, before the pointer has travelled.
// Repaint phase changes even when the value stays at a range endpoint.
class SkinFaderGesture
{
public:
    explicit SkinFaderGesture (juce::Slider& slider) : control (slider) {}

    void begin() { if (control.isEnabled()) change (Phase::pressed); }
    void drag (const juce::MouseEvent& event)
    {
        if (phase == Phase::pressed && event.mouseWasDraggedSinceMouseDown() && event.getDistanceFromDragStart() > 0)
            change (Phase::dragging);
    }
    void end() { change (Phase::idle); }

    [[nodiscard]] SkinRenderContext context (bool selected = false) const
    {
        SkinRenderContext result;
        result.bounds = result.contentBounds = control.getLocalBounds().toFloat();
        result.state = JuceSkinAdapter::stateFor (control, control.isMouseOver(), phase != Phase::idle, selected);
        result.state.dragging = phase == Phase::dragging;
        result.minimum = control.getMinimum();
        result.maximum = control.getMaximum();
        result.normalisedValue = control.valueToProportionOfLength (control.getValue());
        result.displayValue = control.getTextFromValue (control.getValue());
        return result;
    }

private:
    enum class Phase { idle, pressed, dragging };
    void change (Phase next)
    {
        if (phase == next) return;
        phase = next;
        control.repaint();
    }

    juce::Slider& control;
    Phase phase = Phase::idle;
};
