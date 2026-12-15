#pragma once

#include "audio/OutputCalibration.h"
#include "skin/SkinRenderDefinition.h"
#include <juce_gui_basics/juce_gui_basics.h>

class InteractiveEqDisplay final : public juce::Component
{
public:
    InteractiveEqDisplay();
    void setEqualizer (const OutputEqualizer&, double sampleRate);
    void setSelectedBand (int);
    void cancelGesture() noexcept { dragging = false; }
    [[nodiscard]] int getSelectedBand() const { return selected; }
    [[nodiscard]] juce::Point<float> bandPosition (int) const;
    [[nodiscard]] juce::Colour bandColour (int, juce::Colour ink = {}) const;
    void applySkin (juce::Component& owner, SkinRenderTarget, juce::String plotSlot);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    std::function<void (int)> onSelect;
    std::function<void (const OutputEqualizer&)> onEdit;

private:
    juce::Component* skinOwner = nullptr;
    SkinRenderTarget ownerTarget = SkinRenderTarget::surface;
    juce::String surfaceSlot;
    OutputEqualizer eq;
    OutputEqualizerResponse composite;
    std::array<OutputEqualizerResponse, 5> bandResponses;
    double rate = 0.0;
    int selected = 2;
    bool dragging = false;
    juce::Point<float> dragStart;
    OutputEqBand originalBand;
    [[nodiscard]] juce::Rectangle<float> plot() const;
    [[nodiscard]] const char* labelSlot() const;
    [[nodiscard]] float xForHz (double) const;
    [[nodiscard]] float yForDb (double) const;
    [[nodiscard]] int nearestBand (juce::Point<float>) const;
    void pickBand (int);
    void edit (OutputEqBand);
};
