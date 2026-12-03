#include "skin/CompiledSkin.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinLayoutCompiler.h"
#include "skin/SkinManager.h"

#include <juce_core/juce_core.h>
#include <tuple>
#include <algorithm>

namespace
{
SkinLength pixels (float value) { return { SkinLength::Unit::pixels, value }; }
SkinLength percent (float value) { return { SkinLength::Unit::percent, value }; }
SkinLength fraction (float value) { return { SkinLength::Unit::fraction, value }; }

SkinLayoutNode visual (juce::String id, SkinLength width = {}, SkinLength height = {})
{
    SkinLayoutNode node;
    node.nodeType = SkinLayoutNodeType::visual;
    node.common.id = std::move (id);
    node.common.style = "surface.default";
    node.common.width = width;
    node.common.height = height;
    node.payload = SkinVisualLayout {};
    return node;
}

SkinLayoutNode component (juce::String id, juce::String componentId,
                          SkinLength width = {}, SkinLength height = {})
{
    SkinLayoutNode node;
    node.nodeType = SkinLayoutNodeType::component;
    node.common.id = std::move (id);
    node.common.width = width;
    node.common.height = height;
    SkinComponentLayout layout;
    layout.componentId = std::move (componentId);
    layout.focusOrder = 1;
    node.payload = std::move (layout);
    return node;
}

SkinLayoutDefinition definitionWith (SkinLayoutNode root)
{
    SkinLayoutDefinition result;
    result.base = std::move (root);
    return result;
}

SkinLayoutNode flex (SkinLayoutNodeType type, juce::String id,
                     std::vector<SkinLayoutNode> children)
{
    SkinLayoutNode node;
    node.nodeType = type;
    node.common.id = std::move (id);
    SkinFlexLayout layout;
    layout.children = std::move (children);
    node.payload = std::move (layout);
    return node;
}

const SkinResolvedNode* child (const SkinResolvedNode& root, juce::StringRef id)
{
    for (const auto& candidate : root.children)
        if (candidate.nodeId == id) return &candidate;
    return nullptr;
}

class SkinLayoutEngineTests final : public juce::UnitTest
{
public:
    SkinLayoutEngineTests() : UnitTest ("SkinLayoutEngine") {}

    void runTest() override
    {
        beginTest ("Artwork state selects whole-page branches while projection retains the chosen style");
        {
            auto layout = definitionWith (visual ("cover-page"));
            layout.supportsSourcesSection = false;
            SkinValidationReport report;
            for (const auto& [name, condition] : std::array {
                     std::pair { "tape-page", "view.listeningView == 'artwork' and view.artworkStyle == 'tapeMachine'" },
                     std::pair { "vinyl-page", "view.listeningView == 'artwork' and view.artworkStyle == 'vinyl'" } })
            {
                SkinLayoutDefinition::Breakpoint branch;
                branch.root = visual (name);
                branch.stateCondition = SkinExpression::compile (condition, skinLayoutContextTypes(), SkinTokenStore {}, report, "layout.json", "/when/state");
                expect (branch.stateCondition.has_value(), report.toText());
                layout.breakpoints.push_back (std::move (branch));
            }
            for (const auto& [style, expected] : std::array {
                     std::pair { ArtworkStyle::cover, "cover-page" },
                     std::pair { ArtworkStyle::vinyl, "vinyl-page" },
                     std::pair { ArtworkStyle::tapeMachine, "tape-page" } })
            {
                SkinLayoutState state;
                state.listeningView = ListeningView::artwork;
                state.settingsSection = SettingsSection::sources;
                state.artworkStyle = style;
                const auto projected = layout.projectState (state);
                expect (projected.settingsSection == SettingsSection::audio && projected.artworkStyle == style);
                for (const auto size : { juce::Point<float> { 1040, 700 }, juce::Point<float> { 1240, 800 } })
                {
                    const auto page = SkinLayoutEngine::resolve (layout, { 0, 0, size.x, size.y }, 1, report, {}, nullptr, state);
                    expect (page.has_value(), report.toText());
                    if (page) expectEquals (page->root.nodeId, juce::String (expected));
                }
                state.listeningView = ListeningView::deck;
                expectEquals (layout.select ({ 0, 0, 1240, 800 }, 1, WorkspaceMode::listening, state).root.common.id,
                              juce::String ("cover-page"));
                expect (layout.projectState (state).artworkStyle == style);
            }
        }

        beginTest ("Artwork sampling expands referenced styles without discarding valid view and input combinations");
        {
            const auto legacy = skinLayoutStateSamples ({});
            expect (std::all_of (legacy.begin(), legacy.end(), [] (const auto& state) { return state.artworkStyle == ArtworkStyle::cover; }));
            const auto styles = skinLayoutStateSamples ({ "view.artworkStyle" });
            expectEquals (styles.size(), legacy.size() * 3);
            const auto combined = skinLayoutStateSamples ({ "view.artworkStyle", "view.listeningView", "view.liveInput" });
            std::set<std::tuple<ArtworkStyle, ListeningView, bool>> combinations;
            for (const auto& state : combined)
            {
                combinations.emplace (state.artworkStyle, state.listeningView, state.liveInput);
                expect (! state.liveInput || ! state.queueOpen);
            }
            for (auto style : { ArtworkStyle::cover, ArtworkStyle::vinyl, ArtworkStyle::tapeMachine })
                for (auto view : { ListeningView::deck, ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer })
                    for (bool live : { false, true }) expect (combinations.contains ({ style, view, live }));
        }

        beginTest ("Artwork conditions require 0.13 in both visibility predicates and reachable breakpoint roots");
        {
            const auto root = [] (const juce::String& id)
            {
                auto node = juce::var (new juce::DynamicObject());
                node.getDynamicObject()->setProperty ("id", id);
                node.getDynamicObject()->setProperty ("type", "column");
                juce::Array<juce::var> children;
                int focus = 0;
                for (const auto* componentId : { "library.add", "queue.table", "transport.previous", "transport.playPause",
                         "transport.next", "transport.seek", "transport.time", "transport.volume", "settings.open",
                         "workspace.studio", "workspace.listening", "app.status" })
                {
                    const auto* descriptor = PlayerComponentCatalog::find (componentId);
                    auto childNode = juce::var (new juce::DynamicObject());
                    childNode.getDynamicObject()->setProperty ("id", id + "-" + juce::String (componentId).replaceCharacter ('.', '-'));
                    childNode.getDynamicObject()->setProperty ("type", "component");
                    childNode.getDynamicObject()->setProperty ("component", componentId);
                    childNode.getDynamicObject()->setProperty ("style", descriptor->defaultRendererTarget + ".default");
                    if (descriptor->interactive) childNode.getDynamicObject()->setProperty ("focusOrder", ++focus);
                    children.add (childNode);
                }
                node.getDynamicObject()->setProperty ("children", children);
                return node;
            };
            for (const bool breakpoint : { false, true })
            {
                auto document = juce::var (new juce::DynamicObject());
                document.getDynamicObject()->setProperty ("apiVersion", 1);
                document.getDynamicObject()->setProperty ("root", root ("cover-root"));
                if (breakpoint)
                {
                    auto branch = juce::JSON::parse (R"({"when":{"state":"view.artworkStyle == 'tapeMachine'"}})");
                    branch.getDynamicObject()->setProperty ("root", root ("tape-root"));
                    document.getDynamicObject()->setProperty ("breakpoints", juce::Array<juce::var> { branch });
                }
                else
                    document["root"]["children"].getArray()->add (juce::JSON::parse (
                        R"({"id":"tape-decoration","type":"visual","style":"surface.default","pointerEvents":"none","visibleWhen":"view.artworkStyle == 'tapeMachine'"})"));
                for (const bool supports013 : { false, true })
                {
                    SkinValidationReport report;
                    const auto validated = SkinSchemaValidator::validate (SkinSchemaDocument::layout, document, "layout.json", report);
                    expect (validated.has_value(), report.toText());
                    if (! validated) continue;
                    const auto compiled = SkinLayoutCompiler::compile (*validated, SkinLayoutEntry::listening, report, supports013);
                    expect (compiled.has_value() == supports013, report.toText());
                    expect (report.hasCode ("COMPAT005") == ! supports013, report.toText());
                    if (compiled)
                    {
                        std::set<ArtworkStyle> sampled;
                        for (const auto& state : compiled->validationStates) sampled.insert (state.artworkStyle);
                        expectEquals (sampled.size(), size_t (3));
                        SkinLayoutState tape;
                        tape.artworkStyle = ArtworkStyle::tapeMachine;
                        if (breakpoint)
                            expectEquals (compiled->select ({ 0, 0, 1240, 800 }, 1, WorkspaceMode::listening, tape).root.common.id,
                                          juce::String ("tape-root"));
                    }
                }
            }
        }

        beginTest ("Visualizer navigation and transport fit both player sizes for queue, media and monitor input");
        {
            juce::TemporaryFile temp;
            SkinManager manager;
            SkinValidationReport report;
            expect (manager.initialise (temp.getFile(), report), report.toText());
            const auto skin = manager.activeSession()->compiledSkin();
            for (auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
                for (float width : { 1040.f, 1240.f })
                    for (const bool dark : { false, true })
                    for (int input = 0; input < 3; ++input)
                    {
                        SkinLayoutState state;
                        state.listeningView = ListeningView::visualizer;
                        state.fullscreen = entry == SkinLayoutEntry::immersive;
                        state.darkAppearance = dark;
                        state.liveInput = state.systemAudio = input != 0;
                        state.systemMediaAvailable = input == 1;
                        const auto page = SkinLayoutEngine::resolve (skin->layouts.at (entry), { 0, 0, width, juce::exactlyEqual (width, 1040.0f) ? 700.f : 800.f },
                                                                    1, report, WorkspaceMode::listening, skin.get(), state);
                        expect (page.has_value(), report.toText());
                        if (! page) continue;
                        const auto* tools = page->component ("visualizer.toolbar");
                        const auto* plot = page->component ("visualizer.view");
                        const auto* back = page->component ("player.view.deck");
                        const auto* tab = page->component ("player.view.artwork");
                        expect (plot && tools && back && tab && plot->presentation == "plotsOnly"
                                && tools->bounds.getWidth() >= 350 && juce::exactlyEqual (tools->bounds.getHeight(), 32.0f)
                                && back->bounds.getRight() <= tools->bounds.getX() && tools->bounds.getRight() <= tab->bounds.getX()
                                && tools->bounds.getBottom() <= plot->bounds.getY());
                        const auto* title = page->component ("transport.title");
                        const auto* artist = page->component ("transport.artist");
                        if (input == 2) expect (! title && ! artist);
                        else expect (plot && title && artist && title->bounds.getY() >= plot->bounds.getBottom()
                                     && artist->bounds.getY() >= title->bounds.getBottom());
                    }
        }
        beginTest ("conditional subtrees reclaim width and gap without modifying the definition");
        {
            auto content = visual ("content");
            content.common.grow = 1;
            auto queue = component ("queue", "queue.table", pixels (300));
            SkinValidationReport conditionReport;
            queue.common.visibleWhen = SkinExpression::compile ("view.queueOpen",
                skinLayoutContextTypes(), SkinTokenStore {}, conditionReport, "layout.json", "/visibleWhen");
            auto root = flex (SkinLayoutNodeType::row, "root", { content, queue });
            std::get<SkinFlexLayout> (root.payload).gap = 16;
            const auto layout = definitionWith (root);
            SkinValidationReport report;
            const auto open = SkinLayoutEngine::resolve (layout, { 0, 0, 1000, 400 }, 1, report, {}, nullptr, { true });
            const auto closed = SkinLayoutEngine::resolve (layout, { 0, 0, 1000, 400 }, 1, report, {}, nullptr, { false });
            expect (open && closed, report.toText());
            if (open && closed)
            {
                expectWithinAbsoluteError (open->root.children.front().bounds.getWidth(), 684.0f, 0.01f);
                expectWithinAbsoluteError (closed->root.children.front().bounds.getWidth(), 1000.0f, 0.01f);
                expect (closed->component ("queue.table") == nullptr);
                expectEquals (static_cast<int> (std::get<SkinFlexLayout> (layout.base.payload).children.size()), 2);
            }
        }

        beginTest ("fitRows preserves authored space under a statically hidden ancestor");
        {
            CompiledSkin skin;
            auto& renderer = skin.renderers["directoryList.default"].renderer;
            renderer.target = SkinRenderTarget::directoryList;
            auto& row = renderer.rowLayout.emplace().base;
            row.rowHeight.emplace().value = SkinCompiledRenderValue (40.0);
            row.rowGap.emplace().value = SkinCompiledRenderValue (8.0);

            struct Case
            {
                bool ancestorVisible, listVisible;
                float ancestorOpacity, height;
            };
            for (const auto test : { Case { true, true, 1.0f, 144.0f },
                                     Case { false, true, 1.0f, 32.0f },
                                     Case { true, false, 1.0f, 32.0f },
                                     Case { true, true, 0.0f, 144.0f } })
            {
                auto list = component ("directories", "settings.music.directories");
                list.common.minHeight = 32.0f;
                list.common.visible = test.listVisible;
                std::get<SkinComponentLayout> (list.payload).presentation = "fitRows";
                auto group = flex (SkinLayoutNodeType::column, "directory-group", { std::move (list) });
                auto section = flex (SkinLayoutNodeType::column, "directory-section", { std::move (group) });
                section.common.visible = test.ancestorVisible;
                section.common.opacity = test.ancestorOpacity;
                auto add = component ("add-folder", "settings.music.add", {}, pixels (36));
                std::get<SkinComponentLayout> (add.payload).focusOrder = 2;
                auto root = flex (SkinLayoutNodeType::column, "root", { std::move (section), std::move (add) });
                std::get<SkinFlexLayout> (root.payload).gap = 12;
                SkinLayoutState state;
                state.listRowCounts["settings.music.directories"] = 3;
                SkinValidationReport report;
                auto definition = definitionWith (std::move (root));
                definition.contentSizedLists.add ("settings.music.directories");
                const auto result = SkinLayoutEngine::resolve (definition,
                    { 0, 0, 500, 400 }, 1.0f, report, {}, &skin, state);
                expect (result.has_value(), report.toText());
                if (result)
                {
                    const auto* directories = result->component ("settings.music.directories");
                    const auto* addFolder = result->component ("settings.music.add");
                    expect (directories != nullptr && addFolder != nullptr);
                    if (directories && addFolder)
                    {
                        expectEquals (directories->bounds.getHeight(), test.height);
                        expectEquals (addFolder->bounds.getY(), test.height + 12.0f);
                    }
                }
            }
        }

        beginTest ("Content-sized lists use their own row counts, styles and height limits");
        {
            CompiledSkin skin;
            auto directories = component ("directories", "settings.music.directories");
            auto skins = component ("skins", "settings.skins.library");
            for (const auto& [node, target, rowHeight, rowGap] : {
                std::tuple { &directories, SkinRenderTarget::directoryList, 32.0, 8.0 },
                std::tuple { &skins, SkinRenderTarget::skinList, 50.0, 6.0 } })
            {
                std::get<SkinComponentLayout> (node->payload).presentation = "fitRows";
                auto& renderer = skin.renderers[skinRenderTargetName (target) + ".default"].renderer;
                renderer.target = target;
                auto& row = renderer.rowLayout.emplace().base;
                row.rowHeight.emplace().value = SkinCompiledRenderValue (rowHeight);
                row.rowGap.emplace().value = SkinCompiledRenderValue (rowGap);
            }
            skins.common.maxHeight = 224;
            skins.common.style = "skinList.custom";
            skin.renderers[skins.common.style].renderer.target = SkinRenderTarget::skinList;
            auto definition = definitionWith (flex (SkinLayoutNodeType::column, "settings", { directories, skins }));
            definition.contentSizedLists = { "settings.music.directories", "settings.skins.library" };
            SkinLayoutState state;
            state.listRowCounts["settings.music.directories"] = 3;
            for (const auto& [count, expected] : { std::pair { 0, 56.0f }, { 1, 56.0f }, { 2, 112.0f }, { 8, 224.0f } })
            {
                state.listRowCounts["settings.skins.library"] = count;
                SkinValidationReport report;
                const auto result = SkinLayoutEngine::resolve (definition, { 0, 0, 640, 480 }, 1.0f, report, {}, &skin, state);
                expect (result.has_value(), report.toText());
                if (result)
                {
                    expectEquals (result->component ("settings.music.directories")->bounds.getHeight(), 120.0f);
                    const auto bounds = result->component ("settings.skins.library")->bounds;
                    expectEquals (bounds.getY(), 120.0f);
                    expectEquals (bounds.getHeight(), expected);
                }
            }
        }

        beginTest ("row applies padding, margin, gap, percent, grow and stretch exactly");
        {
            auto fixed = visual ("fixed", pixels (50));
            fixed.common.margin.left = pixels (5);
            fixed.common.margin.right = pixels (5);
            auto proportional = visual ("percent", percent (25));
            auto growing = visual ("grow");
            growing.common.grow = 1;
            auto root = flex (SkinLayoutNodeType::row, "root",
                              { std::move (fixed), std::move (proportional), std::move (growing) });
            root.common.padding.top = root.common.padding.right
                = root.common.padding.bottom = root.common.padding.left = pixels (10);
            std::get<SkinFlexLayout> (root.payload).gap = 10;
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 240, 100 }, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                const auto* a = child (result->root, "fixed");
                const auto* b = child (result->root, "percent");
                const auto* c = child (result->root, "grow");
                expect (a && a->bounds == juce::Rectangle<float> (15, 10, 50, 80));
                expect (b && b->bounds == juce::Rectangle<float> (80, 10, 55, 80));
                expect (c && c->bounds == juce::Rectangle<float> (145, 10, 85, 80));
            }
        }

        beginTest ("flex shrink honours min sizes and cumulative rounding closes the edge");
        {
            auto a = visual ("a", {}, pixels (80));
            auto b = visual ("b", {}, pixels (80));
            a.common.minHeight = b.common.minHeight = 30;
            auto root = flex (SkinLayoutNodeType::column, "root",
                              { std::move (a), std::move (b) });
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 100, 100 }, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                expect (result->root.children[0].bounds == juce::Rectangle<float> (0, 0, 100, 50));
                expect (result->root.children[1].bounds == juce::Rectangle<float> (0, 50, 100, 50));
            }
        }
        {
            auto capped = visual ("capped", pixels (50));
            capped.common.grow = 1;
            capped.common.maxWidth = 60;
            auto remainder = visual ("remainder", pixels (50));
            remainder.common.grow = 1;
            auto root = flex (SkinLayoutNodeType::row, "root",
                              { std::move (capped), std::move (remainder) });
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 200, 40 }, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                expectWithinAbsoluteError (result->root.children[0].bounds.getWidth(), 60.0f, 0.001f);
                expectWithinAbsoluteError (result->root.children[1].bounds.getWidth(), 140.0f, 0.001f);
            }
        }
        {
            auto a = visual ("a"); a.common.grow = 1;
            auto b = visual ("b"); b.common.grow = 1;
            auto c = visual ("c"); c.common.grow = 1;
            auto root = flex (SkinLayoutNodeType::row, "root",
                              { std::move (a), std::move (b), std::move (c) });
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 100, 40 }, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                expectWithinAbsoluteError (result->root.children[0].bounds.getWidth(), 33.0f, 0.001f);
                expectWithinAbsoluteError (result->root.children[1].bounds.getWidth(), 34.0f, 0.001f);
                expectWithinAbsoluteError (result->root.children[2].bounds.getRight(), 100.0f, 0.001f);
            }
        }

        beginTest ("justify spaceBetween places remaining space between siblings");
        {
            auto root = flex (SkinLayoutNodeType::row, "root",
                              { visual ("a", pixels (50)), visual ("b", pixels (50)) });
            std::get<SkinFlexLayout> (root.payload).justify = SkinJustify::spaceBetween;
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 200, 40 }, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                expectWithinAbsoluteError (result->root.children[0].bounds.getX(), 0.0f, 0.001f);
                expectWithinAbsoluteError (result->root.children[1].bounds.getX(), 150.0f, 0.001f);
            }
        }

        beginTest ("grid resolves fixed and fr tracks, gaps and explicit spans");
        {
            SkinLayoutNode root;
            root.nodeType = SkinLayoutNodeType::grid;
            root.common.id = "grid";
            SkinGridLayout grid;
            grid.columns = { pixels (100), fraction (1), fraction (2) };
            grid.rows = { fraction (1), fraction (1) };
            grid.columnGap = 10;
            grid.rowGap = 10;
            auto first = visual ("first");
            first.common.gridColumn = 2;
            first.common.gridRow = 1;
            auto span = visual ("span");
            span.common.gridColumn = 1;
            span.common.gridRow = 2;
            span.common.columnSpan = 3;
            grid.children.push_back (std::move (first));
            grid.children.push_back (std::move (span));
            root.payload = std::move (grid);
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 300, 110 }, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                const auto* firstResult = child (result->root, "first");
                const auto* spanResult = child (result->root, "span");
                expect (firstResult && firstResult->bounds == juce::Rectangle<float> (110, 0, 60, 50));
                expect (spanResult && spanResult->bounds == juce::Rectangle<float> (0, 60, 300, 50));
            }
        }

        beginTest ("automatic grid placement contributes to auto track sizes");
        {
            SkinLayoutNode root;
            root.nodeType = SkinLayoutNodeType::grid;
            root.common.id = "grid";
            SkinGridLayout grid;
            grid.columns = { SkinLength {} };
            grid.rows = { SkinLength {} };
            grid.children.push_back (component ("play", "transport.playPause"));
            root.payload = std::move (grid);
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (
                definitionWith (std::move (root)), { 0, 0, 200, 100 }, 1.0f,
                report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                const auto* play = child (result->root, "play");
                expect (play != nullptr);
                if (play != nullptr)
                {
                    expect (play->bounds.getPosition() == juce::Point<float> (0, 0));
                    expect (play->bounds.getWidth() >= 28.0f);
                    expect (play->bounds.getHeight() >= 28.0f);
                }
            }
        }

        beginTest ("stack anchors, z-order and clipping are deterministic");
        {
            SkinLayoutNode root;
            root.nodeType = SkinLayoutNodeType::stack;
            root.common.id = "stack";
            root.common.padding.top = root.common.padding.right
                = root.common.padding.bottom = root.common.padding.left = pixels (10);
            root.common.clip = true;
            SkinStackLayout stack;
            auto fill = visual ("fill");
            fill.common.anchors.left = pixels (5);
            fill.common.anchors.right = pixels (15);
            fill.common.anchors.top = pixels (10);
            fill.common.anchors.bottom = pixels (20);
            fill.common.zIndex = 2;
            auto badge = visual ("badge", pixels (30), pixels (20));
            badge.common.anchors.right = pixels (0);
            badge.common.anchors.bottom = pixels (0);
            badge.common.zIndex = 1;
            stack.children.push_back (std::move (fill));
            stack.children.push_back (std::move (badge));
            root.payload = std::move (stack);
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 200, 120 }, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                expectEquals (result->root.children[0].nodeId, juce::String ("badge"));
                expectEquals (result->root.children[1].nodeId, juce::String ("fill"));
                const auto* fillResult = child (result->root, "fill");
                expect (fillResult && fillResult->bounds == juce::Rectangle<float> (15, 20, 160, 70));
                expect (fillResult && fillResult->clipBounds == juce::Rectangle<float> (0, 0, 200, 120));
            }
        }

        beginTest ("vertical scroll preserves content height and clips to its viewport");
        {
            SkinLayoutNode root;
            root.nodeType = SkinLayoutNodeType::scroll;
            root.common.id = "scroll";
            root.common.padding.top = root.common.padding.right
                = root.common.padding.bottom = root.common.padding.left = pixels (6);
            SkinScrollLayout scroll;
            scroll.direction = SkinScrollLayout::Direction::vertical;
            scroll.child = std::make_unique<SkinLayoutNode> (visual ("content", {}, pixels (240)));
            root.payload = std::move (scroll);
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 180, 100 }, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                expect (result->root.scrollViewportBounds
                        == juce::Rectangle<float> (6, 6, 168, 88));
                expect (result->root.scrollContentBounds
                        == juce::Rectangle<float> (6, 6, 160, 240));
                expect (result->root.children[0].bounds
                        == juce::Rectangle<float> (6, 6, 160, 240));
                expect (result->root.children[0].clipBounds
                        == juce::Rectangle<float> (6, 6, 168, 88));
            }
        }

        beginTest ("scrolling content does not impose its minimum along the scrolling axis");
        for (const auto vertical : { true, false })
        {
            auto contents = visual ("contents", pixels (400), pixels (400));
            if (vertical) contents.common.minHeight = 400;
            else contents.common.minWidth = 400;
            SkinLayoutNode viewport;
            viewport.nodeType = SkinLayoutNodeType::scroll;
            viewport.common.id = "viewport";
            viewport.common.grow = 1;
            SkinScrollLayout scroll;
            scroll.direction = vertical ? SkinScrollLayout::Direction::vertical
                                        : SkinScrollLayout::Direction::horizontal;
            scroll.child = std::make_unique<SkinLayoutNode> (std::move (contents));
            viewport.payload = std::move (scroll);
            auto footer = visual ("fixed", pixels (40), pixels (40));
            footer.common.shrink = 0;
            auto root = flex (vertical ? SkinLayoutNodeType::column : SkinLayoutNodeType::row,
                              "root", { std::move (viewport), std::move (footer) });
            SkinValidationReport report;
            const auto resolved = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                { 0, 0, 180, 180 }, 1.0f, report);
            expect (resolved.has_value(), report.toText());
            if (resolved)
            {
                const auto* view = child (resolved->root, "viewport");
                expect (view != nullptr);
                if (view)
                {
                    expectWithinAbsoluteError (vertical ? view->bounds.getHeight() : view->bounds.getWidth(), 140.0f, 0.01f);
                    expectWithinAbsoluteError (vertical ? view->scrollContentBounds.getHeight() : view->scrollContentBounds.getWidth(), 400.0f, 0.01f);
                }
            }
        }

        beginTest ("horizontal scroll reserves its scrollbar without clipping content height");
        {
            SkinLayoutNode root;
            root.nodeType = SkinLayoutNodeType::scroll;
            root.common.id = "horizontal-scroll";
            root.common.padding.top = root.common.padding.right
                = root.common.padding.bottom = root.common.padding.left = pixels (6);
            SkinScrollLayout scroll;
            scroll.direction = SkinScrollLayout::Direction::horizontal;
            scroll.child = std::make_unique<SkinLayoutNode> (
                visual ("content", pixels (240), {}));
            root.payload = std::move (scroll);
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (
                definitionWith (std::move (root)), { 0, 0, 180, 100 }, 1.0f,
                report);
            expect (result.has_value(), report.toText());
            if (result)
            {
                expect (result->root.scrollViewportBounds
                        == juce::Rectangle<float> (6, 6, 168, 88));
                expect (result->root.scrollContentBounds
                        == juce::Rectangle<float> (6, 6, 240, 80));
                expect (result->root.children[0].bounds
                        == juce::Rectangle<float> (6, 6, 240, 80));
            }
        }

        beginTest ("subpixel overflow follows the same rounded geometry as JUCE");
        {
            SkinLayoutNode root;
            root.nodeType = SkinLayoutNodeType::scroll;
            root.common.id = "subpixel-scroll";
            SkinScrollLayout scroll;
            scroll.direction = SkinScrollLayout::Direction::vertical;
            scroll.child = std::make_unique<SkinLayoutNode> (
                visual ("content", {}, pixels (100.4f)));
            root.payload = std::move (scroll);
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (
                definitionWith (std::move (root)), { 0, 0, 180, 100 }, 1.0f,
                report);
            expect (result.has_value(), report.toText());
            if (result)
                expectEquals (juce::roundToInt (
                                  result->root.scrollContentBounds.getWidth()),
                              180,
                              "a hidden scrollbar must not leave a cross-axis gutter");
        }

        beginTest ("first inclusive breakpoint root wins at exact width, height and scale bounds");
        {
            auto definition = definitionWith (visual ("base"));
            SkinLayoutDefinition::Breakpoint first;
            first.widths.minimum = 1000.0f; first.widths.maximum = 1200.0f;
            first.heights.minimum = 700.0f; first.heights.maximum = 900.0f;
            first.scaleFactors.minimum = 1.0f; first.scaleFactors.maximum = 2.0f;
            first.root = visual ("first");
            SkinLayoutDefinition::Breakpoint second;
            second.widths.minimum = 1000.0f; second.widths.maximum = 1200.0f;
            second.root = visual ("second");
            definition.breakpoints.push_back (std::move (first));
            definition.breakpoints.push_back (std::move (second));
            for (const auto bounds : { juce::Rectangle<float> (0, 0, 1000, 700),
                                       juce::Rectangle<float> (0, 0, 1200, 900) })
            {
                SkinValidationReport report;
                const auto result = SkinLayoutEngine::resolve (definition, bounds,
                                                               bounds.getWidth() < 1100.0f ? 1.0f : 2.0f,
                                                               report);
                expect (result.has_value(), report.toText());
                if (result) expectEquals (result->root.nodeId, juce::String ("first"));
            }
        }

        beginTest ("workspace predicates combine with dimensions and preserve legacy defaults");
        {
            auto definition = definitionWith (visual ("base"));
            definition.ancillaryStyles = { { "popupMenu", "popupMenu.default" },
                                            { "tooltip", "tooltip.default" } };
            for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
            {
                SkinLayoutDefinition::Breakpoint breakpoint;
                breakpoint.workspace = workspace;
                breakpoint.widths.maximum = 1240.0f;
                breakpoint.heights.minimum = 700.0f;
                breakpoint.scaleFactors.maximum = 2.0f;
                breakpoint.root = visual (toString (workspace));
                if (workspace == WorkspaceMode::studio)
                    breakpoint.ancillaryStyles = { { "popupMenu", "popupMenu.studio" },
                                                    { "scrollBar", "scrollBar.studio" } };
                definition.breakpoints.push_back (std::move (breakpoint));
            }
            for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
            {
                SkinValidationReport report;
                const auto result = SkinLayoutEngine::resolve (definition, { 0, 0, 1240, 700 },
                                                               2.0f, report, workspace);
                expect (result.has_value(), report.toText());
                if (result)
                {
                    expectEquals (result->root.nodeId, toString (workspace));
                    expectEquals (result->ancillaryStyles.at ("tooltip"), juce::String ("tooltip.default"));
                    expectEquals (result->ancillaryStyles.at ("popupMenu"), juce::String (
                        workspace == WorkspaceMode::studio ? "popupMenu.studio" : "popupMenu.default"));
                    expect (result->ancillaryStyles.contains ("scrollBar") == (workspace == WorkspaceMode::studio));
                }
                const auto outside = SkinLayoutEngine::resolve (definition, { 0, 0, 1241, 700 },
                                                                2.0f, report, workspace);
                expect (outside.has_value(), report.toText());
                if (outside)
                {
                    expectEquals (outside->root.nodeId, juce::String ("base"));
                    expect (outside->ancillaryStyles == definition.ancillaryStyles);
                }
                definition.defaultWorkspace = workspace;
                const auto inferred = SkinLayoutEngine::resolve (definition, { 0, 0, 1240, 700 },
                                                                 2.0f, report);
                expect (inferred.has_value(), report.toText());
                if (inferred) expectEquals (inferred->root.nodeId, toString (workspace));
            }
        }

        beginTest ("rejects non-finite bounds, impossible minimums and sub-28 interactive controls");
        {
            SkinValidationReport report;
            expect (! SkinLayoutEngine::resolve (definitionWith (visual ("root")),
                                                 { 0, 0, std::numeric_limits<float>::infinity(), 100 },
                                                 1.0f, report));
            expect (report.hasCode ("LAYOUT017"));
        }
        {
            auto root = visual ("root");
            root.common.minWidth = 200;
            SkinValidationReport report;
            expect (! SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                 { 0, 0, 100, 100 }, 1.0f, report));
            expect (report.hasCode ("LAYOUT016"));
        }
        {
            auto root = flex (SkinLayoutNodeType::row, "root",
                              { component ("button", "library.add", pixels (20), pixels (20)) });
            SkinValidationReport report;
            expect (! SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                 { 0, 0, 100, 100 }, 1.0f, report));
            expect (report.hasCode ("LAYOUT015"));
        }
        {
            auto root = flex (SkinLayoutNodeType::row, "root",
                              { component ("label", "app.status", pixels (10), pixels (10)) });
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (std::move (root)),
                                                           { 0, 0, 100, 20 }, 1.0f, report);
            expect (result.has_value(), report.toText());
        }

        beginTest ("standard product size matrix always resolves to the exact supplied root bounds");
        for (const auto bounds : { juce::Rectangle<float> (0, 0, 1040, 700),
                                   juce::Rectangle<float> (0, 0, 1240, 800),
                                   juce::Rectangle<float> (0, 0, 1440, 900),
                                   juce::Rectangle<float> (0, 0, 1728, 1117) })
        {
            SkinValidationReport report;
            const auto result = SkinLayoutEngine::resolve (definitionWith (visual ("root")),
                                                           bounds, 1.0f, report);
            expect (result.has_value(), report.toText());
            if (result) expect (result->root.bounds == bounds);
        }
    }
};

SkinLayoutEngineTests skinLayoutEngineTests;
} // namespace
