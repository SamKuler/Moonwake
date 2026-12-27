#include "skin/SkinLayoutEngine.h"
#include "skin/SkinManager.h"
#include "skin/SkinRenderCompiler.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/NotificationLabel.h"
#include "ui/ScrollBarAutoFade.h"
#include "ui/SkinLayoutHost.h"
#include "ui/StatusFeedback.h"
#include "ui/UiMotionImage.h"
#include "ui/SkinTableListBox.h"
#include "ui/ConsoleMixerComponent.h"
#include "fixtures/LibraryAudioBackend.h"
#include "ui/LyricsComponent.h"
#include "ui/SkinEffectChainViewport.h"
#include "ui/PluginEditorHost.h"
#include "fixtures/NativeTestWindow.h"
#include "fixtures/TestComponentPeer.h"

#include <juce_animation/juce_animation.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <map>
#include <limits>
#include <memory>

namespace
{
juce::File freshHostDirectory()
{
    const auto root = juce::File::getCurrentWorkingDirectory()
                          .getChildFile ("build")
                          .getChildFile ("skin-layout-host-tests")
                          .getChildFile (juce::Uuid().toString());
    static_cast<void> (root.deleteRecursively());
    root.createDirectory();
    return root;
}

juce::File writeScrollableHostSkin (const juce::File& root)
{
    const auto source = root.getChildFile ("scrollable-source");
    source.createDirectory();
    source.getChildFile ("layouts").createDirectory();
    source.getChildFile ("manifest.json").replaceWithText (R"json({
      "skinApi": 1,
      "id": "com.example.scroll-host",
      "name": "Scrollable Host Test",
      "version": "1.0.0",
      "author": { "name": "Tests" },
      "minAppVersion": "0.1.0",
      "extends": "builtin.foundation",
      "capabilities": ["renderers", "layouts", "animations"],
      "entrypoints": {
        "components": "components/index.json",
        "layouts": { "listening": "layouts/listening.json" }
      }
    })json");
    source.getChildFile ("components").createDirectory();
    source.getChildFile ("components/index.json").replaceWithText (R"json({
      "surface": { "animated": "components/surface-animated.json" }
    })json");
    source.getChildFile ("components/surface-animated.json").replaceWithText (R"json({
      "apiVersion": 1,
      "target": "surface",
      "layers": [
        { "id": "body", "type": "roundedRect", "frame": { "anchor": "bounds" },
          "radius": 8, "fill": "#2040D0FF" }
      ],
      "transitions": {
        "workspaceEnter": {
          "durationMs": 1000, "easing": "linear",
          "properties": ["body.opacity"],
          "from": { "body.opacity": 0.1 }
        }
      }
    })json");
    source.getChildFile ("layouts/listening.json").replaceWithText (R"json({
      "apiVersion": 1,
      "root": {
        "id": "host-stack", "type": "stack", "clip": true, "opacity": 0.8,
        "children": [
          { "id": "host-background", "type": "visual", "style": "surface.animated",
            "width": "100%", "height": "100%", "zIndex": 0 },
          {
            "id": "host-content", "type": "column", "width": "100%", "height": "100%",
            "padding": 12, "gap": 8, "opacity": 0.5, "zIndex": 1,
            "children": [
              {
                "id": "host-header", "type": "row", "height": 40, "gap": 8,
                "children": [
                  { "id": "host-studio", "type": "component", "component": "workspace.studio", "width": 108, "height": 34, "focusOrder": 10 },
                  { "id": "host-listening", "type": "component", "component": "workspace.listening", "width": 108, "height": 34, "focusOrder": 20 },
                  { "id": "host-settings", "type": "component", "component": "settings.open", "width": 92, "height": 34, "focusOrder": 30 },
                  { "id": "host-add", "type": "component", "component": "library.add", "width": 92, "height": 34, "focusOrder": 40 }
                ]
              },
              {
                "id": "queue-scroll", "type": "scroll", "direction": "vertical", "height": 80, "padding": 6,
                "child": { "id": "host-queue", "type": "component", "component": "queue.table", "height": 200, "focusOrder": 50 }
              },
              {
                "id": "host-transport", "type": "row", "height": 64, "gap": 8,
                "children": [
                  { "id": "host-previous", "type": "component", "component": "transport.previous", "width": 64, "height": 44, "focusOrder": 60 },
                  { "id": "host-play", "type": "component", "component": "transport.playPause", "width": 72, "height": 48, "focusOrder": 70 },
                  { "id": "host-next", "type": "component", "component": "transport.next", "width": 64, "height": 44, "focusOrder": 80 },
                  { "id": "host-volume", "type": "component", "component": "transport.volume", "width": 56, "height": 56, "focusOrder": 100 }
                ]
              },
              { "id": "host-seek", "type": "component", "component": "transport.seek", "presentation": "linearHorizontal", "height": 30, "focusOrder": 90 },
              { "id": "host-time", "type": "component", "component": "transport.time", "height": 22 },
              { "id": "host-status", "type": "component", "component": "app.status", "height": 28 }
            ]
          }
        ]
      }
    })json");
    return source;
}

class PaintedTable final : public juce::TableListBox
{
public:
    void paintOverChildren (juce::Graphics& graphics) override
    {
        graphics.fillAll (juce::Colours::red);
    }
};

std::unique_ptr<juce::Component> componentFor (juce::StringRef id)
{
    const auto* descriptor = PlayerComponentCatalog::find (juce::String (id));
    if (descriptor == nullptr) return {};
    switch (descriptor->kind)
    {
        case SkinComponentKind::label:
            return std::make_unique<juce::Label>();
        case SkinComponentKind::textButton:
            return std::make_unique<juce::TextButton>();
        case SkinComponentKind::toggleButton:
            return std::make_unique<juce::ToggleButton>();
        case SkinComponentKind::comboBox:
            return std::make_unique<juce::ComboBox>();
        case SkinComponentKind::textEditor:
            return std::make_unique<juce::TextEditor>();
        case SkinComponentKind::linearSlider:
        case SkinComponentKind::slider:
        {
            auto slider = std::make_unique<juce::Slider>();
            slider->setWantsKeyboardFocus (true);
            return slider;
        }
        case SkinComponentKind::table:
            return std::make_unique<PaintedTable>();
        case SkinComponentKind::progressBar:
        {
            static double progress = 0.0;
            return std::make_unique<juce::ProgressBar> (progress);
        }
        case SkinComponentKind::musicSources:
        case SkinComponentKind::onlineCatalog:
        case SkinComponentKind::visualizer:
        case SkinComponentKind::lyrics:
        case SkinComponentKind::artwork:
        case SkinComponentKind::effectChain:
        case SkinComponentKind::outputStage:
        case SkinComponentKind::surface:
        case SkinComponentKind::channelMixer:
        case SkinComponentKind::outputCalibration:
        case SkinComponentKind::channelMap:
        case SkinComponentKind::pluginList:
        case SkinComponentKind::skinList:
        case SkinComponentKind::directoryList:
        case SkinComponentKind::smartPlaylistEditor:
        case SkinComponentKind::smartPlaylistRuleList:
        case SkinComponentKind::playlistGrid:
            return std::make_unique<juce::Component>();
    }
    return {};
}

juce::Rectangle<int> rootBoundsFor (juce::Component& root,
                                    juce::Component& child)
{
    return root.getLocalArea (&child, child.getLocalBounds());
}

void suffixLayoutIds (juce::var node)
{
    if (! node.isObject()) return;
    node.getDynamicObject()->setProperty ("id", node.getProperty ("id", {}).toString() + "-studio");
    if (const auto* children = node.getProperty ("children", {}).getArray())
        for (const auto& child : *children) suffixLayoutIds (child);
    suffixLayoutIds (node.getProperty ("child", {}));
}

void setQueuePresentation (juce::var node, const juce::String& presentation)
{
    if (! node.isObject()) return;
    if (node.getProperty ("component", {}).toString() == "queue.table")
    {
        if (presentation.isEmpty()) node.getDynamicObject()->removeProperty ("presentation");
        else node.getDynamicObject()->setProperty ("presentation", presentation);
        node.getDynamicObject()->setProperty ("style", presentation == "list" ? "table.list" : "table.default");
    }
    if (const auto* children = node.getProperty ("children", {}).getArray())
        for (const auto& child : *children) setQueuePresentation (child, presentation);
    setQueuePresentation (node.getProperty ("child", {}), presentation);
}

juce::Viewport* ancestorViewport (juce::Component& component)
{
    for (auto* current = component.getParentComponent(); current != nullptr;
         current = current->getParentComponent())
        if (auto* viewport = dynamic_cast<juce::Viewport*> (current))
            return viewport;
    return nullptr;
}

class SkinLayoutHostTests final : public juce::UnitTest
{
public:
    SkinLayoutHostTests() : UnitTest ("SkinLayoutHost", "skin") {}

    void runTest() override
    {
        beginTest ("surface selection follows silent button updates and survives layout replacement");
        {
            const auto storage = freshHostDirectory();
            const auto source = writeScrollableHostSkin (storage);
            const auto manifestFile = source.getChildFile ("manifest.json");
            auto manifest = juce::JSON::parse (manifestFile);
            manifest.getDynamicObject()->setProperty ("minAppVersion", "0.12.0");
            manifestFile.replaceWithText (juce::JSON::toString (manifest));
            source.getChildFile ("components/surface-animated.json").replaceWithText (R"json({
              "apiVersion":1, "target":"surface",
              "layers":[{"id":"line","type":"rect","frame":{"x":0,"y":0,"width":20,"height":8},"fill":"#FF0000FF"}],
              "variants":{"selected":{"line.frame.x":80}},
              "transitions":{"selected":{"durationMs":1000,"easing":"linear","properties":["line.frame.x"]}}
            })json");
            const auto layoutFile = source.getChildFile ("layouts/listening.json");
            auto document = juce::JSON::parse (layoutFile);
            auto base = document["root"];
            auto& surface = base["children"].getArray()->getReference (0);
            surface.getDynamicObject()->setProperty ("selectedBy", "workspace.studio");
            surface.getDynamicObject()->setProperty ("animationId", "selection-probe");
            auto replacement = base.clone();
            const auto rename = [&] (auto&& self, juce::var node) -> void
            {
                node.getDynamicObject()->setProperty ("id", "replacement-" + node["id"].toString());
                if (const auto* children = node["children"].getArray())
                    for (const auto& child : *children) self (self, child);
                if (node["child"].isObject()) self (self, node["child"]);
            };
            rename (rename, replacement);
            auto branch = juce::JSON::parse (R"json({"when":{"state":"view.darkAppearance"}})json");
            branch.getDynamicObject()->setProperty ("root", replacement);
            document.getDynamicObject()->setProperty ("breakpoints", juce::Array<juce::var> { branch });
            layoutFile.replaceWithText (juce::JSON::toString (document));

            SkinValidationReport report;
            SkinManager manager;
            expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
            const auto imported = manager.importSkin (source);
            expect (! imported.hasErrors(), imported.toText());
            expect (manager.preview ({ "com.example.scroll-host", "1.0.0" }, report), report.toText());
            juce::Component root;
            root.setBounds (0, 0, 1240, 800);
            root.setVisible (true);
            SkinComponentBindings bindings;
            std::map<juce::String, std::unique_ptr<juce::Component>> components;
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            {
                auto component = componentFor (descriptor.id);
                root.addAndMakeVisible (*component);
                expect (bindings.bind (descriptor.id, *component, report), report.toText());
                components.emplace (descriptor.id, std::move (component));
            }
            SkinLayoutHost host (manager, bindings);
            auto& selected = dynamic_cast<juce::Button&> (*components.at ("workspace.studio"));
            const auto render = [&]
            {
                juce::Image image (juce::Image::ARGB, 1240, 800, true);
                juce::Graphics graphics (image);
                root.paintEntireComponent (graphics, true);
                return image;
            };
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1, report), report.toText());
            expect (render().getPixelAt (5, 2).getRed() > 200);
            const auto buttonBounds = rootBoundsFor (root, selected);
            selected.setToggleState (true, juce::dontSendNotification);
            static_cast<void> (render());
            SkinLayoutState nextState;
            nextState.darkAppearance = true;
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1, report,
                                WorkspaceMode::listening, nextState), report.toText());
            const auto during = render();
            expect (during.getPixelAt (90, 2).getAlpha() == 0,
                    "The replacement surface continues the shared transition instead of jumping to the endpoint.");
            expect (rootBoundsFor (root, selected) == buttonBounds);
            manager.activeSession()->animations().setReduceMotionEnabled (true);
            expect (render().getPixelAt (85, 2).getRed() > 200);
            selected.setToggleState (false, juce::dontSendNotification);
            expect (render().getPixelAt (5, 2).getRed() > 200);
            host.clear();
            selected.setToggleState (true, juce::dontSendNotification);
            static_cast<void> (storage.deleteRecursively());
        }

        beginTest ("keyboard traversal follows declared order across nested layouts and composite controls");
        {
            const auto storage = freshHostDirectory();
            SkinValidationReport report;
            SkinManager manager;
            expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
            juce::Component root;
            root.setBounds (0, 0, 1240, 800);
            root.setVisible (true);
            root.setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
            SkinComponentBindings bindings;
            PlayerController player (std::make_unique<LibraryAudioBackend>());
            std::map<juce::String, std::unique_ptr<juce::Component>> components;
            juce::Component effectContent;
            juce::TextButton effectEdit ("Edit"), effectRemove ("Remove");
            effectContent.addAndMakeVisible (effectEdit);
            effectContent.addAndMakeVisible (effectRemove);
            effectEdit.setBounds (0, 0, 60, 30);
            effectRemove.setBounds (70, 0, 60, 30);
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            {
                auto component = componentFor (descriptor.id);
                if (descriptor.id == "console.mixer")
                {
                    auto mixer = std::make_unique<ConsoleMixerComponent> (player);
                    mixer->refresh (OutputLayout::stereo, 48000.0);
                    component = std::move (mixer);
                }
                if (descriptor.id == "effects.chain")
                {
                    auto chain = std::make_unique<SkinEffectChainViewport>();
                    chain->setViewedComponent (&effectContent, false);
                    component = std::move (chain);
                }
                root.addAndMakeVisible (*component);
                expect (bindings.bind (descriptor.id, *component, report), report.toText());
                components.emplace (descriptor.id, std::move (component));
            }
            SkinLayoutHost host (manager, bindings);
            const auto ownerFor = [&] (juce::Component* component)
            {
                for (auto* current = component; current != nullptr; current = current->getParentComponent())
                    if (current->getProperties().contains (SkinComponentBindings::componentIdProperty))
                        return current;
                return component;
            };
            const auto checkTraversal = [&]
            {
                auto traverser = host.createKeyboardFocusTraverser();
                const auto actual = traverser->getAllComponents (&root);
                expect (! actual.empty());
                if (actual.empty()) return;
                expect (traverser->getDefaultComponent (&root) == actual.front());
                expect (actual.front()->createKeyboardFocusTraverser()->getAllComponents (&root) == actual,
                        "component-driven Tab traversal must use the skin scene's traverser");
                int previousOrder = 0;
                for (size_t index = 0; index < actual.size(); ++index)
                {
                    auto* component = actual[index];
                    const auto declaredOrder = ownerFor (component)->getExplicitFocusOrder();
                    const auto order = declaredOrder > 0 ? declaredOrder : std::numeric_limits<int>::max();
                    expect (order >= previousOrder, component->getName());
                    previousOrder = order;
                    expect (traverser->getNextComponent (component)
                                == (index + 1 < actual.size() ? actual[index + 1] : nullptr));
                    expect (traverser->getPreviousComponent (component)
                                == (index > 0 ? actual[index - 1] : nullptr));
                }
                auto native = juce::KeyboardFocusTraverser().getAllComponents (&root);
                expectEquals (static_cast<int> (actual.size()), static_cast<int> (native.size()));
                for (auto* component : native)
                    expect (std::find (actual.begin(), actual.end(), component) != actual.end());
            };
            for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                for (const auto entry : { SkinLayoutEntry::studio, SkinLayoutEntry::listening,
                                          SkinLayoutEntry::effects, SkinLayoutEntry::settings })
                {
                    expect (host.apply (entry, root.getLocalBounds(), 1.0f, report, workspace), report.toText());
                    checkTraversal();
                    if (entry == SkinLayoutEntry::studio)
                    {
                        const auto traversal = host.createKeyboardFocusTraverser()->getAllComponents (&root);
                        for (const auto* id : { "speaker.L", "speaker.R" })
                        {
                            const auto* channel = player.getConsoleState().findChannel (id);
                            expect (channel != nullptr);
                            if (! channel) continue;
                            for (const auto& title : { channel->name + " fader", "Mute " + channel->name, "Solo " + channel->name })
                                expect (std::any_of (traversal.begin(), traversal.end(), [&] (auto* item)
                                {
                                    return components.at ("console.mixer")->isParentOf (item) && item->getTitle() == title;
                                }), "Tab must reach " + title);
                        }
                    }
                    if (entry == SkinLayoutEntry::effects)
                    {
                        const auto actual = host.createKeyboardFocusTraverser()->getAllComponents (&root);
                        expect (std::find (actual.begin(), actual.end(), &effectEdit) != actual.end());
                        expect (std::find (actual.begin(), actual.end(), &effectRemove) != actual.end());
                        expect (std::find (actual.begin(), actual.end(), &effectEdit)
                                    < std::find (actual.begin(), actual.end(), &effectRemove));
                        components.at ("effects.chain")->setEnabled (false);
                        const auto disabled = host.createKeyboardFocusTraverser()->getAllComponents (&root);
                        expect (std::find (disabled.begin(), disabled.end(), &effectEdit) == disabled.end());
                        expect (std::find (disabled.begin(), disabled.end(), &effectRemove) == disabled.end());
                        components.at ("effects.chain")->setEnabled (true);
                    }
                }
            components.at ("workspace.studio")->setEnabled (false);
            components.at ("workspace.listening")->setVisible (false);
            checkTraversal();
            const auto filtered = host.createKeyboardFocusTraverser()->getAllComponents (&root);
            expect (std::find (filtered.begin(), filtered.end(), components.at ("workspace.studio").get()) == filtered.end());
            expect (std::find (filtered.begin(), filtered.end(), components.at ("workspace.listening").get()) == filtered.end());
            components.at ("workspace.studio")->setEnabled (true);
            components.at ("workspace.listening")->setVisible (true);

            beginTest ("focus changes invalidate the entire skinned list rather than selected-row fragments");
            {
                expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report, {}, { true }), report.toText());
                root.addToDesktop (0);
                root.toFront (true);
                auto* list = components.at ("queue.table").get();
                auto* wrapper = list->getParentComponent();
                auto* other = components.at ("transport.next").get();
                struct DirtyRegion final : juce::CachedComponentImage
                {
                    explicit DirtyRegion (juce::Component& component) : owner (component) {}
                    void paint (juce::Graphics& graphics) override { owner.paintEntireComponent (graphics, false); }
                    bool invalidateAll() override { dirty = owner.getLocalBounds(); return true; }
                    bool invalidate (const juce::Rectangle<int>& area) override { dirty = dirty.getUnion (area); return true; }
                    void releaseResources() override {}
                    juce::Component& owner;
                    juce::Rectangle<int> dirty;
                };
                other->grabKeyboardFocus();
                auto* probe = new DirtyRegion (*wrapper);
                wrapper->setCachedComponentImage (probe);
                probe->dirty = {};
                list->grabKeyboardFocus();
                expect (list->hasKeyboardFocus (true));
                expect (probe->dirty.contains (wrapper->getLocalBounds()),
                        "The whole focus frame must be repainted on focus gain.");
                probe->dirty = {};
                other->grabKeyboardFocus();
                expect (probe->dirty.contains (wrapper->getLocalBounds()),
                        "The whole focus frame must be removed on focus loss.");
                wrapper->setCachedComponentImage (nullptr);
                root.removeFromDesktop();
            }

            beginTest ("relayout preserves live focus without restoring controls removed by the next page");
            const auto previewSource = storage.getChildFile ("focus-preview");
            expect (previewSource.createDirectory());
            expect (previewSource.getChildFile ("manifest.json").replaceWithText (R"json({
              "skinApi":1,"id":"com.example.focus-preview","name":"Focus Preview",
              "version":"1.0.0","author":{"name":"Tests"},"minAppVersion":"0.7.0",
              "extends":"builtin.foundation","capabilities":["tokens"],
              "entrypoints":{"tokens":"tokens.json"}
            })json"));
            expect (previewSource.getChildFile ("tokens.json").replaceWithText (
                R"json({"colors":{"focusPreview":"#112233FF"}})json"));
            const auto previewImport = manager.importSkin (previewSource);
            expect (! previewImport.hasErrors(), previewImport.toText());
            expect (host.apply (SkinLayoutEntry::collection, root.getLocalBounds(), 1.0f, report), report.toText());
            root.addToDesktop (0);
            root.toFront (true);
            auto& search = dynamic_cast<juce::TextEditor&> (*components.at ("library.search"));
            search.setText ("Moonwake", false);
            search.grabKeyboardFocus();
            expect (search.hasKeyboardFocus (false), "native focus requires a visible test peer");
            expect (host.apply (SkinLayoutEntry::collection, { 0, 0, 1040, 700 }, 1.0f, report), report.toText());
            expect (search.hasKeyboardFocus (false), "same-page resize must retain the focused editor");
            expect (manager.preview ({ "com.example.focus-preview", "1.0.0" }, report), report.toText());
            expectEquals (manager.activeSelection().id, juce::String ("com.example.focus-preview"));
            expect (search.isVisible() && search.isShowing(), "Changing the preview session preserves the current visible editor");
            expect (search.hasKeyboardFocus (false), "Changing only the preview session does not move focus");
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report), report.toText());
            expect (search.isVisible() && search.isShowing(), "The inherited Listening page includes the search editor");
            expect (search.hasKeyboardFocus (false), "skin preview must retain a still-visible editor");
            manager.cancelPreview();
            expectEquals (manager.activeSelection().id, juce::String ("builtin.default"));
            expect (host.apply (SkinLayoutEntry::collection, root.getLocalBounds(), 1.0f, report), report.toText());
            expect (search.isVisible() && search.isShowing(), "The restored Default collection page includes the search editor");
            expect (search.hasKeyboardFocus (false));
            expect (host.apply (SkinLayoutEntry::settings, root.getLocalBounds(), 1.0f, report), report.toText());
            expect (! search.hasKeyboardFocus (true), "a hidden editor must not reclaim focus after changing page");
            root.removeFromDesktop();

            beginTest ("declared order interleaves clipped groups and a scroll viewport");
            const auto source = writeScrollableHostSkin (storage);
            const auto file = source.getChildFile ("layouts/listening.json");
            auto document = juce::JSON::parse (file);
            const std::map<juce::String, int> orders {
                { "transport.volume", 10 }, { "queue.table", 20 }, { "transport.previous", 30 },
                { "transport.playPause", 40 }, { "workspace.listening", 50 }, { "settings.open", 60 },
                { "library.add", 70 }, { "transport.next", 80 }, { "workspace.studio", 90 }, { "transport.seek", 100 }
            };
            const auto reorder = [&] (const auto& self, juce::var node) -> void
            {
                if (! node.isObject()) return;
                const auto id = node.getProperty ("component", {}).toString();
                if (const auto found = orders.find (id); found != orders.end())
                    node.getDynamicObject()->setProperty ("focusOrder", found->second);
                if (node.getProperty ("id", {}).toString() == "host-header")
                    node.getDynamicObject()->setProperty ("clip", true);
                if (const auto* children = node.getProperty ("children", {}).getArray())
                    for (const auto& child : *children) self (self, child);
                self (self, node.getProperty ("child", {}));
            };
            reorder (reorder, document.getProperty ("root", {}));
            expect (file.replaceWithText (juce::JSON::toString (document)));
            const auto imported = manager.importSkin (source);
            expect (! imported.hasErrors(), imported.toText());
            expect (manager.activate ({ "com.example.scroll-host", "1.0.0" }, false, report), report.toText());
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report), report.toText());
            checkTraversal();
            expect (host.createKeyboardFocusTraverser()->getDefaultComponent (&root)
                        == components.at ("transport.volume").get());
            static_cast<void> (storage.deleteRecursively());
        }

        beginTest ("keyboard focus reveals nested scroll content and ignores unrelated components");
        {
            const auto storage = freshHostDirectory();
            const auto source = writeScrollableHostSkin (storage);
            const auto file = source.getChildFile ("layouts/listening.json");
            auto document = juce::JSON::parse (file);
            auto content = document.getProperty ("root", {});
            content.getDynamicObject()->setProperty ("width", 1800);
            content.getDynamicObject()->setProperty ("height", 1000);
            const auto spaceContent = [&] (const auto& self, juce::var node) -> void
            {
                if (! node.isObject()) return;
                if (auto* children = node.getProperty ("children", {}).getArray())
                {
                    if (node.getProperty ("id", {}).toString() == "host-content")
                        children->insert (1, juce::JSON::parse (R"json({
                            "id": "focus-vertical-space", "type": "visual", "style": "surface.default", "height": 650, "shrink": 0
                        })json"));
                    if (node.getProperty ("id", {}).toString() == "host-transport")
                        children->insert (0, juce::JSON::parse (R"json({
                            "id": "focus-horizontal-space", "type": "visual", "style": "surface.default", "grow": 1
                        })json"));
                    for (const auto& child : *children) self (self, child);
                }
                self (self, node.getProperty ("child", {}));
            };
            spaceContent (spaceContent, content);
            auto horizontal = juce::JSON::parse (R"json({
                "id": "focus-horizontal-scroll", "type": "scroll", "direction": "horizontal", "height": 1000
            })json");
            horizontal.getDynamicObject()->setProperty ("child", content);
            auto vertical = juce::JSON::parse (R"json({
                "id": "focus-vertical-scroll", "type": "scroll", "direction": "vertical"
            })json");
            vertical.getDynamicObject()->setProperty ("child", horizontal);
            document.getDynamicObject()->setProperty ("root", vertical);
            expect (file.replaceWithText (juce::JSON::toString (document)));
            SkinValidationReport report;
            SkinManager manager;
            expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
            const auto imported = manager.importSkin (source);
            expect (! imported.hasErrors(), imported.toText());
            expect (manager.activate ({ "com.example.scroll-host", "1.0.0" }, false, report), report.toText());
            juce::Component root;
            root.setBounds (0, 0, 1040, 700);
            root.setVisible (true);
            root.setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
            SkinComponentBindings bindings;
            std::map<juce::String, std::unique_ptr<juce::Component>> components;
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            {
                auto component = componentFor (descriptor.id);
                root.addAndMakeVisible (*component);
                expect (bindings.bind (descriptor.id, *component, report), report.toText());
                components.emplace (descriptor.id, std::move (component));
            }
            juce::TextButton unrelated ("Unrelated");
            root.addAndMakeVisible (unrelated);
            unrelated.setBounds (0, 0, 80, 30);
            SkinLayoutHost host (manager, bindings);
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report), report.toText());
            root.addToDesktop (0);
            root.toFront (true);
            auto& first = *components.at ("workspace.studio");
            auto& last = *components.at ("transport.next");
            std::vector<juce::Component::SafePointer<juce::Viewport>> viewports;
            for (auto* parent = last.getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
                if (auto* viewport = dynamic_cast<juce::Viewport*> (parent))
                    viewports.emplace_back (viewport);
            expectEquals (static_cast<int> (viewports.size()), 2);
            const auto dispatchFocusEvents = [&]
            {
                const auto active = dispatchNativeFocusTestEvents (root, 5);
                expect (active, "Focus traversal requires a foreground native test window");
                return active;
            };
            first.grabKeyboardFocus();
            if (! dispatchFocusEvents()) return;
            expect (first.hasKeyboardFocus (false));
            juce::StringArray focusPath;
            for (int step = 0; step < 20 && ! last.hasKeyboardFocus (false); ++step)
            {
                auto* current = juce::Component::getCurrentlyFocusedComponent();
                if (current == nullptr) break;
                focusPath.add (current->getProperties().getWithDefault (
                    SkinComponentBindings::componentIdProperty, current->getName()).toString());
                current->moveKeyboardFocusToSibling (true);
                if (! dispatchFocusEvents()) return;
            }
            expect (last.hasKeyboardFocus (false), "Tab reaches the offscreen button in the same scroll subtree: "
                                                     + focusPath.joinIntoString (", "));
            for (const auto& viewport : viewports)
            {
                const auto bounds = viewport->getViewedComponent()->getLocalArea (&last, last.getLocalBounds());
                expect (viewport->getViewArea().contains (bounds),
                        "every nested viewport must reveal the focused control: " + viewport->getName());
                expect (viewport->getViewPosition() != juce::Point<int>());
            }
            for (const auto& viewport : viewports)
                viewport->setViewPosition (0, 0);
            unrelated.grabKeyboardFocus();
            if (! dispatchFocusEvents()) return;
            for (const auto& viewport : viewports)
                expect (viewport->getViewPosition() == juce::Point<int>(), "unrelated focus must not move a skin viewport");
            host.revealComponent (last);
            expect (unrelated.hasKeyboardFocus (false), "Revealing an action preserves keyboard focus.");
            for (const auto& viewport : viewports)
            {
                const auto bounds = viewport->getViewedComponent()->getLocalArea (&last, last.getLocalBounds());
                expect (viewport->getViewArea().contains (bounds), "Explicit reveal covers every enclosing viewport.");
            }
            for (const auto& viewport : viewports)
                viewport->setViewPosition (0, 0);
            last.grabKeyboardFocus();
            if (! dispatchFocusEvents()) return;
            for (const auto& viewport : viewports)
                expect (viewport->getViewPosition() != juce::Point<int>(), "direct focus also reveals content");
            expect (manager.activate ({ "builtin.foundation", "1.0.0" }, false, report), report.toText());
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report), report.toText());
            for (const auto& viewport : viewports)
                expect (viewport == nullptr, "replacing the skin destroys its viewport and focus subscription");
            unrelated.grabKeyboardFocus();
            if (! dispatchFocusEvents()) return;
            expect (unrelated.hasKeyboardFocus (false));
            root.removeFromDesktop();
            static_cast<void> (storage.deleteRecursively());
        }

        beginTest ("workspace context switches the resolved tree without changing the layout entry");
        {
            const auto storage = freshHostDirectory();
            const auto source = writeScrollableHostSkin (storage);
            const auto manifestFile = source.getChildFile ("manifest.json");
            auto manifest = juce::JSON::parse (manifestFile);
            manifest.getDynamicObject()->setProperty ("minAppVersion", "0.12.0");
            expect (manifestFile.replaceWithText (juce::JSON::toString (manifest, true)));
            const auto indexFile = source.getChildFile ("components/index.json");
            auto index = juce::JSON::parse (indexFile);
            index.getDynamicObject()->setProperty ("scrollBar", juce::JSON::parse (
                R"json({"wide":"components/wide-scroll.json"})json"));
            expect (indexFile.replaceWithText (juce::JSON::toString (index, true)));
            expect (source.getChildFile ("components/wide-scroll.json").replaceWithText (R"json({
              "apiVersion":1,"target":"scrollBar",
              "layers":[{"id":"thumb","type":"rect","frame":{"anchor":"bounds"},"fill":"#808080FF"}],
              "controlStyle":{"thickness":20,"minThumbLength":24}
            })json"));
            const auto file = source.getChildFile ("layouts/listening.json");
            auto document = juce::JSON::parse (file);
            auto baseStyles = juce::var (new juce::DynamicObject());
            baseStyles.getDynamicObject()->setProperty ("popupMenu", "popupMenu.default");
            document.getDynamicObject()->setProperty ("ancillaryStyles", baseStyles);
            auto themedRoot = document.getProperty ("root", {}).clone();
            suffixLayoutIds (themedRoot);
            themedRoot.getDynamicObject()->setProperty ("padding", 20);
            auto condition = juce::var (new juce::DynamicObject());
            condition.getDynamicObject()->setProperty ("workspace", "studio");
            auto breakpoint = juce::var (new juce::DynamicObject());
            breakpoint.getDynamicObject()->setProperty ("when", condition);
            breakpoint.getDynamicObject()->setProperty ("root", themedRoot);
            auto themedStyles = juce::var (new juce::DynamicObject());
            themedStyles.getDynamicObject()->setProperty ("tooltip", "tooltip.default");
            themedStyles.getDynamicObject()->setProperty ("scrollBar", "scrollBar.wide");
            breakpoint.getDynamicObject()->setProperty ("ancillaryStyles", themedStyles);
            document.getDynamicObject()->setProperty ("breakpoints", juce::Array<juce::var> { breakpoint });
            expect (file.replaceWithText (juce::JSON::toString (document, true)));
            SkinValidationReport report;
            SkinManager manager;
            expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
            const auto imported = manager.importSkin (source);
            expect (! imported.hasErrors(), imported.toText());
            expect (manager.preview ({ "com.example.scroll-host", "1.0.0" }, report), report.toText());
            juce::Component root;
            root.setBounds (0, 0, 1240, 800);
            SkinComponentBindings bindings;
            std::vector<std::unique_ptr<juce::Component>> components;
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
                if (descriptor.requiredIn.contains (SkinLayoutEntry::listening))
                {
                    auto component = componentFor (descriptor.id);
                    root.addAndMakeVisible (*component);
                    expect (bindings.bind (descriptor.id, *component, report), report.toText());
                    components.push_back (std::move (component));
                }
            SkinLayoutHost host (manager, bindings);
            auto* queue = bindings.find ("queue.table");
            expect (queue != nullptr);
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report), report.toText());
            auto* queueList = dynamic_cast<juce::ListBox*> (queue);
            expect (queueList != nullptr);
            if (queueList == nullptr) return;
            const auto original = rootBoundsFor (root, *queue);
            expectEquals (queueList->getViewport()->getScrollBarThickness(), 12);
            expectEquals (host.ancillaryStyleFor (SkinRenderTarget::popupMenu), juce::String ("popupMenu.default"));
            expect (host.ancillaryStyleFor (SkinRenderTarget::tooltip).isEmpty());
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f,
                                report, WorkspaceMode::studio), report.toText());
            expect (rootBoundsFor (root, *queue) != original);
            expectEquals (queueList->getViewport()->getScrollBarThickness(), 20);
            expectEquals (ancestorViewport (*queue)->getScrollBarThickness(), 20);
            expect (host.apply (SkinLayoutEntry::listening, { 0, 0, 1100, 740 }, 1.0f,
                                report, WorkspaceMode::studio), report.toText());
            expectEquals (queueList->getViewport()->getScrollBarThickness(), 20);
            expectEquals (host.ancillaryStyleFor (SkinRenderTarget::popupMenu), juce::String ("popupMenu.default"));
            expectEquals (host.ancillaryStyleFor (SkinRenderTarget::tooltip), juce::String ("tooltip.default"));
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report), report.toText());
            expect (rootBoundsFor (root, *queue) == original);
            expectEquals (queueList->getViewport()->getScrollBarThickness(), 12);
            expect (host.ancillaryStyleFor (SkinRenderTarget::tooltip).isEmpty());
            host.clear();
            expect (host.ancillaryStyleFor (SkinRenderTarget::popupMenu).isEmpty());
            storage.deleteRecursively();
        }

        for (const auto missingPresentation : { false, true })
        {
            beginTest (juce::String (missingPresentation ? "implicit" : "explicit")
                + " table mode uses skin rows, preserves user columns and restores the original host state");
            const auto storage = freshHostDirectory();
            const auto source = writeScrollableHostSkin (storage);
            const auto file = source.getChildFile ("layouts/listening.json");
            auto document = juce::JSON::parse (file);
            auto tableRoot = document.getProperty ("root", {});
            setQueuePresentation (tableRoot, missingPresentation ? juce::String{} : juce::String ("table"));
            auto listRoot = tableRoot.clone();
            suffixLayoutIds (listRoot);
            setQueuePresentation (listRoot, "list");
            auto condition = juce::var (new juce::DynamicObject());
            condition.getDynamicObject()->setProperty ("workspace", "studio");
            auto breakpoint = juce::var (new juce::DynamicObject());
            breakpoint.getDynamicObject()->setProperty ("when", condition);
            breakpoint.getDynamicObject()->setProperty ("root", listRoot);
            document.getDynamicObject()->setProperty ("breakpoints", juce::Array<juce::var> { breakpoint });
            expect (file.replaceWithText (juce::JSON::toString (document, true)));
            SkinValidationReport report;
            SkinManager manager;
            expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
            const auto imported = manager.importSkin (source);
            expect (! imported.hasErrors(), imported.toText());
            expect (manager.preview ({ "com.example.scroll-host", "1.0.0" }, report), report.toText());
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
            {
                const auto session = manager.activeSession();
                return JuceSkinAdapter::RuntimeBinding {
                    session->compiledSkin()->resolveStyle (target, style),
                    &session->animations(), session.get(), false };
            }, renderer);
            juce::Component root;
            root.setLookAndFeel (&adapter);
            root.setBounds (0, 0, 1240, 800);
            SkinComponentBindings bindings;
            std::vector<std::unique_ptr<juce::Component>> components;
            SkinTableListBox queue;
            queue.setOutlineThickness (0);
            queue.setRowHeight (32);
            queue.setHeaderHeight (24);
            auto& header = queue.getHeader();
            header.addColumn ("Title", 1, 240, 80, -1);
            header.addColumn ("Artist / album", 2, 360, 100, -1);
            header.addColumn ("Duration", 3, 90, 40, 120);
            const auto visibleColumns = [&]
            {
                std::vector<std::pair<int, int>> columns;
                for (int index = 0; index < header.getNumColumns (true); ++index)
                {
                    const auto id = header.getColumnIdOfIndex (index, true);
                    columns.emplace_back (id, header.getColumnWidth (id));
                }
                return columns;
            };
            const auto originalColumns = visibleColumns();
            root.addAndMakeVisible (queue);
            expect (bindings.bind ("queue.table", queue, report), report.toText());
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
                if (descriptor.id != "queue.table" && descriptor.requiredIn.contains (SkinLayoutEntry::listening))
                {
                    auto component = componentFor (descriptor.id);
                    root.addAndMakeVisible (*component);
                    expect (bindings.bind (descriptor.id, *component, report), report.toText());
                    components.push_back (std::move (component));
                }
            expect (queue.getBounds().isEmpty());
            SkinLayoutHost host (manager, bindings);
            const auto apply = [&] (WorkspaceMode workspace, int width)
            {
                expect (host.apply (SkinLayoutEntry::listening, { 0, 0, width, 800 },
                                    1.0f, report, workspace), report.toText());
            };
            apply (WorkspaceMode::listening, 1240);
            expectEquals (queue.getRowHeight(), 40);
            expectEquals (queue.getHeaderHeight(), 28);
            expectEquals (queue.getProperties()[JuceSkinAdapter::presentationProperty].toString(), juce::String ("table"));
            header.setColumnWidth (1, 220);
            header.setColumnWidth (3, 88);
            header.setColumnWidth (2, queue.getVisibleContentWidth() - 220 - 88);
            header.moveColumn (3, 0);
            header.setSortColumnId (3, false);
            const auto expectColumns = [&] (const auto& columns)
            {
                expect (visibleColumns() == columns);
                expectEquals (header.getSortColumnId(), 3);
                expect (! header.isSortedForwards());
            };
            const auto customised = visibleColumns();
            const auto titleRatio = 220.0 / (queue.getVisibleContentWidth() - 88);
            apply (WorkspaceMode::listening, 1240);
            expectColumns (customised);
            apply (WorkspaceMode::studio, 1240);
            expectEquals (queue.getRowHeight(), 56);
            expectEquals (queue.getHeaderHeight(), 0);
            expectEquals (header.getColumnWidth (3), 56);
            apply (WorkspaceMode::listening, 1240);
            expectEquals (queue.getRowHeight(), 40);
            expectEquals (queue.getHeaderHeight(), 28);
            expectColumns (customised);
            for (const auto width : { 1040, 1240 })
            {
                apply (WorkspaceMode::listening, width);
                expectEquals (header.getColumnWidth (3), 88);
                expectEquals (header.getColumnIdOfIndex (0, true), 3);
                expectEquals (header.getSortColumnId(), 3);
                expectWithinAbsoluteError (static_cast<double> (header.getColumnWidth (1)),
                    titleRatio * (queue.getVisibleContentWidth() - 88), 1.0);
                const auto resizedColumns = visibleColumns();
                apply (WorkspaceMode::studio, width);
                apply (WorkspaceMode::listening, width);
                expectColumns (resizedColumns);
            }
            host.clear();
            expect (queue.getBounds().isEmpty());
            expectEquals (queue.getRowHeight(), 32);
            expectEquals (queue.getHeaderHeight(), 24);
            expectColumns (originalColumns);
            expect (header.isStretchToFitActive());
            expect (! queue.getProperties().contains (JuceSkinAdapter::presentationProperty));
            root.setLookAndFeel (nullptr);
            storage.deleteRecursively();
        }

        beginTest ("active Listening layout positions and styles real bound components");
        {
            const auto storage = freshHostDirectory();
            SkinValidationReport report;
            SkinManager manager;
            expect (manager.initialise (storage.getChildFile ("installs"), report),
                    report.toText());

            juce::Component root;
            root.setBounds (0, 0, 1240, 800);
            root.setVisible (true);
            SkinComponentBindings bindings;
            std::map<juce::String, std::unique_ptr<juce::Component>> components;
            const auto session = manager.activeSession();
            expect (session != nullptr);
            const auto skin = session != nullptr ? session->compiledSkin() : nullptr;
            expect (skin != nullptr);
            if (skin == nullptr) return;
            const juce::Rectangle<int> appliedBounds (37, 23, 1160, 740);
            const auto expected = SkinLayoutEngine::resolve (
                skin->layouts.at (SkinLayoutEntry::listening),
                appliedBounds.toFloat(), 1.25f, report, {}, skin.get(), { true });
            expect (expected.has_value(), report.toText());
            if (! expected) return;
            juce::StringArray ids;
            const auto collectComponents = [&] (const auto& self, const SkinResolvedNode& node) -> void
            {
                if (node.componentId.isNotEmpty()) ids.addIfNotAlreadyThere (node.componentId);
                for (const auto& child : node.children) self (self, child);
            };
            collectComponents (collectComponents, expected->root);
            for (const auto& id : ids)
            {
                auto component = componentFor (id);
                expect (component != nullptr);
                if (component == nullptr) continue;
                if (id == "transport.volume")
                    dynamic_cast<juce::Slider&> (*component).setSliderStyle (
                        juce::Slider::RotaryHorizontalVerticalDrag);
                root.addAndMakeVisible (*component);
                expect (bindings.bind (id, *component, report), report.toText());
                components.emplace (id, std::move (component));
            }

            SkinLayoutHost host (manager, bindings);
            expect (host.apply (SkinLayoutEntry::listening, appliedBounds,
                                1.25f, report, {}, { true }), report.toText());

            for (const auto& id : ids)
                if (const auto* node = expected->component (id))
                {
                    auto& component = *components.at (id);
                    expect (rootBoundsFor (root, component)
                                == node->bounds.getSmallestIntegerContainer(),
                            id);
                    expectEquals (
                        component.getProperties().getWithDefault (
                            JuceSkinAdapter::styleProperty, {}).toString(),
                        node->style, id);
                    expectEquals (component.getExplicitFocusOrder(),
                                  node->focusOrder, id);
                    expect (component.isVisible() == node->visible, id);
                    expectWithinAbsoluteError (
                        static_cast<double> (component.getProperties()
                            .getWithDefault (
                                JuceSkinAdapter::scaleFactorProperty, 0.0)),
                        1.25, 0.0001, id);
                }

            juce::Image rendered (juce::Image::ARGB, 1240, 800, true);
            {
                juce::Graphics graphics (rendered);
                root.paintEntireComponent (graphics, true);
            }
            expect (rendered.getPixelAt (40, 26).getAlpha() > 0);

            auto* volume = dynamic_cast<juce::Slider*> (
                components.at ("transport.volume").get());
            expect (volume != nullptr);
            const auto* volumeNode = expected->component ("transport.volume");
            expect (volumeNode != nullptr);
            if (volume != nullptr && volumeNode != nullptr)
                expect (volume->getSliderStyle() == (volumeNode->presentation == "rotary"
                    ? juce::Slider::RotaryHorizontalVerticalDrag : juce::Slider::LinearHorizontal));
            expect (components.at ("queue.title")->isVisible());
            expect (host.apply (SkinLayoutEntry::listening, appliedBounds, 1.25f, report, {}, { false }), report.toText());
            expect (! components.at ("queue.table")->isVisible());
            expect (components.at ("queue.toggle")->isVisible());
            expect (host.apply (SkinLayoutEntry::listening, appliedBounds, 1.25f, report, {}, { true }), report.toText());
            expect (components.at ("queue.table")->isVisible());


            const auto previousBounds = rootBoundsFor (
                root, *components.at ("transport.playPause"));
            auto* previousParent = components.at ("transport.playPause")
                                       ->getParentComponent();
            SkinComponentBindings missingVolume;
            for (const auto& [id, component] : components)
                if (id != "transport.volume")
                    expect (missingVolume.bind (id, *component, report), report.toText());
            bindings = std::move (missingVolume);
            SkinValidationReport failure;
            expect (! host.apply (SkinLayoutEntry::listening, appliedBounds,
                                  1.25f, failure));
            expect (failure.hasCode ("COMPONENT007"), failure.toText());
            expect (rootBoundsFor (root, *components.at ("transport.playPause"))
                    == previousBounds);
            expect (components.at ("transport.playPause")->getParentComponent()
                    == previousParent);

            expect (bindings.bind ("transport.volume", *components.at ("transport.volume"), report),
                    report.toText());
            failure = {};
            expect (! host.apply (SkinLayoutEntry::listening,
                                  { 0, 0, 100, 100 }, 1.0f, failure));
            expect (rootBoundsFor (root, *components.at ("transport.playPause"))
                    == previousBounds);
            expect (components.at ("transport.playPause")->getParentComponent()
                    == previousParent);

            host.clear();
            for (const auto& [id, component] : components)
            {
                juce::ignoreUnused (id);
                expect (component->getParentComponent() == &root);
            }
            static_cast<void> (storage.deleteRecursively());
        }

        beginTest ("nested clipping, opacity, z-order and scroll state are committed transactionally");
        {
            const auto storage = freshHostDirectory();
            SkinValidationReport report;
            SkinManager manager;
            expect (manager.initialise (storage.getChildFile ("installs"), report),
                    report.toText());
            const auto source = writeScrollableHostSkin (storage);
            const auto importReport = manager.importSkin (source);
            expect (! importReport.hasErrors(), importReport.toText());
            expect (manager.preview ({ "com.example.scroll-host", "1.0.0" }, report),
                    report.toText());

            juce::Component root;
            root.setBounds (0, 0, 1240, 800);
            root.setVisible (true);
            SkinComponentBindings bindings;
            std::map<juce::String, std::unique_ptr<juce::Component>> components;
            const juce::StringArray ids {
                "app.status", "workspace.studio", "workspace.listening",
                "settings.open", "library.add", "queue.table",
                "transport.previous", "transport.playPause", "transport.next",
                "transport.seek", "transport.time", "transport.volume"
            };
            for (const auto& id : ids)
            {
                auto component = componentFor (id);
                expect (component != nullptr);
                if (component == nullptr) continue;
                if (id == "transport.volume")
                    dynamic_cast<juce::Slider&> (*component).setSliderStyle (
                        juce::Slider::RotaryHorizontalVerticalDrag);
                root.addAndMakeVisible (*component);
                expect (bindings.bind (id, *component, report), report.toText());
                components.emplace (id, std::move (component));
            }

            SkinLayoutHost host (manager, bindings);
            const juce::Rectangle<int> appliedBounds (31, 19, 1160, 740);
            expect (host.apply (SkinLayoutEntry::listening, appliedBounds, 1.0f,
                                report), report.toText());
            SkinValidationReport prePaintResizeReport;
            expect (host.apply (SkinLayoutEntry::listening, appliedBounds, 1.0f,
                                prePaintResizeReport),
                    "a resize before the first paint must retain pending entry animations\n"
                        + prePaintResizeReport.toText());
            auto& queue = *components.at ("queue.table");
            auto* viewport = ancestorViewport (queue);
            expect (viewport != nullptr);
            expect (queue.isVisible(), "queue hidden");
            expect (queue.getBounds() == juce::Rectangle<int> (0, 0, 1112, 200),
                    "queue=" + queue.getBounds().toString());
            expect (dynamic_cast<juce::Slider&> (
                        *components.at ("transport.volume")).getSliderStyle()
                        == juce::Slider::LinearHorizontal,
                    "empty presentation must select the catalog default target");
            if (viewport != nullptr)
            {
                expect (root.getLocalArea (viewport, viewport->getLocalBounds())
                        == juce::Rectangle<int> (49, 85, 1124, 68));
                expectEquals (viewport->getHeight(), 68);
                expectEquals (viewport->getScrollBarThickness(), 12);
                expectEquals (viewport->getMaximumVisibleWidth(),
                              queue.getWidth(),
                              "vertical scrollbar must not cover queue content");
                expect (viewport->getViewedComponent() != nullptr);
                if (viewport->getViewedComponent() != nullptr)
                {
                    expectEquals (viewport->getViewedComponent()->getHeight(), 200);
                    expect (viewport->getViewedComponent()->isVisible(),
                            "viewed component hidden");
                }
                viewport->setViewPosition (0, 50);
                expectEquals (viewport->getViewPositionY(), 50);
            }
            expectWithinAbsoluteError (static_cast<double> (queue.getAlpha()),
                                       0.4, 0.0001);

            juce::Image directQueue (juce::Image::ARGB, 40, 40, true);
            {
                juce::Graphics graphics (directQueue);
                queue.paintEntireComponent (graphics, true);
            }
            expect (directQueue.getPixelAt (8, 8).getRed() > 200,
                    "direct=" + directQueue.getPixelAt (8, 8).toDisplayString (true));

            juce::Image directViewport (juce::Image::ARGB, 120, 80, true);
            if (viewport != nullptr)
            {
                {
                    juce::Graphics graphics (directViewport);
                    viewport->paintEntireComponent (graphics, true);
                }
                expect (directViewport.getPixelAt (8, 8).getRed()
                            > directViewport.getPixelAt (8, 8).getGreen(),
                        "viewport="
                            + directViewport.getPixelAt (8, 8).toDisplayString (true)
                            + " queueRoot=" + rootBoundsFor (root, queue).toString()
                            + " parent=" + queue.getParentComponent()->getBounds().toString()
                            + " content="
                            + viewport->getViewedComponent()->getBounds().toString());
            }

            juce::Image image (juce::Image::ARGB, 1240, 800, true);
            {
                juce::Graphics graphics (image);
                root.paintEntireComponent (graphics, true);
            }
            expect (host.isAnimationDriveActive(),
                    "animated visual layers need an active repaint drive");
            const auto animationProbe = juce::Point<int> (
                appliedBounds.getX() + 2, appliedBounds.getY() + 2);
            const auto firstAnimatedAlpha = image.getPixelAt (
                animationProbe.x, animationProbe.y).getAlpha();
            if (viewport != nullptr)
            {
                const auto visibleArea = root.getLocalArea (
                    viewport, viewport->getLocalBounds());
                const auto inside = image.getPixelAt (
                    visibleArea.getX() + 8, visibleArea.getY() + 8);
                const auto below = image.getPixelAt (
                    visibleArea.getX() + 8, visibleArea.getBottom() + 8);
                expect (inside.getRed() > inside.getGreen(),
                        "inside=" + inside.toDisplayString (true)
                            + " area=" + visibleArea.toString());
                expect (below.getRed() <= below.getGreen() + 8,
                        "below=" + below.toDisplayString (true)
                            + " area=" + visibleArea.toString());
            }

            SkinValidationReport resizeReport;
            juce::Thread::sleep (120);
            expect (host.apply (SkinLayoutEntry::listening,
                                appliedBounds.withWidth (1140), 1.0f,
                                resizeReport), resizeReport.toText());
            auto* replacementViewport = ancestorViewport (queue);
            expect (replacementViewport != nullptr);
            if (replacementViewport != nullptr)
                expectEquals (replacementViewport->getViewPositionY(), 50);
            juce::Image resizedImage (juce::Image::ARGB, 1240, 800, true);
            {
                juce::Graphics graphics (resizedImage);
                root.paintEntireComponent (graphics, true);
            }
            expect (resizedImage.getPixelAt (animationProbe.x, animationProbe.y)
                            .getAlpha()
                        > firstAnimatedAlpha + 8,
                    "resizing the same workspace must continue, not restart, its entry animation");

            host.clear();
            expectWithinAbsoluteError (static_cast<double> (queue.getAlpha()),
                                       1.0, 0.0001);
            expect (queue.getParentComponent() == &root);
            expect (dynamic_cast<juce::Slider&> (
                        *components.at ("transport.volume")).getSliderStyle()
                        == juce::Slider::RotaryHorizontalVerticalDrag,
                    "clear must restore the original slider presentation");
            static_cast<void> (storage.deleteRecursively());
        }
    }
};

SkinLayoutHostTests skinLayoutHostTests;

class SkinEntryAnimations final : public juce::UnitTest
{
public:
    SkinEntryAnimations() : UnitTest ("SkinEntryAnimations", "skin") {}

    void runTest() override
    {
        beginTest ("Preview and workspace patches share a timeline across surfaces, controls and slots");
        juce::TemporaryFile storage;
        const auto source = writeScrollableHostSkin (storage.getFile());
        expect (source.getChildFile ("components/index.json").replaceWithText (R"json({
          "surface":{"animated":"components/surface.json","listRow":"components/surface.json"},
          "textButton":{"default":"components/textButton.json"},
          "label":{"default":"components/label.json"}
        })json"));
        auto probe = juce::JSON::parse (R"json({
          "apiVersion":1,
          "layers":[
            {"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#2040D0FF"},
            {"id":"edge","type":"rect","frame":{"x":0,"y":0,"width":{"$context":"bounds.width"},"height":1},"fill":"#00FF00FF"}
          ],
          "variants":{"focused":{"body.fill":"#FF0000FF"}},
          "transitions":{
            "workspaceEnter":{"durationMs":1000,"delayMs":5000,"easing":"linear",
              "properties":["body.opacity","body.transform.translateX","edge.frame.width"],
              "from":{"body.opacity":0.25,"body.transform.translateX":8,"edge.frame.width":0}},
            "previewEnter":{"durationMs":1000,"delayMs":5000,"easing":"linear",
              "properties":["body.opacity","body.transform.translateY"],
              "from":{"body.opacity":0.5,"body.transform.translateY":8}}
          }
        })json");
        for (const auto& target : juce::StringArray { "surface", "textButton", "label" })
        {
            probe.getDynamicObject()->setProperty ("target", target);
            expect (source.getChildFile ("components/" + target + ".json")
                        .replaceWithText (juce::JSON::toString (probe)));
        }
        SkinManager manager;
        SkinValidationReport report;
        const SkinSelection selection { "com.example.scroll-host", "1.0.0" };
        if (! manager.initialise (storage.getFile().getChildFile ("installs"), report))
            { expect (false, report.toText()); return; }
        const auto imported = manager.importSkin (source);
        if (imported.hasErrors()) { expect (false, imported.toText()); return; }
        if (! manager.preview (selection, report)) { expect (false, report.toText()); return; }

        double now = 0.0;
        auto session = std::make_shared<SkinSession> (manager.activeSession()->compiledSkin(), true, [&] { return now; });
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), true, session.get() };
        }, renderer);
        juce::Component root;
        root.setLookAndFeel (&adapter);
        root.setSize (1240, 800);
        SkinComponentBindings bindings;
        std::map<juce::String, std::unique_ptr<juce::Component>> controls;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            auto component = componentFor (descriptor.id);
            root.addAndMakeVisible (*component);
            expect (bindings.bind (descriptor.id, *component, report), report.toText());
            controls.emplace (descriptor.id, std::move (component));
        }
        SkinLayoutHost host (manager, bindings);
        auto& button = *controls.at ("workspace.studio");
        auto& label = *controls.at ("transport.time");
        const auto apply = [&] (SkinLayoutEntry entry = SkinLayoutEntry::listening)
        {
            expect (host.apply (entry, root.getLocalBounds(), 1.0f, report, {}, {}, session), report.toText());
        };
        const auto paint = [] (juce::Component& component)
        {
            juce::Image image (juce::Image::ARGB, component.getWidth(), component.getHeight(), true);
            juce::Graphics graphics (image);
            component.paintEntireComponent (graphics, true);
            return image;
        };
        const auto slot = [&] (const juce::String& name, const juce::String& instance)
        {
            juce::Image image (juce::Image::ARGB, 40, 32, true);
            juce::Graphics graphics (image);
            SkinRenderContext context;
            context.bounds = image.getBounds().toFloat();
            expect (adapter.drawCustomSlot (graphics, *controls.at ("queue.table"), SkinRenderTarget::table,
                name, SkinRenderTarget::surface, context, instance));
            return image;
        };
        const auto alpha = [&] (const juce::Image& image, int expected, int x = 16, int y = 12)
        {
            expectWithinAbsoluteError (static_cast<int> (image.getPixelAt (x, y).getAlpha()), expected, 2);
        };
        apply();
        root.setSize (1040, 700);
        apply();
        const auto first = paint (button);
        alpha (first, 128);
        alpha (first, 0, 2, 12);
        alpha (first, 0, 16, 2);
        alpha (paint (label), 128);
        alpha (slot ("row.surface", "one"), 128);
        alpha (paint (root), 102, 32, 500); // The layout applies 80% opacity to its background.
        expect (host.isAnimationDriveActive() && adapter.isAnimationDriveActive());

        beginTest ("Notification fades multiply the resolved opacity without accumulating previous frames");
        auto& notice = *controls.at ("app.status");
        const auto originalAlpha = notice.getAlpha();
        expectWithinAbsoluteError (originalAlpha, 0.4f, 0.005f);
        host.setTransientOpacity (notice, 0.25f);
        expectWithinAbsoluteError (notice.getAlpha(), 0.1f, 0.005f);
        host.setTransientOpacity (notice, 0.5f);
        expectWithinAbsoluteError (notice.getAlpha(), 0.2f, 0.005f);
        host.setTransientOpacity (notice, 1.0f);
        expectWithinAbsoluteError (notice.getAlpha(), originalAlpha, 0.005f);

        beginTest ("Resize preserves progress and distinct shared-style slots start independently");
        now = 5500.0;
        root.setSize (1240, 800);
        apply();
        alpha (paint (button), 191);
        alpha (paint (label), 191);
        const auto resized = paint (root);
        alpha (resized, 153, 32, 500);
        alpha (resized, 204, 600, 0);
        alpha (resized, 0, 640, 0);
        alpha (slot ("row.surface", "one"), 191);
        alpha (slot ("row.surface", "two"), 128);
        alpha (slot ("header.surface", "one"), 128);
        now = 12000.0;
        alpha (paint (button), 255);
        alpha (slot ("header.surface", "one"), 255);

        beginTest ("Returning to a route starts workspace entry without replaying the preview");
        apply (SkinLayoutEntry::studio);
        apply();
        alpha (paint (button), 64);
        alpha (paint (button), 64, 16, 2);
        alpha (paint (label), 64);
        alpha (slot ("row.surface", "one"), 64);
        alpha (paint (root), 51, 32, 500);
        juce::TextButton detached;
        detached.setLookAndFeel (&adapter);
        detached.setSize (40, 32);
        alpha (paint (detached), 255);

        beginTest ("Session replacement, confirmation, cancellation and developer reload use the installed session");
        const auto install = [&]
        {
            session = manager.activeSession();
            apply();
        };
        install();
        alpha (paint (button), 128);
        session->animations().setReduceMotionEnabled (true);
        session->animations().setReduceMotionEnabled (false);
        expect (manager.applyPreview (report), report.toText());
        install();
        alpha (paint (button), 255);
        expect (manager.preview (selection, report), report.toText());
        install();
        alpha (paint (button), 128);
        manager.cancelPreview();
        install();
        alpha (paint (button), 64);
        expect (manager.setDeveloperDirectory (source, report), report.toText());
        expect (manager.reloadDeveloperSkin (report), report.toText());
        install();
        alpha (paint (button), 128);

        beginTest ("Reduced motion consumes both entries and leaves no pending animation");
        expect (manager.reloadDeveloperSkin (report), report.toText());
        install();
        session->animations().setReduceMotionEnabled (true);
        alpha (paint (button), 255);
        alpha (slot ("row.surface", "one"), 255);
        alpha (paint (root), 204, 32, 500);
        session->animations().setReduceMotionEnabled (false);
        alpha (paint (button), 255);
        alpha (slot ("row.surface", "one"), 255);
        alpha (paint (root), 204, 32, 500);
        expect (! session->animations().isTimerNeeded());
        expect (! session->runtimeReport().hasErrors(), session->runtimeReport().toText());
    }
};

SkinEntryAnimations skinEntryAnimations;

class SkinNotificationMotion final : public juce::UnitTest
{
public:
    SkinNotificationMotion() : UnitTest ("SkinNotificationMotion", "skin") {}

    void runTest() override
    {
        beginTest ("A fixed-height notice scrolls within the text frame and leaves the close button clear");
        juce::TemporaryFile storage;
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (storage.getFile(), report)) { expect (false, report.toText()); return; }
        auto skin = std::make_shared<CompiledSkin> (*manager.activeSession()->compiledSkin());
        const auto settings = SkinSchemaValidator::validate (SkinSchemaDocument::tokens, juce::JSON::parse (R"json({
          "fonts":{"probe":{"families":["sans-serif"],"weight":400}},
          "metrics":{"notice.thumbWidth":24,"notice.thumbGap":3},
          "durations":{"notice.fade":10000,"scrollBar.delay":1,"scrollBar.fade":10000},
          "strings":{"motion.noticeEasing":"easeIn","motion.scrollBarEasing":"linear"}
        })json"), "tokens.json", report);
        const auto tokens = settings ? SkinTokenStore::compile (*settings, &skin->tokens, report) : std::nullopt;
        if (! tokens) { expect (false, report.toText()); return; }
        skin->tokens = *tokens;
        const auto compile = [&] (const juce::String& style, const juce::var& document)
        {
            if (auto valid = SkinSchemaValidator::validate (SkinSchemaDocument::render, document, style + ".json", report))
                if (const auto program = SkinRenderCompiler::compileProgram (*valid, skin->tokens, report))
                    skin->renderers[style].renderer = *program;
        };
        auto label = juce::JSON::parse (R"json({
          "apiVersion":1,"target":"label","layers":[
            {"id":"label","type":"text","frame":{"anchor":"contentBounds","inset":{"left":6,"right":12,"top":8,"bottom":8}},
             "text":{"$context":"text.primary"},"font":{"$ref":"fonts.probe"},"fontSize":12,
             "color":"#00FF00FF","align":"right","maxLines":3,"overflow":"ellipsis"}],
          "variants":{"hover":{"label.frame.inset.right":0}},
          "transitions":{"hover":{"durationMs":1000,"easing":"linear","properties":["label.frame.inset.right"]}}
        })json");
        compile ("label.notice", label);
        label["layers"][0]["frame"]["inset"].getDynamicObject()->setProperty ("right", 2);
        compile ("label.tight", label);
        compile ("surface.thumb", juce::JSON::parse (R"json({
          "apiVersion":1,"target":"surface","layers":[
            {"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF0000FF"}]
        })json"));
        if (report.hasErrors()) { expect (false, report.toText()); return; }
        for (const auto* style : { "label.notice", "label.tight" })
            skin->renderers.at (style).slotStyles["notice.thumb"] = "surface.thumb";
        double frameMs = 0.0;
        SkinSession session (skin, false, [&] { return frameMs; });
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), &session.animations(),
                                                    &session, true, &session };
        }, renderer);
        NotificationLabel notice;
        const auto initialLanguage = I18n::currentLanguage();
        I18n::setLanguage (I18n::Language::japanese);
        notice.setSeverity (true);
        expectEquals (notice.skinSeverity(), juce::String ("Error"));
        expectEquals (notice.getDescription(), I18n::tr ("player.error"));
        notice.setSeverity (false);
        expectEquals (notice.skinSeverity(), juce::String ("Success"));
        expectEquals (notice.getDescription(), I18n::tr ("player.success"));
        notice.clearSeverity();
        expect (notice.skinSeverity().isEmpty() && notice.getDescription().isEmpty());
        I18n::setLanguage (initialLanguage);
        SkinComponentBindings bindings;
        expect (bindings.bind ("app.status", notice, report), report.toText());
        notice.setLookAndFeel (&adapter);
        notice.setBorderSize ({ 0, 0, 0, 28 });
        notice.getProperties().set (JuceSkinAdapter::styleProperty, "label.notice");
        notice.setText ("One\nTwo\nThree\nFour\nFive\nSix", juce::dontSendNotification);
        const auto paintedBounds = [&]
        {
            const auto image = notice.createComponentSnapshot (notice.getLocalBounds());
            juce::Rectangle<int> thumb, glyphs;
            for (int y = 0; y < image.getHeight(); ++y)
                for (int x = 0; x < image.getWidth(); ++x)
                {
                    const auto colour = image.getPixelAt (x, y);
                    if (colour == juce::Colours::red) thumb = thumb.getUnion ({ x, y, 1, 1 });
                    if (colour.getGreen() > 0) glyphs = glyphs.getUnion ({ x, y, 1, 1 });
                }
            return std::pair { thumb, glyphs };
        };
        const auto thumbPixels = [&] (int maxHeight)
        {
            const auto size = notice.fit (adapter, { 192, 32 }, { 192, maxHeight });
            notice.setSize (size.x, size.y);
            return paintedBounds().first;
        };
        expect (thumbPixels (32) == juce::Rectangle<int> (155, 8, 9, 8));
        expectEquals (notice.displayText(), juce::String ("One"));
        const auto time = juce::Time::getCurrentTime();
        const juce::MouseEvent scroll (juce::Desktop::getInstance().getMainMouseSource(), {}, {}, 0, 0, 0, 0, 0,
                                        &notice, &notice, time, {}, time, 1, false);
        juce::MouseWheelDetails wheel {};
        wheel.deltaY = -1.0f;
        notice.mouseWheelMove (scroll, wheel);
        expect (thumbPixels (32) == juce::Rectangle<int> (155, 16, 9, 8));
        expectEquals (notice.displayText(), juce::String ("Six"));

        beginTest ("Growing notices reserve the combined insets once and omit a thumb with no available gutter");
        expect (thumbPixels (100) == juce::Rectangle<int> (155, 26, 9, 18));
        expectEquals (notice.getHeight(), 52);
        expectEquals (notice.displayText(), juce::String ("Four\nFive\nSix"));
        notice.getProperties().set (JuceSkinAdapter::styleProperty, "label.tight");
        expect (thumbPixels (32).isEmpty());
        wheel.deltaY = 1.0f;
        notice.mouseWheelMove (scroll, wheel);
        expectEquals (notice.displayText(), juce::String ("One"));

        beginTest ("Right-aligned notice text keeps its gutter through hover animation and scrolling");
        {
            TestUiRoot pointerHost;
            const auto centre = notice.getLocalBounds().getCentre();
            pointerHost.setBounds (notice.getLocalBounds().withPosition (juce::Desktop::getMousePosition() - centre));
            pointerHost.setVisible (true);
            pointerHost.addToDesktop (0);
            pointerHost.addAndMakeVisible (notice);
            notice.getProperties().set (JuceSkinAdapter::styleProperty, "label.notice");
            notice.setText ("WWWW\nTwo\nThree\nFour\nFive\nWWWW", juce::dontSendNotification);
            expect (thumbPixels (32) == juce::Rectangle<int> (155, 8, 9, 8));
            const auto original = paintedBounds().second;
            expect (! original.isEmpty() && original.getRight() <= 152);
            auto& peer = dynamic_cast<TestComponentPeer&> (*pointerHost.getPeer());
            bool dirty = false;
            peer.onRepaint = [&] (juce::Rectangle<int>) { dirty = true; };
            peer.handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse,
                centre.toFloat(), {}, 0, 0, juce::Time::currentTimeMillis());
            peer.onRepaint = {};
            expect (dirty && notice.isMouseOver (true));
            expect (paintedBounds().second == original && session.animations().isTimerNeeded());
            frameMs = 500;
            expect (paintedBounds().second == original);
            frameMs = 1000;
            wheel.deltaY = -1.0f;
            notice.mouseWheelMove (scroll, wheel);
            const auto [moved, glyphs] = paintedBounds();
            expect (moved == juce::Rectangle<int> (155, 16, 9, 8) && glyphs == original);
            notice.setText ("WWWW", juce::dontSendNotification);
            expect (thumbPixels (32).isEmpty());
            expect (paintedBounds().second == original.translated (12, 0));
        }
        expect (! session.runtimeReport().hasErrors(), session.runtimeReport().toText());

        beginTest ("Reduced motion completes a long notice entrance and an idle scroll fade on the next frame");
        TestUiRoot root;
        root.setBounds (-200, -200, 80, 100);
        root.setVisible (true);
        root.addToDesktop (0);
        juce::ScrollBar bar (true);
        bar.setBounds (0, 0, 12, 100);
        bar.setRangeLimits (0, 1000);
        bar.setCurrentRange (0, 100);
        root.addAndMakeVisible (bar);
        ScrollBarAutoFade scrollFade (bar, [&] { return adapter.reduceMotionFor (bar, SkinRenderTarget::scrollBar); },
            [&] (juce::StringRef key, int fallback) { return adapter.durationFor (bar, SkinRenderTarget::scrollBar, key, fallback); },
            [&] { return session.motionSetting ("scrollBarEasing"); });
        double now = 0.0;
        StatusFeedback feedback;
        feedback.showSuccess ("Saved", now);
        notice.setText (feedback.message(), juce::dontSendNotification);
        UiValueAnimation entrance;
        entrance.setEasing (session.motionSetting ("noticeEasing"));
        entrance.start (0.0f, 1.0f, adapter.durationFor (notice, SkinRenderTarget::label, "durations.notice.fade", 0),
            [&] (float alpha) { notice.setAlpha (alpha); }, [&] { feedback.startReading (now); },
            [&] { return adapter.reduceMotionFor (notice, SkinRenderTarget::label); });
        const auto waitUntil = [] (auto ready)
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
            while (! ready() && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            return ready();
        };
        expect (waitUntil ([&] { return bar.getAlpha() < 1.0f; }));
        expect (scrollFade.isActive() && bar.getAlpha() > 0.0f && entrance.isRunning() && notice.getAlpha() < 1.0f);
        now = 3.0;
        expect (! feedback.expire (now, notice.lineCount(), entrance.isRunning()));
        session.animations().setReduceMotionEnabled (true);
        expect (waitUntil ([&] { return ! scrollFade.isActive() && ! entrance.isRunning(); }));
        expectEquals (notice.getAlpha(), 1.0f);
        expectEquals (bar.getAlpha(), 0.0f);
        expect (! feedback.expire (5.99));
        expect (feedback.expire (6.0));

        beginTest ("An error replacing a success during entry receives its full reading interval");
        feedback.showSuccess ("Saved", 0.0);
        feedback.setError (StatusFeedback::ErrorSource::operation, "Could not load file", 1.0);
        expect (! feedback.expire (9.99, 2, true));
        feedback.startReading (10.0);
        expect (! feedback.expire (16.99, 2));
        expect (feedback.expire (17.0, 2));
    }
};

SkinNotificationMotion skinNotificationMotion;

class SkinHostMotionTokens final : public juce::UnitTest
{
public:
    SkinHostMotionTokens() : UnitTest ("SkinHostMotionTokens", "skin") {}

    void runTest() override
    {
        beginTest ("Drawer edges change the path while preserving the resolved layout");
        juce::TemporaryFile storage;
        SkinValidationReport report;
        SkinManager manager;
        if (! manager.initialise (storage.getFile(), report)) { expect (false, report.toText()); return; }
        TestUiRoot root;
        root.setSize (1040, 700);
        root.setVisible (true);
        root.addToDesktop (0);
        SkinComponentBindings bindings;
        std::vector<std::unique_ptr<juce::Component>> components;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            auto component = componentFor (descriptor.id);
            root.addAndMakeVisible (*component);
            expect (bindings.bind (descriptor.id, *component, report), report.toText());
            components.push_back (std::move (component));
        }
        SkinLayoutHost host (manager, bindings);
        for (const auto& edge : juce::StringArray { "top", "left", "bottom", "right", "unknown" })
        {
            auto declarations = juce::JSON::parse (R"json({
              "strings":{"motion.panelEnterEasing":"easeIn","motion.panelExitEasing":"linear"},
              "durations":{"panelEnter":1000,"panelExit":1000}
            })json");
            declarations["strings"].getDynamicObject()->setProperty ("motion.drawerEdge", edge);
            const auto doc = SkinSchemaValidator::validate (SkinSchemaDocument::tokens, declarations, "tokens.json", report);
            auto skin = std::make_shared<CompiledSkin> (*manager.activeSession()->compiledSkin());
            const auto tokens = doc ? SkinTokenStore::compile (*doc, &skin->tokens, report) : std::nullopt;
            if (! tokens) { expect (false, report.toText()); return; }
            skin->tokens = *tokens;
            const auto session = std::make_shared<SkinSession> (skin, false);
            const auto apply = [&] (bool open)
            {
                SkinLayoutState state;
                state.queueOpen = open;
                expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f,
                                    report, WorkspaceMode::listening, state, session), report.toText());
            };
            apply (true);
            if (! host.queueDrawer()) { expect (false, "Missing queue drawer"); return; }
            const auto target = host.queueDrawer()->getBounds();
            apply (false);
            host.finishAnimations();
            apply (true);
            const auto start = host.queueDrawer()->getBounds();
            if (edge == "top") expect (start.getBottom() == 0 && start.getX() == target.getX());
            else if (edge == "bottom") expect (start.getY() == root.getHeight() && start.getX() == target.getX());
            else if (edge == "left") expect (start.getRight() == 0 && start.getY() == target.getY());
            else expect (start.getX() == root.getWidth() && start.getY() == target.getY());
            if (edge == "top")
            {
                const auto started = juce::Time::getMillisecondCounterHiRes();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (220);
                const auto elapsed = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
                const auto current = host.queueDrawer()->getBounds();
                const auto progress = static_cast<float> (current.getY() - start.getY())
                                    / static_cast<float> (target.getY() - start.getY());
                expect (progress > 0.0f && progress < 1.0f);
                expectWithinAbsoluteError (progress, juce::Easings::createEaseIn() (static_cast<float> (elapsed)), 0.06f);
                apply (false);
                apply (true);
                expect (host.queueDrawer()->getBounds() == current, "A reversal continues from the displayed frame");
                session->animations().setReduceMotionEnabled (true);
                apply (false);
                apply (true);
                expect (! host.isAnimationDriveActive());
            }
            host.finishAnimations();
            expect (host.queueDrawer()->getBounds() == target);
        }
    }
};

SkinHostMotionTokens skinHostMotionTokens;

class SliderDefaultPresentationTests final : public juce::UnitTest
{
public:
    SliderDefaultPresentationTests() : UnitTest ("Slider default presentation", "skin") {}

    void runTest() override
    {
        beginTest ("omitted slider presentations use catalog defaults across layout changes");
        const auto storage = freshHostDirectory();
        const auto source = writeScrollableHostSkin (storage);
        const auto manifestFile = source.getChildFile ("manifest.json");
        auto manifest = juce::JSON::parse (manifestFile);
        manifest.getDynamicObject()->setProperty ("minAppVersion", "0.13.0");
        expect (manifestFile.replaceWithText (juce::JSON::toString (manifest, true)));
        const auto layoutFile = source.getChildFile ("layouts/listening.json");
        auto document = juce::JSON::parse (layoutFile);
        auto layoutRoot = document.getProperty ("root", {});
        auto content = (*layoutRoot.getProperty ("children", {}).getArray())[1];
        content.getProperty ("children", {}).getArray()->add (juce::JSON::parse (R"json({
          "id":"host-vu-reference", "type":"component", "component":"output.vuReference",
          "width":36, "height":140, "focusOrder":110
        })json"));
        auto rotaryRoot = layoutRoot.clone();
        suffixLayoutIds (rotaryRoot);
        const auto useRotary = [] (const auto& self, juce::var node) -> void
        {
            if (node.getProperty ("component", {}).toString() == "transport.volume")
                node.getDynamicObject()->setProperty ("presentation", "rotary");
            if (const auto* children = node.getProperty ("children", {}).getArray())
                for (const auto& child : *children) self (self, child);
        };
        useRotary (useRotary, rotaryRoot);
        auto breakpoint = juce::JSON::parse (R"json({"when":{"workspace":"studio"}})json");
        breakpoint.getDynamicObject()->setProperty ("root", rotaryRoot);
        document.getDynamicObject()->setProperty ("breakpoints", juce::Array<juce::var> { breakpoint });
        expect (layoutFile.replaceWithText (juce::JSON::toString (document, true)));

        SkinValidationReport report;
        SkinManager manager;
        expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
        const auto imported = manager.importSkin (source);
        expect (! imported.hasErrors(), imported.toText());
        expect (manager.preview ({ "com.example.scroll-host", "1.0.0" }, report), report.toText());
        juce::Component root;
        root.setBounds (0, 0, 1240, 800);
        SkinComponentBindings bindings;
        std::vector<std::unique_ptr<juce::Component>> components;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            if (descriptor.requiredIn.contains (SkinLayoutEntry::listening)
                || descriptor.id == "output.vuReference")
            {
                auto component = componentFor (descriptor.id);
                root.addAndMakeVisible (*component);
                expect (bindings.bind (descriptor.id, *component, report), report.toText());
                components.push_back (std::move (component));
            }
        auto& volume = dynamic_cast<juce::Slider&> (*bindings.find ("transport.volume"));
        auto& reference = dynamic_cast<juce::Slider&> (*bindings.find ("output.vuReference"));
        volume.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        reference.setSliderStyle (juce::Slider::LinearBarVertical);
        SkinLayoutHost host (manager, bindings);
        for (const auto workspace : { WorkspaceMode::listening, WorkspaceMode::studio,
                                      WorkspaceMode::listening })
        {
            expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f,
                                report, workspace), report.toText());
            expect (reference.getSliderStyle() == juce::Slider::LinearVertical);
            expect (volume.getSliderStyle() == (workspace == WorkspaceMode::studio
                ? juce::Slider::RotaryHorizontalVerticalDrag : juce::Slider::LinearHorizontal));
        }
        host.clear();
        expect (reference.getSliderStyle() == juce::Slider::LinearBarVertical);
        expect (volume.getSliderStyle() == juce::Slider::RotaryHorizontalVerticalDrag);
        static_cast<void> (storage.deleteRecursively());
    }
};

SliderDefaultPresentationTests sliderDefaultPresentationTests;

class SkinPageTransitionTests final : public juce::UnitTest
{
    class ColourProbe final : public juce::Component
    {
    public:
        explicit ColourProbe (juce::Colour value) : colour (value) {}
        void paint (juce::Graphics& g) override { ++paints; g.fillAll (colour); }
        int paints = 0;
        void setColour (juce::Colour next) { colour = next; repaint(); }
    private:
        juce::Colour colour;
    };
    class ColourLabel final : public juce::Label
    {
    public:
        void paint (juce::Graphics& g) override { g.fillAll (juce::Colours::red); }
    };
    class TransportTimeProbe final : public juce::Label
    {
    public:
        void paint (juce::Graphics& g) override
        {
            const auto style = getProperties()[JuceSkinAdapter::styleProperty].toString();
            g.fillAll (style.endsWith ("AmbientTime") ? juce::Colours::red : juce::Colours::blue);
        }
    };
public:
    SkinPageTransitionTests() : UnitTest ("SkinPageTransition", "skin") {}
    void runTest() override
    {
        beginTest ("Compile the page transition fixture");
        const auto storage = freshHostDirectory();
        juce::ScopeGuard cleanup ([&] { storage.deleteRecursively(); });
        const auto source = storage.getChildFile ("source");
        expect (juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Resources/Skins/Default").copyDirectoryTo (source));
        auto manifest = juce::JSON::parse (source.getChildFile ("manifest.json"));
        manifest.getDynamicObject()->setProperty ("id", "com.example.page-transition");
        expect (source.getChildFile ("manifest.json").replaceWithText (juce::JSON::toString (manifest)));
        auto tokens = juce::JSON::parse (source.getChildFile ("tokens.json"));
        tokens["durations"].getDynamicObject()->setProperty ("pageChange", 1000);
        expect (source.getChildFile ("tokens.json").replaceWithText (juce::JSON::toString (tokens)));
        SkinValidationReport report;
        SkinManager manager;
        expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
        expect (! manager.importSkin (source).hasErrors());
        expect (manager.activate ({ "com.example.page-transition", manifest["version"].toString() }, false, report), report.toText());
        for (const auto bounds : { juce::Rectangle<int> (0, 0, 1040, 700), juce::Rectangle<int> (0, 0, 1240, 800) })
            for (const auto dark : { false, true })
            {
                beginTest ("Page content shares one blend at " + bounds.toString() + (dark ? " dark" : " light"));
                TestUiRoot root;
                root.setBounds (bounds);
                root.setVisible (true);
                root.addToDesktop (0);
                SkinComponentBindings bindings;
                std::map<juce::String, std::unique_ptr<juce::Component>> controls;
                for (const auto& descriptor : PlayerComponentCatalog::descriptors())
                {
                    auto component = componentFor (descriptor.id);
                    if (descriptor.id == "artwork.ambience") component = std::make_unique<ColourProbe> (juce::Colours::green);
                    if (descriptor.id == "transport.time") component = std::make_unique<TransportTimeProbe>();
                    if (descriptor.id == "settings.sources.panel") component = std::make_unique<ColourProbe> (juce::Colours::red);
                    if (descriptor.id == "lyrics.view") component = std::make_unique<ColourProbe> (juce::Colours::red);
                    if (descriptor.id == "artwork.cover") component = std::make_unique<ColourProbe> (juce::Colours::blue);
                    if (descriptor.id == "nowPlaying.title") component = std::make_unique<ColourLabel>();
                    if (descriptor.id == "effects.chain" || descriptor.id == "console.mixer")
                        component = std::make_unique<ColourProbe> (juce::Colours::green);
                    root.addAndMakeVisible (*component);
                    expect (bindings.bind (descriptor.id, *component, report), report.toText());
                    controls.emplace (descriptor.id, std::move (component));
                }
                SkinLayoutHost host (manager, bindings);
                SkinLayoutState state;
                state.darkAppearance = dark;
                const auto apply = [&] (ListeningView view)
                {
                    state.listeningView = view;
                    expect (host.apply (SkinLayoutEntry::listening, bounds, 1, report, WorkspaceMode::listening, state), report.toText());
                };
                const auto expectPixelNear = [&] (juce::Colour actual, juce::Colour expected, const juce::String& message)
                {
                    // Native and software bitmap backends can round channels by one level.
                    expect (std::abs (static_cast<int> (actual.getRed()) - expected.getRed()) <= 2
                            && std::abs (static_cast<int> (actual.getGreen()) - expected.getGreen()) <= 2
                            && std::abs (static_cast<int> (actual.getBlue()) - expected.getBlue()) <= 2,
                            message + ": " + actual.toString() + " vs " + expected.toString());
                };
                const auto frameScale = UiMotionImage::snapshotScale (root, bounds);
                const auto pixelAt = [frameScale] (const juce::Image& image, int x, int y)
                {
                    return image.getPixelAt (juce::roundToInt (static_cast<float> (x) * frameScale),
                                             juce::roundToInt (static_cast<float> (y) * frameScale));
                };
                const auto render = [&]
                {
                    // Compare live frames and transition snapshots on the same device-pixel grid.
                    juce::Image image (juce::Image::ARGB,
                        juce::roundToInt (static_cast<float> (bounds.getWidth()) * frameScale),
                        juce::roundToInt (static_cast<float> (bounds.getHeight()) * frameScale), true, juce::SoftwareImageType());
                    juce::Graphics g (image);
                    g.fillAll (host.backgroundColour());
                    g.addTransform (juce::AffineTransform::scale (frameScale));
                    root.paintEntireComponent (g, true);
                    return image;
                };
                apply (ListeningView::lyrics);
                host.finishAnimations();
                const auto target = render();
                const auto titleBounds = rootBoundsFor (root, *controls.at ("nowPlaying.title"));
                const auto lyricBounds = rootBoundsFor (root, *controls.at ("lyrics.view"));
                const auto timeBounds = rootBoundsFor (root, *controls.at ("transport.time"));
                const auto playBounds = rootBoundsFor (root, *controls.at ("transport.playPause"));
                const auto backgroundPoint = playBounds.getTopLeft().translated (-8, -4);
                const std::array points { titleBounds.getCentre(), lyricBounds.getCentre().withX (lyricBounds.getX() + 8),
                    lyricBounds.getCentre().withX (lyricBounds.getRight() - 8),
                    timeBounds.getCentre().withX (timeBounds.getX() + 5), backgroundPoint };
                apply (ListeningView::artwork);
                host.finishAnimations();
                const auto original = render();
                apply (ListeningView::lyrics);
                const auto initial = render();
                for (const auto point : points)
                    expectPixelNear (pixelAt (initial, point.x, point.y), pixelAt (original, point.x, point.y),
                                     "Incoming region " + point.toString() + " starts on the outgoing frame");
                juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
                const auto during = render();
                std::vector<float> weights;
                for (const auto point : points)
                {
                    const auto before = pixelAt (original, point.x, point.y);
                    const auto after = pixelAt (target, point.x, point.y);
                    const auto current = pixelAt (during, point.x, point.y);
                    if (point == backgroundPoint)
                    {
                        expectPixelNear (after, before, "Focused pages share the same artwork background");
                        expectPixelNear (current, before, "The shared artwork background stays constant during the fade");
                        continue;
                    }
                    const std::array delta { static_cast<int> (after.getRed()) - before.getRed(),
                        static_cast<int> (after.getGreen()) - before.getGreen(), static_cast<int> (after.getBlue()) - before.getBlue() };
                    const std::array sample { static_cast<int> (current.getRed()) - before.getRed(),
                        static_cast<int> (current.getGreen()) - before.getGreen(), static_cast<int> (current.getBlue()) - before.getBlue() };
                    int squaredLength = 0, projection = 0;
                    for (size_t channel = 0; channel < delta.size(); ++channel)
                    {
                        squaredLength += delta[channel] * delta[channel];
                        projection += delta[channel] * sample[channel];
                    }
                    expect (squaredLength > 0);
                    if (squaredLength > 0) weights.push_back (static_cast<float> (projection) / static_cast<float> (squaredLength));
                }
                expectEquals (static_cast<int> (weights.size()), static_cast<int> (points.size() - 1));
                if (weights.size() == points.size() - 1)
                {
                    expect (weights[0] > 0 && weights[0] < 1);
                    for (size_t i = 1; i < weights.size(); ++i)
                        expectWithinAbsoluteError (weights[0], weights[i], 0.025f,
                            "Page content and transport share the same blend progress at " + points[i].toString());
                }
                expect (rootBoundsFor (root, *controls.at ("nowPlaying.title")) == titleBounds);
                expect (rootBoundsFor (root, *controls.at ("lyrics.view")) == lyricBounds);
                apply (ListeningView::artwork);
                const auto reversed = render();
                for (const auto point : points)
                {
                    const auto before = pixelAt (during, point.x, point.y), after = pixelAt (reversed, point.x, point.y);
                    expectPixelNear (after, before, "Reversing the page transition preserves the displayed pixels");
                }
                host.finishAnimations();
                expect (pixelAt (render(), points[0].x, points[0].y) == pixelAt (original, points[0].x, points[0].y));
                expect (host.apply (SkinLayoutEntry::effects, bounds, 1, report, WorkspaceMode::studio, state), report.toText());
                expect (host.isAnimationDriveActive(), "An outgoing content frame overlaps the native editor during capture");
                auto& native = dynamic_cast<ColourProbe&> (*controls.at ("effects.chain"));
                juce::AudioProcessorGraph nativeProcessor;
                PluginEditorHost nativeEditor (nativeProcessor);
                ColourProbe nativePaint (juce::Colours::green);
                native.addAndMakeVisible (nativeEditor);
                nativeEditor.setBounds (20, 20, 180, 100);
                nativeEditor.addAndMakeVisible (nativePaint);
                nativePaint.setBounds (nativeEditor.getLocalBounds());
                nativePaint.paints = 0;
                host.animateNextContentChange();
                expectEquals (nativePaint.paints, 0, "Page capture must not paint an embedded native editor");
                expect (native.isVisible());
                host.finishAnimations();
                expect (host.apply (SkinLayoutEntry::library, bounds, 1, report, WorkspaceMode::listening, state), report.toText());
                host.finishAnimations();
                const auto libraryFrame = render();
                host.animateNextContentChange();
                apply (ListeningView::lyrics);
                const auto fromLibrary = render();
                for (const auto point : points)
                    expectPixelNear (pixelAt (fromLibrary, point.x, point.y), pixelAt (libraryFrame, point.x, point.y),
                                     "A pre-captured Library frame covers every incoming Lyrics region");
                host.finishAnimations();
                expect (host.apply (SkinLayoutEntry::library, bounds, 1, report, WorkspaceMode::listening, state), report.toText());
                host.finishAnimations();
                host.animateNextContentChange();
                expect (host.apply (SkinLayoutEntry::effects, bounds, 1, report, WorkspaceMode::studio, state), report.toText());
                expect (nativeEditor.isShowing() && host.isAnimationDriveActive(),
                        "The incoming Effects page must host a live editor during the fade");
                const auto nativePoint = rootBoundsFor (root, nativeEditor).getCentre();
                expect (pixelAt (render(), nativePoint.x, nativePoint.y) == juce::Colours::green,
                        "A pre-captured Library frame leaves the incoming native editor unobscured");

                nativeEditor.setBounds (80, 50, 280, 150);
                nativePaint.setBounds (nativeEditor.getLocalBounds());
                const auto resizedNativePoint = rootBoundsFor (root, nativeEditor).getBottomRight().translated (-8, -8);
                expect (pixelAt (render(), resizedNativePoint.x, resizedNativePoint.y) == juce::Colours::green,
                        "An editor resized after layout commit stays outside the page snapshot");
                nativeEditor.setAlpha (0.0f);
                expectPixelNear (pixelAt (render(), resizedNativePoint.x, resizedNativePoint.y),
                                pixelAt (libraryFrame, resizedNativePoint.x, resizedNativePoint.y),
                                "A transparent editor leaves the outgoing page intact");
                nativeEditor.setAlpha (1.0f);
                nativeEditor.setVisible (false);
                const auto coveredNativePoint = pixelAt (render(), resizedNativePoint.x, resizedNativePoint.y);
                expectPixelNear (coveredNativePoint, pixelAt (libraryFrame, resizedNativePoint.x, resizedNativePoint.y),
                                "Hiding the editor restores the outgoing page over its former bounds");
                beginTest ("Effect rack page switches preserve the complete outgoing frame at " + bounds.toString() + (dark ? " dark" : " light"));
                for (const auto page : { SkinLayoutEntry::listening, SkinLayoutEntry::library,
                                         SkinLayoutEntry::collection, SkinLayoutEntry::online, SkinLayoutEntry::settings })
                for (const auto destination : { SkinLayoutEntry::studio, SkinLayoutEntry::effects })
                for (const bool precaptured : { false, true })
                {
                    const auto switchTo = [&] (SkinLayoutEntry entry)
                    {
                        state.listeningView = ListeningView::deck;
                        expect (host.apply (entry, bounds, 1, report,
                            entry == SkinLayoutEntry::studio || entry == SkinLayoutEntry::effects
                                ? WorkspaceMode::studio : WorkspaceMode::listening, state), report.toText());
                    };
                    switchTo (destination);
                    host.finishAnimations();
                    auto& surface = *controls.at (destination == SkinLayoutEntry::studio ? "console.mixer" : "effects.chain");
                    expect (surface.isShowing() && ! surface.getLocalBounds().isEmpty(), skinLayoutEntryName (destination));
                    const auto rackPoint = rootBoundsFor (root, surface).getCentre();
                    switchTo (page);
                    host.finishAnimations();
                    const auto before = render();
                    if (precaptured) host.animateNextContentChange();
                    switchTo (destination);
                    expectPixelNear (pixelAt (render(), rackPoint.x, rackPoint.y),
                        pixelAt (before, rackPoint.x, rackPoint.y),
                        skinLayoutEntryName (page) + " -> " + skinLayoutEntryName (destination) + " keeps the outgoing rack-region pixels");
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
                    const auto middle = render();
                    if (precaptured) host.animateNextContentChange();
                    switchTo (page);
                    expectPixelNear (pixelAt (render(), rackPoint.x, rackPoint.y),
                        pixelAt (middle, rackPoint.x, rackPoint.y), "Rapid reversal preserves the displayed rack region");
                    host.finishAnimations();
                    expectPixelNear (pixelAt (render(), rackPoint.x, rackPoint.y),
                        pixelAt (before, rackPoint.x, rackPoint.y), "Returning restores the complete page");
                    expect (root.getBounds() == bounds, "Page switching preserves window bounds");
                }

                beginTest ("Shared transport blends its background across focused and analysis pages at " + bounds.toString() + (dark ? " dark" : " light"));
                for (const bool ambience : { true, false })
                for (const bool precaptured : { false, true })
                for (auto focused : { ListeningView::lyrics, ListeningView::artwork })
                {
                    dynamic_cast<ColourProbe&> (*controls.at ("artwork.ambience")).setColour (
                        ambience ? juce::Colours::green : juce::Colours::transparentBlack);
                    apply (focused);
                    host.finishAnimations();
                    const auto focusedFrame = render();
                    std::vector<juce::Point<int>> samples { backgroundPoint };
                    for (const auto& id : { "transport.previous", "transport.next", "transport.volumeLabel", "transport.volumeValue" })
                    {
                        const auto area = rootBoundsFor (root, *controls.at (id));
                        if (controls.at (id)->isShowing() && ! area.isEmpty()) samples.push_back (area.getTopLeft().translated (1, 1));
                    }
                    apply (ListeningView::visualizer);
                    host.finishAnimations();
                    const auto visualizerFrame = render();
                    apply (focused);
                    const auto firstFocused = render();
                    for (const auto point : samples)
                        expectPixelNear (pixelAt (firstFocused, point.x, point.y), pixelAt (visualizerFrame, point.x, point.y),
                            "Transparent control regions return on the outgoing background");
                    host.finishAnimations();
                    if (precaptured) host.animateNextContentChange();
                    apply (ListeningView::visualizer);
                    const auto firstVisualizer = render();
                    for (const auto point : samples)
                        expectPixelNear (pixelAt (firstVisualizer, point.x, point.y), pixelAt (focusedFrame, point.x, point.y),
                            "Transparent control regions begin on their outgoing background");
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
                    const auto blended = render();
                    std::optional<float> referenceWeight;
                    for (const auto point : samples)
                    {
                        const auto from = pixelAt (focusedFrame, point.x, point.y), to = pixelAt (visualizerFrame, point.x, point.y);
                        const auto pixel = pixelAt (blended, point.x, point.y);
                        const std::array delta { static_cast<int> (to.getRed()) - from.getRed(),
                            static_cast<int> (to.getGreen()) - from.getGreen(), static_cast<int> (to.getBlue()) - from.getBlue() };
                        const std::array value { static_cast<int> (pixel.getRed()) - from.getRed(),
                            static_cast<int> (pixel.getGreen()) - from.getGreen(), static_cast<int> (pixel.getBlue()) - from.getBlue() };
                        int squaredLength = 0, projection = 0;
                        for (size_t channel = 0; channel < delta.size(); ++channel)
                        { squaredLength += delta[channel] * delta[channel]; projection += delta[channel] * value[channel]; }
                        if (squaredLength < 100) continue;
                        const auto weight = static_cast<float> (projection) / static_cast<float> (squaredLength);
                        expect (weight > 0.0f && weight < 1.0f, "Control backgrounds show an intermediate blend");
                        if (referenceWeight) expectWithinAbsoluteError (weight, *referenceWeight, 0.03f,
                            "Control backgrounds share the surrounding page timeline");
                        else referenceWeight = weight;
                    }
                    apply (focused);
                    const auto reversedFrame = render();
                    for (const auto point : samples)
                        expectPixelNear (pixelAt (reversedFrame, point.x, point.y), pixelAt (blended, point.x, point.y),
                            "A rapid reversal keeps the current background under controls");
                    host.finishAnimations();
                    const auto completed = render();
                    for (const auto point : samples)
                        expectPixelNear (pixelAt (completed, point.x, point.y), pixelAt (focusedFrame, point.x, point.y),
                            "The completed page restores its full background");
                }

                beginTest ("Sources uses the settings page fade at " + bounds.toString() + (dark ? " dark" : " light"));
                const auto settings = [&] (SettingsSection section)
                {
                    state.settingsSection = section;
                    expect (host.apply (SkinLayoutEntry::settings, bounds, 1, report,
                                        WorkspaceMode::listening, state), report.toText());
                };
                settings (SettingsSection::sources);
                host.finishAnimations();
                const auto sourcePoint = rootBoundsFor (root, *controls.at ("settings.sources.panel")).getCentre();
                const auto sourceScale = UiMotionImage::snapshotScale (root, bounds);
                const auto pixel = [&]
                {
                    // Keep the live and captured frames on the same device-pixel grid.
                    juce::Image image (juce::Image::ARGB, juce::roundToInt (static_cast<float> (bounds.getWidth()) * sourceScale),
                        juce::roundToInt (static_cast<float> (bounds.getHeight()) * sourceScale), true, juce::SoftwareImageType());
                    juce::Graphics g (image);
                    g.fillAll (host.backgroundColour());
                    g.addTransform (juce::AffineTransform::scale (sourceScale));
                    root.paintEntireComponent (g, true);
                    return image.getPixelAt (juce::roundToInt (static_cast<float> (sourcePoint.x) * sourceScale),
                                             juce::roundToInt (static_cast<float> (sourcePoint.y) * sourceScale));
                };
                const auto sourcePixel = pixel();
                settings (SettingsSection::audio);
                host.finishAnimations();
                const auto audioPixel = pixel();
                expect (sourcePixel != audioPixel);
                settings (SettingsSection::sources);
                expect (host.isAnimationDriveActive());
                expectPixelNear (pixel(), audioPixel, "Sources begins with the outgoing settings pixels");
                juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
                const auto middle = pixel();
                expect (middle != sourcePixel && middle != audioPixel, "Sources paints an intermediate blended frame");
                settings (SettingsSection::audio);
                expectPixelNear (pixel(), middle, "Reversing Sources keeps the current blended frame");
                host.finishAnimations();
                expectPixelNear (pixel(), audioPixel, "The previous settings section is restored");
                manager.activeSession()->animations().setReduceMotionEnabled (true);
                settings (SettingsSection::sources);
                expect (! host.isAnimationDriveActive());
                expectPixelNear (pixel(), sourcePixel, "Reduced motion applies the target immediately");
                manager.activeSession()->animations().setReduceMotionEnabled (false);
                host.clear();
            }

        beginTest ("An auto-hidden native editor stays outside page capture");
        const auto nativeSource = writeScrollableHostSkin (storage.getChildFile ("native-controls"));
        auto nativeManifest = juce::JSON::parse (nativeSource.getChildFile ("manifest.json"));
        nativeManifest.getDynamicObject()->setProperty ("minAppVersion", "0.13.0");
        expect (nativeSource.getChildFile ("manifest.json").replaceWithText (juce::JSON::toString (nativeManifest)));
        auto nativeLayout = juce::JSON::parse (nativeSource.getChildFile ("layouts/listening.json"));
        nativeLayout["root"]["children"].getArray()->add (juce::JSON::parse (R"json({
            "id":"native-controls", "type":"component", "component":"effects.chain", "focusOrder":500,
            "anchors":{"left":0,"right":0,"top":0,"bottom":0}, "visibleWhen":"view.controlsVisible"
        })json"));
        expect (nativeSource.getChildFile ("layouts/listening.json").replaceWithText (juce::JSON::toString (nativeLayout)));
        expect (! manager.importSkin (nativeSource).hasErrors());
        expect (manager.activate ({"com.example.scroll-host", "1.0.0"}, false, report), report.toText());
        TestUiRoot nativeRoot;
        nativeRoot.setBounds (0, 0, 1240, 800);
        nativeRoot.setVisible (true);
        nativeRoot.addToDesktop (0);
        SkinComponentBindings nativeBindings;
        std::map<juce::String, std::unique_ptr<juce::Component>> nativeControls;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            auto component = descriptor.id == "effects.chain"
                ? std::unique_ptr<juce::Component> (std::make_unique<ColourProbe> (juce::Colours::green)) : componentFor (descriptor.id);
            nativeRoot.addAndMakeVisible (*component);
            expect (nativeBindings.bind (descriptor.id, *component, report), report.toText());
            nativeControls.emplace (descriptor.id, std::move (component));
        }
        SkinLayoutHost nativeHost (manager, nativeBindings);
        expect (nativeHost.apply (SkinLayoutEntry::listening, nativeRoot.getLocalBounds(), 1, report), report.toText());
        auto& nativeOverlay = dynamic_cast<ColourProbe&> (*nativeControls.at ("effects.chain"));
        expect (nativeOverlay.isShowing() && rootBoundsFor (nativeRoot, nativeOverlay) == nativeRoot.getLocalBounds());
        juce::AudioProcessorGraph overlayProcessor;
        PluginEditorHost overlayEditor (overlayProcessor);
        ColourProbe overlayPaint (juce::Colours::green);
        nativeOverlay.addAndMakeVisible (overlayEditor);
        overlayEditor.setBounds (20, 20, 180, 100);
        overlayEditor.addAndMakeVisible (overlayPaint);
        overlayPaint.setBounds (overlayEditor.getLocalBounds());
        overlayPaint.paints = 0;
        nativeHost.animateNextContentChange();
        expectEquals (overlayPaint.paints, 0, "Native isolation follows the editor host, including auto-hide overlays");
        nativeHost.clear();

        beginTest ("Page capture skips native children inside a buffered controls group");
        auto* rootChildren = nativeLayout["root"]["children"].getArray();
        auto editor = rootChildren->getLast().clone();
        editor.getDynamicObject()->removeProperty ("anchors");
        editor.getDynamicObject()->removeProperty ("visibleWhen");
        editor.getDynamicObject()->setProperty ("grow", 1);
        auto group = juce::JSON::parse (R"json({
            "id":"mixed-native-controls", "type":"row", "visibleWhen":"view.controlsVisible",
            "anchors":{"left":0,"right":0,"top":0,"bottom":0},
            "children":[{"id":"native-status", "type":"component", "component":"nowPlaying.title", "width":180, "height":32}]
        })json");
        group["children"].getArray()->insert (0, editor);
        rootChildren->getReference (rootChildren->size() - 1) = group;
        nativeManifest.getDynamicObject()->setProperty ("version", "1.0.1");
        expect (nativeSource.getChildFile ("manifest.json").replaceWithText (juce::JSON::toString (nativeManifest)));
        expect (nativeSource.getChildFile ("layouts/listening.json").replaceWithText (juce::JSON::toString (nativeLayout)));
        const auto mixedImport = manager.importSkin (nativeSource);
        expect (! mixedImport.hasErrors(), mixedImport.toText());
        expect (manager.activate ({"com.example.scroll-host", "1.0.1"}, false, report), report.toText());
        SkinLayoutState reveal;
        reveal.controlsVisible = false;
        expect (nativeHost.apply (SkinLayoutEntry::listening, nativeRoot.getLocalBounds(), 1, report, {}, reveal), report.toText());
        nativeHost.finishAnimations();
        reveal.controlsVisible = true;
        expect (nativeHost.apply (SkinLayoutEntry::listening, nativeRoot.getLocalBounds(), 1, report, {}, reveal), report.toText());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
        expect (nativeOverlay.isShowing() && nativeHost.isAnimationDriveActive());
        bool hasHostCache = false;
        for (auto* layer = nativeOverlay.getParentComponent(); layer != nullptr; layer = layer->getParentComponent())
            hasHostCache |= layer->getCachedComponentImage() != nullptr;
        expect (hasHostCache, "The fixture exercises an active host bitmap cache");
        overlayPaint.paints = 0;
        nativeHost.animateNextContentChange();
        expectEquals (overlayPaint.paints, 0, "Clipped page capture must bypass native-containing ancestor caches");
        nativeHost.clear();
    }
};
SkinPageTransitionTests skinPageTransitionTests;

class SkinPresentationAccessibilityTests final : public juce::UnitTest
{
public:
    SkinPresentationAccessibilityTests() : UnitTest ("SkinPresentationAccessibility", "skin") {}
    void runTest() override
    {
        beginTest ("document and compact presentations refresh the same lyric component's accessible role");
        const auto storage = freshHostDirectory();
        SkinValidationReport report;
        SkinManager manager;
        expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
        expect (manager.activate ({ "builtin.default", "1.1.0" }, false, report), report.toText());
        juce::Component root;
        root.setBounds (0, 0, 1240, 800);
        root.addToDesktop (0);
        root.setVisible (true);
        struct AccessibilitySlider final : juce::Slider
        {
            int handlerCreations = 0;
            std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
            {
                ++handlerCreations;
                return juce::Slider::createAccessibilityHandler();
            }
        };
        SkinComponentBindings bindings;
        std::map<juce::String, std::unique_ptr<juce::Component>> components;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            auto component = componentFor (descriptor.id);
            if (descriptor.id == "lyrics.view") component = std::make_unique<LyricsComponent>();
            if (descriptor.id == "transport.volume") component = std::make_unique<AccessibilitySlider>();
            root.addAndMakeVisible (*component);
            expect (bindings.bind (descriptor.id, *component, report), report.toText());
            components.emplace (descriptor.id, std::move (component));
        }
        SkinLayoutHost host (manager, bindings);
        auto* lyrics = components.at ("lyrics.view").get();
        SkinLayoutState state;
        state.listeningView = ListeningView::lyrics;
        expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report,
                            WorkspaceMode::listening, state), report.toText());
        auto* handler = lyrics->getAccessibilityHandler();
        expect (handler && handler->getRole() == juce::AccessibilityRole::staticText);
        auto* volume = dynamic_cast<AccessibilitySlider*> (components.at ("transport.volume").get());
        expect (volume->getAccessibilityHandler() != nullptr);
        const auto creations = volume->handlerCreations;
        root.setSize (1040, 700);
        state.darkAppearance = true;
        expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report,
                            WorkspaceMode::listening, state), report.toText());
        expect (volume->getAccessibilityHandler() != nullptr);
        expectEquals (volume->handlerCreations, creations,
                      "Resizing and recolouring an unchanged presentation retains its accessibility handler");
        root.setSize (420, 172);
        expect (host.apply (SkinLayoutEntry::mini, root.getLocalBounds(), 1.0f, report), report.toText());
        expect (! lyrics->isShowing(), "The compact default Mini opens lyrics through its options menu.");
        const auto imported = manager.importSkin (juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/skins/third-party-complete"));
        expect (! imported.hasErrors(), imported.toText());
        expect (manager.preview ({ "com.example.complete-third-party", "1.0.0" }, report), report.toText());
        expect (host.apply (SkinLayoutEntry::mini, root.getLocalBounds(), 1.0f, report), report.toText());
        handler = lyrics->getAccessibilityHandler();
        expect (handler && handler->getRole() == juce::AccessibilityRole::button);
        manager.cancelPreview();
        root.setSize (1240, 800);
        expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report,
                            WorkspaceMode::listening, state), report.toText());
        handler = lyrics->getAccessibilityHandler();
        expect (handler && handler->getRole() == juce::AccessibilityRole::staticText);
        host.clear();
        static_cast<void> (storage.deleteRecursively());
    }
};
SkinPresentationAccessibilityTests skinPresentationAccessibilityTests;

class EffectPickerLayoutTests final : public juce::UnitTest
{
public:
    EffectPickerLayoutTests() : UnitTest ("EffectPickerLayout", "skin") {}
    void runTest() override
    {
        beginTest ("Only the opted-in Studio chooser follows the anchor in the same third-party skin");
        juce::TemporaryFile storage;
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (storage.getFile(), report)) { expect (false, report.toText()); return; }
        const auto source = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("docs/skin-api/examples/CompleteThirdParty");
        const auto imported = manager.importSkin (source);
        if (imported.hasErrors()) { expect (false, imported.toText()); return; }
        if (! manager.activate ({ "com.example.complete-third-party", "1.1.0" }, false, report))
            { expect (false, report.toText()); return; }
        juce::Component root;
        root.setSize (1040, 700);
        root.setVisible (true);
        SkinComponentBindings bindings;
        std::vector<std::unique_ptr<juce::Component>> components;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            auto control = componentFor (descriptor.id);
            root.addAndMakeVisible (*control);
            expect (bindings.bind (descriptor.id, *control, report));
            components.push_back (std::move (control));
        }
        SkinLayoutHost host (manager, bindings);
        SkinLayoutState state;
        state.effectsBrowserOpen = true;
        const juce::Rectangle<int> anchor (990, 620, 32, 32);
        for (auto entry : { SkinLayoutEntry::studio, SkinLayoutEntry::effects })
        {
            if (! host.apply (entry, root.getLocalBounds(), 1, report, WorkspaceMode::studio, state))
                { expect (false, report.toText()); return; }
            auto& list = *bindings.find ("effects.browser.list");
            const auto original = rootBoundsFor (root, list);
            host.positionEffectPopover (anchor);
            host.finishAnimations();
            if (entry == SkinLayoutEntry::effects)
            {
                expect (! host.effectPopover() && rootBoundsFor (root, list) == original);
                continue;
            }
            auto* panel = host.effectPopover();
            if (! panel) { expect (false, "Missing anchored panel"); return; }
            auto bounds = rootBoundsFor (root, *panel);
            expect (bounds.getRight() == anchor.getRight() && bounds.getBottom() == anchor.getY() - 6);
            for (auto id : { "effects.filter", "effects.browser.list", "effects.browser.close", "effects.add" })
                expect (bounds.contains (rootBoundsFor (root, *bindings.find (id))), id);
            host.positionEffectPopover ({ 0, 64, 40, 32 });
            bounds = rootBoundsFor (root, *panel);
            expect (bounds.getX() == 12 && bounds.getY() == 102);
        }
    }
} effectPickerLayoutTests;

class SkinOverlayInputTests final : public juce::UnitTest
{
public:
    SkinOverlayInputTests() : UnitTest ("SkinOverlayInput", "skin") {}
    void runTest() override
    {
        beginTest ("skin containers block covered controls without taking focus or blocking their own children");
        for (const auto* pointerMode : { "none", "block" })
        {
            const auto storage = freshHostDirectory();
            const auto source = writeScrollableHostSkin (storage);
            const auto layoutFile = source.getChildFile ("layouts/listening.json");
            auto document = juce::JSON::parse (layoutFile);
            auto overlay = juce::JSON::parse (R"json({
              "id":"overlay", "type":"column", "zIndex":2,
              "width":600, "height":120, "anchors":{"top":60,"left":12},
              "padding":8, "style":"surface.default",
              "children":[{"id":"overlay-action", "type":"component",
                "component":"queue.actions", "width":100, "height":28, "focusOrder":110}]
            })json");
            overlay.getDynamicObject()->setProperty ("pointerEvents", pointerMode);
            document["root"]["children"].getArray()->add (overlay);
            expect (layoutFile.replaceWithText (juce::JSON::toString (document)));
            SkinValidationReport report;
            SkinManager manager;
            expect (manager.initialise (storage.getChildFile ("installs"), report), report.toText());
            const auto imported = manager.importSkin (source);
            expect (! imported.hasErrors(), imported.toText());
            if (! imported.hasErrors())
            {
                expect (manager.activate ({ "com.example.scroll-host", "1.0.0" }, false, report), report.toText());
                juce::Component root;
                root.setBounds (0, 0, 1240, 800);
                root.setVisible (true);
                SkinComponentBindings bindings;
                std::map<juce::String, std::unique_ptr<juce::Component>> controls;
                for (const auto& descriptor : PlayerComponentCatalog::descriptors())
                {
                    auto control = componentFor (descriptor.id);
                    root.addAndMakeVisible (*control);
                    expect (bindings.bind (descriptor.id, *control, report));
                    controls.emplace (descriptor.id, std::move (control));
                }
                SkinLayoutHost host (manager, bindings);
                expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report), report.toText());
                auto* queue = controls.at ("queue.table").get();
                auto* hit = root.getComponentAt (juce::Point<int> (118, 116));
                const auto hitQueue = hit == queue || queue->isParentOf (hit);
                expect (juce::String (pointerMode) == "block" ? ! hitQueue : hitQueue,
                        "Only the blocking overlay must intercept its blank area.");
                if (juce::String (pointerMode) == "block")
                {
                    expect (hit != nullptr && ! hit->getWantsKeyboardFocus());
                    auto* actions = controls.at ("queue.actions").get();
                    expect (root.getComponentAt (rootBoundsFor (root, *actions).getCentre()) == actions,
                            "The overlay's own controls must remain clickable.");
                }
                auto* volume = controls.at ("transport.volume").get();
                const auto previousBounds = rootBoundsFor (root, *volume);
                auto* outsideHit = root.getComponentAt (juce::Point<int> (900, 116));
                expect (outsideHit == queue || queue->isParentOf (outsideHit),
                        "Input outside the overlay must still reach the underlying queue.");
                auto* page = queue->findParentComponentOfClass<juce::Viewport>();
                expect (page != nullptr);
                if (page != nullptr && hit != nullptr && outsideHit != nullptr)
                {
                    const auto wheelAt = [] (juce::Component& target)
                    {
                        const auto now = juce::Time::getCurrentTime();
                        const juce::MouseEvent event { juce::Desktop::getInstance().getMainMouseSource(),
                            { 1.0f, 1.0f }, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            &target, &target, now, { 1.0f, 1.0f }, now, 1, false };
                        target.mouseWheelMove (event, { 0.0f, -0.25f, false, true, false });
                    };
                    page->setViewPosition (0, 0);
                    wheelAt (*hit);
                    expect (juce::String (pointerMode) == "block" ? page->getViewPositionY() == 0
                                                                 : page->getViewPositionY() > 0,
                            "The blocking overlay must keep wheel input away from the covered scroller.");
                    page->setViewPosition (0, 0);
                    wheelAt (*outsideHit);
                    expect (page->getViewPositionY() > 0, "Uncovered scroll content must remain usable.");
                }
                expect (host.apply (SkinLayoutEntry::listening, root.getLocalBounds(), 1.0f, report), report.toText());
                expect (rootBoundsFor (root, *volume) == previousBounds);
            }
            static_cast<void> (storage.deleteRecursively());
        }
    }
};
SkinOverlayInputTests skinOverlayInputTests;
} // namespace
