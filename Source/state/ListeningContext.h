#pragma once

#include "audio/MonitorMode.h"
#include "audio/SourceEffects.h"
#include "audio/SpatialMotion.h"
#include <juce_data_structures/juce_data_structures.h>
#include <optional>
#include <vector>

enum class SampleRateMode { system, fixed, matchSource };

struct OutputPolicy
{
    SampleRateMode mode = SampleRateMode::system;
    bool highQuality = false;
    bool exclusive = false;
    bool operator== (const OutputPolicy&) const = default;
};

struct DeviceProfile
{
    juce::String identifier, presetId;
    double volume = 0.8;
    bool trackHead = false;
};

struct ListeningContext
{
    OutputPolicy policy;
    Spatial::Settings spatial;
    SourceEffects source;
};

struct SpatialPathPreset
{
    static constexpr size_t maximumPresets = 512;
    juce::String id, name;
    float period = Spatial::Parameters {}.period;
    std::vector<Spatial::Position> points;

    static bool validName (const juce::String&);
    bool matches (const Spatial::Trajectory&) const;
    bool operator== (const SpatialPathPreset& other) const
    {
        return id == other.id && name == other.name && juce::exactlyEqual (period, other.period) && points == other.points;
    }
};

namespace ListeningContextStore
{
std::optional<MonitorMode> readMonitorMode (const juce::ValueTree&);
MonitorMode restoreMonitorMode (const juce::ValueTree& context, OutputLayout, MonitorMode, const Spatial::Parameters&);
juce::ValueTree spatialToTree (const Spatial::Settings&);
std::optional<Spatial::Settings> spatialFromTree (const juce::ValueTree&);
void appendPathPresets (juce::ValueTree&, const std::vector<SpatialPathPreset>&);
std::optional<std::vector<SpatialPathPreset>> pathPresetsFromTree (const juce::ValueTree&);
void writePolicy (juce::ValueTree&, OutputPolicy);
std::optional<OutputPolicy> readPolicy (const juce::ValueTree&);
juce::ValueTree serialize (const ListeningContext&);
std::optional<ListeningContext> deserialize (const juce::ValueTree&);
}
