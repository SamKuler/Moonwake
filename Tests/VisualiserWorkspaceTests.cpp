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
        first.options.spectrumFrequency.scale = VisualiserScale::linear;
        first.options.palettes[1] = SignalPalette::ice;
        first.options.waterfallCamera = { 0.25f, -0.5f, 2.f };
        auto second = makeVisualiserPanel (VisualiserPlot::spectrum);
        second.options.spectrumFrequency.scale = VisualiserScale::mel;
        second.options.bands = 128;
        second.options.palettes[1] = SignalPalette::viridis;
        second.options.stereoCamera = { -1.f, 0.75f, 0.5f };
        saved.visualiserWorkspace.panels = { first, second };
        auto a = makeVisualiserPanel (VisualiserPlot::stereo), b = makeVisualiserPanel (VisualiserPlot::stereo);
        a.options.stereo = StereoMode::polarSample;
        b.options.stereo = StereoMode::polarLevel;
        saved.visualiserWorkspace.windows = { { a, { "10 20 640 360", true } }, { b, { "700 40 440 480", false } } };
        const auto document = AppStateStore::toValueTree (saved).createXml();
        expect (document != nullptr);
        if (! document) return;
        const auto loaded = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*document));
        expect (loaded.visualiserWorkspace == saved.visualiserWorkspace);
        expect (first.id != second.id && a.id != b.id && first.id != a.id);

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
