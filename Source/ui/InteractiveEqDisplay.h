#pragma once

#include "audio/OutputCalibration.h"
#include "skin/SkinRenderDefinition.h"
#include <juce_gui_basics/juce_gui_basics.h>

class SkinTokenStore;
class JuceSkinAdapter;
struct SkinRenderContext;

class EqPlotStyle
{
public:
    EqPlotStyle (const juce::Component& owner, SkinRenderTarget);
    [[nodiscard]] juce::Colour colour (juce::StringRef, juce::Colour fallback) const;
    [[nodiscard]] float metric (juce::StringRef, float fallback) const;
    static void drawSurface (juce::Graphics&, JuceSkinAdapter&, const juce::Component& owner,
                             SkinRenderTarget, juce::StringRef slot, const SkinRenderContext&);
    [[nodiscard]] static juce::Path responsePath (juce::Rectangle<float> plot, const OutputEqualizerResponse&);
    static void drawHorizontalLine (juce::Graphics&, float y, float left, float right, float thickness);
    static void drawVerticalLine (juce::Graphics&, float x, float top, float bottom, float thickness);

private:
    const SkinTokenStore* tokens = nullptr;
};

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
    void resized() override { cancelGesture(); }
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { cancelGesture(); repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    std::function<void (int)> onSelect;
    std::function<void (const OutputEqualizer&)> onEdit;

private:
    const juce::Component* skinOwner = nullptr;
    SkinRenderTarget ownerTarget = SkinRenderTarget::surface;
    juce::String surfaceSlot;
    OutputEqualizer eq;
    OutputEqualizerResponse composite;
    std::array<OutputEqualizerResponse, outputEqBandCount> bandResponses;
    double rate = 0.0;
    int selected = 2;
    bool dragging = false;
    juce::Point<float> dragStart;
    OutputEqBand originalBand;
    [[nodiscard]] juce::Rectangle<float> plot() const;
    [[nodiscard]] const char* labelSlot() const;
    [[nodiscard]] juce::Point<float> bandPosition (int, juce::Rectangle<float>) const;
    [[nodiscard]] int nearestBand (juce::Point<float>, juce::Rectangle<float>) const;
    void pickBand (int);
    void edit (OutputEqBand);
};
