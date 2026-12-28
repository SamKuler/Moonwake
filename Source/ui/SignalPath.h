#pragma once

#include "i18n/TranslationManager.h"
#include "app/PlayerViewState.h"
#include "audio/ConsoleState.h"
#include "audio/DopOutput.h"
#include "audio/LiveAudioInput.h"
#include "audio/LoudnessComparison.h"
#include "audio/SourceEffects.h"
#include "audio/SourceMonitor.h"
#include "audio/SpatialMonitor.h"

struct AudioDeviceSettingsView;

namespace SignalPath
{
inline juce::String sceneBypassText() { return I18n::tr ("studio.sceneBypassed"); }
inline juce::String monitorBypassText() { return I18n::tr ("studio.monitorBypassed"); }

enum class Stage
{
    source, decoding, conversion, ratePolicy, channels, normalization, spatial, speed, transition,
    channelPre, inserts, strips, masterPre, masterInserts, master, comparison, volume, monitoring,
    calibration, headphoneEq, routing, device, systemPlayback, dop
};

enum class Impact { neutral, mayAlterSamples, unverified };

enum class SoundCheck
{
    noDevice, disconnected, noTrack, unavailableTrack, loading, idle, inputError, inputWaiting, inputStopped,
    volumeOff, masterMuted, masterFaderDown, channelsMuted, calibration, dopPaused, dopActive, systemPlayback,
    unroutedSignal, routedSignal, quietInput, quietMix, quietMonitor, unverified
};

struct Step
{
    Stage stage;
    juce::String value;
    Impact impact = Impact::neutral;
};

struct Report
{
    juce::String title, status, deviceName;
    std::vector<Step> steps;
    SoundCheck sound = SoundCheck::unverified;
};

struct Caption
{
    juce::String name, detail;
    std::optional<juce::String> compact = std::nullopt;
    bool bypassed = false;
    bool operator== (const Caption&) const = default;
};

struct Overview
{
    Caption source, input, scene, mix, monitor, correction, device;
    juce::String listeningFormat;
    bool beforeMix = false;
    bool operator== (const Overview&) const = default;
};

struct Inputs
{
    Inputs (const PlayerViewState& player, const ConsoleState& mixer) : state (player), console (mixer) {}
    const PlayerViewState& state;
    const ConsoleState& console;
    const TrackItem* track = nullptr;
    std::optional<float> normalizationGain;
    const AudioDeviceSettingsView* device = nullptr;
    SourceMonitorReadings sourceLevels;
    std::array<float, 2> monitorPeaks {};
    LiveInputStatus live;
    juce::String systemPlayer;
    Spatial::Monitor monitor;
    Spatial::Parameters spatial;
    SourceEffects sourceEffects;
    LoudnessPreferences normalization;
    LoudnessComparisonStatus comparison;
    juce::String transition;
    bool dim = false, mono = false;
    std::vector<OutputChannelCalibration> calibration;
    OutputEqualizer headphoneEq;
    CalibrationTestSignal testSignal;
    DopOutput::Progress dop;
    juce::String dopDevice;
};

[[nodiscard]] bool canUseDop (const PlayerViewState&, const TrackItem*);
[[nodiscard]] Report describe (const Inputs&);
[[nodiscard]] Overview overview (const Inputs&, const SourceMonitorReadings&, int activeObjects);
}
