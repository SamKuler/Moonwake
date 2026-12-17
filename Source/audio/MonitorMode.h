#pragma once

#include "OutputLayout.h"
#include <optional>

// The mix layout belongs to the plug-in graph. The monitor determines the ports it needs.
enum class MonitorMode { speakers, apple, binaural, before };

inline constexpr bool isPostMonitor (MonitorMode mode) noexcept
{
    return mode == MonitorMode::binaural || mode == MonitorMode::apple;
}

inline constexpr bool supportsMonitorLayout (OutputLayout layout, MonitorMode mode) noexcept
{
    return mode != MonitorMode::before || layout == OutputLayout::stereo;
}

inline OutputLayout deviceLayoutFor (OutputLayout mix, MonitorMode mode) noexcept
{
    return mode == MonitorMode::speakers ? mix : OutputLayout::stereo;
}

inline int mixLayoutCapacity (int availableOutputs, MonitorMode mode) noexcept
{
    return mode != MonitorMode::speakers && availableOutputs >= 2 ? maximumOutputChannels : availableOutputs;
}

inline juce::String monitorModeDisplayName (MonitorMode mode)
{
    switch (mode)
    {
        case MonitorMode::speakers: return "Direct";
        case MonitorMode::before: return juce::String::fromUTF8 ("HRTF → Mix");
        case MonitorMode::apple: return "Apple Spatial Mixer";
        case MonitorMode::binaural: return "Moonwake HRTF";
    }
    return {};
}

inline juce::String monitorModeId (MonitorMode mode)
{
    switch (mode)
    {
        case MonitorMode::speakers: return "speakers";
        case MonitorMode::before: return "before";
        case MonitorMode::apple: return "apple";
        case MonitorMode::binaural: return "binaural";
    }
    return {};
}

inline std::optional<MonitorMode> monitorModeFromId (const juce::String& id)
{
    for (const auto mode : { MonitorMode::speakers, MonitorMode::apple, MonitorMode::binaural, MonitorMode::before })
        if (id == monitorModeId (mode)) return mode;
    return std::nullopt;
}
