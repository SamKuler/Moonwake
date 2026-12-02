#pragma once

#include "audio/VisualiserFrequencyScale.h"

enum class SignalPalette { theme, monochrome, ice, ember, violet, inferno, viridis, phosphor };
enum class SpectrogramMode { flat, waterfall };
enum class SpectrumMode { curve, bars };
enum class WaveformMode { overview, scope };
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
    bool operator== (const PlotCamera&) const = default;
};

struct FrequencyOptions
{
    VisualiserScale scale = VisualiserScale::logarithmic;
    int maximumHz = 20000, levelRange = 90; // A zero frequency limit selects the full Nyquist range.
    bool operator== (const FrequencyOptions&) const = default;
};

struct VisualiserOptions
{
    VisualiserInput input;
    SpectrogramMode spectrogram = SpectrogramMode::flat;
    SpectrumMode spectrum = SpectrumMode::curve;
    WaveformMode waveform = WaveformMode::overview;
    StereoMode stereo = StereoMode::midSide;
    FrequencyOptions historyFrequency, spectrumFrequency;
    std::array<SignalPalette, 4> palettes {};
    PlotCamera waterfallCamera, stereoCamera;
    int historySeconds = 15, bands = 64, overviewSeconds = 15, scopeMs = 20, trailMs = 500;
    float amplitude = 1.0f; // zero selects automatic scaling.
    bool peakHold = false, overlay = false;
    bool separateSpectrogramChannels = false, separateSpectrumChannels = false;
    bool operator== (const VisualiserOptions&) const = default;
};
