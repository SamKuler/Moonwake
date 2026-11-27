#pragma once

#include <juce_core/juce_core.h>
#include <array>

enum class VisualiserPlot { spectrogram, spectrum, waveform, stereo };
inline constexpr std::array visualiserPlots { VisualiserPlot::spectrogram, VisualiserPlot::spectrum,
                                            VisualiserPlot::waveform, VisualiserPlot::stereo };
inline constexpr std::array visualiserPlotTitles { "Spectrogram", "Spectrum", "Waveform", "Stereo image" };

struct VisualiserWindowPlacement
{
    juce::String bounds;
    bool pinned = false;
    bool operator== (const VisualiserWindowPlacement&) const = default;
};

using VisualiserWindowPlacements = std::array<VisualiserWindowPlacement, visualiserPlots.size()>;
