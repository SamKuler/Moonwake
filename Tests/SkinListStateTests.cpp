#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinRenderCompiler.h"
#include "skin/SkinSchemaValidator.h"
#include "ui/LibraryMetadataEditor.h"
#include "ui/PlaylistImportReview.h"
#include "ui/settings/AudioSettingsPanel.h"
#include "ui/settings/MusicDirectoriesPanel.h"
#include "ui/settings/PluginSettingsPanel.h"
#include "ui/settings/SkinLibraryPanel.h"

#include <tuple>

namespace
{
struct ListSkin
{
    ListSkin()
        : adapter ([this] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
          {
              if (target == SkinRenderTarget::label && style == "pluginText")
                  return JuceSkinAdapter::RuntimeBinding { &pluginText };
              const auto found = styles.find (target);
              return JuceSkinAdapter::RuntimeBinding { found == styles.end() ? nullptr : &found->second };
          }, renderer)
    {
        for (auto target : { SkinRenderTarget::surface, SkinRenderTarget::label })
            compile (styles[target], target, R"json({
              "apiVersion":1, "layers":[
                {"id":"tile","type":"rect","frame":{"anchor":"bounds"},"fill":"#0000FFFF"}],
              "variants":{
                "selected":{"tile.fill":"#FFFF00FF"}, "hover":{"tile.fill":"#00FF00FF"},
                "pressed":{"tile.fill":"#FF0000FF"}, "disabled":{"tile.fill":"#FFFFFFFF"}}
            })json");

        for (auto target : { SkinRenderTarget::pluginList, SkinRenderTarget::directoryList,
                             SkinRenderTarget::skinList, SkinRenderTarget::channelMap })
        {
            auto document = juce::String (R"json({
              "apiVersion":1, "layers":[
                {"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#00000000"}],
              "rowLayout":{"rowHeight":32, "slots":{
                "row.surface":{"x":0,"y":0,"width":20,"height":32},
                "row.name":{"x":20,"y":0,"width":20,"height":32}}}
            })json");
            if (target == SkinRenderTarget::channelMap)
                document = document.replace ("row.name", "row.source");
            compile (styles[target], target, document);
        }

        compile (pluginText, SkinRenderTarget::label, R"json({
          "apiVersion":1, "layers":[
            {"id":"format","type":"rect","frame":{"anchor":"bounds"},"fill":"#0000FFFF",
             "visible":{"$expr":"text.primary == 'VST3' or text.primary == 'AU'"}},
            {"id":"merged","type":"rect","frame":{"anchor":"bounds"},"fill":"#FFFF00FF",
             "visible":{"$expr":"text.primary == 'VST3 (off)' or text.primary == 'AU (off)'"}},
            {"id":"enabled","type":"rect","frame":{"anchor":"bounds"},"fill":"#00FF00FF",
             "visible":{"$expr":"text.primary == 'Enabled' and state.enabled"}},
            {"id":"disabled","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF0000FF",
             "visible":{"$expr":"text.primary == 'Disabled' and not state.enabled"}}]
        })json");
    }

    void compile (SkinRenderStyleEntry& entry, SkinRenderTarget target, const juce::String& text)
    {
        auto document = juce::JSON::parse (text);
        document.getDynamicObject()->setProperty ("target", skinRenderTargetName (target));
        if (target == SkinRenderTarget::pluginList)
        {
            auto layout = document["rowLayout"];
            layout.getDynamicObject()->setProperty ("headerHeight", 12);
            layout["slots"].getDynamicObject()->setProperty ("row.format",
                juce::JSON::parse (R"({"x":40,"y":0,"width":80,"height":32})"));
            layout.getDynamicObject()->setProperty ("breakpoints", juce::JSON::parse (R"json([
              {"when":{"minWidth":240},"slots":{"row.status":{"x":120,"y":8,"width":0,"height":16}}},
              {"when":{"minWidth":300},"slots":{"row.status":{"x":120,"y":8,"width":70,"height":16}}}
            ])json"));
            entry.slotStyles = { { "row.format", "pluginText" }, { "row.status", "pluginText" } };
        }
        const auto validated = SkinSchemaValidator::validate (SkinSchemaDocument::render, document, "list.json", report);
        if (validated)
            if (const auto program = SkinRenderCompiler::compileProgram (*validated, {}, report))
                entry.renderer = *program;
    }

    SkinValidationReport report;
    std::map<SkinRenderTarget, SkinRenderStyleEntry> styles;
    SkinRenderStyleEntry pluginText;
    SkinRenderer renderer;
    JuceSkinAdapter adapter;
};

juce::Image paintListRow (juce::ListBox& list, int row)
{
    juce::Image image (juce::Image::ARGB, list.getVisibleRowWidth(), list.getRowHeight(), true);
    juce::Graphics graphics (image);
    list.getListBoxModel()->paintListBoxItem (
        row, graphics, image.getWidth(), image.getHeight(), list.isRowSelected (row));
    return image;
}

juce::MouseEvent atPoint (juce::ListBox& list, juce::Point<int> point, bool down = false)
{
    auto* child = list.getComponentAt (point);
    if (child == nullptr) child = &list;
    const auto pos = child->getLocalPoint (&list, point).toFloat();
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), pos,
             juce::ModifierKeys (down ? juce::ModifierKeys::leftButtonModifier : 0),
             0, 0, 0, 0, 0, child, child, now, pos, now, 1, false };
}

class SkinListStateTests final : public juce::UnitTest
{
public:
    SkinListStateTests() : UnitTest ("SkinListState", "ui") {}

    void runTest() override
    {
        beginTest ("The chooser and settings inventory split format and status only for a visible status slot");
        ListSkin skin;
        expect (! skin.report.hasErrors(), skin.report.toText());
        if (skin.report.hasErrors()) return;
        struct OfflineController final : PlayerController
        {
            OfflineController() : PlayerController (std::make_unique<LibraryAudioBackend> (2)) {}
            std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
        } controller;
        PluginSettingsPanel settings (controller, &skin.adapter);
        auto& inventory = dynamic_cast<PluginCatalogList&> (settings.knownListControl());
        PluginCatalogList chooser (&skin.adapter, "player.chooseAnEffect");
        int selected = -1;
        chooser.onSelectionChanged = [&] (int row) { selected = row; };
        juce::Array<juce::PluginDescription> plugins;
        for (int i = 0; i < 8; ++i)
        {
            juce::PluginDescription plugin;
            plugin.name = "Effect " + juce::String (i);
            plugin.pluginFormatName = i % 2 == 0 ? "VST3" : "AudioUnit";
            plugins.add (plugin);
        }
        for (auto* list : { &chooser, &inventory })
        {
            list->setVisible (true);
            for (const bool enabled : { false, true })
            {
                list->setPlugins (plugins, { enabled, enabled }, false);
                for (int width : { 200, 270, 350 })
                {
                    list->setSize (width, 108);
                    for (int row : { 0, 1 })
                    {
                        const auto image = paintListRow (*list, row);
                        const auto split = width == 350;
                        expect (image.getPixelAt (60, 16) == (enabled || split ? juce::Colours::blue : juce::Colours::yellow));
                        if (split)
                            expect (image.getPixelAt (130, 16) == (enabled ? juce::Colours::lime : juce::Colours::red));
                        else
                            expect (image.getPixelAt (130, 16).isTransparent());
                    }
                }
            }
        }

        beginTest ("A legacy chooser selects on one click and activates on double-click");
        {
            int activations = 0;
            chooser.onActivate = [&] { ++activations; };
            const auto event = atPoint (chooser, { 10, 24 }, true);
            event.eventComponent->mouseDown (event);
            event.eventComponent->mouseUp (event);
            expect (selected == 0 && activations == 0);
            event.eventComponent->mouseDoubleClick (event);
            expectEquals (activations, 1);
            chooser.setSelectedPlugin (-1);
            chooser.onActivate = {};
        }
        beginTest ("Row hover follows the viewport while a press stays with the row where it started");
        const auto expectState = [this] (juce::ListBox& list, int row, juce::Colour expected)
        {
            const auto image = paintListRow (list, row);
            for (const int x : { 10, 30 })
                expect (image.getPixelAt (x, 16) == expected,
                        list.getName() + " row " + juce::String (row) + (x == 10 ? " surface" : " label"));
        };
        const juce::Point<int> first { 10, 24 };
        chooser.mouseMove (atPoint (chooser, first));
        expectState (chooser, 0, juce::Colours::lime);
        expectState (chooser, 1, juce::Colours::blue);
        chooser.mouseDown (atPoint (chooser, first, true));
        expectState (chooser, 0, juce::Colours::red);
        chooser.getViewport()->setViewPosition (0, 64);
        expectState (chooser, 0, juce::Colours::blue);
        expectState (chooser, 2, juce::Colours::lime);
        chooser.mouseDrag (atPoint (chooser, { 10, 112 }, true));
        expectState (chooser, 5, juce::Colours::blue);
        chooser.mouseUp (atPoint (chooser, first));
        chooser.mouseMove (atPoint (chooser, { 10, 6 }));
        expectState (chooser, 1, juce::Colours::blue);
        chooser.mouseMove (atPoint (chooser, { chooser.getWidth() - 1, 24 }));
        expectState (chooser, 2, juce::Colours::blue);
        chooser.mouseExit (atPoint (chooser, { -1, 0 }));
        chooser.setSelectedPlugin (0);
        expect (chooser.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
        expectEquals (selected, 1);
        expectState (chooser, 1, juce::Colours::yellow);
        chooser.setEnabled (false);
        expectState (chooser, 1, juce::Colours::white);

        beginTest ("Read-only inventories and channel mappings hover without row activation");
        AudioSettingsPanel audio (controller, &skin.adapter);
        auto& channels = dynamic_cast<juce::ListBox&> (audio.channelMapControl());
        channels.setVisible (true);
        channels.setSize (350, 108);
        for (auto* list : { static_cast<juce::ListBox*> (&inventory), &channels })
        {
            expect (list->getComponentAt (first) == list);
            list->mouseDown (atPoint (*list, first, true));
            expectState (*list, 0, juce::Colours::lime);
            list->mouseUp (atPoint (*list, first));
            list->setEnabled (false);
            expectState (*list, 0, juce::Colours::white);
        }
        inventory.setEnabled (true);
        expect (inventory.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
        expectEquals (inventory.scrollPosition(), 1);
        expectEquals (inventory.getSelectedRow(), -1);

        beginTest ("Directory selection and skin library state reach the label and the surface together");
        MusicDirectoriesPanel music (skin.adapter);
        SkinValidationReport report;
        SkinComponentBindings bindings;
        music.bind (bindings, report);
        auto& folders = dynamic_cast<juce::ListBox&> (*bindings.find ("settings.music.directories"));
        folders.setVisible (true);
        folders.setSize (350, 108);
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-list-" + juce::Uuid().toString());
        music.refresh ({ { "one", root.getChildFile ("One") }, { "two", root.getChildFile ("Two") } });
        expect (folders.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
        expectEquals (music.selectedDirectoryId(), juce::String ("two"));
        expectState (folders, 1, juce::Colours::yellow);
        {
            SkinManager manager;
            const auto ready = manager.initialise (root, report);
            expect (ready, report.toText());
            if (ready)
            {
                SkinLibraryPanel library (manager, &skin.adapter);
                auto& skins = dynamic_cast<juce::ListBox&> (library.libraryControl());
                skins.setVisible (true);
                skins.setSize (350, 108);
                expectState (skins, 0, juce::Colours::yellow);
                for (auto* list : { &folders, &skins })
                {
                    list->mouseDown (atPoint (*list, first, true));
                    expectState (*list, 0, juce::Colours::red);
                    list->mouseUp (atPoint (*list, first));
                    expectState (*list, 0, juce::Colours::lime);
                    list->setEnabled (false);
                    expectState (*list, 0, juce::Colours::white);
                }
            }
        }
        expect (deleteTestDirectory (root));
        testLibraryDialogs (skin);
    }

private:
    void testLibraryDialogs (ListSkin& skin)
    {
        beginTest ("Editor preflight checks derived action and input sizes, including breakpoint overrides");
        SkinValidationReport setup;
        const auto base = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, setup);
        const auto foundation = base ? SkinCompiler::compile (*base, {}, setup) : nullptr;
        expect (foundation != nullptr, setup.toText());
        if (! foundation) return;
        const auto compile = [&] (int minWidth, SkinValidationReport& report)
        {
            const auto bytes = [] (const juce::String& value)
            {
                return juce::MemoryBlock (value.toRawUTF8(), value.getNumBytesAsUTF8());
            };
            auto editor = juce::JSON::parse (base->readText ("components/smart-playlist-editor.json", report));
            auto layout = editor["rowLayout"];
            auto* slots = layout["slots"].getDynamicObject();
            slots->setProperty ("editor.metadata", juce::JSON::parse (R"({"x":240,"y":300,"width":144,"height":164})"));
            slots->setProperty ("editor.matches", juce::JSON::parse (R"({"x":240,"y":300,"width":180,"height":100})"));
            auto changes = juce::JSON::parse (R"([
                {"when":{"maxWidth":1199},"slots":{
                    "editor.metadata":{"x":240,"y":300,"width":143,"height":164},
                    "editor.matches":{"x":1120,"y":300,"width":180,"height":100}}},
                {"when":{"minWidth":1100,"maxWidth":1120},"slots":{
                    "editor.add":{"x":910,"y":527,"width":116,"height":32}}}
            ])");
            changes[0]["when"].getDynamicObject()->setProperty ("minWidth", minWidth);
            layout.getDynamicObject()->setProperty ("breakpoints", changes);
            const auto package = SkinPackage::fromEmbedded ("test.dialogs", {
                { "manifest.json", bytes (R"({"skinApi":1,"id":"test.dialogs","version":"1.0.0",
                    "name":"Dialogs","author":{"name":"Tests"},"minAppVersion":"0.14.0","extends":"builtin.foundation",
                    "capabilities":["renderers"],"entrypoints":{"components":"components/index.json"}})") },
                { "components/index.json", bytes (R"({"smartPlaylistEditor":{"default":"components/editor.json"}})") },
                { "components/editor.json", bytes (juce::JSON::toString (editor)) }
            }, report);
            return package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        };
        SkinValidationReport invalid;
        expect (compile (1040, invalid) == nullptr && invalid.hasCode ("RENDER004"), invalid.toText());
        const auto valid = compile (1100, setup);
        expect (valid != nullptr, setup.toText());
        if (! valid) return;
        constexpr auto target = SkinRenderTarget::smartPlaylistEditor;
        auto& style = skin.styles[target];
        style = *valid->resolveStyle (target, {});
        auto& frames = style.renderer.rowLayout->base.slots;
        SkinRenderContext context;
        context.bounds = context.contentBounds = { 0, 0, 1040, 700 };
        for (const auto& [slot, dimension, size] : {
                std::tuple { "editor.matches", &SkinRowSlotFrame::width, 1.0 },
                std::tuple { "editor.metadata", &SkinRowSlotFrame::height, 1.0 },
                std::tuple { "editor.metadata", &SkinRowSlotFrame::x, 900.0 },
                std::tuple { "editor.matches", &SkinRowSlotFrame::y, 601.0 },
                std::tuple { "editor.add", &SkinRowSlotFrame::height, 40.0 },
                std::tuple { "editor.add", &SkinRowSlotFrame::x, 880.0 } })
        {
            auto& binding = frames.at (slot).*dimension;
            const juce::ScopedValueSetter<SkinCompiledValueOrExpression> change (binding.value, SkinCompiledRenderValue (size));
            SkinValidationReport failure;
            expect (! resolveSkinRowLayout (style.renderer, context, failure) && failure.hasCode ("RENDER004"), slot);
        }

        beginTest ("Library dialogs restore legacy regions on an unusable resize and recover their custom layout");
        style.slotStyles["editor.matches"] = "table.candidates";
        auto& table = skin.styles[SkinRenderTarget::table];
        skin.compile (table, SkinRenderTarget::table, R"({
            "apiVersion":1, "layers":[{"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#00000000"}],
            "rowLayout":{"rowHeight":32,"rowGap":6,"slots":{
                "row.surface":{"x":8,"y":4,"width":150,"height":24},
                "cell.title":{"x":24,"y":4,"width":20,"height":24},
                "cell.location":{"x":56,"y":4,"width":20,"height":24},
                "cell.duration":{"x":96,"y":4,"width":20,"height":24}}}})");
        expect (table.renderer.rowLayout.has_value(), skin.report.toText());
        if (! table.renderer.rowLayout) return;
        juce::Component host;
        host.setSize (1040, 700);
        LibraryMetadataEditor metadata (skin.adapter);
        host.addAndMakeVisible (metadata);
        metadata.parentSizeChanged();
        LibraryImportResult input;
        input.reviewLibrary.emplace_back().title = "Candidate";
        input.reviewRows.emplace_back().candidates = std::make_shared<std::vector<size_t>> (1, 0);
        auto review = showPlaylistImportReview (host, skin.adapter, std::move (input), [] (auto) {});
        juce::ListBox* matches = nullptr;
        for (auto* child : review->getChildren())
            if (auto* list = dynamic_cast<juce::ListBox*> (child)) matches = list;
        expect (matches != nullptr);
        if (! matches) { review->exitModalState (0); return; }
        for (const int width : { 1040, 1120, 1160, 1240 })
        {
            host.setSize (width, 700);
            const bool shiftedAdd = width == 1120;
            const bool fallback = shiftedAdd || width == 1160;
            expectEquals (matches->getWidth(), fallback ? 792 : 180);
            expect (host.getLocalBounds().contains (matches->getBounds()));
            // The shifted add button extends the form beyond the rules but its five actions align to the rules.
            const auto formLeft = fallback ? matches->getX() : 240;
            const auto formRight = shiftedAdd ? 910 + 116 : fallback ? matches->getRight() : 240 + 144;
            const auto fieldWidth = (formRight - formLeft - 24) / 2;
            int fields = 0, actions = 0;
            for (auto* control : metadata.getChildren())
                if (auto* editor = dynamic_cast<juce::TextEditor*> (control))
                {
                    expectEquals (editor->getX(), fields % 2 == 0 ? formLeft : formRight - fieldWidth);
                    ++fields;
                    expectEquals (editor->getWidth(), fieldWidth);
                    expectEquals (editor->getHeight(), fallback ? 36 : 28);
                    expect (host.getLocalBounds().contains (editor->getBounds()));
                }
            for (auto* control : review->getChildren())
                if (auto* button = dynamic_cast<juce::TextButton*> (control); button && button->getExplicitFocusOrder() <= 10)
                {
                    if (fallback) expectEquals (button->getX(), matches->getX() + 4 + 158 * actions);
                    ++actions;
                    expectEquals (button->getWidth(), fallback ? 150 : 28);
                    expect (host.getLocalBounds().contains (button->getBounds()));
                }
            expectEquals (fields, 8);
            expectEquals (actions, 5);
        }

        beginTest ("Candidate row surfaces honour insets and leave the gap clear with or without an explicit frame");
        expectEquals (matches->getRowHeight(), 38);
        const auto inset = paintListRow (*matches, 0);
        expect (inset.getPixelAt (7, 16).isTransparent());
        expect (inset.getPixelAt (12, 3).isTransparent());
        expect (inset.getPixelAt (12, 16) == juce::Colours::blue);
        expect (inset.getPixelAt (12, 28).isTransparent());
        expect (inset.getPixelAt (12, 35).isTransparent());
        table.renderer.rowLayout->base.slots.at ("row.surface").height.value = SkinCompiledRenderValue (0.0);
        host.setSize (1240, 800);
        const auto hidden = paintListRow (*matches, 0);
        expect (hidden.getPixelAt (12, 16).isTransparent());
        expect (hidden.getPixelAt (32, 16) == juce::Colours::blue);
        table.renderer.rowLayout->base.slots.erase ("row.surface");
        host.setSize (1040, 700);
        matches->selectRow (0);
        const auto full = paintListRow (*matches, 0);
        expect (full.getPixelAt (0, 31) == juce::Colours::yellow);
        expect (full.getPixelAt (0, 32).isTransparent());

        beginTest ("Fallback bounds keep fields and actions usable with wide gaps and oversized editor rows");
        auto& rows = *style.renderer.rowLayout;
        frames.at ("editor.name").width.value = SkinCompiledRenderValue (60.0);
        frames.at ("editor.rules").width.value = SkinCompiledRenderValue (512.0);
        frames.erase ("editor.matches");
        auto& form = frames.at ("editor.metadata");
        form.x.value = SkinCompiledRenderValue (124.0);
        form.y.value = SkinCompiledRenderValue (240.0);
        form.width.value = SkinCompiledRenderValue (700.0);
        form.height.value = SkinCompiledRenderValue (240.0);
        rows.breakpoints.resize (1);
        auto& narrow = rows.breakpoints.front().values;
        narrow.slots.clear();
        narrow.slots["editor.metadata"] = form;
        narrow.slots.at ("editor.metadata").width.value = SkinCompiledRenderValue (143.0);
        narrow.rowHeight = rows.base.rowHeight;
        narrow.rowHeight->value = SkinCompiledRenderValue (1200.0);
        const auto checkControls = [&] (int fieldWidth)
        {
            for (auto* view : { static_cast<juce::Component*> (&metadata), review.get() })
            {
                std::vector<juce::Rectangle<int>> controls;
                for (auto* child : view->getChildren())
                {
                    if (dynamic_cast<juce::Label*> (child)) continue;
                    const auto frame = child->getBounds();
                    expect (host.getLocalBounds().contains (frame), frame.toString());
                    for (auto placed : controls) expect (! placed.intersects (frame), frame.toString());
                    controls.push_back (frame);
                    if (view == &metadata && dynamic_cast<juce::TextEditor*> (child))
                        expectEquals (frame.getWidth(), fieldWidth);
                    expect (frame.getWidth() >= 28 && frame.getHeight() >= 28, frame.toString());
                }
                expectEquals (static_cast<int> (controls.size()), 10);
            }
            expect (matches->getWidth() >= 180 && matches->getHeight() >= 100);
        };
        for (const int width : { 1240, 1120, 1040 })
        {
            host.setSize (width, 700);
            checkControls (width == 1120 ? 60 : 84);
        }

        beginTest ("Omitted dialog regions adapt short source frames and oversized action padding");
        rows.breakpoints.clear();
        frames.erase ("editor.metadata");
        for (const auto* key : { "editor.name", "editor.rules", "editor.add" })
            frames.at (key).y.value = SkinCompiledRenderValue (230.0);
        frames.at ("editor.rules").height.value = SkinCompiledRenderValue (100.0);
        host.setSize (1120, 700);
        checkControls (60);
        frames.at ("editor.name").y.value = SkinCompiledRenderValue (270.0);
        frames.at ("editor.rules").y.value = SkinCompiledRenderValue (320.0);
        frames.at ("editor.add").y.value = SkinCompiledRenderValue (430.0);
        frames.at ("editor.add").height.value = SkinCompiledRenderValue (320.0);
        for (const auto* key : { "editor.preview", "editor.save", "editor.cancel" })
            frames.at (key).y.value = SkinCompiledRenderValue (800.0);
        host.setSize (1120, 900);
        checkControls (60);
        frames.at ("editor.name").width.value = SkinCompiledRenderValue (568.0);
        frames.at ("editor.rules").width.value = SkinCompiledRenderValue (792.0);
        frames.at ("editor.add").y.value = SkinCompiledRenderValue (570.0);
        host.setSize (1160, 900);
        checkControls (384);
        review->exitModalState (0);
    }
} skinListStateTests;
} // namespace
