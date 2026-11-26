#pragma once

#include "audio/AudioVisualiser.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/UiValueAnimation.h"

class AudioVisualiserComponent final : public juce::Component, private juce::Timer, private juce::AsyncUpdater
{
public:
    AudioVisualiserComponent (AudioVisualiser&, JuceSkinAdapter&);
    ~AudioVisualiserComponent() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;
    bool restoreGrid();
    void refreshVisibility();

private:
    void handleAsyncUpdate() override { refreshVisibility(); }
    void timerCallback() override;
    void refreshSnapshot();
    void refreshStyles();
    void focusPanel (int);
    void updateSpectrogram();
    void displayMenu();
    void drawPanel (juce::Graphics&, int);
    void drawCaption (juce::Graphics&, juce::StringRef slot, const juce::String&, juce::Rectangle<float>);
    void drawHistory (juce::Graphics&, juce::Rectangle<float>);
    void drawSpectrum (juce::Graphics&, juce::Rectangle<float>);
    void drawWaveform (juce::Graphics&, juce::Rectangle<float>);
    void drawStereo (juce::Graphics&, juce::Rectangle<float>);
    double maximumHz() const;

    AudioVisualiser& analyser;
    JuceSkinAdapter& adapter;
    AudioVisualiserSnapshot data;
    juce::ToggleButton freeze { "Freeze" };
    juce::TextButton clear { "Clear" }, display { "Display" };
    juce::ComboBox pairs;
    juce::Label status;
    std::array<juce::TextButton, 4> focus;
    std::array<juce::Rectangle<int>, 4> panels {};
    std::vector<VisualiserChannelPair> choices;
    juce::StringArray labels;
    juce::Image spectrogram;
    int nextColumn = 0, columns = 0;
    double lastSeconds = -1.0;
    int focusedPanel = -1, dbRange = 90, bandLimit = 20000;
    bool active = false, peakHold = false;
    std::array<float, AudioVisualiserSnapshot::fftSize / 2 + 1> peaks {};
    SkinResolvedControlStyle style;
    UiValueAnimation fade;
};
