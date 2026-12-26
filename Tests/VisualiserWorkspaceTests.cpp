#include "state/VisualiserPreferences.h"
#include "state/AppStateStore.h"

class VisualiserWorkspaceTests final : public juce::UnitTest
{
public:
    VisualiserWorkspaceTests() : UnitTest ("Visualiser workspace state", "state") {}
    void runTest() override
    {
        beginTest ("Repeated plot types retain independent identities, preferences, cameras and placements");
        PlayerAppState saved;
        auto first = makeVisualiserPanel (VisualiserPlot::spectrum);
        first.options.tap = VisualiserTap::input;
        first.options.spectrumFrequency.scale = VisualiserScale::linear;
        first.options.spectrumFrequency.measure = BandMeasure::rms;
        first.options.historyFrequency.measure = BandMeasure::energy;
        first.options.historySeconds = 8;
        first.options.waveformRms = true;
        first.options.palettes[1] = SignalPalette::ice;
        first.options.input = { { 4, 5 }, VisualiserChannelMode::midSide };
        first.options.waterfallCamera = { 0.25f, -0.5f, 2.f };
        auto second = makeVisualiserPanel (VisualiserPlot::spectrum);
        second.options.tap = VisualiserTap::monitor;
        second.options.spectrumFrequency.scale = VisualiserScale::mel;
        second.options.bands = 128;
        second.options.input = { { 8, 9 }, VisualiserChannelMode::side };
        second.options.palettes[1] = SignalPalette::viridis;
        second.options.stereoCamera = { -1.f, 0.75f, 0.5f };
        saved.visualiserWorkspace.panels = { first, second };
        auto a = makeVisualiserPanel (VisualiserPlot::stereo), b = makeVisualiserPanel (VisualiserPlot::stereo);
        a.options.stereo = StereoMode::polarSample;
        a.options.polarSampleScale = TraceScale::absolute;
        a.options.xyScale = TraceScale::absolute;
        a.options.observationMs = 200;
        a.options.persistenceMs = 900;
        a.options.fanMeasure = FanMeasure::peak;
        a.options.tap = VisualiserTap::monitor;
        a.options.input.pair = { 6, 7 };
        b.options.stereo = StereoMode::polarLevel;
        b.options.polarDetection = PolarDetection::envelope;
        b.options.polarScale = PolarScale::linear;
        b.options.midSideScale = TraceScale::absolute;
        b.options.midSidePersistenceMs = 250;
        b.options.input.pair = { 2, 3 };
        saved.visualiserWorkspace.windows = { { a, { "10 20 640 360", true } }, { b, { "700 40 440 480", false } } };
        const auto document = AppStateStore::toValueTree (saved).createXml();
        expect (document != nullptr);
        if (! document) return;
        const auto loaded = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*document));
        expect (loaded.visualiserWorkspace == saved.visualiserWorkspace);
        expect (first.id != second.id && a.id != b.id && first.id != a.id);

        beginTest ("A saved shared persistence survives migration without overriding the new Auto scales");
        juce::ValueTree legacyScope ("Visualiser");
        legacyScope.setProperty ("persistenceMs", 250, nullptr);
        const auto restoredScope = readVisualiserPreferences (legacyScope);
        expectEquals (restoredScope.midSidePersistenceMs, 250);
        expectEquals (restoredScope.persistenceMs, 250);
        expect (restoredScope.midSideScale == TraceScale::automatic && restoredScope.polarSampleScale == TraceScale::automatic);

        beginTest ("Nested splits and user proportions survive XML and disk state restoration");
        VisualiserWorkspaceState arranged;
        arranged.panels = { first, second, makeVisualiserPanel (VisualiserPlot::stereo), makeVisualiserPanel (VisualiserPlot::spectrogram) };
        const auto& c = arranged.panels[2].id;
        const auto& d = arranged.panels[3].id;
        arranged.layout = VisualiserLayoutNode::split (VisualiserSplitAxis::vertical,
            VisualiserLayoutNode::split (VisualiserSplitAxis::horizontal, { first.id },
                VisualiserLayoutNode::split (VisualiserSplitAxis::horizontal, { second.id }, { c }, 0.6), 0.34), { d }, 0.7);
        juce::ValueTree arrangedState ("MoonwakeState");
        arrangedState.appendChild (storeVisualiserWorkspace (arranged), nullptr);
        expect (readVisualiserWorkspace (juce::ValueTree::fromXml (*arrangedState.createXml())) == arranged);

        beginTest ("Removing and docking leaves collapses empty branches and retains panel identity");
        auto layout = arranged.layout;
        expect (dockVisualiserLayoutPanel (layout, c, second.id, VisualiserDockEdge::bottom));
        expect (visualiserLayoutPanels (*layout) == juce::StringArray { first.id, second.id, c, d });
        const auto kept = reconcileVisualiserLayout (layout, { first.id, c });
        expect (kept && ! kept->isLeaf() && kept->children[0].panelId == first.id && kept->children[1].panelId == c);
        const auto unchanged = layout;
        expect (! dockVisualiserLayoutPanel (layout, c, c, VisualiserDockEdge::left) && layout == unchanged);
        expect (! dockVisualiserLayoutPanel (layout, c, "missing", VisualiserDockEdge::left) && layout == unchanged);
        expect (dockVisualiserLayoutPanel (layout, d, {}, VisualiserDockEdge::left));
        expect (layout->axis == VisualiserSplitAxis::horizontal && layout->children[0].panelId == d);
        expect (! reconcileVisualiserLayout (layout, {}).has_value());

        beginTest ("Corrupt saved layouts recover every available panel once with finite proportions");
        auto damaged = storeVisualiserWorkspace (arranged);
        auto rootSplit = damaged.getChildWithName ("Layout").getChild (0);
        rootSplit.setProperty ("ratio", "nan", nullptr);
        auto upper = rootSplit.getChild (0);
        upper.getChild (1).getChild (0).setProperty ("panel", first.id, nullptr);
        upper.getChild (1).getChild (1).setProperty ("panel", "missing", nullptr);
        juce::ValueTree damagedState ("MoonwakeState");
        damagedState.appendChild (damaged, nullptr);
        const auto repaired = readVisualiserWorkspace (damagedState);
        expect (repaired.layout.has_value());
        if (repaired.layout)
        {
            const auto ids = visualiserLayoutPanels (*repaired.layout);
            expectEquals (ids.size(), 4);
            for (const auto& panel : arranged.panels) expect (ids.contains (panel.id));
            juce::ValueTree repairedState ("MoonwakeState");
            repairedState.appendChild (storeVisualiserWorkspace (repaired), nullptr);
            expect (readVisualiserWorkspace (repairedState) == repaired);
        }

        beginTest ("Full frequency range survives persistence alongside explicit fixed limits");
        VisualiserOptions fullRange;
        fullRange.historyFrequency.maximumHz = 0;
        fullRange.spectrumFrequency.maximumHz = 0;
        expect (readVisualiserPreferences (storeVisualiserPreferences (fullRange)) == fullRange);
        fullRange.spectrumFrequency.maximumHz = 20000;
        expect (readVisualiserPreferences (storeVisualiserPreferences (fullRange)) == fullRange);

        beginTest ("An intentionally empty dashboard survives saving and reopening");
        saved.visualiserWorkspace.panels.clear();
        expect (AppStateStore::fromValueTree (AppStateStore::toValueTree (saved)).visualiserWorkspace.panels.empty());

        beginTest ("Legacy global options and four window placements migrate without opening windows");
        juce::ValueTree legacy ("MoonwakeState");
        VisualiserOptions options;
        options.spectrum = SpectrumMode::bars;
        options.bands = 64;
        options.stereo = StereoMode::fan;
        legacy.appendChild (storeVisualiserPreferences (options), nullptr);
        juce::ValueTree windows ("VisualiserWindows"), placement ("Stereo");
        placement.setProperty ("bounds", "30 40 500 320", nullptr);
        placement.setProperty ("pinned", true, nullptr);
        windows.appendChild (placement, nullptr);
        legacy.appendChild (windows, nullptr);
        const auto migrated = readVisualiserWorkspace (legacy);
        expectEquals (static_cast<int> (migrated.panels.size()), 4);
        for (size_t i = 0; i < migrated.panels.size(); ++i)
        {
            expect (migrated.panels[i].plot == visualiserPlots[i]);
            expect (migrated.panels[i].options == options);
        }
        expectEquals (static_cast<int> (migrated.windows.size()), 1);
        if (! migrated.windows.empty())
        {
            expect (migrated.windows[0].panel.plot == VisualiserPlot::stereo);
            expect (migrated.windows[0].panel.options == options);
            expect (migrated.windows[0].placement == VisualiserWindowPlacement { "30 40 500 320", true });
        }
        juce::ValueTree converted ("MoonwakeState");
        converted.appendChild (storeVisualiserWorkspace (migrated), nullptr);
        expect (readVisualiserWorkspace (converted) == migrated);

        beginTest ("Legacy input defaults and invalid persisted channel selections resolve to usable inputs");
        juce::ValueTree oldOptions ("Visualiser");
        expect (readVisualiserPreferences (oldOptions).input == VisualiserInput {});
        expect (readVisualiserPreferences (oldOptions).tap == VisualiserTap::output);
        oldOptions.setProperty ("tap", 0, nullptr);
        expect (readVisualiserPreferences (oldOptions).tap == VisualiserTap::output);
        oldOptions.setProperty ("tap", 1, nullptr);
        expect (readVisualiserPreferences (oldOptions).tap == VisualiserTap::input);
        oldOptions.setProperty ("tap", 99, nullptr);
        expect (readVisualiserPreferences (oldOptions).tap == VisualiserTap::output);
        auto invalid = storeVisualiserPreferences (first.options);
        invalid.setProperty ("inputLeft", -1, nullptr);
        invalid.setProperty ("inputRight", maximumOutputChannels, nullptr);
        invalid.setProperty ("inputMode", 99, nullptr);
        expect (readVisualiserPreferences (invalid).input == VisualiserInput {});
        invalid.setProperty ("inputLeft", 5, nullptr);
        invalid.setProperty ("inputRight", 5, nullptr);
        expect (readVisualiserPreferences (invalid).input.pair == VisualiserChannelPair {});

        beginTest ("Invalid or duplicate stored instance identifiers cannot alias a different panel");
        auto tree = storeVisualiserWorkspace (saved.visualiserWorkspace);
        auto panels = tree.getChildWithName ("Panels");
        juce::ValueTree valid ("Panel");
        valid.setProperty ("id", "valid", nullptr);
        valid.setProperty ("plot", 1, nullptr);
        panels.appendChild (valid, nullptr);
        auto duplicate = valid.createCopy();
        duplicate.setProperty ("plot", 2, nullptr);
        panels.appendChild (duplicate, nullptr);
        auto unknown = valid.createCopy();
        unknown.setProperty ("id", "unknown", nullptr);
        unknown.setProperty ("plot", 99, nullptr);
        panels.appendChild (unknown, nullptr);
        juce::ValueTree app ("MoonwakeState");
        app.appendChild (tree, nullptr);
        const auto recovered = readVisualiserWorkspace (app);
        expectEquals (static_cast<int> (recovered.panels.size()), 1);
        if (! recovered.panels.empty()) expect (recovered.panels[0].plot == VisualiserPlot::spectrum);
        expect (recovered.windows == saved.visualiserWorkspace.windows);
    }
};
static VisualiserWorkspaceTests visualiserWorkspaceTests;
