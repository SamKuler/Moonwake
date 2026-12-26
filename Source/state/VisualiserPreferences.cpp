#include "VisualiserPreferences.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace
{
template<class T>
T choice (const juce::ValueTree& tree, const char* key, T fallback, std::initializer_list<T> valid)
{
    if (! tree.hasProperty (key)) return fallback;
    const auto text = tree.getProperty (key).toString();
    for (auto x : valid)
        if (text == juce::String (x)) return x;
    return fallback;
}
template<class Enum>
Enum enumChoice (const juce::ValueTree& tree, const juce::Identifier& key, Enum fallback, int count)
{
    const auto text = tree.getProperty (key).toString();
    for (int i = 0; i < count; ++i)
        if (text == juce::String (i)) return static_cast<Enum> (i);
    return fallback;
}

juce::ValueTree storeLayout (const VisualiserLayoutNode& node)
{
    juce::ValueTree result (node.isLeaf() ? "Leaf" : "Split");
    if (node.isLeaf()) result.setProperty ("panel", node.panelId, nullptr);
    else
    {
        result.setProperty ("axis", node.axis == VisualiserSplitAxis::horizontal ? "horizontal" : "vertical", nullptr);
        result.setProperty ("ratio", node.ratio, nullptr);
        for (const auto& child : node.children) result.appendChild (storeLayout (child), nullptr);
    }
    return result;
}

std::optional<VisualiserLayoutNode> readLayout (const juce::ValueTree& tree, int depthRemaining)
{
    if (tree.hasType ("Leaf")) return VisualiserLayoutNode { tree["panel"].toString() };
    if (depthRemaining <= 0 || ! tree.hasType ("Split") || tree.getNumChildren() != 2) return {};
    const auto axis = tree["axis"].toString();
    if (axis != "horizontal" && axis != "vertical") return {};
    auto first = readLayout (tree.getChild (0), depthRemaining - 1);
    auto second = readLayout (tree.getChild (1), depthRemaining - 1);
    if (! first) return second;
    if (! second) return first;
    return VisualiserLayoutNode::split (axis == "horizontal" ? VisualiserSplitAxis::horizontal : VisualiserSplitAxis::vertical,
        std::move (*first), std::move (*second), static_cast<double> (tree.getProperty ("ratio", 0.5)));
}
}
juce::ValueTree storeVisualiserPreferences (const VisualiserOptions& o)
{
    juce::ValueTree t ("Visualiser");
    auto write = [&] (auto key, auto value) { t.setProperty (key, value, nullptr); };
    write ("tap", static_cast<int> (o.tap));
    write ("inputLeft", o.input.pair.left);
    write ("inputRight", o.input.pair.right);
    write ("inputMode", static_cast<int> (o.input.mode));
    write ("spectrogram", static_cast<int> (o.spectrogram));
    write ("spectrum", static_cast<int> (o.spectrum));
    write ("waveform", static_cast<int> (o.waveform));
    write ("stereo", static_cast<int> (o.stereo));
    write ("polarDetection", static_cast<int> (o.polarDetection));
    write ("polarScale", static_cast<int> (o.polarScale));
    write ("polarSampleScale", static_cast<int> (o.polarSampleScale));
    write ("midSideScale", static_cast<int> (o.midSideScale));
    write ("xyScale", static_cast<int> (o.xyScale));
    write ("observationMs", o.observationMs);
    write ("fanMeasure", static_cast<int> (o.fanMeasure));
    write ("persistenceMs", o.persistenceMs);
    write ("midSidePersistenceMs", o.midSidePersistenceMs);
    write ("waveformRms", o.waveformRms);
    write ("history", o.historySeconds);
    write ("bands", o.bands);
    write ("overview", o.overviewSeconds);
    write ("scope", o.scopeMs);
    write ("trail", o.trailMs);
    write ("amplitude", o.amplitude);
    write ("overlay", o.overlay);
    write ("peakHold", o.peakHold);
    write ("separateSpectrogramChannels", o.separateSpectrogramChannels);
    write ("separateSpectrumChannels", o.separateSpectrumChannels);
    for (size_t i = 0; i < o.palettes.size(); ++i)
        write ("palette" + juce::String (static_cast<int> (i)), static_cast<int> (o.palettes[i]));
    const auto frequency = [&] (const char* name, FrequencyOptions f)
    {
        juce::ValueTree child (name);
        child.setProperty ("scale", static_cast<int> (f.scale), nullptr);
        child.setProperty ("maximumHz", f.maximumHz, nullptr);
        child.setProperty ("levelRange", f.levelRange, nullptr);
        child.setProperty ("measure", static_cast<int> (f.measure), nullptr);
        t.appendChild (child, nullptr);
    };
    frequency ("HistoryFrequency", o.historyFrequency);
    frequency ("SpectrumFrequency", o.spectrumFrequency);
    const auto camera = [&] (const char* name, PlotCamera c)
    {
        juce::ValueTree child (name);
        child.setProperty ("yaw", c.yaw, nullptr);
        child.setProperty ("pitch", c.pitch, nullptr);
        child.setProperty ("zoom", c.zoom, nullptr);
        t.appendChild (child, nullptr);
    };
    camera ("WaterfallCamera", o.waterfallCamera);
    camera ("StereoCamera", o.stereoCamera);
    return t;
}

VisualiserOptions readVisualiserPreferences (const juce::ValueTree& t)
{
    VisualiserOptions o;
    o.tap = enumChoice (t, "tap", o.tap, static_cast<int> (visualiserTaps.size()));
    o.input.pair.left = enumChoice (t, "inputLeft", 0, maximumOutputChannels);
    o.input.pair.right = enumChoice (t, "inputRight", 1, maximumOutputChannels);
    o.input.mode = enumChoice (t, "inputMode", o.input.mode, 6);
    if (o.input.pair.left == o.input.pair.right && o.input.mode != VisualiserChannelMode::left
        && o.input.mode != VisualiserChannelMode::right) o.input.pair = {};
    o.spectrogram = enumChoice (t, "spectrogram", o.spectrogram, 2);
    o.spectrum = enumChoice (t, "spectrum", o.spectrum, 2);
    o.waveform = enumChoice (t, "waveform", o.waveform, 2);
    o.stereo = enumChoice (t, "stereo", o.stereo, 6);
    o.polarDetection = enumChoice (t, "polarDetection", o.polarDetection, 3);
    o.polarScale = enumChoice (t, "polarScale", o.polarScale, 2);
    o.polarSampleScale = enumChoice (t, "polarSampleScale", o.polarSampleScale, 2);
    o.midSideScale = enumChoice (t, "midSideScale", o.midSideScale, 2);
    o.xyScale = enumChoice (t, "xyScale", o.xyScale, 2);
    o.observationMs = choice (t, "observationMs", o.observationMs, { 50, 80, 100, 200 });
    o.fanMeasure = enumChoice (t, "fanMeasure", o.fanMeasure, 3);
    const auto durations = { 100, 250, 450, 900 };
    o.persistenceMs = choice (t, "persistenceMs", o.persistenceMs, durations);
    // Older panels stored one duration for both point displays.
    const auto midSideDefault = t.hasProperty ("persistenceMs") ? o.persistenceMs : o.midSidePersistenceMs;
    o.midSidePersistenceMs = choice (t, "midSidePersistenceMs", midSideDefault, durations);
    o.waveformRms = choice (t, "waveformRms", 0, { 0, 1 }) == 1;
    o.historySeconds = choice (t, "history", o.historySeconds, { 5, 8, 15, 30, 60 });
    o.bands = choice (t, "bands", o.bands, { 32, 64, 128 });
    o.overviewSeconds = choice (t, "overview", o.overviewSeconds, { 1, 5, 15, 30, 60 });
    o.scopeMs = choice (t, "scope", o.scopeMs, { 5, 10, 20, 50, 100 });
    o.trailMs = choice (t, "trail", o.trailMs, { 100, 500, 1000, 2000 });
    const auto amplitude = t.getProperty ("amplitude", o.amplitude).toString();
    auto cursor = amplitude.getCharPointer();
    const auto parsed = juce::CharacterFunctions::readDoubleValue (cursor);
    if (cursor.isEmpty() && amplitude.isNotEmpty())
        for (float value : { 0.f, 0.25f, 0.5f, 1.f })
            if (juce::exactlyEqual (parsed, static_cast<double> (value))) o.amplitude = value;
    o.overlay = choice (t, "overlay", 0, { 0, 1 }) == 1;
    o.peakHold = choice (t, "peakHold", 0, { 0, 1 }) == 1;
    o.separateSpectrogramChannels = choice (t, "separateSpectrogramChannels", 0, { 0, 1 }) == 1;
    o.separateSpectrumChannels = choice (t, "separateSpectrumChannels", 0, { 0, 1 }) == 1;
    for (size_t i = 0; i < o.palettes.size(); ++i)
        o.palettes[i] = enumChoice (t, "palette" + juce::String (static_cast<int> (i)), o.palettes[i], 8);
    const auto frequency = [&] (const char* name, FrequencyOptions& f)
    {
        const auto child = t.getChildWithName (name);
        f.scale = enumChoice (child, "scale", f.scale, 3);
        f.measure = enumChoice (child, "measure", f.measure, 4);
        f.maximumHz = choice (child, "maximumHz", f.maximumHz, { 0, 2000, 10000, 20000 });
        f.levelRange = choice (child, "levelRange", f.levelRange, { 60, 90, 120 });
    };
    frequency ("HistoryFrequency", o.historyFrequency);
    frequency ("SpectrumFrequency", o.spectrumFrequency);
    const auto camera = [&] (const char* name, PlotCamera& c)
    {
        const auto child = t.getChildWithName (name);
        const auto read = [&] (const char* key, float fallback, float low, float high)
        {
            const auto value = static_cast<float> (child.getProperty (key, fallback));
            return std::isfinite (value) ? std::clamp (value, low, high) : fallback;
        };
        c.yaw = read ("yaw", c.yaw, -juce::MathConstants<float>::pi, juce::MathConstants<float>::pi);
        c.pitch = read ("pitch", c.pitch, -1.5f, 1.5f);
        c.zoom = read ("zoom", c.zoom, 0.4f, 2.5f);
    };
    camera ("WaterfallCamera", o.waterfallCamera);
    camera ("StereoCamera", o.stereoCamera);
    return o;
}


juce::ValueTree storeVisualiserWorkspace (const VisualiserWorkspaceState& state)
{
    juce::ValueTree workspace ("VisualiserWorkspace"), panels ("Panels"), windows ("Windows");
    const auto record = [] (const VisualiserPanelState& panel, const char* type)
    {
        juce::ValueTree item (type);
        item.setProperty ("id", panel.id, nullptr);
        item.setProperty ("plot", static_cast<int> (panel.plot), nullptr);
        item.appendChild (storeVisualiserPreferences (panel.options), nullptr);
        return item;
    };
    for (const auto& panel : state.panels) panels.appendChild (record (panel, "Panel"), nullptr);
    for (const auto& window : state.windows)
    {
        auto item = record (window.panel, "Window");
        item.setProperty ("bounds", window.placement.bounds, nullptr);
        item.setProperty ("pinned", window.placement.pinned, nullptr);
        windows.appendChild (item, nullptr);
    }
    workspace.appendChild (panels, nullptr);
    workspace.appendChild (windows, nullptr);
    if (state.layout)
    {
        juce::ValueTree layout ("Layout");
        layout.appendChild (storeLayout (*state.layout), nullptr);
        workspace.appendChild (layout, nullptr);
    }
    return workspace;
}

VisualiserWorkspaceState readVisualiserWorkspace (const juce::ValueTree& appState)
{
    VisualiserWorkspaceState state;
    const auto workspace = appState.getChildWithName ("VisualiserWorkspace");
    if (! workspace.isValid())
    {
        const auto legacy = readVisualiserPreferences (appState.getChildWithName ("Visualiser"));
        state.panels = defaultVisualiserPanels (legacy);
        constexpr std::array keys { "Spectrogram", "Spectrum", "Waveform", "Stereo" };
        const auto windows = appState.getChildWithName ("VisualiserWindows");
        for (size_t i = 0; i < keys.size(); ++i)
        {
            const auto entry = windows.getChildWithName (keys[i]);
            if (entry.isValid()) state.windows.push_back ({
                { "window-" + juce::String (static_cast<int> (i)), static_cast<VisualiserPlot> (i), legacy },
                { entry["bounds"].toString(), entry["pinned"].toString() == "1" } });
        }
        return state;
    }
    state.panels.clear();
    juce::StringArray ids;
    const auto readPanel = [&] (const juce::ValueTree& item) -> std::optional<VisualiserPanelState>
    {
        const auto id = item["id"].toString();
        if (id.isEmpty() || ids.contains (id)) return std::nullopt;
        const auto value = item["plot"].toString();
        for (auto plot : visualiserPlots)
            if (value == juce::String (static_cast<int> (plot)))
            {
                ids.add (id);
                return VisualiserPanelState { id, plot, readVisualiserPreferences (item.getChildWithName ("Visualiser")) };
            }
        return std::nullopt;
    };
    for (const auto& item : workspace.getChildWithName ("Panels"))
        if (item.hasType ("Panel"))
            if (auto panel = readPanel (item)) state.panels.push_back (std::move (*panel));
    for (const auto& item : workspace.getChildWithName ("Windows"))
        if (item.hasType ("Window"))
            if (auto panel = readPanel (item)) state.windows.push_back ({ std::move (*panel),
                { item["bounds"].toString(), item["pinned"].toString() == "1" } });
    juce::StringArray panelIds;
    for (const auto& panel : state.panels) panelIds.add (panel.id);
    state.layout = reconcileVisualiserLayout (
        readLayout (workspace.getChildWithName ("Layout").getChild (0), panelIds.size()), panelIds);
    return state;
}
