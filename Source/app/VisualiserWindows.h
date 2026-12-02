#pragma once

#include "VisualiserOptions.h"
#include "VisualiserLayout.h"
#include <juce_core/juce_core.h>
#include <array>
#include <vector>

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



struct VisualiserPanelState
{
    juce::String id;
    VisualiserPlot plot = VisualiserPlot::spectrogram;
    VisualiserOptions options;
    bool operator== (const VisualiserPanelState&) const = default;
};

struct VisualiserWindowState
{
    VisualiserPanelState panel;
    VisualiserWindowPlacement placement;
    bool operator== (const VisualiserWindowState&) const = default;
};

inline VisualiserPanelState makeVisualiserPanel (VisualiserPlot plot, const VisualiserOptions& options = {})
{
    return { juce::Uuid().toString(), plot, options };
}

inline std::vector<VisualiserPanelState> defaultVisualiserPanels (const VisualiserOptions& options = {})
{
    std::vector<VisualiserPanelState> result;
    for (auto plot : visualiserPlots)
        result.push_back ({ "panel-" + juce::String (static_cast<int> (plot)), plot, options });
    return result;
}

struct VisualiserWorkspaceState
{
    std::vector<VisualiserPanelState> panels = defaultVisualiserPanels();
    std::vector<VisualiserWindowState> windows;
    std::optional<VisualiserLayoutNode> layout {};
    bool operator== (const VisualiserWorkspaceState&) const = default;
};
