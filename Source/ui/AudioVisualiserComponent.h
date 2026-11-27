#pragma once

#include "app/VisualiserWindows.h"
#include "ui/AudioVisualiserToolbar.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/UiValueAnimation.h"

class AudioVisualiserComponent final : public juce::Component,
                                      private AudioVisualiserDisplay::Consumer,
                                      private juce::AsyncUpdater
{
public:
    AudioVisualiserComponent (AudioVisualiserDisplay&, JuceSkinAdapter&, std::optional<VisualiserPlot> = std::nullopt, AudioVisualiserToolbar* navigation = nullptr);
    AudioVisualiserToolbar* toolbar();
    ~AudioVisualiserComponent() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    bool restoreGrid();
    void refreshVisibility();
    void setWindowActions (std::function<void (VisualiserPlot)> open, std::function<bool (VisualiserPlot)> isOpen);
    juce::Point<int> minimumPlotSize();
    void setTitleLeadingInset (int inset);
    std::function<void()> onTitleDrag, onReadoutLayoutChanged;

private:
    void handleAsyncUpdate() override { refreshVisibility(); }
    void displayChanged() override;
    void refreshStyles();
    void focusPanel (int);
    void updateSpectrogram();
    void releaseSpectrogram();
    void settingsMenu (size_t, std::optional<juce::Point<int>> screenPoint = std::nullopt);
    juce::Rectangle<int> plotHeader (size_t) const;
    void drawPanel (juce::Graphics&, int);
    void drawCaption (juce::Graphics&, juce::StringRef, const juce::String&, juce::Rectangle<float>);
    struct Footer
    {
        juce::String left, middle, right;
        std::optional<double> middlePosition;
    };
    Footer plotFooter (size_t plot) const;
    float axisGutter (size_t plot) const;
    float axisSpacing() const;
    float minimumFooterWidth (size_t plot);
    float axisTextWidth (const juce::String&) const;
    float axisLineHeight() const;
    void drawHistory (juce::Graphics&, juce::Rectangle<float>);
    void drawWaterfall (juce::Graphics&, juce::Rectangle<float>);
    void drawSpectrum (juce::Graphics&, juce::Rectangle<float>);
    void drawWaveform (juce::Graphics&, juce::Rectangle<float>);
    void drawStereo (juce::Graphics&, juce::Rectangle<float>);
    int cameraPanelAt (juce::Point<int>) const;
    int scopeDuration() const;
    float waveformRange() const;
    double maximumHz (const FrequencyOptions&) const;
    std::array<juce::Colour, 3> colours (size_t) const;
    juce::Colour traceColour (size_t, bool secondary = false) const;
    juce::Colour energyColour (size_t, float level) const;

    AudioVisualiserDisplay& shared;
    JuceSkinAdapter& adapter;
    const AudioVisualiserSnapshot& data;
    const VisualiserOptions& opts;
    const std::optional<VisualiserPlot> singlePlot;
    std::unique_ptr<AudioVisualiserToolbar> localTools;
    std::function<void (VisualiserPlot)> openWindow;
    int titleLeadingInset = 0;
    AudioVisualiserToolbar* navigationTools;
    std::array<juce::TextButton, 4> focus, settings;
    std::array<juce::Rectangle<int>, 4> panels {};
    static constexpr int textureBands = 256;
    juce::Image spectrogram;
    std::vector<uint8_t> heights;
    VisualiserFilterBank historyBank;
    VisualiserOptions cachedOptions;
    double cachedRate = -1, lastSeconds = -1;
    uint64_t epoch = 0, dropped = 0;
    int nextColumn = 0, columns = 0, focusedPanel = -1, dragPanel = -1;
    PlotCamera dragOrigin;
    bool active = false;
    SkinResolvedControlStyle style;
    std::optional<JuceSkinAdapter::TextStyle> axisStyle;
    std::optional<float> widestMeterLabel;
    UiValueAnimation fade;
};
