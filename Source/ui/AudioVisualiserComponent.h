#pragma once

#include "app/VisualiserWindows.h"
#include "ui/AudioVisualiserDisplay.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/UiContentTransition.h"
#include "ui/VisualiserSkin.h"

class AudioVisualiserComponent final : public juce::Component,
                                      private AudioVisualiserDisplay::Consumer,
                                      private juce::AsyncUpdater
{
public:
    AudioVisualiserComponent (AudioVisualiserDisplay&, JuceSkinAdapter&, VisualiserPlot);
    void setPlot (VisualiserPlot);
    [[nodiscard]] VisualiserPlot plot() const { return currentPlot; }
    [[nodiscard]] juce::PopupMenu createSettingsMenu();
    void setExpanded (bool);
    ~AudioVisualiserComponent() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;
    void visibilityChanged() override;
    void enablementChanged() override { if (! isEnabled()) { dragPanel = -1; draggingTitle = false; } }
    void parentHierarchyChanged() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void refreshVisibility();
    [[nodiscard]] juce::Rectangle<int> plotHeader() const;
    juce::Point<int> minimumPlotSize();
    [[nodiscard]] juce::ScaledImage createPanelDragImage (const juce::Array<juce::Displays::Display>&);
    void setTitleLeadingInset (int inset);
    std::function<void()> onTitleDrag, onReadoutLayoutChanged;
    std::function<void()> onExpand, onOpenWindow, onDuplicate, onRemove;
    std::function<void (const juce::MouseEvent&)> onPanelDrag, onPanelDragEnd;
    std::function<void (VisualiserPlot)> onPlotChanged;

private:
    void handleAsyncUpdate() override { refreshVisibility(); }
    void displayChanged() override;
    void refreshStyles();
    juce::Rectangle<int> plotBounds() const { return getLocalBounds(); }
    void updateSpectrogram();
    void releaseSpectrogram();
    void showSettingsMenu (std::optional<juce::Point<int>> screenPoint = std::nullopt);
    int minimumPlotHeight() const;
    void drawPanel (juce::Graphics&, int);
    void drawCaption (juce::Graphics&, juce::StringRef, const juce::String&, juce::Rectangle<float>);
    struct Footer
    {
        juce::String left, middle, right;
        std::optional<double> middlePosition;
    };
    Footer plotFooter (size_t plot) const;
    float axisGutter (size_t plot, std::optional<float> height) const;
    float axisSpacing() const;
    float minimumFooterWidth (size_t plot);
    float axisTextWidth (const juce::String&) const;
    juce::String stereoTick (double value) const;
    float axisLineHeight() const;
    void drawHistory (juce::Graphics&, juce::Rectangle<float>);
    void drawWaterfall (juce::Graphics&, juce::Rectangle<float>, int channel);
    juce::Rectangle<float> signalBounds (juce::Rectangle<float>, int channel) const;
    int plottedSignalCount() const;
    juce::String plottedSignalLabel (int channel) const;
    void drawSignalLegend (juce::Graphics&, juce::Rectangle<float>, int channel);
    void drawSpectrum (juce::Graphics&, juce::Rectangle<float>);
    void drawWaveform (juce::Graphics&, juce::Rectangle<float>);
    void drawStereo (juce::Graphics&, juce::Rectangle<float>);
    void drawSampleTrace (juce::Graphics&, juce::Point<float> origin, float radius);
    void drawPolar (juce::Graphics&, juce::Rectangle<float>);
    juce::Rectangle<float> polarPlotBounds (juce::Rectangle<float>) const;
    int cameraPanelAt (juce::Point<int>) const;
    int scopeDuration() const;
    float waveformRange() const;
    double maximumHz (const FrequencyOptions&) const;
    std::array<juce::Colour, 3> colours (size_t) const;
    juce::Colour traceColour (size_t, bool secondary = false) const;
    juce::Colour energyColour (size_t, float level) const;

    AudioVisualiserDisplay& shared;
    JuceSkinAdapter& adapter;
    VisualiserOptions opts;
    VisualiserPlot currentPlot;
    int titleLeadingInset = 0;
    juce::TextButton expand, settings;
    bool expanded = false;
    bool draggingTitle = false;
    static constexpr int textureBands = AudioVisualiserSnapshot::curveBands;
    juce::Image spectrogram, sampleTraceImage, sampleClips;
    uint64_t sampleTraceRevision = 0, sampleTraceEpoch = 0;
    std::vector<uint8_t> heights;
    std::array<juce::Colour, 256> historyPalette;
    bool paletteDirty = true;
    VisualiserFilterBank historyBank;
    VisualiserOptions cachedOptions;
    VisualiserTap cachedTap = VisualiserTap::output;
    double cachedRate = -1, lastSeconds = -1;
    uint64_t epoch = 0, dropped = 0;
    int nextColumn = 0, columns = 0, dragPanel = -1;
    PlotCamera dragOrigin;
    bool active = false;
    SkinResolvedControlStyle style;
    VisualiserPlotStyle appearance;
    std::optional<JuceSkinAdapter::TextStyle> axisStyle;
    std::optional<float> widestMeterLabel;
    UiContentTransition contentTransition { *this, adapter, SkinRenderTarget::visualizer };
};
