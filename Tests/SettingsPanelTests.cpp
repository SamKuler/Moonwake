#include "fixtures/TestComponentPeer.h"
#include "app/ProductIdentity.h"
#include "fixtures/SkinTestControl.h"
#include "ui/settings/AudioSettingsPanel.h"
#include "ui/settings/MusicDirectoriesPanel.h"
#include "ui/settings/PluginSettingsPanel.h"
#include "ui/settings/SkinLibraryPanel.h"
#include "ui/settings/SettingsSkinContext.h"
#include "ui/settings/LyricsAppearancePanel.h"
#include "ui/settings/DailyListeningSettingsPanel.h"
#include "ui/SkinLayoutHost.h"
#include "ui/PresetControls.h"
#include "ui/LoudnessControls.h"
#include "ui/OutputCalibrationComponent.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/SkinTableListBox.h"
#include "plugins/PluginManager.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <map>

namespace
{

class PanelDesktopBackend final : public DesktopBackend
{
public:
    bool install (int, DesktopShortcut) override { return true; }
    void remove (int) override {}
    void refresh() override {}
};

class PanelAudioBackend final : public IAudioDeviceBackend
{
public:
    struct Capability
    {
        juce::Array<double> rates;
        juce::Array<int> buffers;
        int outputs = 0;
    };

    PanelAudioBackend()
    {
        capabilities.emplace ("Built-in Output",
                              Capability { { 44100.0, 48000.0 }, { 128, 256 }, 2 });
        capabilities.emplace ("Aggregate 10ch",
                              Capability { { 48000.0, 96000.0 }, { 64, 128, 256 }, 10 });
        setup.outputDeviceName = "Built-in Output";
        setup.sampleRate = 48000.0;
        setup.bufferSize = 256;
        setup.useDefaultOutputChannels = false;
        setup.outputChannels.setRange (0, 2, true);
    }

    juce::String initialiseWithDefaultDevices (int, int) override { return initialisationError; }
    juce::StringArray getOutputDeviceNames() const override
    {
        return { "Built-in Output", "Aggregate 10ch" };
    }
    AudioDeviceBackendState getCurrentDeviceState() const override
    {
        AudioDeviceBackendState state;
        const auto found = capabilities.find (setup.outputDeviceName);
        if (found == capabilities.end()) return state;
        state.open = true;
        state.name = setup.outputDeviceName;
        state.sampleRate = setup.sampleRate;
        state.sampleRates = found->second.rates;
        state.bufferSize = setup.bufferSize;
        state.bufferSizes = found->second.buffers;
        state.availableOutputChannels = found->second.outputs;
        state.activeOutputChannels = setup.outputChannels;
        for (int channel = 0; channel < found->second.outputs; ++channel)
            state.outputChannelNames.add ("Line Output " + juce::String (channel + 1));
        return state;
    }
    juce::AudioDeviceManager::AudioDeviceSetup getAudioDeviceSetup() const override
    {
        return setup;
    }
    juce::String setAudioDeviceSetup (
        const juce::AudioDeviceManager::AudioDeviceSetup& requested, bool) override
    {
        if (nextError.isNotEmpty())
        {
            auto result = nextError;
            nextError.clear();
            return result;
        }
        const auto found = capabilities.find (requested.outputDeviceName);
        if (found == capabilities.end()) return "Unknown device.";
        auto applied = requested;
        if (applied.sampleRate == 0.0) applied.sampleRate = found->second.rates.getFirst();
        if (applied.bufferSize == 0) applied.bufferSize = found->second.buffers.getFirst();
        if (applied.outputChannels.countNumberOfSetBits() > found->second.outputs)
            return "Not enough outputs.";
        setup = applied;
        return {};
    }
    void addAudioCallback (juce::AudioIODeviceCallback*) override {}
    void removeAudioCallback (juce::AudioIODeviceCallback*) override {}

    juce::AudioDeviceManager::AudioDeviceSetup setup;
    juce::String nextError;
    juce::String initialisationError;

private:
    std::map<juce::String, Capability> capabilities;
};

class DeviceRefreshTests final : public juce::UnitTest
{
public:
    DeviceRefreshTests() : juce::UnitTest ("Audio settings device refresh", "ui") {}
    void runTest() override
    {
        beginTest ("An output change during input discovery is picked up on the next poll without recursively probing devices");
        struct Controller final : PlayerController
        {
            Controller() : PlayerController (std::make_unique<PanelAudioBackend>()) {}
            std::function<void()> deviceChanged;
            std::vector<LiveInputDevice> getAudioInputDevices() const override
            {
                if (deviceChanged) deviceChanged();
                return {};
            }
        } controller;
        int scans = 0;
        controller.deviceChanged = [&]
        {
            if (++scans <= 3)
                expect (controller.setMonitorMode (scans % 2 == 1 ? MonitorMode::binaural : MonitorMode::speakers).isEmpty());
        };
        AudioSettingsPanel panel (controller);
        expectEquals (scans, 1);
        controller.deviceChanged = {};
        panel.refreshLiveInputStatus();
        expect (panel.channelLayoutControl().isItemEnabled (static_cast<int> (OutputLayout::nineOneSix) + 1));
    }
} deviceRefreshTests;

juce::File freshPanelDirectory (const juce::String& name)
{
    const auto result = juce::File::getCurrentWorkingDirectory()
                            .getChildFile ("build")
                            .getChildFile ("settings-panel-tests")
                            .getChildFile (name + "-" + juce::Uuid().toString());
    result.createDirectory();
    return result;
}

juce::File writeDeveloperSkin (const juce::File& root)
{
    const auto source = root.getChildFile ("developer-skin");
    source.createDirectory();
    source.getChildFile ("manifest.json").replaceWithText (R"json({
      "skinApi": 1,
      "id": "com.example.settings-developer",
      "name": "Settings Developer",
      "version": "1.0.0",
      "author": { "name": "Tests" },
      "minAppVersion": "0.1.0",
      "extends": "builtin.foundation",
      "capabilities": ["tokens"],
      "entrypoints": { "tokens": "tokens.json" }
    })json");
    source.getChildFile ("tokens.json").replaceWithText (
        R"json({"colors":{"settingsTest":"#cc8844"}})json");
    return source;
}

juce::File writeImportableSkin (const juce::File& root, int index)
{
    const auto source = root.getChildFile ("import-skin-" + juce::String (index));
    source.createDirectory();
    source.getChildFile ("manifest.json").replaceWithText (
        juce::String (R"json({
          "skinApi": 1,
          "id": "com.example.settingsskin)json") + juce::String (index) + R"json(",
          "name": "Scrollable Skin )json" + juce::String (index) + R"json(",
          "version": "1.0.0",
          "author": { "name": "Tests" },
          "minAppVersion": "0.1.0",
          "extends": "builtin.foundation",
          "capabilities": ["tokens"],
          "entrypoints": { "tokens": "tokens.json" }
        })json");
    source.getChildFile ("tokens.json").replaceWithText (
        "{\"colors\":{\"scrollProbe\":\"#"
        + juce::Colour::fromHSV (static_cast<float> (index) / 12.0f,
                                 0.5f, 0.8f, 1.0f)
              .toDisplayString (false)
        + "\"}}");
    return source;
}

juce::MouseEvent wheelEventFor (juce::Component& component)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(),
             { 1.0f, 1.0f }, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
             &component, &component, now, { 1.0f, 1.0f }, now, 1, false };
}

juce::ComboBox* routingSelector (juce::ListBox& list, int row)
{
    auto* component = list.getComponentForRowNumber (row);
    if (component != nullptr)
        for (auto* child : component->getChildren())
            if (auto* selector = dynamic_cast<juce::ComboBox*> (child)) return selector;
    return nullptr;
}

SkinRenderStyleEntry geometrySlot (juce::Colour colour)
{
    SkinRenderStyleEntry entry;
    entry.renderer.target = SkinRenderTarget::label;
    entry.renderer.worstCaseOperations = 1;
    SkinRenderLayer layer;
    layer.id = "geometry";
    layer.primitive = SkinPrimitive::rectangle;
    const auto property = [&] (const juce::String& name, SkinCompiledRenderValue value)
    {
        const auto* descriptor = skinRenderPropertyDescriptor (layer.primitive, name);
        layer.properties[name] = { std::move (value), descriptor->fallback,
                                    descriptor, false, {}, {}, 0, {} };
    };
    property ("frame.anchor", juce::String ("bounds"));
    property ("visible", true);
    property ("opacity", 1.0);
    property ("transform.scaleX", 1.0);
    property ("transform.scaleY", 1.0);
    property ("fill", colour);
    entry.renderer.baseLayers.push_back (std::move (layer));
    return entry;
}

juce::Rectangle<int> colourBounds (const juce::Image& image, juce::Colour colour)
{
    juce::Rectangle<int> result;
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
            if (image.getPixelAt (x, y) == colour)
                result = result.getUnion ({ x, y, 1, 1 });
    return result;
}

struct PanelSkin
{
    PanelSkin() : adapter ([this] (const juce::Component&, SkinRenderTarget target,
                                   const juce::String& style)
    {
        return JuceSkinAdapter::RuntimeBinding { compiled ? compiled->resolveStyle (target, style) : nullptr,
            session ? &session->animations() : nullptr, session.get(), false, session.get() };
    }, renderer)
    {
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        if (package) compiled = SkinCompiler::compile (*package, {}, report);
    }

    SkinValidationReport report;
    std::shared_ptr<const CompiledSkin> compiled;
    std::shared_ptr<SkinSession> session;
    SkinRenderer renderer;
    JuceSkinAdapter adapter;
};

SkinRenderPropertyBinding rowMetric (juce::StringRef name, double value)
{
    const auto& descriptor = skinRowLayoutMetricDescriptor (name);
    return { SkinCompiledRenderValue { value }, descriptor.fallback,
             &descriptor, false, {}, {}, 0, {} };
}

SkinRenderPropertyBinding rowFrameNumber (juce::StringRef field, double value)
{
    const auto* descriptor = skinRenderPropertyDescriptor (
        SkinPrimitive::rectangle, "frame." + juce::String (field));
    return { SkinCompiledRenderValue { value }, descriptor->fallback,
             descriptor, false, {}, {}, 0, {} };
}

class SettingsPanelTests final : public juce::UnitTest
{
public:
    SettingsPanelTests() : UnitTest ("SettingsPanel", "ui") {}

    void runTest() override
    {
        beginTest ("effect chooser selection and activation use the shared plug-in list");
        {
            PluginCatalogList chooser (nullptr, "player.chooseAnEffect");
            const auto language = I18n::currentLanguage();
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            expectEquals (chooser.getName(), I18n::tr ("player.chooseAnEffect"));
            expectEquals (chooser.getTitle(), chooser.getName());
            I18n::setLanguage (language);
            expectEquals (chooser.getTitle(), I18n::tr ("player.chooseAnEffect"));
            juce::Array<juce::PluginDescription> plugins;
            for (const auto* name : { "Compressor", "Equalizer", "Reverb" })
            {
                juce::PluginDescription plugin;
                plugin.name = name;
                plugin.pluginFormatName = "VST3";
                plugins.add (plugin);
            }
            int selected = -1, changes = 0, activations = 0;
            chooser.onSelectionChanged = [&] (int row) { selected = row; ++changes; };
            chooser.onActivate = [&] { ++activations; };
            chooser.setPlugins (plugins, {}, false);
            expect (chooser.getWantsKeyboardFocus());
            chooser.setSelectedPlugin (1);
            expectEquals (changes, 0, "Restoring a selection must not change the model");
            chooser.selectRow (2);
            expectEquals (selected, 2);
            expectEquals (changes, 1);
            expect (chooser.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
            expectEquals (activations, 1);
            chooser.setPlugins ({}, {}, true);
            expect (! chooser.getWantsKeyboardFocus(), "Empty results must not create an invisible Tab stop");
            expectEquals (changes, 1, "Refreshing the filter must not report a user selection");
        }

        const bool nativeUi = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_NATIVE_UI_TESTS", {}) == "1";
        const auto expectAccessibleList = [this, nativeUi] (
            juce::Component& component, int expectedRows,
            juce::StringRef expectedFirstRowText, bool firstRowSelected)
        {
            component.setVisible (true);
            // Cocoa accessibility requires a real NSView; the ordinary suite stays offscreen.
            if (! nativeUi) return;
            juce::Component accessibilityHost;
            accessibilityHost.setBounds (0, 0,
                                          juce::jmax (1, component.getWidth()),
                                          juce::jmax (1, component.getHeight()));
            accessibilityHost.addAndMakeVisible (component);
            accessibilityHost.addToDesktop (0);
            auto* handler = component.getAccessibilityHandler();
            expect (handler != nullptr);
            if (handler == nullptr)
                return;
            expect (handler->getRole() == juce::AccessibilityRole::list);
            auto* table = handler->getTableInterface();
            expect (table != nullptr);
            if (table == nullptr)
                return;
            expectEquals (table->getNumRows(), expectedRows);
            if (expectedRows <= 0)
                return;
            auto* row = table->getRowHandler (0);
            expect (row != nullptr);
            if (row == nullptr)
                return;
            expect (row->getTitle().containsIgnoreCase (expectedFirstRowText));
            expect (row->getCurrentState().isSelected() == firstRowSelected);
        };

        PanelSkin foundationSkin;
        beginTest ("settings text slots keep skin-defined insets, column gaps and separated metadata lines");
        {
            expect (foundationSkin.compiled != nullptr, foundationSkin.report.toText());
            if (! foundationSkin.compiled) return;
            std::map<juce::String, SkinRenderStyleEntry> slots {
                { "name", geometrySlot (juce::Colours::red) },
                { "detail", geometrySlot (juce::Colours::green) },
                { "data", geometrySlot (juce::Colours::blue) },
                { "status", geometrySlot (juce::Colours::yellow) }
            };
            std::map<SkinRenderTarget, SkinRenderStyleEntry> owners;
            for (const auto target : { SkinRenderTarget::channelMap,
                                       SkinRenderTarget::pluginList, SkinRenderTarget::skinList })
            {
                auto& entry = owners[target];
                entry = *foundationSkin.compiled->resolveStyle (target, {});
                entry.slotStyles = {
                    { "header.label", "name" }, { "empty.message", "status" },
                    { "row.source", "name" }, { "row.destination", "data" },
                    { "row.name", "name" }, { "row.manufacturer", "detail" },
                    { "row.format", "data" }, { "row.author", "detail" },
                    { "row.version", "data" }, { "row.status", "status" }
                };
                entry.renderer.rowLayout->base.headerHeight = rowMetric ("headerHeight", 32);
            }
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target,
                                          const juce::String& style)
            {
                if (target == SkinRenderTarget::label)
                {
                    const auto found = slots.find (style);
                    return JuceSkinAdapter::RuntimeBinding {
                        found != slots.end() ? &found->second : nullptr };
                }
                const auto found = owners.find (target);
                return JuceSkinAdapter::RuntimeBinding {
                    found != owners.end() ? &found->second : nullptr };
            }, renderer);
            PlayerController controller (std::make_unique<PanelAudioBackend>());
            juce::KnownPluginList plugins;
            juce::PluginDescription description;
            description.name = "Concert Hall Reverb";
            description.manufacturerName = "Example Audio";
            description.pluginFormatName = "AudioUnit";
            description.fileOrIdentifier = "test:concert-hall";
            plugins.addType (description);
            description.name = "Stereo Delay";
            description.fileOrIdentifier = "test:stereo-delay";
            description.uniqueId = 2;
            plugins.addType (description);
            StateRestoreResult restored;
            restored.pluginCache = plugins.createXml();
            expect (controller.applyPreparedState (std::move (restored)));
            AudioSettingsPanel audio (controller, &adapter);
            PluginSettingsPanel effects (controller, &adapter);
            const auto paintRow = [&] (juce::Component& component, int width)
            {
                auto* list = dynamic_cast<juce::ListBox*> (&component);
                expect (list != nullptr);
                juce::Image image (juce::Image::ARGB, width, list->getRowHeight(), true);
                juce::Graphics graphics (image);
                list->getListBoxModel()->paintListBoxItem (0, graphics, width, list->getRowHeight(), false);
                return image;
            };
            for (auto* component : { &audio.channelMapControl(), &effects.knownListControl() })
            {
                component->setBounds (0, 0, 520, 160);
                auto* list = dynamic_cast<juce::ListBox*> (component);
                expect (list != nullptr);
                if (list == nullptr) continue;
                expectEquals (list->getOutlineThickness(), 0);
                const auto row = paintRow (*component, 520);
                auto* header = list->getHeaderComponent();
                const auto image = header->createComponentSnapshot (header->getLocalBounds());
                expectEquals (colourBounds (image, juce::Colours::red).getX(), 10);
                expectEquals (colourBounds (row, juce::Colours::red).getX(), 10);
            }
            for (const auto width : { 180, 320, 520 })
            {
                const auto image = paintRow (effects.knownListControl(), width);
                const auto name = colourBounds (image, juce::Colours::red);
                const auto maker = colourBounds (image, juce::Colours::green);
                const auto format = colourBounds (image, juce::Colours::blue);
                expect (! name.isEmpty() && ! maker.isEmpty() && ! format.isEmpty());
                expect (! name.intersects (maker) && ! name.intersects (format)
                        && ! maker.intersects (format));
                expect (format.getX() - juce::jmax (name.getRight(), maker.getRight()) >= 12);
                if (width < 420)
                {
                    expect (maker.getY() - name.getBottom() >= 2);
                    expect (maker.getHeight() >= 15);
                }
                else expect (maker.getX() - name.getRight() >= 12);
                expectEquals (format.getRight(), width - 10);
            }

            const auto root = freshPanelDirectory ("text-geometry");
            SkinManager manager;
            SkinValidationReport report;
            expect (manager.initialise (root.getChildFile ("installed"), report), report.toText());
            const auto importReport = manager.importSkin (writeImportableSkin (root, 0));
            expect (! importReport.hasErrors(), importReport.toText());
            SkinLibraryPanel skins (manager, &adapter);
            skins.libraryControl().setBounds (0, 0, 520, 168);
            if (auto* list = dynamic_cast<juce::ListBox*> (&skins.libraryControl()))
            {
                expectEquals (skins.skinCount(), 2);
                expectEquals (list->getOutlineThickness(), 0);
                expectEquals (list->getRowHeight(), 56);
                expectEquals (list->getViewport()->getMaximumVisibleHeight(), 168);
                expectEquals (list->getRowPosition (1, true).getBottom(), 112);
                expect (! list->getVerticalScrollBar().isVisible());
                expect (! list->getHorizontalScrollBar().isVisible());
            }
            else
            {
                expect (false, "Skin library must remain a native ListBox.");
            }
            for (const auto width : { 180, 320, 520 })
            {
                const auto image = paintRow (skins.libraryControl(), width);
                const auto name = colourBounds (image, juce::Colours::red);
                const auto author = colourBounds (image, juce::Colours::green);
                const auto version = colourBounds (image, juce::Colours::blue);
                const auto status = colourBounds (image, juce::Colours::yellow);
                expect (! name.isEmpty() && ! author.isEmpty());
                expect (author.getY() - name.getBottom() >= 2);
                expect (version.getX() - name.getRight() >= 8);
                expect (status.getX() - version.getRight() >= 8);
                expect (status.getRight() <= width - 14);
            }
            expectEquals (effects.scanAllControl().getButtonText(), juce::String ("Scan"));
            expectEquals (effects.scanFolderControl().getButtonText(), juce::String ("Add folder"));
            expectEquals (skins.importControl().getButtonText(), juce::String ("Import skin"));
            expectEquals (skins.applyControl().getButtonText(), juce::String ("Apply"));

            beginTest ("skin row profiles control native row hit testing, scroll offsets and equal-bounds reflow");
            const std::array targets { SkinRenderTarget::channelMap, SkinRenderTarget::pluginList, SkinRenderTarget::skinList };
            const std::array<juce::Component*, 3> lists {
                &audio.channelMapControl(), &effects.knownListControl(), &skins.libraryControl() };
            for (size_t index = 0; index < lists.size(); ++index)
            {
                auto& profile = *owners[targets[index]].renderer.rowLayout;
                profile.breakpoints.clear();
                profile.base.rowHeight = rowMetric ("rowHeight", 64.0);
                profile.base.rowGap = rowMetric ("rowGap", 8.0);
                profile.base.headerHeight = rowMetric ("headerHeight", index == 2 ? 0.0 : 26.0);
                const auto nameSlot = index == 0 ? "row.source" : "row.name";
                profile.base.slots[nameSlot].x = rowFrameNumber ("x", 27.0);
                if (index != 2)
                    profile.base.slots["header.label"].x = rowFrameNumber ("x", 23.0);
                auto* list = dynamic_cast<juce::ListBox*> (lists[index]);
                const auto headerHeight = index == 2 ? 0 : 26;
                list->setBounds (0, 0, 520, headerHeight + 72);
                expectEquals (list->getRowHeight(), 72);
                expectEquals (list->getRowPosition (1, true).getY(), headerHeight + 72);
                expectEquals (list->getRowContainingPosition (20, headerHeight + 5), 0);
                list->getViewport()->setViewPosition (0, 72);
                expectEquals (list->getViewport()->getViewPositionY(), 72);
                expectEquals (list->getRowContainingPosition (20, headerHeight + 5), 1);
                expectEquals (colourBounds (paintRow (*list, 520), juce::Colours::red).getX(), 27);
                if (const auto* header = list->getHeaderComponent())
                    expectEquals (header->getHeight(), 26);

                profile.base.rowHeight = rowMetric ("rowHeight", 80.0);
                list->resized();
                expectEquals (list->getRowHeight(), 88,
                              "Reapplying a skin at unchanged component bounds updates row geometry.");
                expectEquals (list->getRowPosition (1, false).getY()
                                  - list->getRowPosition (0, false).getY(), 88);

                profile.base.rowHeight = rowMetric ("rowHeight", 20.0);
                profile.base.rowGap = rowMetric ("rowGap", 0.0);
                const auto probeWidth = 410 + list->getViewport()->getScrollBarThickness() / 2;
                list->setSize (probeWidth, headerHeight + 72);
                expect (! list->getVerticalScrollBar().isVisible(),
                        "The compact skin starts without a scrollbar.");
                profile.base.rowHeight = rowMetric ("rowHeight", 64.0);
                profile.base.rowGap = rowMetric ("rowGap", 8.0);
                SkinRowLayoutDefinition::Breakpoint wide;
                wide.minWidth = 410.0f;
                wide.values.rowHeight = rowMetric ("rowHeight", 80.0);
                profile.breakpoints.push_back (std::move (wide));
                list->resized();
                expect (list->getViewport()->getMaximumVisibleWidth() < 410,
                        "viewport=" + juce::String (list->getViewport()->getMaximumVisibleWidth())
                            + ", scrollbar=" + juce::String (list->getViewport()->getScrollBarThickness())
                            + ", visible=" + juce::String (list->getVerticalScrollBar().isVisible() ? 1 : 0));
                expectEquals (list->getRowHeight(), 72,
                              "Width breakpoints use the same available row width as row painting.");
            }

            effects.knownListControl().setSize (420, 46);
            if (auto* list = dynamic_cast<juce::ListBox*> (&effects.knownListControl()))
            {
                expectEquals (list->getViewport()->getMaximumVisibleHeight(), 20,
                              "A skin row taller than the available viewport must not hide the entire list.");
                expect (list->getRowContainingPosition (20, 31) >= 0);
            }

            beginTest ("empty plugin text uses the profile frame in component coordinates");
            PlayerController emptyController (std::make_unique<PanelAudioBackend>());
            PluginSettingsPanel emptyPlugins (emptyController, &adapter);
            emptyPlugins.knownListControl().setBounds (0, 0, 520, 180);
            const auto emptyImage = emptyPlugins.knownListControl().createComponentSnapshot (
                emptyPlugins.knownListControl().getLocalBounds());
            const auto empty = colourBounds (emptyImage, juce::Colours::yellow);
            expect (empty == juce::Rectangle<int> (10, 36, 500, 134), empty.toString());
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("custom settings targets expose every frozen third-party context field");
        {
            const auto channel = [&] (std::string_view path)
            {
                return SettingsSkinContext::channelMapValue (
                    path, 3, "LFE", "CoreAudio Out 4", true);
            };
            expectWithinAbsoluteError (std::get<double> (*channel ("channel.index")),
                                       3.0, 0.001);
            expectEquals (std::get<juce::String> (*channel ("channel.sourceLabel")),
                          juce::String ("LFE"));
            expectEquals (std::get<juce::String> (*channel ("channel.deviceLabel")),
                          juce::String ("CoreAudio Out 4"));
            expect (std::get<bool> (*channel ("channel.connected")));

            const auto plugin = [&] (std::string_view path)
            {
                return SettingsSkinContext::pluginListValue (
                    path, 2, "Compressor", "Sam Kuler", "VST3", true);
            };
            expectWithinAbsoluteError (std::get<double> (*plugin ("plugin.index")),
                                       2.0, 0.001);
            expectEquals (std::get<juce::String> (*plugin ("plugin.name")),
                          juce::String ("Compressor"));
            expectEquals (std::get<juce::String> (*plugin ("plugin.manufacturer")),
                          juce::String ("Sam Kuler"));
            expectEquals (std::get<juce::String> (*plugin ("plugin.format")),
                          juce::String ("VST3"));
            expect (std::get<bool> (*plugin ("plugin.enabled")));

            const auto skin = [&] (std::string_view path)
            {
                return SettingsSkinContext::skinListValue (
                    path, 1, "com.example.skin", "Example Skin", "Example Author",
                    "2.0.0", false, true, true);
            };
            expectWithinAbsoluteError (std::get<double> (*skin ("skin.index")),
                                       1.0, 0.001);
            expectEquals (std::get<juce::String> (*skin ("skin.id")),
                          juce::String ("com.example.skin"));
            expectEquals (std::get<juce::String> (*skin ("skin.name")),
                          juce::String ("Example Skin"));
            expectEquals (std::get<juce::String> (*skin ("skin.author")),
                          juce::String ("Example Author"));
            expectEquals (std::get<juce::String> (*skin ("skin.version")),
                          juce::String ("2.0.0"));
            expect (! std::get<bool> (*skin ("skin.builtin")));
            expect (std::get<bool> (*skin ("skin.active")));
            expect (std::get<bool> (*skin ("skin.previewed")));
            expect (! skin ("skin.builtIn").has_value());
        }

        beginTest ("Controller exposes only actual device initialisation failures");
        {
            PlayerController ready (std::make_unique<PanelAudioBackend>());
            expect (ready.getAudioInitialisationError().isEmpty());
            auto backend = std::make_unique<PanelAudioBackend>();
            backend->initialisationError = "CoreAudio could not open the output device.";
            PlayerController failed (std::move (backend));
            expectEquals (failed.getAudioInitialisationError(),
                          juce::String ("CoreAudio could not open the output device."));
            failed.clearPlaylist();
            expect (failed.getAudioInitialisationError().isNotEmpty(),
                    "Unrelated status messages do not overwrite the startup diagnostic.");
        }

        beginTest ("Language changes relabel the system input and routed channels without changing the selected ports");
        {
            const auto original = I18n::currentLanguage();
            juce::ScopeGuard restore { [original] { I18n::setLanguage (original); } };
            struct InputController final : PlayerController
            {
                InputController() : PlayerController (std::make_unique<PanelAudioBackend>()) {}
                std::vector<LiveInputDevice> getAudioInputDevices() const override
                {
                    // A hardware device can have the same name as the built-in entry.
                    return { { "moonwake:system-audio", "System audio", 2, true },
                             { "test:hardware", "System audio", 0, false },
                             { "test:microphone", "Microphone", 1, false } };
                }
            } controller;
            expect (controller.setOutputRouting ({ 1, -1 }).isEmpty());
            AudioSettingsPanel panel (controller, &foundationSkin.adapter);
            auto& input = panel.inputControl();
            input.setSelectedId (2, juce::dontSendNotification);
            auto& routes = dynamic_cast<juce::ListBox&> (panel.routingControl());
            routes.setBounds (0, 0, 420, 180);
            routes.setVisible (true);
            for (const auto& option : I18n::languageOptions)
            {
                if (option.id == I18n::Language::system) continue;
                I18n::setLanguage (option.id);
                expectEquals (input.getSelectedId(), 2);
                expect (input.getText().startsWith (I18n::tr ("studio.systemAudio") + " / 2"));
                expectEquals (panel.bufferSizeControl().getTextWhenNoChoicesAvailable(), I18n::tr ("native.noChoices"));
                expectEquals (input.getItemText (2), juce::String ("System audio"));
                const auto monoSuffix = " / 1" + I18n::tr ("studio.singleChannelUnit");
                expectEquals (input.getItemText (3), "Microphone" + monoSuffix);
                expect (panel.channelLayoutControl().getItemText (0).endsWith (monoSuffix));
                const auto hint = panel.channelLayoutControl().getTooltip();
                expect (hint.contains (I18n::tr ("studio.outputOptions"))
                     && hint.contains (I18n::tr ("studio.speakersAndHeadphones")) && hint.contains ("2"), hint);
                const auto route = routes.getListBoxModel()->getNameForRow (0);
                expect (route.contains ("L") && route.contains ("2 - Line Output 2")
                     && ! route.contains ("{") && ! route.contains (juce::String::fromUTF8 ("～"))
                     && ! route.contains ("~"), route);
                expect (routes.getListBoxModel()->getNameForRow (1).startsWith (
                    I18n::format ("studio.unroutedChannel", { { "channel", "R" } })));
                auto* left = routingSelector (routes, 0);
                expect (left != nullptr);
                if (left)
                {
                    expectEquals (left->getSelectedId(), 3);
                    expectEquals (left->getTitle(), I18n::format ("studio.outputFor", { { "channel", "L" } }));
                    expect (left->getTooltip().contains ("L") && ! left->getTooltip().contains ("{"));
                    if (option.id == I18n::Language::simplifiedChinese)
                        expectEquals (left->getTitle(), juce::String::fromUTF8 ("L 声道的输出端口"));
                }
                expect (controller.getAudioDeviceSettings().outputRouting == std::vector<int> ({ 1, -1 }));
            }
        }

        beginTest ("channel routing presents the active device ports in callback order");
        {
            auto backend = std::make_unique<PanelAudioBackend>();
            auto* fake = backend.get();
            PlayerController controller (std::move (backend));
            expect (controller.selectOutputDevice ("Aggregate 10ch").isEmpty());
            expect (controller.setOutputRouting ({ 2, 7 }).isEmpty());
            AudioSettingsPanel panel (controller, &foundationSkin.adapter);
            panel.refresh();
            auto* list = dynamic_cast<juce::ListBox*> (&panel.routingControl());
            expect (list != nullptr);
            if (list)
            {
                list->setBounds (0, 0, 420, 180);
                list->setVisible (true);
                expectEquals (list->getListBoxModel()->getNameForRow (0), juce::String ("L to 3 - Line Output 3. Choose an output using the selector."));
                expectEquals (list->getListBoxModel()->getNameForRow (1), juce::String ("R to 8 - Line Output 8. Choose an output using the selector."));
                expect (controller.setOutputRouting ({ -1, -1 }).isEmpty());
                panel.refresh();
                expectEquals (list->getListBoxModel()->getNameForRow (0), juce::String ("L is disconnected. Choose an output using the selector."));
                expectEquals (list->getListBoxModel()->getNameForRow (1), juce::String ("R is disconnected. Choose an output using the selector."));
                auto* left = routingSelector (*list, 0);
                auto* right = routingSelector (*list, 1);
                expect (left != nullptr && right != nullptr);
                if (left != nullptr && right != nullptr)
                {
                    expectEquals (left->getText(), juce::String ("Disconnected"),
                                  "Same-count refresh updates the displayed destination immediately.");
                    left->setSelectedId (4, juce::sendNotificationSync);
                    expect (controller.getAudioDeviceSettings().outputRouting == std::vector<int> ({ 2, -1 }));
                    expectEquals (left->getText(), juce::String ("3 - Line Output 3"));
                    expect (! right->isItemEnabled (4), "A port occupied by another speaker is unavailable.");
                    left->setSelectedId (1, juce::sendNotificationSync);
                    expect (right->isItemEnabled (4), "Disconnecting frees the port in other selectors immediately.");
                    right->setSelectedId (4, juce::sendNotificationSync);
                    expect (controller.getAudioDeviceSettings().outputRouting == std::vector<int> ({ -1, 2 }));
                    expect (! left->isItemEnabled (4));
                    fake->nextError = "Routing rejected.";
                    right->setSelectedId (5, juce::sendNotificationSync);
                    expect (controller.getAudioDeviceSettings().outputRouting == std::vector<int> ({ -1, 2 }));
                    expectEquals (right->getSelectedId(), 4, "A rejected route restores the committed selection.");
                }
            }
        }

        beginTest ("Headphone monitoring keeps a 9.1.6 mix independent of the stereo device ports");
        {
            PlayerController controller (std::make_unique<PanelAudioBackend>());
            AudioSettingsPanel panel (controller, &foundationSkin.adapter);
            auto& layouts = panel.channelLayoutControl();
            const auto surround = static_cast<int> (OutputLayout::nineOneSix) + 1;
            expectEquals (layouts.indexOfItemId (surround), -1);

            expect (controller.setMonitorMode (MonitorMode::binaural).isEmpty());
            panel.refreshLiveInputStatus();
            expect (layouts.isItemEnabled (surround));
            layouts.setSelectedId (surround, juce::sendNotificationSync);
            expect (controller.getOutputLayout() == OutputLayout::nineOneSix);
            expectEquals (layouts.getSelectedId(), surround);
            expectEquals (panel.displayedChannelCount(), 2);

            auto& ports = dynamic_cast<juce::ListBox&> (panel.routingControl());
            ports.setBounds (0, 0, 420, 180);
            ports.setVisible (true);
            expectEquals (ports.getListBoxModel()->getNumRows(), 2);
            auto* right = routingSelector (ports, 1);
            expect (right != nullptr);
            if (right != nullptr)
            {
                right->setSelectedId (1, juce::sendNotificationSync);
                expect (controller.getAudioDeviceSettings().outputRouting == std::vector<int> ({ 0, -1 }));
                expectEquals (layouts.getSelectedId(), surround);
                right->setSelectedId (3, juce::sendNotificationSync);
                expect (controller.getAudioDeviceSettings().outputRouting == std::vector<int> ({ 0, 1 }));
            }

            expect (controller.setOutputLayout (OutputLayout::stereo).isEmpty());
            panel.refreshLiveInputStatus();
            expectEquals (layouts.getSelectedId(), static_cast<int> (OutputLayout::stereo) + 1);
            expect (controller.setMonitorMode (MonitorMode::speakers).isEmpty());
            panel.refreshLiveInputStatus();
            expectEquals (layouts.indexOfItemId (surround), -1);
        }

        beginTest ("Audio controls mirror capabilities and roll back rejected changes");
        {
            auto backend = std::make_unique<PanelAudioBackend>();
            auto* fake = backend.get();
            PlayerController controller (std::move (backend));
            AudioSettingsPanel panel (controller, &foundationSkin.adapter);
            std::vector<std::pair<juce::String, bool>> notices;
            panel.setStatusCallback ([&] (const juce::String& message, bool isError)
            {
                notices.emplace_back (message, isError);
            });
            panel.refresh();
            expect (notices.empty(), "Refreshing capabilities does not announce an operation.");

            expectEquals (panel.deviceControl().getNumItems(), 2);
            expect (panel.deviceControl().getText().contains ("Built-in Output"));
            expectEquals (panel.sampleRateControl().getNumItems(), 4);
            expectEquals (panel.bufferSizeControl().getNumItems(), 2);
            expectEquals (panel.displayedChannelCount(), 2);
            expect (panel.channelLayoutControl().isItemEnabled (static_cast<int> (OutputLayout::stereo) + 1));
            expectEquals (panel.channelLayoutControl().indexOfItemId (static_cast<int> (OutputLayout::fiveOne) + 1), -1);
            expectEquals (panel.channelLayoutControl().getNumItems(), 3);
            const auto deviceRevision = controller.getAudioDeviceConfigurationRevision();
            panel.channelLayoutControl().setSelectedId (static_cast<int> (OutputLayout::fiveOne) + 1,
                                                        juce::sendNotificationSync);
            expect (controller.getViewState().outputLayout == OutputLayout::stereo);
            expect (controller.getAudioDeviceConfigurationRevision() == deviceRevision,
                    "A stale popup result leaves the audio configuration unchanged");
            expectEquals (panel.channelLayoutControl().getSelectedId(), static_cast<int> (OutputLayout::stereo) + 1);

            panel.deviceControl().setSelectedItemIndex (1, juce::sendNotificationSync);
            expect (panel.deviceControl().getText().contains ("Aggregate 10ch"));
            expect (! notices.empty() && ! notices.back().second,
                    "A successful user device change is informational.");
            expectEquals (panel.sampleRateControl().getNumItems(), 4);
            expectEquals (panel.bufferSizeControl().getNumItems(), 3);
            expect (panel.channelLayoutControl().isItemEnabled (static_cast<int> (OutputLayout::sevenOneTwo) + 1));
            expectEquals (panel.channelLayoutControl().indexOfItemId (static_cast<int> (OutputLayout::nineOneSix) + 1), -1);

            panel.channelLayoutControl().setSelectedId (4, juce::sendNotificationSync);
            expectEquals (panel.displayedChannelCount(), 10);
            panel.routingControl().setBounds (0, 0, 420, 460);
            expect (! panel.routingControl().getWantsKeyboardFocus(), "Focus belongs to each output selector.");
            expectAccessibleList (panel.routingControl(), 10, "L", false);

            auto* map = dynamic_cast<juce::ListBox*> (&panel.routingControl());
            expect (map != nullptr);
            if (map != nullptr)
            {
                map->setSize (420, 180);
                auto* viewport = map->getViewport();
                auto& scrollbar = viewport->getVerticalScrollBar();
                expect (scrollbar.isVisible(), "Compact channel maps need scrolling.");
                expect (map->isParentOf (map->getComponentAt (viewport->getBounds().getCentre())),
                        "Routing rows receive pointer events for port selection.");
                const auto scrollbarPoint = map->getLocalArea (
                    &scrollbar, scrollbar.getLocalBounds()).getCentre();
                expect (map->getComponentAt (scrollbarPoint) == &scrollbar,
                        "The channel map scrollbar remains reachable.");
                map->mouseWheelMove (wheelEventFor (*map),
                                     { 0.0f, -5.0f, false, false, false });
                const auto scrollDeadline = juce::Time::getMillisecondCounterHiRes() + 1000.0;
                while (viewport->getViewPositionY() == 0
                       && juce::Time::getMillisecondCounterHiRes() < scrollDeadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
                expect (viewport->getViewPositionY() > 0);
                expectEquals (viewport->getViewArea().getBottom(),
                              viewport->getViewedComponent()->getHeight(),
                              "Scrolling reaches the final output channel.");
                if (auto* selector = routingSelector (*map, 9))
                    expect (selector->getWantsKeyboardFocus(), "Each visible output supports keyboard focus.");
                else
                    expect (false, "The final visible channel has an output selector.");
                if (nativeUi)
                {
                    juce::Component focusHost;
                    focusHost.setSize (420, 180);
                    focusHost.addAndMakeVisible (*map);
                    focusHost.addToDesktop (0);
                    focusHost.setVisible (true);
                    focusHost.toFront (true);
                    map->scrollToEnsureRowIsOnscreen (0);
                    auto* lower = routingSelector (*map, 6);
                    expect (lower != nullptr);
                    if (lower != nullptr)
                    {
                        lower->grabKeyboardFocus();
                        expect (lower->hasKeyboardFocus (true));
                        expect (viewport->getViewArea().contains (
                            viewport->getViewedComponent()->getLocalArea (lower, lower->getLocalBounds())),
                            "Keyboard focus reveals the output selector inside its native list.");
                    }
                }

            }

            panel.sampleRateControl().setSelectedItemIndex (1, juce::sendNotificationSync);
            expectWithinAbsoluteError (controller.getAudioDeviceSettings().currentSampleRate,
                                       96000.0, 0.01);
            fake->nextError = "CoreAudio rejected the rate.";
            const auto previousRate = panel.sampleRateControl().getSelectedId();
            panel.sampleRateControl().setSelectedItemIndex (0, juce::sendNotificationSync);
            expectEquals (panel.sampleRateControl().getSelectedId(), previousRate);
            expect (! notices.empty() && notices.back().second,
                    "A rejected device change carries an explicit error flag.");
            expect (notices.back().first.contains ("CoreAudio rejected the rate."));
            expectWithinAbsoluteError (controller.getAudioDeviceSettings().currentSampleRate,
                                       96000.0, 0.01);
        }

        beginTest ("Controller persists committed skin and developer configuration");
        {
            const auto root = freshPanelDirectory ("skin-controller-state");
            const auto stateFile = root.getChildFile ("state.xml");
            const auto pluginFile = root.getChildFile ("plugins.xml");
            const SkinPersistenceState expected {
                "com.example.remembered", "2.4.0",
                root.getChildFile ("developer")
            };

            {
                PlayerController writer (std::make_unique<PanelAudioBackend>());
                writer.setSkinPersistenceState (expected);
                expect (writer.saveState (stateFile, pluginFile),
                        writer.getLastStatusMessage());
            }

            PlayerController reader (std::make_unique<PanelAudioBackend>());
            expect (reader.loadState (stateFile, pluginFile),
                    reader.getLastStatusMessage());
            const auto restored = reader.getSkinPersistenceState();
            expectEquals (restored.activeSkinId, expected.activeSkinId);
            expectEquals (restored.activeSkinVersion, expected.activeSkinVersion);
            expectEquals (restored.developerDirectory.getFullPathName(),
                          expected.developerDirectory.getFullPathName());
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("Controller reports every state and plug-in cache save failure");
        {
            const auto root = freshPanelDirectory ("save-errors");
            const auto stateParent = root.getChildFile ("state-parent");
            const auto pluginParent = root.getChildFile ("plugin-parent");
            expect (stateParent.replaceWithText ("not a directory"));
            expect (pluginParent.replaceWithText ("not a directory"));

            PlayerController controller (std::make_unique<PanelAudioBackend>());
            expect (! controller.saveState (stateParent.getChildFile ("state.xml"),
                                            pluginParent.getChildFile ("plugins.xml")));
            const auto status = controller.getLastStatusMessage();
            expect (status.containsIgnoreCase ("application state"), status);
            expect (status.containsIgnoreCase ("plug-in cache"), status);
            expect (status.contains (stateParent.getFullPathName()), status);
            expect (status.contains (pluginParent.getFullPathName()), status);
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("Plug-in controls expose formats and mutually exclusive scan actions");
        {
            PlayerController controller (std::make_unique<PanelAudioBackend>());
            PluginSettingsPanel panel (controller, &foundationSkin.adapter);
            panel.refreshInventory();
            panel.refreshScanState();
            expectEquals (panel.formatsControl().getText(), juce::String ("Plug-ins"));
            const auto supportsAu = controller.getRegisteredPluginFormats().contains ("AudioUnit");
            expect (panel.vst3Enabled.getToggleState());
            expect (panel.auEnabled.getToggleState() == supportsAu);
            expect (panel.auEnabled.isEnabled() == supportsAu);
            expectEquals (panel.scanScopeControl().getNumItems(), supportsAu ? 3 : 2);
            expect (panel.defaultLocationsControl().getTooltip().contains ("Audio Units") == supportsAu);
            expectEquals (panel.filters.format.getNumItems(), 1);
            expect (panel.scanAllControl().isEnabled());
            expect (panel.scanFolderControl().isEnabled());
            expect (! panel.cancelControl().isEnabled());
            expectEquals (panel.knownPluginCount(), controller.getKnownPlugins().size());
        }

        beginTest ("a hidden scan scope cannot restrict scanning in a legacy skin");
        {
            PlayerController controller (std::make_unique<PanelAudioBackend>());
            PluginSettingsPanel panel (controller, &foundationSkin.adapter);
            panel.scanScopeControl().setVisible (true);
            panel.scanScopeControl().setSelectedId (2, juce::sendNotificationSync);
            expect (controller.setPluginFormatPreferences ({ false, true }));
            panel.refreshScanState();
            expect (! panel.scanAllControl().isEnabled());
            panel.scanScopeControl().setVisible (false);
            panel.refreshScanState();
            expect (panel.scanAllControl().isEnabled() ==
                          controller.getRegisteredPluginFormats().contains ("AudioUnit"));
            panel.scanScopeControl().setVisible (true);
            panel.refreshScanState();
            expectEquals (panel.scanScopeControl().getSelectedId(), 2);
            expect (! panel.scanAllControl().isEnabled());
        }

        beginTest ("completed scans refresh the catalog once even before the first UI poll");
        {
            const auto root = freshPanelDirectory ("completed-plugin-scan");
            juce::KnownPluginList known;
            for (int index = 0; index < 2; ++index)
            {
                juce::PluginDescription plugin;
                plugin.name = index == 0 ? "Zulu" : "Alpha";
                plugin.pluginFormatName = "VST3";
                plugin.fileOrIdentifier = "completed-scan-fixture-" + juce::String (index);
                plugin.uniqueId = 900 + index;
                known.addType (plugin);
            }
            PlayerController controller (std::make_unique<PanelAudioBackend>());
            StateRestoreResult initial;
            initial.pluginCache = known.createXml();
            expect (controller.applyPreparedState (std::move (initial)));
            PluginSettingsPanel panel (controller, &foundationSkin.adapter);
            auto* list = dynamic_cast<juce::ListBox*> (&panel.knownListControl());
            expect (list != nullptr);
            if (list != nullptr)
                expect (list->getListBoxModel()->getNameForRow (0).startsWith ("Zulu"));

            int catalogChanges = 0;
            panel.onCatalogChanged = [&] { ++catalogChanges; };
            expect (controller.startPluginScan (root));
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
            while (controller.getPluginScanStatus().scanning
                   && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::Thread::sleep (1);
            expect (! controller.getPluginScanStatus().scanning);
            expectEquals (controller.getKnownPlugins()[0].name, juce::String ("Alpha"));

            panel.refreshScanState();
            expectEquals (catalogChanges, 1);
            if (list != nullptr)
                expect (list->getListBoxModel()->getNameForRow (0).startsWith ("Alpha"));
            panel.refreshScanState();
            panel.refreshScanState();
            expectEquals (catalogChanges, 1);
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("cancelling a scan preserves seeded inventory, filtered rows and cache after restart");
        for (const auto filtered : { false, true })
        {
            const auto root = freshPanelDirectory ("cancel-populated-scan");
            PluginScannerConfiguration scanner;
            scanner.executable = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
            scanner.resultDirectory = root;
            scanner.argumentsBeforeProtocol = { "--plugin-scan-fixture", "hang" };
            scanner.perCandidateTimeoutMilliseconds = 5000;
            scanner.candidateProvider = [] (const juce::String& format, const juce::FileSearchPath&)
            {
                return format == "VST3" ? juce::StringArray { "/tmp/Pending.vst3" } : juce::StringArray {};
            };
            PlayerController controller (std::make_unique<PanelAudioBackend>(), scanner);
            juce::KnownPluginList known;
            for (int i = 0; i < 2; ++i)
            {
                juce::PluginDescription plugin;
                plugin.name = i == 0 ? "Saved AU" : "Saved VST3";
                plugin.pluginFormatName = i == 0 ? "AudioUnit" : "VST3";
                plugin.fileOrIdentifier = "saved-plugin-" + juce::String (i);
                plugin.uniqueId = i + 50;
                known.addType (plugin);
            }
            StateRestoreResult initial;
            initial.pluginCache = known.createXml();
            expect (controller.applyPreparedState (std::move (initial)));
            PluginSettingsPanel panel (controller, &foundationSkin.adapter);
            panel.knownListControl().setBounds (0, 0, 560, 180);
            panel.knownListControl().setLookAndFeel (&foundationSkin.adapter);
            if (filtered)
            {
                panel.filters.search.setText ("Saved", false);
                panel.filters.format.setText ("AU", juce::sendNotificationSync);
            }
            const auto expected = filtered ? 1 : 2;
            expectEquals (panel.knownPluginCount(), expected);
            const auto beforeScan = panel.knownListControl().createComponentSnapshot (
                panel.knownListControl().getLocalBounds());
            const auto waitUntil = [] (const std::function<bool()>& done)
            {
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
                while (! done() && juce::Time::getMillisecondCounterHiRes() < deadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
                return done();
            };
            expect (controller.startPluginScan());
            expect (waitUntil ([&] { return controller.getPluginScanStatus().currentItem.isNotEmpty(); }));
            panel.refreshScanState();
            expect (panel.cancelControl().isEnabled());
            panel.cancelControl().triggerClick();
            expect (waitUntil ([&] { return ! controller.getPluginScanStatus().scanning; }));
            panel.refreshScanState();
            expectEquals (controller.getKnownPlugins().size(), 2);
            expectEquals (panel.knownPluginCount(), expected);
            auto* list = dynamic_cast<juce::ListBox*> (&panel.knownListControl());
            expect (list != nullptr);
            if (list)
            {
                expectEquals (list->getListBoxModel()->getNumRows(), expected);
                expect (list->getRowPosition (0, true).intersects (list->getViewport()->getBounds()));
                const auto image = list->createComponentSnapshot (list->getLocalBounds());
                expect (image.isValid());
                int changedPixels = 0;
                for (int y = 0; y < image.getHeight(); ++y)
                    for (int x = 0; x < image.getWidth(); ++x)
                        if (image.getPixelAt (x, y) != beforeScan.getPixelAt (x, y)) ++changedPixels;
                expectEquals (changedPixels, 0, "Cancelling retains the rendered inventory, not only its row count.");
                expect (list->getListBoxModel()->getNameForRow (0).contains ("Saved"));
            }
            panel.knownListControl().setLookAndFeel (nullptr);
            const auto state = root.getChildFile ("state.xml"), cache = root.getChildFile ("plugins.xml");
            expect (controller.saveState (state, cache));
            PlayerController reopened (std::make_unique<PanelAudioBackend>());
            expect (reopened.loadState (state, cache));
            expectEquals (reopened.getKnownPlugins().size(), 2);
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("plug-in filters compose and format preferences survive a controller restart");
        {
            const auto root = freshPanelDirectory ("plugin-filters");
            const auto cache = root.getChildFile ("plugins.xml");
            const auto stateFile = root.getChildFile ("state.xml");
            PluginManager writer;
            for (int index = 0; index < 4; ++index)
            {
                juce::PluginDescription plugin;
                plugin.name = index < 2 ? "Clean EQ" : index == 2 ? "Glass Delay" : "Keys Synth";
                plugin.manufacturerName = index < 2 ? "Acme Audio" : "Other";
                plugin.pluginFormatName = index == 1 ? "AudioUnit" : "VST3";
                plugin.category = index < 2 ? "Fx|EQ" : index == 2 ? "Fx|Delay" : "Instrument|Synth";
                plugin.isInstrument = index == 3;
                plugin.fileOrIdentifier = "filter-fixture-" + juce::String (index);
                plugin.uniqueId = 700 + index;
                writer.getKnownPluginList().addType (plugin);
            }
            juce::String error;
            expect (writer.writeKnownPluginCacheAtomically (cache, error), error);
            expect (AppStateStore::writeAtomically ({}, stateFile, error), error);
            PlayerController controller (std::make_unique<PanelAudioBackend>());
            expect (controller.loadState (stateFile, cache));
            PluginSettingsPanel panel (controller, &foundationSkin.adapter);
            const auto select = [this] (juce::ComboBox& box, const juce::String& label)
            {
                for (int i = 0; i < box.getNumItems(); ++i)
                    if (box.getItemText (i) == label)
                    {
                        box.setSelectedItemIndex (i, juce::sendNotificationSync);
                        return;
                    }
                expect (false, "Missing filter choice: " + label);
            };
            expectEquals (panel.knownPluginCount(), 4);
            select (panel.filters.type, "EQ");
            expectEquals (panel.knownPluginCount(), 2);
            select (panel.filters.manufacturer, "Other");
            expectEquals (panel.knownPluginCount(), 0);
            select (panel.filters.manufacturer, "Acme Audio");
            select (panel.filters.format, "AU");
            expectEquals (panel.knownPluginCount(), 1);
            panel.refreshInventory();
            expectEquals (panel.knownPluginCount(), 1);
            expectEquals (panel.filters.type.getText(), juce::String ("EQ"));
            panel.auEnabled.setToggleState (false, juce::sendNotificationSync);
            expectEquals (controller.getKnownPlugins().size(), 4);
            expectEquals (controller.getInsertEffectPlugins().size(), 2);
            auto* list = dynamic_cast<juce::ListBox*> (&panel.knownListControl());
            expect (list && list->getListBoxModel()->getNameForRow (0).contains ("format disabled"));
            panel.vst3Enabled.setToggleState (false, juce::sendNotificationSync);
            expect (! panel.scanAllControl().isEnabled() && panel.scanFolderControl().isEnabled());
            expect (controller.getInsertEffectPlugins().isEmpty());
            expect (controller.saveState (stateFile, cache));
            PlayerController reopened (std::make_unique<PanelAudioBackend>());
            expect (reopened.loadState (stateFile, cache));
            expect (reopened.getPluginFormatPreferences() == PluginFormatPreferences { false, false });
            expectEquals (reopened.getKnownPlugins().size(), 4);
            expect (reopened.getInsertEffectPlugins().isEmpty());
            expect (reopened.setPluginFormatPreferences ({ false, true }));
            expectEquals (reopened.getInsertEffectPlugins().size(),
                          reopened.getRegisteredPluginFormats().contains ("AudioUnit") ? 1 : 0);
            panel.filters.search.setVisible (true);
            panel.filters.search.setText ("Clean", false);
            for (auto* box : { &panel.filters.type, &panel.filters.manufacturer, &panel.filters.format })
                box->setVisible (false);
            panel.filters.clearHiddenFilters();
            expectEquals (panel.filters.search.getText(), juce::String ("Clean"));
            expectEquals (panel.knownPluginCount(), 2);
            expectEquals (panel.filters.type.getSelectedId(), 1);
            expectEquals (panel.filters.manufacturer.getSelectedId(), 1);
            expectEquals (panel.filters.format.getSelectedId(), 1);
            panel.filters.search.setVisible (false);
            panel.filters.clearHiddenFilters();
            expectEquals (panel.knownPluginCount(), 4);
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("Long plug-in inventories support keyboard paging and visible scroll state");
        {
            const auto root = freshPanelDirectory ("plugin-scroll");
            const auto cache = root.getChildFile ("plugins.xml");
            PluginManager writer;
            for (int index = 0; index < 20; ++index)
            {
                juce::PluginDescription description;
                description.name = "Effect " + juce::String (index).paddedLeft ('0', 2);
                description.pluginFormatName = index % 2 == 0 ? "VST3" : "AudioUnit";
                description.fileOrIdentifier = "/tmp/Effect" + juce::String (index);
                description.uniqueId = 1000 + index;
                writer.getKnownPluginList().addType (description);
            }
            juce::String cacheError;
            expect (writer.writeKnownPluginCacheAtomically (cache, cacheError), cacheError);

            PlayerController controller (std::make_unique<PanelAudioBackend>());
            static_cast<void> (controller.loadState (root.getChildFile ("missing-state.xml"),
                                                     cache));
            PluginSettingsPanel panel (controller, &foundationSkin.adapter);
            panel.knownListControl().setBounds (0, 0, 320, 150);
            panel.refreshInventory();
            expectEquals (panel.knownPluginCount(), 20);
            expectAccessibleList (panel.knownListControl(), 20,
                                  "Effect 00", false);
            expect (panel.knownListControl().keyPressed (
                juce::KeyPress (juce::KeyPress::downKey)));
            expectEquals (panel.knownListScrollPosition(), 1);
            if (auto* list = dynamic_cast<juce::ListBox*> (
                    &panel.knownListControl()))
            {
                expectEquals (list->getViewport()->getViewPositionY(), 44);
                auto* viewport = list->getViewport();
                for (const auto height : { 132, 232, 280 })
                {
                    list->setSize (360, height);
                    const auto visibleHeight = viewport->getMaximumVisibleHeight();
                    expectEquals (visibleHeight, height - list->getHeaderComponent()->getHeight(),
                                  "The list uses all available space, including partial rows.");
                    expect (visibleHeight > 0);
                    list->keyPressed (juce::KeyPress (juce::KeyPress::endKey));
                    expectEquals (viewport->getViewPositionY() + visibleHeight,
                                  panel.knownPluginCount() * list->getRowHeight(),
                                  "The final plugin must remain fully reachable");
                    viewport->setViewPosition (0, 53);
                    expectEquals (viewport->getViewPositionY(), 53,
                                  "Dragging the scroll bar must preserve pixel movement.");
                    viewport->setViewPosition (0, 0);
                    viewport->mouseWheelMove (wheelEventFor (*viewport), { 0.0f, -0.01f, false, true, false });
                    expect (viewport->getViewPositionY() > 0 && viewport->getViewPositionY() < list->getRowHeight(),
                            "Small trackpad deltas must scroll rather than snapping back.");
                }
                list->keyPressed (juce::KeyPress (juce::KeyPress::homeKey));
                list->keyPressed (juce::KeyPress (juce::KeyPress::downKey));
            }
            else
                expect (false, "Known plug-in control must remain a native ListBox.");
            expect (panel.knownListControl().keyPressed (
                juce::KeyPress (juce::KeyPress::upKey)));
            expectEquals (panel.knownListScrollPosition(), 0);
            expect (panel.knownListControl().keyPressed (
                juce::KeyPress (juce::KeyPress::pageDownKey)));
            expect (panel.knownListScrollPosition() > 1);
            expect (panel.knownListControl().keyPressed (
                juce::KeyPress (juce::KeyPress::pageUpKey)));
            expectEquals (panel.knownListScrollPosition(), 0);

            const auto wheelEvent = wheelEventFor (panel.knownListControl());
            panel.knownListControl().mouseWheelMove (
                wheelEvent, { 0.0f, -1.0f, false, false, false });
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (panel.knownListScrollPosition() > 0);
            panel.knownListControl().mouseWheelMove (
                wheelEvent, { 0.0f, 1.0f, false, false, false });
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expectEquals (panel.knownListScrollPosition(), 0);

            expect (panel.knownListControl().keyPressed (
                juce::KeyPress (juce::KeyPress::endKey)));
            expect (panel.knownListScrollPosition() > 0);
            expect (panel.knownListControl().keyPressed (
                juce::KeyPress (juce::KeyPress::homeKey)));
            expectEquals (panel.knownListScrollPosition(), 0);
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("Skin actions distinguish selection preview apply cancel and developer reload");
        {
            const auto root = freshPanelDirectory ("skins");
            SkinManager manager;
            SkinValidationReport report;
            expect (manager.initialise (root.getChildFile ("installed"), report),
                    report.toText());
            for (int index = 0; index < 8; ++index)
            {
                const auto importReport = manager.importSkin (
                    writeImportableSkin (root, index));
                expect (! importReport.hasErrors(), importReport.toText());
            }
            const auto descriptions = manager.selectableSkinDescriptions();
            const auto imported = std::find_if (
                descriptions.begin(), descriptions.end(), [] (const auto& description)
                {
                    return description.selection.id == "com.example.settingsskin0";
                });
            expect (imported != descriptions.end());
            if (imported != descriptions.end())
            {
                expectEquals (imported->name, juce::String ("Scrollable Skin 0"));
                expectEquals (imported->author, juce::String ("Tests"));
                expect (! imported->builtIn);
            }
            SkinLibraryPanel panel (manager, &foundationSkin.adapter);
            std::vector<std::pair<juce::String, bool>> notices;
            panel.setStatusCallback ([&] (const juce::String& message, bool isError)
            {
                notices.emplace_back (message, isError);
            });
            panel.refresh();
            expect (notices.empty(), "Refreshing installed skins does not announce an operation.");
            panel.importFile (root.getChildFile ("missing.moonwake-skin"));
            expect (! notices.empty() && notices.back().second,
                    "Skin import failures carry an explicit error flag.");
            expectEquals (panel.skinCount(), 9);
            panel.libraryControl().setBounds (0, 0, 320, 170);
            expect (panel.libraryControl().keyPressed (
                juce::KeyPress (juce::KeyPress::homeKey)));
            expectAccessibleList (panel.libraryControl(), panel.skinCount(),
                                  panel.selectedSkin()->id, true);
            const auto firstSkin = panel.selectedSkin();
            expect (panel.libraryControl().keyPressed (
                juce::KeyPress (juce::KeyPress::downKey)));
            expect (panel.selectedSkin() != firstSkin);
            expect (panel.libraryControl().keyPressed (
                juce::KeyPress (juce::KeyPress::upKey)));
            expect (panel.selectedSkin() == firstSkin);
            expect (panel.libraryControl().keyPressed (
                juce::KeyPress (juce::KeyPress::pageDownKey)));
            expect (panel.libraryScrollPosition() > 0);
            expect (panel.libraryControl().keyPressed (
                juce::KeyPress (juce::KeyPress::pageUpKey)));
            expectEquals (panel.libraryScrollPosition(), 0);

            const auto wheelEvent = wheelEventFor (panel.libraryControl());
            panel.libraryControl().mouseWheelMove (
                wheelEvent, { 0.0f, -1.0f, false, false, false });
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (panel.libraryScrollPosition() > 0);
            if (auto* list = dynamic_cast<juce::ListBox*> (
                    &panel.libraryControl()))
                expect (list->getViewport()->getViewPositionY() > 0);
            else
                expect (false, "Skin library control must remain a native ListBox.");
            panel.libraryControl().mouseWheelMove (
                wheelEvent, { 0.0f, 1.0f, false, false, false });
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expectEquals (panel.libraryScrollPosition(), 0);

            expect (panel.libraryControl().keyPressed (
                juce::KeyPress (juce::KeyPress::endKey)));
            expect (panel.libraryScrollPosition() > 0);
            expect (panel.selectedSkin() == descriptions.back().selection);
            expect (panel.libraryControl().keyPressed (
                juce::KeyPress (juce::KeyPress::homeKey)));
            expectEquals (panel.libraryScrollPosition(), 0);

            const SkinSelection foundation { "builtin.foundation", "1.0.0" };
            expect (! panel.selectSkin (foundation));
            expect (panel.selectSkin ({ "builtin.default", "1.1.0" }));
            expect (! panel.removeControl().isEnabled());
            expect (! panel.previewControl().isEnabled());
            const SkinSelection importedSelection { "com.example.settingsskin0", "1.0.0" };
            expect (panel.selectSkin (importedSelection));
            expect (panel.removeControl().isEnabled());
            expect (panel.previewControl().isEnabled());
            panel.previewControl().onClick();
            expect (manager.isPreviewing());
            expect (! notices.empty() && ! notices.back().second,
                    "Successful skin preview is distinguishable from a validation error.");
            expect (panel.applyControl().isEnabled());
            expect (panel.cancelPreviewControl().isEnabled());
            panel.cancelPreviewControl().onClick();
            expect (! manager.isPreviewing());
            expect (manager.activeSelection()
                    == SkinSelection { "builtin.default", "1.1.0" });

            expect (panel.selectSkin (importedSelection));
            panel.previewControl().onClick();
            panel.applyControl().onClick();
            expect (! manager.isPreviewing());
            expect (manager.committedSelection() == importedSelection);
            expect (! panel.removeControl().isEnabled());

            manager.restoreFoundation();
            panel.refresh();
            expectEquals (panel.skinCount(), 9);
            expect (! panel.selectSkin (foundation));
            expect (panel.selectSkin ({ "builtin.default", "1.1.0" }));
            expect (panel.previewControl().isEnabled());
            panel.previewControl().onClick();
            panel.applyControl().onClick();
            expect (manager.committedSelection()
                    == SkinSelection { "builtin.default", "1.1.0" });

            const auto developer = writeDeveloperSkin (root);
            panel.setDeveloperDirectory (developer);
            expect (manager.developerDirectory() == developer);
            expect (manager.isPreviewing());
            expect (manager.activeSelection().id
                    == juce::String ("com.example.settings-developer"));
            expect (! panel.applyControl().isEnabled());
            expect (panel.cancelPreviewControl().isEnabled());
            manager.cancelPreview();
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("Skin recovery retains the failed input and keeps unrelated successes separate");
        {
            const auto root = freshPanelDirectory ("skin-error-recovery");
            SkinManager manager;
            SkinValidationReport report;
            expect (manager.initialise (root.getChildFile ("installed"), report), report.toText());
            SkinLibraryPanel panel (manager, &foundationSkin.adapter);
            juce::Component settings, inlineSlot;
            settings.addAndMakeVisible (inlineSlot);
            panel.addTo (settings);
            SkinComponentBindings bindings;
            panel.bind (bindings, report);
            auto* inlineError = bindings.find ("settings.skins.error");
            expect (inlineError != nullptr, report.toText());
            if (inlineError == nullptr)
            {
                static_cast<void> (root.deleteRecursively());
                return;
            }
            inlineSlot.addAndMakeVisible (*inlineError);
            panel.updateErrorVisibility();
            expect (! panel.hasError());
            expect (! inlineError->isVisible());
            const auto developer = root.getChildFile ("developer-skin");
            SkinValidationReport expected;
            expect (! manager.setDeveloperDirectory (developer, expected));
            panel.setDeveloperDirectory (developer);
            const auto details = panel.errorDetails();
            expect (panel.errorSummary().contains ("PKG007"));
            expect (! panel.errorSummary().contains ("Saved developer skin directory is unavailable."));
            expectEquals (inlineError->getDescription(), panel.errorSummary());
            expect (panel.hasError());
            expect (expected.hasErrors());
            expect (inlineError->isVisible());
            juce::String copied;
            const auto copyDetails = [&] (const juce::String& contents) { copied = contents; };
            const auto runMenuAction = [this] (const juce::PopupMenu& menu, const juce::String& label)
            {
                juce::PopupMenu::MenuItemIterator item (menu);
                while (item.next())
                    if (item.getItem().text == label)
                    {
                        if (item.getItem().isEnabled && item.getItem().action)
                        {
                            item.getItem().action();
                            return true;
                        }
                        return false;
                    }
                expect (false, "Missing recovery control " + label);
                return false;
            };
            auto recovery = panel.createActionsMenu (true, copyDetails);
            expect (runMenuAction (recovery, "Copy error details"));
            expectEquals (copied, details);
            expect (copied.endsWith (expected.toText()), "Copy details retains the complete validation report");

            panel.importFile (writeImportableSkin (root, 0));
            expectEquals (panel.skinCount(), 2);
            expectEquals (panel.errorDetails(), details);
            expect (inlineError->isVisible());
            expect (manager.developerDirectory() == juce::File());

            expect (writeDeveloperSkin (root) == developer);
            expect (runMenuAction (recovery, "Retry load developer folder"));
            expect (manager.developerDirectory() == developer);
            expect (manager.isDeveloperPreviewing());
            expect (panel.errorDetails().isEmpty());
            expect (! panel.hasError());
            expect (! inlineError->isVisible());

            const auto tokens = developer.getChildFile ("tokens.json");
            expect (tokens.replaceWithText ("invalid"));
            panel.reloadControl().onClick();
            const auto reloadDetails = panel.errorDetails();
            expect (reloadDetails.isNotEmpty());
            const auto reloadMenu = panel.createActionsMenu (true, copyDetails);
            const auto other = writeDeveloperSkin (root.getChildFile ("another"));
            panel.setDeveloperDirectory (other);
            expectEquals (panel.errorDetails(), reloadDetails);
            const auto newPreview = manager.activeSession();
            expect (runMenuAction (reloadMenu, "Retry reload developer folder"));
            expect (manager.activeSession() == newPreview);
            expect (manager.developerDirectory() == other);
            expectEquals (panel.errorDetails(), reloadDetails);
            expect (! runMenuAction (panel.createActionsMenu (true, copyDetails), "Retry reload developer folder"));
            expect (runMenuAction (recovery, "Dismiss error"));
            expectEquals (panel.errorDetails(), reloadDetails);
            expect (runMenuAction (reloadMenu, "Dismiss error"));
            expect (panel.errorDetails().isEmpty());
            expect (! panel.hasError());
            static_cast<void> (root.deleteRecursively());
        }

        beginTest ("Third-party continuous Settings retains nested page scrolling");
        {
            const auto rootDirectory = freshPanelDirectory ("layout-host");
            SkinManager manager;
            SkinValidationReport report;
            expect (manager.initialise (rootDirectory.getChildFile ("installed"), report),
                    report.toText());
            const auto continuousFixture = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/skins/continuous-settings");
            const auto importedContinuous = manager.importSkin (continuousFixture);
            expect (! importedContinuous.hasErrors(), importedContinuous.toText());
            expect (manager.activate ({ "com.example.continuous-settings", "1.0.0" }, false, report), report.toText());
            PlayerController controller (std::make_unique<PanelAudioBackend>());
            expect (controller.selectOutputDevice ("Aggregate 10ch").isEmpty());
            expect (controller.setOutputLayout (OutputLayout::sevenOneTwo).isEmpty());
            AudioSettingsPanel audio (controller, &foundationSkin.adapter);
            PresetControls listeningPresets ("Listening setup");
            LoudnessControls loudness (controller);
            OutputCalibrationComponent calibration;
            juce::Label calibrationTitle;
            juce::TextButton calibrationReset { "Reset" };
            PluginSettingsPanel plugins (controller, &foundationSkin.adapter);
            MusicDirectoriesPanel music (foundationSkin.adapter);
            SkinLibraryPanel skins (manager, &foundationSkin.adapter);
            LyricsAppearancePanel lyricAppearance (foundationSkin.adapter);
            DesktopIntegration desktop (rootDirectory.getChildFile ("desktop.xml"), MoonwakeIdentity::version, {},
                [] (DesktopIntegration&) { return std::make_unique<PanelDesktopBackend>(); });
            auto desktopPreferences = desktop.preferences();
            desktopPreferences.weekly = false;
            desktop.change (desktopPreferences);
            DesktopLyricsWindow desktopLyrics (foundationSkin.adapter);
            DailyListeningSettingsPanel daily (controller, desktop, desktopLyrics, foundationSkin.adapter);
            TestUiRoot root;
            juce::Label title;
            juce::TextButton close { "Close" };
            juce::Label brand, status, deviceStatus;
            juce::TextButton fullscreen, mini;
            std::array<juce::TextButton, settingsSectionNames.size()> sectionButtons;
            juce::TextButton studio, listening, effects, settings;
            juce::TextButton libraryOpen { "Library" }, playerOpen { "Now Playing" };
            juce::TextButton favouritesOpen { "Favourites" }, queueOpen { "Play Queue" }, addMusic { "Add music" };
            for (auto* component : std::array<juce::Component*, 11> {
                     &brand, &status, &studio, &listening, &effects, &settings,
                     &libraryOpen, &playerOpen, &favouritesOpen, &queueOpen, &addMusic })
                root.addAndMakeVisible (component);
            root.addAndMakeVisible (title);
            root.addAndMakeVisible (close);
            root.addAndMakeVisible (deviceStatus);
            root.addAndMakeVisible (fullscreen);
            root.addAndMakeVisible (mini);
            for (auto& button : sectionButtons) root.addAndMakeVisible (button);
            audio.addTo (root);
            loudness.addTo (root);
            listeningPresets.addTo (root);
            root.addAndMakeVisible (calibration);
            root.addAndMakeVisible (calibrationTitle);
            root.addAndMakeVisible (calibrationReset);
            music.addTo (root);
            plugins.addTo (root);
            skins.addTo (root);
            lyricAppearance.addTo (root);
            daily.addTo (root);

            SkinComponentBindings bindings;
            std::vector<std::unique_ptr<juce::Component>> chromeControls;
            expect (bindings.bind ("settings.title", title, report));
            expect (bindings.bind ("settings.close", close, report));
            expect (bindings.bind ("app.brand.title", brand, report));
            expect (bindings.bind ("app.status", status, report));
            expect (bindings.bind ("workspace.studio", studio, report));
            expect (bindings.bind ("workspace.listening", listening, report));
            expect (bindings.bind ("effects.open", effects, report));
            expect (bindings.bind ("settings.open", settings, report));
            expect (bindings.bind ("library.open", libraryOpen, report));
            expect (bindings.bind ("library.add", addMusic, report));
            expect (bindings.bind ("player.open", playerOpen, report));
            expect (bindings.bind ("library.browseFavourites", favouritesOpen, report));
            expect (bindings.bind ("library.browseQueue", queueOpen, report));
            expect (bindings.bind ("app.deviceStatus", deviceStatus, report));
            expect (bindings.bind ("player.fullscreen", fullscreen, report));
            expect (bindings.bind ("player.mini", mini, report));
            for (size_t i = 0; i < sectionButtons.size(); ++i)
                expect (bindings.bind ("settings.section." + juce::String (settingsSectionNames[i].data()), sectionButtons[i], report));
            audio.bind (bindings, report);
            loudness.bind (bindings, report);
            listeningPresets.bind (bindings, "listeningPreset", report);
            expect (bindings.bind ("output.calibration", calibration, report));
            expect (bindings.bind ("settings.calibration.title", calibrationTitle, report));
            expect (bindings.bind ("output.reset", calibrationReset, report));
            music.bind (bindings, report);
            plugins.bind (bindings, report);
            skins.bind (bindings, report);
            lyricAppearance.bind (bindings, report);
            daily.bind (bindings, report);
            double progress = 0;
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
                if (! bindings.find (descriptor.id))
                {
                    auto control = makeSkinTestControl (descriptor.kind, progress);
                    root.addAndMakeVisible (*control);
                    expect (bindings.bind (descriptor.id, *control, report), descriptor.id);
                    chromeControls.push_back (std::move (control));
                }
            expect (! report.hasErrors(), report.toText());

            SkinLayoutHost host (manager, bindings);
            root.setSize (1240, 800);
            expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(),
                                1.0f, report),
                    report.toText());
            expect (libraryOpen.isVisible());
            expect (playerOpen.isVisible());
            expect (! favouritesOpen.isVisible());
            expect (! queueOpen.isVisible());
            expect (addMusic.isVisible());
            expect (listeningPresets.selector.isVisible() && ! listeningPresets.selector.getBounds().isEmpty());
            expect (listeningPresets.actions.isVisible() && ! listeningPresets.actions.getBounds().isEmpty());
            expect (listeningPresets.selector.getExplicitFocusOrder() < listeningPresets.actions.getExplicitFocusOrder());
            expect (calibration.isVisible() && calibration.getHeight() >= 160);
            expect (calibrationTitle.isVisible() && calibrationReset.isVisible());
            expect (audio.deviceControl().isVisible(), "Audio device control must be visible.");
            expect (audio.headingControl().isVisible(), "Audio heading must be visible.");
            const auto audioHeadingBounds = root.getLocalArea (
                &audio.headingControl(), audio.headingControl().getLocalBounds());
            auto* musicHeading = bindings.find ("settings.music.heading");
            expect (musicHeading != nullptr && musicHeading->isVisible());
            if (musicHeading == nullptr) return;
            const auto musicHeadingBounds = root.getLocalArea (musicHeading, musicHeading->getLocalBounds());
            const auto pluginHeadingBounds = root.getLocalArea (
                &plugins.formatsControl(), plugins.formatsControl().getLocalBounds());
            const auto skinHeadingBounds = root.getLocalArea (
                &skins.headingControl(), skins.headingControl().getLocalBounds());
            expect (audioHeadingBounds.getY() < pluginHeadingBounds.getY());
            expect (musicHeadingBounds.getY() > audioHeadingBounds.getY()
                    && musicHeadingBounds.getY() < pluginHeadingBounds.getY());
            expectEquals (musicHeadingBounds.getX(), audioHeadingBounds.getX());
            expectEquals (audioHeadingBounds.getX(), pluginHeadingBounds.getX());
            expect (skinHeadingBounds.getY() > pluginHeadingBounds.getY(),
                    "Skins must be stacked below plug-ins; plugin y="
                        + juce::String (pluginHeadingBounds.getY())
                        + ", skins y="
                        + juce::String (skinHeadingBounds.getY()));
            expectEquals (pluginHeadingBounds.getX(), skinHeadingBounds.getX());
            expect (audio.deviceControl().getBounds().getWidth() > 340,
                    "Audio settings must use the full page width.");
            expect (plugins.knownListControl().isVisible(),
                    "Plug-in list must be visible.");
            expect (plugins.knownListControl().getBounds().getHeight() > 180,
                    "Plug-in list must retain useful vertical space.");
            expect (skins.libraryControl().isVisible(),
                    "Skin library must be visible.");
            auto* skinList = dynamic_cast<juce::ListBox*> (&skins.libraryControl());
            expect (skinList != nullptr);
            if (skinList != nullptr)
            {
                expect (skinList->getRowHeight() > 0 && skinList->getHeight() >= 2 * skinList->getRowHeight());
                expect (skinList->getHeaderComponent() == nullptr);
            }
            const auto importBounds = root.getLocalArea (
                &skins.importControl(), skins.importControl().getLocalBounds());
            const auto libraryBounds = root.getLocalArea (
                &skins.libraryControl(), skins.libraryControl().getLocalBounds());
            expectEquals (libraryBounds.getHeight(), 112);
            expect (importBounds.getY() > libraryBounds.getY());
            expect (importBounds.getY() - libraryBounds.getBottom() <= 12);
            const auto applyBounds = root.getLocalArea (
                &skins.applyControl(), skins.applyControl().getLocalBounds());
            const auto cancelBounds = root.getLocalArea (
                &skins.cancelPreviewControl(),
                skins.cancelPreviewControl().getLocalBounds());
            expectEquals (applyBounds.getY(), cancelBounds.getY());
            expectEquals (applyBounds.getHeight(), cancelBounds.getHeight());

            root.setSize (1040, 700);
            expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(),
                                1.0f, report),
                    report.toText());
            expect (libraryOpen.isVisible());
            expect (playerOpen.isVisible());
            expect (! favouritesOpen.isVisible());
            expect (! queueOpen.isVisible());
            expect (addMusic.isVisible());
            expect (listeningPresets.selector.isVisible() && listeningPresets.selector.getWidth() >= 60);
            expect (listeningPresets.actions.isVisible() && listeningPresets.actions.getWidth() >= 28);
            const auto compactAudio = root.getLocalArea (
                &audio.deviceControl(), audio.deviceControl().getLocalBounds());
            const auto compactPlugins = root.getLocalArea (
                &plugins.knownListControl(), plugins.knownListControl().getLocalBounds());
            const auto compactSkins = root.getLocalArea (
                &skins.libraryControl(), skins.libraryControl().getLocalBounds());
            expect (compactAudio.getWidth() >= 330);
            expectEquals (compactPlugins.getX(), compactAudio.getX());
            expect (compactPlugins.getY() > compactAudio.getY());
            expect (compactSkins.getX() == compactPlugins.getX());
            expect (compactSkins.getY() > compactPlugins.getY());
            expect (! compactPlugins.intersects (compactSkins));

            const auto outerViewport = [] (juce::Component& component)
            {
                for (auto* parent = component.getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
                    if (auto* viewport = dynamic_cast<juce::Viewport*> (parent)) return viewport;
                return static_cast<juce::Viewport*> (nullptr);
            };
            auto* page = outerViewport (audio.headingControl());
            expect (page != nullptr && page == outerViewport (plugins.formatsControl())
                    && page == outerViewport (skins.headingControl()) && page == outerViewport (*musicHeading),
                    "Settings sections share one page scroller.");
            if (page != nullptr)
            {
                root.setVisible (true);
                root.addToDesktop (0);
                page->setViewPosition (0, 0);
                const auto gap = root.getLocalPoint (page, juce::Point<int> (page->getMaximumVisibleWidth() - 8, 16));
                auto* hit = root.getComponentAt (gap);
                expect (hit == page, "Blank page space receives wheel events.");
                if (hit != nullptr) hit->mouseWheelMove (wheelEventFor (*hit), { 0.0f, -0.25f, false, true, false });
                expect (page->getViewPositionY() > 0, "Wheel over blank space moves the page.");
                page->setViewPosition (0, 0);

                auto* routingList = dynamic_cast<juce::ListBox*> (&audio.routingControl());
                expect (routingList != nullptr);
                if (routingList != nullptr)
                {
                    auto* inner = routingList->getViewport();
                    inner->setViewPosition (0, 100000);
                    const auto innerEnd = inner->getViewPositionY();
                    const auto point = root.getLocalPoint (inner, juce::Point<int> (20, 20)).toFloat();
                    auto* peer = root.getPeer();
                    auto time = juce::Time::currentTimeMillis();
                    expect (root.contains (point.toInt()), "The native test window receives pointer events.");
                    peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0.0f, 0.0f, time);
                    inner->setViewPosition (0, 0);
                    peer->handleMouseWheel (juce::MouseInputSource::InputSourceType::mouse, point, time + 1,
                                             { 0.0f, -0.05f, false, true, false });
                    expect (inner->getViewPositionY() > 0 && inner->getViewPositionY() < innerEnd);
                    expectEquals (page->getViewPositionY(), 0, "The inner list consumes its own available range.");
                    inner->setViewPosition (0, innerEnd - 1);
                    peer->handleMouseWheel (juce::MouseInputSource::InputSourceType::mouse, point, time + 2,
                                             { 0.0f, -0.25f, false, true, false });
                    expectEquals (inner->getViewPositionY(), innerEnd);
                    expectEquals (page->getViewPositionY(), 0, "Reaching the list boundary must not scroll two containers at once.");
                    peer->handleMouseWheel (juce::MouseInputSource::InputSourceType::mouse, point, time + 3,
                                             { 0.0f, -0.25f, false, true, false });
                    expectEquals (inner->getViewPositionY(), innerEnd);
                    expect (page->getViewPositionY() > 0, "A nested list at its boundary passes wheel movement to the page.");
                }
                page->getVerticalScrollBar().setCurrentRangeStart (100000, juce::sendNotificationSync);
                expect (page->getViewArea().contains (page->getViewedComponent()->getLocalArea (
                    &skins.applyControl(), skins.applyControl().getLocalBounds())), "The page scrollbar reaches Appearance actions.");
                const auto end = page->getViewPositionY();
                skins.libraryControl().mouseWheelMove (wheelEventFor (skins.libraryControl()),
                                                       { 0.0f, 0.25f, false, true, false });
                expect (page->getViewPositionY() < end, "A short skin list must not swallow page scrolling.");
                root.removeFromDesktop();
            }
            host.clear();

            beginTest ("Continuous Settings fits visible directory rows and leaves legacy fixed lists at their authored height");
            const auto continuous = rootDirectory.getChildFile ("continuous");
            expect (continuousFixture.copyDirectoryTo (continuous));
            auto manifestFile = continuous.getChildFile ("manifest.json");
            auto manifest = juce::JSON::parse (manifestFile);
            manifest.getDynamicObject()->setProperty ("id", "com.example.continuous-directories");
            manifest.getDynamicObject()->setProperty ("minAppVersion", "0.13.0");
            expect (manifestFile.replaceWithText (juce::JSON::toString (manifest)));
            auto settingsFile = continuous.getChildFile ("layouts/settings.json");
            auto settingsLayout = juce::JSON::parse (settingsFile);
            const auto fitDirectories = [] (auto&& self, juce::var value) -> void
            {
                if (auto* node = value.getDynamicObject())
                {
                    if (node->getProperty ("component").toString() == "settings.music.directories")
                    {
                        node->removeProperty ("height");
                        node->setProperty ("presentation", "fitRows");
                        node->setProperty ("minHeight", 56); node->setProperty ("maxHeight", 168);
                    }
                    for (const auto& property : node->getProperties()) self (self, property.value);
                }
                if (auto* array = value.getArray()) for (const auto& child : *array) self (self, child);
            };
            fitDirectories (fitDirectories, settingsLayout);
            expect (settingsFile.replaceWithText (juce::JSON::toString (settingsLayout)));
            const auto imported = manager.importSkin (continuous);
            expect (! imported.hasErrors(), imported.toText());
            auto* directories = dynamic_cast<juce::ListBox*> (bindings.find ("settings.music.directories"));
            std::vector<MusicDirectory> watched;
            for (int i = 0; i < 12; ++i) watched.push_back ({ juce::String (i), rootDirectory.getChildFile (juce::String (i)), true });
            music.onContentHeightChanged = [&]
            {
                expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(), 1.0f, report), report.toText());
            };
            for (const auto& skin : { SkinSelection { "com.example.continuous-directories", "1.0.0" }, SkinSelection { "com.example.continuous-settings", "1.0.0" } })
            {
                expect (manager.activate (skin, false, report), report.toText());
                music.refresh ({ watched.front() });
                expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(), 1.0f, report), report.toText());
                expect (directories && directories->isVisible() && directories->getParentComponent());
                if (! directories) continue;
                const int one = directories->getHeight();
                music.refresh (watched);
                if (skin.id == "com.example.continuous-settings") expectEquals (directories->getHeight(), one);
                else expect (directories->getHeight() > one, "A continuous Settings page grows its visible fitRows list");
                directories->selectRow (11);
                expect (directories->getViewport()->getViewPositionY() > 0);
                music.refresh ({ watched.front() });
                expectEquals (directories->getHeight(), one);
            }
            music.onContentHeightChanged = {};
            host.clear();

            beginTest ("sectioned Settings binds the selected panel and keeps navigation at both window sizes");
            root.addToDesktop (0);
            root.setVisible (true);
            expect (manager.activate ({ "builtin.default", "1.1.0" }, false, report), report.toText());
            const std::array<juce::StringArray, 7> panelControls {{
                { "settings.audio.deviceLabel", "settings.audio.sampleRateLabel", "settings.audio.bufferSizeLabel",
                  "settings.audio.channelLayoutLabel", "settings.audio.device", "settings.audio.deviceConfiguration", "settings.audio.sampleRate",
                  "settings.audio.bufferSize", "settings.audio.channelLayout", "settings.audio.routing",
                  "listeningPreset.select", "listeningPreset.actions" },
                { "output.calibration", "output.reset" },
                { "settings.loudness.mode", "settings.loudness.target", "settings.loudness.preventClipping",
                  "settings.loudness.analyze" },
                { "settings.music.directories", "settings.music.add", "settings.music.scan",
                  "settings.music.remove", "settings.music.automatic" },
                { "settings.plugins.knownList", "settings.plugins.scanAll", "settings.plugins.scanFolder",
                  "settings.plugins.filter", "settings.plugins.isolation", "settings.plugins.enableVst3", "settings.plugins.enableAu",
                  "settings.plugins.reconfigurationTransitionLabel", "settings.plugins.reconfigurationTransition" },
                { "settings.skins.library", "settings.skins.import", "settings.skins.actions", "settings.skins.preview" },
                { "settings.sources.panel" }
            }};
            for (const auto size : { juce::Point<int> (1240, 800), juce::Point<int> (1040, 700) })
                for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                    for (const auto dark : { false, true })
                    for (size_t section = 0; section < panelControls.size(); ++section)
                    {
                        if (static_cast<SettingsSection> (section) == SettingsSection::music) continue;
                        root.setSize (size.x, size.y);
                        SkinLayoutState state;
                        state.settingsSection = static_cast<SettingsSection> (section);
                        state.darkAppearance = dark;
                        SkinValidationReport sectionReport;
                        expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(), 1.0f,
                                            sectionReport, workspace, state), sectionReport.toText());
                        for (auto* navigation : { &libraryOpen, &playerOpen, &favouritesOpen, &fullscreen, &mini })
                            expect (navigation->isVisible() && ! navigation->getBounds().isEmpty());
                        expect (close.isVisible() && close.getExplicitFocusOrder() > 0
                                && root.getLocalBounds().contains (root.getLocalArea (&close, close.getLocalBounds())),
                                "Settings retains a reachable return action beside the page title");
                        for (size_t i = 0; i < sectionButtons.size(); ++i)
                        {
                            const auto target = static_cast<SettingsSection> (i);
                            const auto group = settingsSectionGroup (target);
                            const auto visible = target != SettingsSection::music
                                && (group == target || group == settingsSectionGroup (state.settingsSection));
                            expect (sectionButtons[i].isVisible() == visible, juce::String (settingsSectionName (target).data()));
                            if (visible) expect (sectionButtons[i].getWidth() >= 28 && sectionButtons[i].getHeight() >= 28);
                        }
                        for (const auto& id : panelControls[section])
                        {
                            auto* component = bindings.find (id);
                            expect (component != nullptr && component->isVisible() && ! component->getBounds().isEmpty(), id);
                        }
                        expect (audio.deviceControl().isVisible() == (section == static_cast<size_t> (SettingsSection::audio)));
                        expect (plugins.knownListControl().isVisible() == (section == static_cast<size_t> (SettingsSection::plugins)));
                        expect (skins.libraryControl().isVisible() == (section == static_cast<size_t> (SettingsSection::appearance)));
                        if (state.settingsSection == SettingsSection::plugins)
                        {
                            host.finishAnimations();
                            auto& inventory = plugins.knownListControl();
                            host.revealComponent (inventory);
                            auto* viewport = outerViewport (inventory);
                            expect (viewport != nullptr, "Plug-in settings retain their page scroller");
                            if (viewport != nullptr)
                                expect (juce::Rectangle<int> (viewport->getMaximumVisibleWidth(), viewport->getMaximumVisibleHeight())
                                            .contains (viewport->getLocalArea (&inventory, inventory.getLocalBounds())),
                                        "The complete plug-in inventory can be revealed inside the page viewport");
                            expect (root.getLocalBounds().contains (root.getLocalArea (&inventory, inventory.getLocalBounds())),
                                    "Revealing the plug-in inventory keeps it inside the window");
                        }
                        const std::map<SettingsSection, std::pair<const char*, const char*>> phases {
                            { SettingsSection::music, { "settings.music.scan", "settings.music.cancel" } },
                            { SettingsSection::plugins, { "settings.plugins.scanAll", "settings.plugins.cancel" } },
                            { SettingsSection::loudness, { "settings.loudness.analyze", "settings.loudness.cancel" } },
                            { SettingsSection::appearance, { "settings.skins.preview", "settings.skins.cancelPreview" } }
                        };
                        if (const auto phase = phases.find (state.settingsSection); phase != phases.end())
                        {
                            auto* start = bindings.find (phase->second.first);
                            auto* cancel = bindings.find (phase->second.second);
                            expect (start->isVisible() && ! cancel->isVisible());
                            state.settingsTaskActive = true;
                            expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(), 1.0f,
                                                sectionReport, workspace, state), sectionReport.toText());
                            expect (! start->isVisible() && cancel->isVisible() && ! cancel->getBounds().isEmpty());
                            if (state.settingsSection == SettingsSection::appearance)
                                expect (skins.applyControl().isVisible());
                        }
                    }
            beginTest ("Settings group buttons reveal their child pages in both built-in skins");
            {
                SkinLayoutState navigationState;
                WorkspaceMode navigationWorkspace = WorkspaceMode::listening;
                const auto applyNavigation = [&]
                {
                    SkinValidationReport navigationReport;
                    expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(), 1.0f,
                                        navigationReport, navigationWorkspace, navigationState), navigationReport.toText());
                    host.finishAnimations();
                };
                for (size_t i = 0; i < sectionButtons.size(); ++i)
                    sectionButtons[i].onClick = [&, i]
                    {
                        navigationState.settingsSection = static_cast<SettingsSection> (i);
                        applyNavigation();
                    };
                juce::ScopeGuard clearNavigation { [&] { for (auto& button : sectionButtons) button.onClick = nullptr; } };
                for (const auto foundation : { false, true })
                {
                    if (foundation) manager.restoreFoundation();
                    else expect (manager.activate ({ "builtin.default", "1.1.0" }, false, report), report.toText());
                    for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
                        for (const auto workspace : { WorkspaceMode::listening, WorkspaceMode::studio })
                            for (const auto dark : { false, true })
                            {
                                root.setSize (size.x, size.y);
                                navigationState = {};
                                navigationState.settingsSection = SettingsSection::playback;
                                navigationState.darkAppearance = dark;
                                navigationWorkspace = workspace;
                                applyNavigation();
                                for (const auto& [parent, childSection] : std::array {
                                         std::pair { SettingsSection::audio, SettingsSection::calibration },
                                         std::pair { SettingsSection::audio, SettingsSection::loudness },
                                         std::pair { SettingsSection::appearance, SettingsSection::lyrics },
                                         std::pair { SettingsSection::appearance, SettingsSection::menuBar } })
                                {
                                    auto& parentButton = sectionButtons[static_cast<size_t> (parent)];
                                    auto& childButton = sectionButtons[static_cast<size_t> (childSection)];
                                    sectionButtons[static_cast<size_t> (SettingsSection::playback)].onClick();
                                    expect (parentButton.isVisible() && ! childButton.isVisible());
                                    parentButton.onClick();
                                    expect (parentButton.isVisible() && childButton.isVisible(), "Entering a group reveals its child route");
                                    expect (root.getLocalPoint (&childButton, juce::Point<int> {}).x > root.getLocalPoint (&parentButton, juce::Point<int> {}).x,
                                            "Child navigation is indented beneath its parent");
                                    expect (root.getLocalBounds().contains (root.getLocalArea (&childButton, childButton.getLocalBounds())));
                                    childButton.onClick();
                                    expect (navigationState.settingsSection == childSection && parentButton.isVisible() && childButton.isVisible());
                                    const auto panel = childSection == SettingsSection::calibration ? "output.calibration"
                                        : childSection == SettingsSection::loudness ? "settings.loudness.mode"
                                        : childSection == SettingsSection::menuBar ? "settings.menuBar.enabled" : "settings.desktop.visible";
                                    expect (bindings.find (panel)->isVisible() && ! bindings.find (panel)->getBounds().isEmpty(), panel);
                                    if (childSection == SettingsSection::lyrics)
                                    {
                                        expect (bindings.find ("settings.desktop.lyricsHeading")->isVisible());
                                        expect (bindings.find ("settings.appearance.lyrics.heading")->isVisible());
                                        expect (! bindings.find ("settings.menuBar.heading")->isVisible());
                                    }
                                    parentButton.onClick();
                                    expect (navigationState.settingsSection == parent && childButton.isVisible());
                                }
                            }
                }
            }
            root.removeFromDesktop();
            beginTest ("built-in Settings aligns form controls and keeps skin actions above their list");
            const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_SETTINGS_FLOW_CAPTURES", {});
            if (captures.isNotEmpty())
            {
                expect (juce::File (captures).createDirectory().wasOk());
                root.setLookAndFeel (&foundationSkin.adapter);
                title.setText ("Settings", juce::dontSendNotification);
                for (size_t index = 0; index < sectionButtons.size(); ++index)
                    sectionButtons[index].setButtonText (juce::String (settingsSectionNames[index].data()).toUpperCase().substring (0, 1)
                        + juce::String (settingsSectionNames[index].data()).substring (1));
                for (const auto& [id, caption] : std::map<juce::String, juce::String> {
                    { "settings.appearance.heading", "Appearance" }, { "settings.appearance.modeLabel", "Theme" },
                    { "settings.appearance.accentLabel", "Accent" }, { "app.brand.title", "Moonwake" } })
                    if (auto* label = dynamic_cast<juce::Label*> (bindings.find (id))) label->setText (caption, juce::dontSendNotification);
                for (const auto& [id, caption] : std::map<juce::String, juce::String> {
                    { "settings.appearance.mode", "System" }, { "settings.appearance.accent", "Neutral" } })
                    if (auto* selector = dynamic_cast<juce::ComboBox*> (bindings.find (id)))
                    {
                        selector->addItem (caption, 1);
                        selector->setSelectedId (1, juce::dontSendNotification);
                    }
                loudness.refresh();
            }
            for (const auto& skin : { SkinSelection { "builtin.default", "1.1.0" }, SkinSelection { "builtin.foundation", "1.0.0" } })
            {
                if (skin.id == "builtin.foundation") manager.restoreFoundation();
                else expect (manager.activate (skin, false, report), report.toText());
                foundationSkin.session = manager.activeSession();
                foundationSkin.compiled = foundationSkin.session->compiledSkin();
                foundationSkin.session->animations().setReduceMotionEnabled (true);
                for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
                    for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                        for (const bool dark : { false, true })
                        for (const auto section : { SettingsSection::plugins, SettingsSection::appearance, SettingsSection::lyrics, SettingsSection::menuBar, SettingsSection::loudness, SettingsSection::about })
                            for (const bool active : { false, true })
                {
                    root.setSize (size.x, size.y);
                    SkinLayoutState state;
                    state.settingsSection = section;
                    state.settingsTaskActive = active;
                    state.darkAppearance = dark;
                    state.releaseNotesAvailable = section == SettingsSection::about && active;
                    SkinValidationReport result;
                    expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(), 1.0f, result, workspace, state), result.toText());
                    lyricAppearance.refresh();
                    daily.refresh();
                    const auto bounds = [&] (const char* id)
                    {
                        auto* control = bindings.find (id);
                        return root.getLocalArea (control, control->getLocalBounds());
                    };
                    if (section == SettingsSection::lyrics)
                    {
                        std::vector<juce::Rectangle<int>> playerGeometry;
                        for (const bool desktopEditor : { false, true })
                        {
                            const juce::String editorPrefix = desktopEditor ? "settings.desktop." : "settings.appearance.lyrics.";
                            const auto origin = bounds ((editorPrefix + "font").toRawUTF8()).getPosition();
                            std::vector<juce::Rectangle<int>> geometry;
                            for (const auto* suffix : { "font", "textSize", "lineSpacing", "translation", "romanization", "preview" })
                            {
                                const auto name = desktopEditor && juce::String (suffix) == "textSize" ? "size" : suffix;
                                geometry.push_back (bounds ((editorPrefix + name).toRawUTF8()).translated (-origin.x, -origin.y));
                            }
                            if (! desktopEditor) playerGeometry = geometry;
                            else expect (playerGeometry == geometry, "Both lyric editors keep the same form geometry");
                        }
                        expect (bounds ("settings.appearance.lyrics.preview").getBottom() <= bounds ("settings.desktop.lyricsHeading").getY());
                        expect (bounds ("settings.desktop.visible").getBottom() <= bounds ("settings.desktop.font").getY());
                        expect (bindings.find ("settings.desktop.visible")->getExplicitFocusOrder()
                            < bindings.find ("settings.desktop.font")->getExplicitFocusOrder());
                        expect (! bindings.find ("settings.menuBar.enabled")->isVisible());
                    }
                    else if (section == SettingsSection::appearance || section == SettingsSection::menuBar)
                    {
                        expect (! bindings.find ("settings.appearance.lyrics.font")->isVisible());
                        expect (! bindings.find ("settings.desktop.visible")->isVisible());
                        expect (bindings.find ("settings.menuBar.enabled")->isVisible() == (section == SettingsSection::menuBar));
                    }
                    if (section == SettingsSection::about)
                    {
                        auto& notes = *dynamic_cast<juce::TextEditor*> (bindings.find ("settings.about.notes"));
                        expect (notes.isVisible() == active);
                        if (active)
                        {
                            foundationSkin.adapter.configureTextEditor (notes);
                            expect (notes.isReadOnly() && notes.getJustificationType() == juce::Justification::topLeft,
                                    skin.id + " release notes must be read-only and top-aligned");
                            expect (bounds ("settings.about.weekly").getBottom() <= bounds ("settings.about.notes").getY());
                        }
                        auto* privacy = bindings.find ("settings.about.privacy");
                        expect (privacy->isVisible() && privacy->getWidth() >= 88);
                        expect (bounds ("settings.about.privacy").getRight() <= bounds ("settings.about.licences").getX());
                        auto* licences = bindings.find ("settings.about.licences");
                        expect (licences->isVisible() && licences->getWidth() >= 88);
                        expect (bounds ("settings.about.version").getBottom() <= bounds ("settings.about.licences").getY());
                        expect (bounds ("settings.about.check").getRight() <= bounds ("settings.about.download").getX());
                    }
                    const juce::String prefix = section == SettingsSection::plugins ? "settings.plugins."
                        : section == SettingsSection::appearance ? "settings.skins." : "settings.loudness.";
                    for (const auto& descriptor : PlayerComponentCatalog::descriptors())
                    {
                        auto* control = bindings.find (descriptor.id);
                        if (! descriptor.id.startsWith (prefix) || ! control || ! control->isVisible()) continue;
                        if (descriptor.kind == SkinComponentKind::textButton || descriptor.kind == SkinComponentKind::toggleButton
                            || descriptor.kind == SkinComponentKind::comboBox || descriptor.kind == SkinComponentKind::textEditor)
                            expectEquals (control->getHeight(), 32, skin.id + ": " + descriptor.id);
                    }
                    if (section == SettingsSection::appearance)
                    {
                        expect (skins.removeControl().isVisible());
                        const auto heading = bounds ("settings.skins.heading");
                        auto right = heading.getRight();
                        int focusOrder = 0;
                        for (const auto* actionId : { "settings.skins.import", "settings.skins.remove", "settings.skins.preview",
                                                     "settings.skins.cancelPreview", "settings.skins.apply", "settings.skins.actions" })
                        {
                            auto* action = bindings.find (actionId);
                            if (! action->isVisible()) continue;
                            const auto rect = bounds (actionId);
                            expect (rect.getY() == heading.getY() && rect.getX() >= right && rect.getRight() <= root.getWidth(), actionId);
                            expect (action->getExplicitFocusOrder() > focusOrder, actionId);
                            right = rect.getRight();
                            focusOrder = action->getExplicitFocusOrder();
                        }
                        expect (right == bounds ("settings.skins.library").getRight());
                        expect (heading.getBottom() < bounds ("settings.skins.library").getY());
                        expect (skins.libraryControl().getExplicitFocusOrder() > focusOrder);
                        expect (skins.previewControl().isVisible() != active);
                        expect (skins.cancelPreviewControl().isVisible() == active && skins.applyControl().isVisible() == active);
                    }
                    if (section == SettingsSection::plugins)
                    {
                        expectEquals (bounds ("settings.plugins.scanFolder").getY(), bounds ("settings.plugins.customDirectories").getY());
                        expectEquals (bounds ("settings.plugins.filter").getY(), bounds ("settings.plugins.typeFilter").getY());
                        expect (bounds ("settings.plugins.scanScope").getBottom() < bounds ("settings.plugins.filter").getY());
                        expect (bounds ("settings.plugins.filter").getBottom() <= bounds ("settings.plugins.knownList").getY());
                        expect (plugins.scanAllControl().isVisible() != active && plugins.cancelControl().isVisible() == active);
                    }
                    if (section == SettingsSection::loudness)
                    {
                        expect (bindings.find ("settings.loudness.analyze")->isVisible() != active);
                        expect (bindings.find ("settings.loudness.cancel")->isVisible() == active);
                    }
                    if (captures.isNotEmpty() && skin.id == "builtin.default" && workspace == WorkspaceMode::listening && active == dark)
                    {
                        status.setVisible (false);
                        bindings.find ("app.statusActions")->setVisible (false);
                        for (size_t index = 0; index < sectionButtons.size(); ++index)
                            sectionButtons[index].setToggleState (index == static_cast<size_t> (section), juce::dontSendNotification);
                        const auto name = juce::String (settingsSectionNames[static_cast<size_t> (section)].data())
                            + "-" + juce::String (size.x) + (dark ? "-dark-active" : "-light-idle") + ".png";
                        const auto image = root.createComponentSnapshot (root.getLocalBounds());
                        auto output = juce::File (captures).getChildFile (name).createOutputStream();
                        expect (output && output->setPosition (0) && output->truncate().wasOk()
                            && juce::PNGImageFormat().writeImageToStream (image, *output));
                    }
                }
            }
            host.clear();
            root.setLookAndFeel (nullptr);
            static_cast<void> (rootDirectory.deleteRecursively());
        }
    }
};

SettingsPanelTests settingsPanelTests;
} // namespace
