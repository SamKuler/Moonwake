#pragma once

#include "audio/OutputCalibration.h"
#include "ConsoleKnob.h"
#include "InteractiveEqDisplay.h"
#include "SkinScrollViewport.h"
#include "skin/SkinRowLayout.h"
#include <juce_gui_basics/juce_gui_basics.h>

class OutputCalibrationComponent final : public juce::Component
{
public:
    OutputCalibrationComponent();
    ~OutputCalibrationComponent() override;
    void setState (OutputLayout, const std::vector<OutputChannelCalibration>&, CalibrationTestSignal,
                   double outputSampleRate = 48000.0);
    void setHeadphoneState (const OutputEqualizer&, double outputSampleRate);
    bool selectSpeaker (juce::AudioChannelSet::ChannelType);
    [[nodiscard]] juce::AudioChannelSet::ChannelType getSelectedSpeaker() const { return selectedChannel(); }
    [[nodiscard]] bool hasActiveProcessing (juce::AudioChannelSet::ChannelType) const;
    void discardEdits();
    void resized() override;
    void paint (juce::Graphics&) override;
    std::function<juce::Result (const OutputChannelCalibration&)> onChange;
    std::function<juce::Result (const OutputEqualizer&)> onHeadphoneChange;
    std::function<void (juce::AudioChannelSet::ChannelType)> onSpeakerChanged;
    // Only an explicit Start sets starting; successful callbacks return the accepted configuration.
    std::function<juce::Result (CalibrationTestSignal&, bool starting)> onTestChange;

private:
    bool selectChannel();
    void updateCalibrationMode();
    void refreshCalibrationTitles();
    void refreshGainLabels (bool slope);
    void refreshChannel();
    bool commitCalibration();
    void selectEqBand();
    bool commitEqualizer();
    void showEqTypeMenu();
    void updateEqTypeButton (OutputEqType);
    void toggleEqualizerBypass (juce::TextButton&);
    void refreshEqBand (const OutputEqualizer&);
    void refreshEqBypass (const OutputEqualizer&);
    bool applyCalibration (const OutputChannelCalibration&);
    bool applyEqualizer (const OutputEqualizer&);
    [[nodiscard]] OutputEqualizer selectedEqualizer() const;
    [[nodiscard]] OutputChannelCalibration selectedCalibration() const;
    bool commitTestParameters (bool starting = false);
    void toggleTest();
    bool sendTest (CalibrationTestSignal);
    void refreshTest();
    void refreshTestLabels();
    void showError (juce::String, const char* validationId = nullptr);
    void escapeEditing();
    [[nodiscard]] juce::AudioChannelSet::ChannelType selectedChannel() const;

    SkinScrollViewport viewport { "Calibration" };
    juce::Component content;
    InteractiveEqDisplay eqResponse;
    ConsoleKnob trimDial { "studio.acousticTrim", -24, 12, 0, ConsoleKnob::Scale::bipolar, "dB", 1, false };
    ConsoleKnob delayDial { "studio.acousticDelay", 0, 200, 0, ConsoleKnob::Scale::linear, "ms", 2, false };
    ConsoleKnob freqDial { "studio.bandFrequency", 20, 20000, 1000, ConsoleKnob::Scale::logarithmic, "Hz", 1, false };
    ConsoleKnob gainDial { "studio.bandGain", -18, 18, 0, ConsoleKnob::Scale::bipolar, "dB", 2, false };
    ConsoleKnob qDial { "studio.bandQ", 0.1, 10, 0.707, ConsoleKnob::Scale::logarithmic, {}, 3, false };
    juce::ComboBox channel, eqBand, signalKind;
    juce::TextEditor trim, delay, level, frequency, eqFrequency, eqGain, eqQ;
    juce::TextButton polarity, eqBypass, eqType, eqBandBypass, startStop;
    juce::Label channelLabel, trimLabel, delayLabel, signalLabel, levelLabel, frequencyLabel, status;
    const char* validationErrorId = nullptr;
    juce::String backendError;
    juce::Label eqBandLabel, eqFrequencyLabel, eqGainLabel, eqQLabel;
    int selectedEqBand = 2;
    double sampleRate = 48000.0;
    juce::AudioChannelSet channels;
    std::vector<OutputChannelCalibration> settings;
    std::optional<OutputEqualizer> headphoneEq;
    CalibrationTestSignal testSignal;
    CalibrationTestSignal::Kind acceptedSignalKind = CalibrationTestSignal::Kind::pinkNoise;
    float acceptedLevelDbFS = -30.0f;
    double acceptedFrequencyHz = 1000.0;
    bool refreshing = false;
};
