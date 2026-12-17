#include "ListeningContext.h"
#include "OutputCalibrationSerialization.h"
#include <algorithm>
#include <set>

bool SpatialPathPreset::validName (const juce::String& value)
{
    return value.isNotEmpty() && value.length() <= 256 && value == value.trim()
        && std::none_of (value.begin(), value.end(), [] (auto c) { return c < 32; });
}

bool SpatialPathPreset::matches (const Spatial::Trajectory& settings) const
{
    return settings.pathSize == static_cast<int> (points.size()) && juce::exactlyEqual (period, settings.period)
        && std::equal (points.begin(), points.end(), settings.path.begin());
}

namespace ListeningContextStore
{
namespace
{
bool readFloat (const juce::var& property, float& result)
{
    double number = 0;
    if (! OutputCalibrationSerialization::number (property, number)
        || std::abs (number) > std::numeric_limits<float>::max()) return false;
    result = static_cast<float> (number);
    return true;
}

bool readPosition (const juce::ValueTree& node, Spatial::Position& position)
{
    return readFloat (node["azimuth"], position.azimuth)
        && readFloat (node["elevation"], position.elevation)
        && readFloat (node["distance"], position.distance);
}

juce::ValueTree pathPoint (Spatial::Position point)
{
    return { "Point", { { "azimuth", point.azimuth }, { "elevation", point.elevation }, { "distance", point.distance } } };
}
}

void appendPathPresets (juce::ValueTree& root, const std::vector<SpatialPathPreset>& paths)
{
    if (paths.empty()) return;
    juce::ValueTree library ("SpatialPaths");
    for (const auto& path : paths)
    {
        juce::ValueTree node ("Path", { { "id", path.id }, { "name", path.name }, { "period", path.period } });
        for (const auto& point : path.points) node.appendChild (pathPoint (point), nullptr);
        library.appendChild (node, nullptr);
    }
    root.appendChild (library, nullptr);
}

std::optional<std::vector<SpatialPathPreset>> pathPresetsFromTree (const juce::ValueTree& root)
{
    std::vector<SpatialPathPreset> result;
    const auto library = root.getChildWithName ("SpatialPaths");
    if (! library.isValid()) return result;
    if (library.getNumChildren() > static_cast<int> (SpatialPathPreset::maximumPresets)
        || std::count_if (root.begin(), root.end(), [] (const auto& child) { return child.hasType ("SpatialPaths"); }) != 1)
        return std::nullopt;

    std::set<juce::String> ids, names;
    for (const auto node : library)
    {
        Spatial::Settings settings;
        const auto id = node["id"].toString(), name = node["name"].toString();
        const juce::Uuid uuid (id);
        if (! node.hasType ("Path") || uuid.isNull() || uuid.toString() != id || ! ids.insert (id).second
            || ! SpatialPathPreset::validName (name) || ! names.insert (name.toLowerCase()).second
            || ! readFloat (node["period"], settings.period)
            || node.getNumChildren() < 2 || node.getNumChildren() > static_cast<int> (settings.path.size()))
            return std::nullopt;
        for (const auto point : node)
        {
            if (! point.hasType ("Point") || point.getNumChildren() != 0
                || ! readPosition (point, settings.path[static_cast<size_t> (settings.pathSize)]))
                return std::nullopt;
            ++settings.pathSize;
        }
        if (settings != Spatial::sanitise (settings)) return std::nullopt;
        result.push_back ({ id, name, settings.period, { settings.path.begin(), settings.path.begin() + settings.pathSize } });
    }
    return result;
}

std::optional<MonitorMode> readMonitorMode (const juce::ValueTree& tree)
{
    if (! tree.hasProperty ("monitorMode")) return MonitorMode::speakers;
    return monitorModeFromId (tree["monitorMode"].toString());
}

MonitorMode restoreMonitorMode (const juce::ValueTree& context, OutputLayout layout, MonitorMode mode,
                                const Spatial::Parameters& spatial)
{
    // Before separate bypasses, a stereo speaker bus could carry source-rendered headphones.
    if (mode == MonitorMode::speakers && layout == OutputLayout::stereo
        && ! context.getChildWithName ("Spatial").hasProperty ("monitorBypassed")
        && (spatial.headphones || spatial.stereoHeadphones()))
        return MonitorMode::before;
    return mode;
}

juce::ValueTree spatialToTree (const Spatial::Settings& value)
{
    juce::ValueTree tree ("Spatial", {
        { "mode", static_cast<int> (value.mode) }, { "headphones", value.headphones },
        { "bypassed", value.bypassed }, { "monitorBypassed", value.monitorBypassed },
        { "pannerHeadphones", value.pannerHeadphones },
        { "upmixAmount", value.upmixAmount }, { "upmixCenter", value.upmixCenter },
        { "upmixSurround", value.upmixSurround }, { "upmixHeight", value.upmixHeight },
        { "upmixAmbience", value.upmixAmbience },
        { "renderer", static_cast<int> (value.renderer) }, { "layout", static_cast<int> (value.layout) },
        { "yaw", value.yaw }, { "pitch", value.pitch }, { "speakerAngle", value.speakerAngle },
        { "azimuth", value.centre.azimuth }, { "elevation", value.centre.elevation },
        { "distance", value.centre.distance }, { "width", value.width }, { "rotation", value.rotation },
        { "room", value.room }, { "period", value.period }, { "motion", static_cast<int> (value.motion) }
    });
    if (value.offsetX != 0.f || value.offsetY != 0.f || value.offsetZ != 0.f)
    {
        tree.setProperty ("fieldX", value.offsetX, nullptr);
        tree.setProperty ("fieldY", value.offsetY, nullptr);
        tree.setProperty ("fieldZ", value.offsetZ, nullptr);
    }
    const auto appendPath = [] (juce::ValueTree& parent, const Spatial::Trajectory& track)
    {
        if (track.phaseOffset > 0) parent.setProperty ("phaseOffset", track.phaseOffset, nullptr);
        if (track.pathEntry >= 0) parent.setProperty ("pathEntry", track.pathEntry, nullptr);
        for (int i = 0; i < track.pathSize; ++i)
            parent.appendChild (pathPoint (track.path[static_cast<size_t> (i)]), nullptr);
    };
    for (const auto& layout : outputLayouts())
        for (int i = 0; i < layout.channels.size(); ++i)
        {
            const auto* track = value.field (layout.layout).find (static_cast<size_t> (i));
            if (! track) continue;
            const auto& point = track->centre;
            juce::ValueTree node ("SourcePosition", { { "layout", layout.id },
                { "channel", static_cast<int> (layout.channels.getTypeOfChannel (i)) },
                { "azimuth", point.azimuth }, { "elevation", point.elevation }, { "distance", point.distance },
                { "period", track->period }, { "motion", static_cast<int> (track->motion) } });
            appendPath (node, *track);
            tree.appendChild (node, nullptr);
        }
    if (value.upmix) tree.setProperty ("upmix", true, nullptr);
    if (value.hrtfId.isNotEmpty()) tree.setProperty ("hrtfId", value.hrtfId, nullptr);
    appendPath (tree, value);
    for (const auto& layout : outputLayouts())
        for (const bool ears : { false, true })
        {
            const auto& room = value.map (layout.layout, ears);
            for (int index = 0; index < layout.channels.size(); ++index)
            {
                const auto& edit = room.slots[static_cast<size_t> (index)];
                if (edit == Spatial::SpeakerEdit {}) continue;
                juce::ValueTree node ("Speaker", { { "layout", layout.id }, { "virtual", ears },
                    { "channel", static_cast<int> (layout.channels.getTypeOfChannel (index)) }, { "feed", static_cast<int> (edit.feed) } });
                if (edit.moved)
                {
                    node.setProperty ("azimuth", edit.azimuth * .1, nullptr);
                    node.setProperty ("elevation", edit.elevation * .1, nullptr);
                }
                tree.appendChild (node, nullptr);
            }
        }
    return tree;
}

std::optional<Spatial::Settings> spatialFromTree (const juce::ValueTree& root)
{
    Spatial::Settings value;
    const auto tree = root.getChildWithName ("Spatial");
    if (! tree.isValid()) return value;
    if (std::count_if (root.begin(), root.end(), [] (const auto& child) { return child.hasType ("Spatial"); }) != 1)
        return std::nullopt;
    value.hrtfId = tree["hrtfId"].toString();
    if (value.hrtfId.length() > 256 || value.hrtfId.containsAnyOf ("/\\") || value.hrtfId.contains (".."))
        return std::nullopt;
    int mode = 0, motion = 0;
    if (! OutputCalibrationSerialization::integer (tree["mode"], mode)
        || ! OutputCalibrationSerialization::integer (tree["motion"], motion)
        || ! OutputCalibrationSerialization::boolean (tree["headphones"], value.headphones)
        || ! readPosition (tree, value.centre) || ! readFloat (tree["width"], value.width)
        || ! readFloat (tree["rotation"], value.rotation) || ! readFloat (tree["room"], value.room)
        || ! readFloat (tree["period"], value.period)) return std::nullopt;
    value.mode = static_cast<Spatial::Mode> (mode);
    value.motion = static_cast<Spatial::Motion> (motion);
    value.pannerHeadphones = Spatial::movable (value.mode) && value.headphones;
    if ((tree.hasProperty ("bypassed") && ! OutputCalibrationSerialization::boolean (tree["bypassed"], value.bypassed))
        || (tree.hasProperty ("pannerHeadphones")
            && ! OutputCalibrationSerialization::boolean (tree["pannerHeadphones"], value.pannerHeadphones)))
        return std::nullopt;
    if (! OutputCalibrationSerialization::boolean (tree.getProperty ("monitorBypassed", value.bypassed), value.monitorBypassed))
        return std::nullopt;
    const auto optionalFloat = [&] (const juce::Identifier& key, float& result)
    {
        return ! tree.hasProperty (key) || readFloat (tree[key], result);
    };
    if ((tree.hasProperty ("upmix") && ! OutputCalibrationSerialization::boolean (tree["upmix"], value.upmix))
        || ! optionalFloat ("fieldX", value.offsetX) || ! optionalFloat ("fieldY", value.offsetY)
        || ! optionalFloat ("fieldZ", value.offsetZ)
        || ! optionalFloat ("upmixAmount", value.upmixAmount) || ! optionalFloat ("upmixCenter", value.upmixCenter)
        || ! optionalFloat ("upmixSurround", value.upmixSurround) || ! optionalFloat ("upmixHeight", value.upmixHeight)
        || ! optionalFloat ("upmixAmbience", value.upmixAmbience)) return std::nullopt;
    const auto readTiming = [] (const juce::ValueTree& parent, Spatial::Trajectory& track)
    {
        return (! parent.hasProperty ("phaseOffset") || OutputCalibrationSerialization::number (parent["phaseOffset"], track.phaseOffset))
            && (! parent.hasProperty ("pathEntry") || OutputCalibrationSerialization::number (parent["pathEntry"], track.pathEntry));
    };
    if (! readTiming (tree, value)) return std::nullopt;
    if (tree.hasProperty ("renderer") || tree.hasProperty ("layout")
        || tree.hasProperty ("yaw") || tree.hasProperty ("pitch"))
    {
        int renderer = 0, layout = 0;
        if (! OutputCalibrationSerialization::integer (tree["renderer"], renderer)
            || ! OutputCalibrationSerialization::integer (tree["layout"], layout)
            || ! readFloat (tree["yaw"], value.yaw) || ! readFloat (tree["pitch"], value.pitch))
            return std::nullopt;
        value.renderer = static_cast<Spatial::Renderer> (renderer);
        value.layout = static_cast<Spatial::Layout> (layout);
        if (tree.hasProperty ("speakerAngle"))
        {
            if (! readFloat (tree["speakerAngle"], value.speakerAngle)) return std::nullopt;
        }
        else if (value.mode == Spatial::Mode::direct && value.headphones)
        {
            // The first HRTF sessions rendered Direct through a fixed +/-30 degree pair.
            value.mode = Spatial::Mode::virtualStereo;
        }
    }
    else if (value.mode == Spatial::Mode::direct)
    {
        // Direct bypassed headphones in sessions saved before independent rendering.
        value.headphones = false;
    }
    for (const auto point : tree)
    {
        if (! point.hasType ("SourcePosition") && point.getNumChildren() != 0) return std::nullopt;
        if (point.hasType ("Speaker") || point.hasType ("SourcePosition"))
        {
            const auto id = point["layout"].toString();
            const auto output = outputLayoutFromString (id);
            bool ears = false;
            int channel = 0, feed = 0;
            if (toString (output) != id || ! OutputCalibrationSerialization::integer (point["channel"], channel))
                return std::nullopt;
            const auto channels = toAudioChannelSet (output);
            int slot = 0;
            while (slot < channels.size() && static_cast<int> (channels.getTypeOfChannel (slot)) != channel) ++slot;
            if (slot == channels.size()) return std::nullopt;
            if (point.hasType ("SourcePosition"))
            {
                auto& field = value.field (output);
                const auto index = static_cast<size_t> (slot);
                Spatial::Trajectory track;
                int movement = 0;
                if (field.find (index) || ! readPosition (point, track.centre) || track.centre.distance <= 0
                    || ! readTiming (point, track)
                    || (point.hasProperty ("period") && ! readFloat (point["period"], track.period))
                    || (point.hasProperty ("motion") && ! OutputCalibrationSerialization::integer (point["motion"], movement)))
                    return std::nullopt;
                track.motion = static_cast<Spatial::Motion> (movement);
                for (const auto node : point)
                {
                    if (! node.hasType ("Point") || node.getNumChildren() != 0 || track.pathSize >= static_cast<int> (track.path.size())
                        || ! readPosition (node, track.path[static_cast<size_t> (track.pathSize)])) return std::nullopt;
                    ++track.pathSize;
                }
                field.set (index, track);
                continue;
            }
            if (! OutputCalibrationSerialization::boolean (point["virtual"], ears)
                || ! OutputCalibrationSerialization::integer (point["feed"], feed)
                || feed < -1 || feed > maximumOutputChannels) return std::nullopt;
            auto& edit = value.map (output, ears).slots[static_cast<size_t> (slot)];
            if (edit != Spatial::SpeakerEdit {}) return std::nullopt;
            edit.feed = static_cast<int8_t> (feed);
            if (point.hasProperty ("azimuth") || point.hasProperty ("elevation"))
            {
                Spatial::Position p;
                if (! readFloat (point["azimuth"], p.azimuth) || ! readFloat (point["elevation"], p.elevation)
                    || std::abs (p.azimuth) > 180 || std::abs (p.elevation) > 90) return std::nullopt;
                edit.setPosition (p);
            }
            if (edit == Spatial::SpeakerEdit {}) return std::nullopt;
            continue;
        }
        if (! point.hasType ("Point") || value.pathSize >= static_cast<int> (value.path.size())
            || ! readPosition (point, value.path[static_cast<size_t> (value.pathSize)])) return std::nullopt;
        ++value.pathSize;
    }
    if (value != Spatial::sanitise (value)) return std::nullopt;
    return value;
}

void writePolicy (juce::ValueTree& tree, OutputPolicy policy)
{
    tree.setProperty ("rateMode", policy.mode == SampleRateMode::fixed ? "fixed"
        : policy.mode == SampleRateMode::matchSource ? "source" : "system", nullptr);
    tree.setProperty ("highQuality", policy.highQuality, nullptr);
    tree.setProperty ("exclusive", policy.exclusive, nullptr);
}

std::optional<OutputPolicy> readPolicy (const juce::ValueTree& tree)
{
    OutputPolicy policy;
    const auto mode = tree["rateMode"].toString();
    if (mode == "fixed") policy.mode = SampleRateMode::fixed;
    else if (mode == "source") policy.mode = SampleRateMode::matchSource;
    else if (mode != "system") return std::nullopt;
    if (! OutputCalibrationSerialization::boolean (tree["highQuality"], policy.highQuality)
        || ! OutputCalibrationSerialization::boolean (tree["exclusive"], policy.exclusive)) return std::nullopt;
    return policy;
}

juce::ValueTree serialize (const ListeningContext& context)
{
    const auto& source = context.source;
    juce::ValueTree tree ("Playback", { { "deck", source.selected == SourceDeck::vinyl ? "vinyl" : "tape" },
        { "enabled", source.enabled }, { "fast", source.vinyl.fast }, { "locked", source.vinyl.locked },
        { "pitch", source.vinyl.pitch }, { "speed", source.tape.speed } });
    writePolicy (tree, context.policy);
    tree.appendChild (spatialToTree (context.spatial), nullptr);
    return tree;
}

std::optional<ListeningContext> deserialize (const juce::ValueTree& tree)
{
    const auto spatial = spatialFromTree (tree);
    const auto policy = readPolicy (tree);
    const auto deck = tree["deck"].toString();
    SourceEffects source;
    double pitch = 0, speed = 0;
    using namespace OutputCalibrationSerialization;
    if (! spatial || ! policy || tree.getNumChildren() != 1 || ! tree.getChild (0).hasType ("Spatial")
        || (deck != "vinyl" && deck != "tape") || ! boolean (tree["enabled"], source.enabled)
        || ! boolean (tree["fast"], source.vinyl.fast) || ! boolean (tree["locked"], source.vinyl.locked)
        || ! number (tree["pitch"], pitch) || ! number (tree["speed"], speed)
        || std::abs (pitch) > 8 || std::abs (speed) > 8) return std::nullopt;
    source.selected = deck == "vinyl" ? SourceDeck::vinyl : SourceDeck::tape;
    source.setTrim (SourceDeck::vinyl, static_cast<float> (pitch));
    source.setTrim (SourceDeck::tape, static_cast<float> (speed));
    return ListeningContext { *policy, *spatial, source };
}
}
