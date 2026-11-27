#pragma once

#include "ui/AudioVisualiserToolbar.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/UiValueAnimation.h"

class AudioVisualiserComponent final : public juce::Component,
                                      private AudioVisualiserDisplay::Consumer,
                                      private juce::AsyncUpdater
{
public:
    enum class Host { embedded, detached };
    AudioVisualiserComponent (AudioVisualiserDisplay&, JuceSkinAdapter&, Host = Host::embedded, AudioVisualiserToolbar* navigation = nullptr);
    AudioVisualiserToolbar& toolbar();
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
    void setWindowAction (juce::String text, juce::String tooltip, juce::String icon, std::function<void()> action);
    void setWindowPinned (bool pinned) { localTools.setWindowPinned (pinned); }

private:
    void handleAsyncUpdate() override { refreshVisibility(); }
    void displayChanged() override;
    void refreshStyles();
    void focusPanel (int);
    void updateSpectrogram();
    void settingsMenu (size_t);
    void drawPanel (juce::Graphics&, int);
    void drawCaption (juce::Graphics&, juce::StringRef, const juce::String&, juce::Rectangle<float>);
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

    AudioVisualiserDisplay& shared;
    JuceSkinAdapter& adapter;
    const AudioVisualiserSnapshot& data;
    const VisualiserOptions& opts;
    AudioVisualiserToolbar localTools;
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
    UiValueAnimation fade;
};
