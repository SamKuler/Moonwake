#pragma once

#include "audio/VisualiserFrequencyScale.h"

// Stored in panel and window preferences.
enum class VisualiserTap { output = 0, input = 1, monitor = 2 };
inline constexpr std::array visualiserTaps { VisualiserTap::input, VisualiserTap::output, VisualiserTap::monitor };
enum class SignalPalette { theme, monochrome, ice, ember, violet, inferno, viridis, phosphor };
enum class SpectrogramMode { flat, waterfall };
enum class SpectrumMode { curve, bars };
enum class WaveformMode { overview, scope };
enum class PolarDetection { peak, rms, envelope };
enum class PolarScale { relative, linear };
enum class TraceScale { automatic, absolute };
enum class FanMeasure { energy, peak, rms };
inline juce::String visualiserAmplitudeLabel (float limit)
{
    return juce::String::fromUTF8 ("±") + juce::String (limit, 6).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
}

enum class StereoMode { midSide, lissajous, fan, trail, polarSample, polarLevel };
inline bool isPolarStereoMode (StereoMode mode)
{
    return mode == StereoMode::polarSample || mode == StereoMode::polarLevel;
}

struct PlotCamera
{
    float yaw = -0.5f, pitch = 0.42f, zoom = 1;
    bool operator== (const PlotCamera& other) const
    {
        return juce::exactlyEqual (yaw, other.yaw) && juce::exactlyEqual (pitch, other.pitch)
            && juce::exactlyEqual (zoom, other.zoom);
    }
};

struct FrequencyOptions
{
    VisualiserScale scale = VisualiserScale::logarithmic;
    int maximumHz = 20000, levelRange = 90; // A zero frequency limit selects the full Nyquist range.
    BandMeasure measure = BandMeasure::scaleDefault;
    bool operator== (const FrequencyOptions&) const = default;
};

struct VisualiserOptions
{
    VisualiserTap tap = VisualiserTap::output;
    VisualiserInput input;
    SpectrogramMode spectrogram = SpectrogramMode::flat;
    SpectrumMode spectrum = SpectrumMode::curve;
    WaveformMode waveform = WaveformMode::overview;
    StereoMode stereo = StereoMode::midSide;
    PolarDetection polarDetection = PolarDetection::peak;
    PolarScale polarScale = PolarScale::relative;
    TraceScale polarSampleScale = TraceScale::automatic, midSideScale = TraceScale::automatic;
    TraceScale xyScale = TraceScale::automatic;
    int observationMs = AudioVisualiserSnapshot::defaultObservationMs;
    FanMeasure fanMeasure = FanMeasure::energy;
    int persistenceMs = 450, midSidePersistenceMs = 900;
    bool waveformRms = false;
    FrequencyOptions historyFrequency, spectrumFrequency;
    std::array<SignalPalette, 4> palettes {};
    PlotCamera waterfallCamera, stereoCamera;
    int historySeconds = 15, bands = 64, overviewSeconds = 15, scopeMs = 20, trailMs = 500;
    float amplitude = 1.0f; // zero selects automatic scaling.
    bool peakHold = false, overlay = false;
    bool separateSpectrogramChannels = false, separateSpectrumChannels = false;

    int tracePersistenceMs() const { return stereo == StereoMode::midSide ? midSidePersistenceMs : persistenceMs; }

    bool autoTraceScale() const
    {
        return (stereo == StereoMode::midSide && midSideScale == TraceScale::automatic)
            || (stereo == StereoMode::lissajous && xyScale == TraceScale::automatic)
            || (stereo == StereoMode::polarSample && polarSampleScale == TraceScale::automatic);
    }

    bool operator== (const VisualiserOptions& other) const
    {
        return tap == other.tap && input == other.input && spectrogram == other.spectrogram && spectrum == other.spectrum
            && waveform == other.waveform && stereo == other.stereo
            && polarDetection == other.polarDetection && polarScale == other.polarScale && fanMeasure == other.fanMeasure
            && polarSampleScale == other.polarSampleScale && midSideScale == other.midSideScale
            && xyScale == other.xyScale && observationMs == other.observationMs
            && persistenceMs == other.persistenceMs && midSidePersistenceMs == other.midSidePersistenceMs
            && waveformRms == other.waveformRms
            && historyFrequency == other.historyFrequency && spectrumFrequency == other.spectrumFrequency
            && palettes == other.palettes && waterfallCamera == other.waterfallCamera && stereoCamera == other.stereoCamera
            && historySeconds == other.historySeconds && bands == other.bands && overviewSeconds == other.overviewSeconds
            && scopeMs == other.scopeMs && trailMs == other.trailMs && juce::exactlyEqual (amplitude, other.amplitude)
            && peakHold == other.peakHold && overlay == other.overlay
            && separateSpectrogramChannels == other.separateSpectrogramChannels
            && separateSpectrumChannels == other.separateSpectrumChannels;
    }
};
