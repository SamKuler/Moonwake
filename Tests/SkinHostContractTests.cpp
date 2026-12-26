#include "ui/JuceSkinAdapter.h"
#include "ui/AlbumArtworkComponent.h"
#include "skin/SkinSession.h"
#include "ui/SignalPathMenu.h"
#include "ui/SignalPath.h"
#include "ui/ConsoleLayout.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinRenderCompiler.h"
#include "skin/SkinSchemaValidator.h"

namespace
{
class SkinHostContractTests final : public juce::UnitTest
{
public:
    SkinHostContractTests() : UnitTest ("Skin host contract", "ui") {}

    void runTest() override
    {
        using Target = SkinRenderTarget;
        beginTest ("Circular activity reports waiting, reduced motion and determinate progress to the renderer");
        SkinRenderer renderer;
        SkinAnimationEngine animations;
        std::map<Target, SkinRenderStyleEntry> styles;
        JuceSkinAdapter adapter ([&] (const juce::Component&, Target target, const juce::String& style)
        {
            auto entry = styles.find (target);
            const bool resolved = entry != styles.end() && (target != Target::surface || style == "marker");
            return JuceSkinAdapter::RuntimeBinding { resolved ? &entry->second : nullptr, &animations };
        }, renderer);
        const auto compile = [&] (Target target, const juce::String& layers)
        {
            SkinValidationReport report;
            auto document = juce::JSON::parse (R"({"apiVersion":1})");
            document.getDynamicObject()->setProperty ("target", skinRenderTargetName (target));
            document.getDynamicObject()->setProperty ("layers", juce::JSON::parse (layers));
            const auto valid = SkinSchemaValidator::validate (SkinSchemaDocument::render, document, "host.json", report);
            if (valid)
                if (const auto program = SkinRenderCompiler::compileProgram (*valid, {}, report))
                    styles[target].renderer = *program;
            expect (! report.hasErrors() && styles.contains (target), report.toText());
        };
        compile (Target::progressBar, R"json([
          {"id":"active","type":"rect","frame":{"anchor":"bounds"},"fill":"#0000FFFF",
           "visible":{"$expr":"progress.circular and progress.indeterminate and not progress.reducedMotion and progress.phase >= 0 and progress.phase < 1"}},
          {"id":"still","type":"rect","frame":{"anchor":"bounds"},"fill":"#00FF00FF",
           "visible":{"$expr":"progress.indeterminate and progress.reducedMotion and progress.phase == 0"}},
          {"id":"half","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF0000FF",
           "visible":{"$expr":"not progress.indeterminate and value.normalized == 0.5"}}])json");
        double value = -1.0;
        juce::ProgressBar progress (value, juce::ProgressBar::Style::circular);
        const auto render = [&]
        {
            juce::Image image (juce::Image::ARGB, 24, 24, true);
            juce::Graphics g (image);
            adapter.drawProgressBar (g, progress, 24, 24, value, {});
            return image.getPixelAt (12, 12);
        };
        expect (render() == juce::Colours::blue);
        animations.setReduceMotionEnabled (true);
        expect (render() == juce::Colours::lime);
        value = 0.5;
        expect (render() == juce::Colours::red);

        beginTest ("An independent disclosure icon is painted inside its gutter on the correct side");
        const auto tile = R"json([{"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#0000FFFF"}])json";
        compile (Target::textButton, tile);
        compile (Target::surface, R"json([{"id":"mark","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF00FFFF"}])json");
        styles[Target::textButton].slotStyles = { { "icon.sectionExpanded", "marker" }, { "icon.menu", "marker" } };
        juce::TextButton button ("Section");
        button.setSize (120, 32);
        const auto drawButton = [&] (JuceSkinAdapter::ButtonMark mark)
        {
            JuceSkinAdapter::setButtonMark (button, mark);
            juce::Image image (juce::Image::ARGB, 120, 32, true);
            juce::Graphics g (image);
            adapter.drawButtonBackground (g, button, {}, false, false);
            return image;
        };
        auto image = drawButton (JuceSkinAdapter::ButtonMark::sectionExpanded);
        expect (image.getPixelAt (7, 16) == juce::Colours::magenta);
        expect (image.getPixelAt (112, 16) == juce::Colours::blue);
        image = drawButton (JuceSkinAdapter::ButtonMark::menu);
        expect (image.getPixelAt (7, 16) == juce::Colours::blue);
        expect (image.getPixelAt (112, 16) == juce::Colours::magenta);

        beginTest ("Power and add icons inside a strip button use its own geometry and selected state");
        const auto bytes = [] (const juce::String& text)
            { return juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8()); };
        SkinValidationReport iconReport;
        auto iconPackage = SkinPackage::fromEmbedded ("icon-materials", {
            { "components/mixer.json", bytes (R"json({"apiVersion":1,"target":"channelMixer",
               "layers":[{"id":"panel","type":"rect","frame":{"anchor":"bounds"},"fill":"#00000000"}]})json") },
            { "components/control.json", bytes (R"json({"apiVersion":1,"target":"textButton",
               "layers":[{"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#0000FFFF"}],
               "controlStyle":{"iconBounds":{"x":{"$expr":"bounds.width - 12"},"y":2,"width":10,"height":10}},
               "variants":{"focused":{"body.fill":"#8888FFFF"}}})json") },
            { "components/icon.json", bytes (R"json({"apiVersion":1,"target":"surface","layers":[
               {"id":"power","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF00FFFF",
                "visible":{"$expr":"icon.name == 'power' and state.selected"}},
               {"id":"add","type":"rect","frame":{"anchor":"bounds"},"fill":"#00FF00FF",
                "visible":{"$expr":"icon.name == 'add'"}}]})json") }
        }, iconReport);
        const auto index = SkinSchemaValidator::validate (SkinSchemaDocument::componentIndex,
            juce::JSON::parse (R"json({
              "channelMixer":{"default":{"renderer":"components/mixer.json",
                "slots":{"strip.insertSlot":"textButton.action","strip.action":"textButton.action"}}},
              "textButton":{"action":{"renderer":"components/control.json",
                "slots":{"icon.power":"surface.symbol","icon.add":"surface.symbol"}}},
              "surface":{"symbol":"components/icon.json"}})json"), "components/index.json", iconReport);
        if (! iconPackage || ! index) { expect (false, iconReport.toText()); return; }
        CompiledSkin nested;
        nested.renderers = SkinRenderCompiler::compileIndex (*index, *iconPackage, {}, {}, iconReport);
        if (iconReport.hasErrors()) { expect (false, iconReport.toText()); return; }
        JuceSkinAdapter stripAdapter ([&] (const juce::Component&, Target target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { nested.resolveStyle (target, style), &animations };
        }, renderer);
        juce::Component mixer;
        mixer.setSize (300, 400);
        for (const auto selected : { true, false })
        {
            SkinRenderContext buttonContext;
            buttonContext.bounds = buttonContext.contentBounds = { 8, 6, 40, 18 };
            buttonContext.state.selected = selected;
            buttonContext.iconName = selected ? "power" : "add";
            buttonContext.iconPathData = PlayerComponentCatalog::fallbackIconPathData (buttonContext.iconName);
            juce::Image row (juce::Image::ARGB, 64, 30, true);
            juce::Graphics g (row);
            expect (stripAdapter.drawCustomSlot (g, mixer, Target::channelMixer,
                    selected ? "strip.insertSlot" : "strip.action", Target::textButton, buttonContext, "insert"));
            expect (row.getPixelAt (37, 9) == (selected ? juce::Colours::magenta : juce::Colours::lime));
            expect (row.getPixelAt (35, 9) == juce::Colours::blue);
            expect (row.getPixelAt (46, 9) == juce::Colours::blue);
        }

        beginTest ("Signal path replaces a changed-stage symbol independently of its endpoints");
        compile (Target::popupMenu, tile);
        SignalPath::Link anchor;
        anchor.setLookAndFeel (&adapter);
        const auto diagramPixels = [&] (SignalPath::Impact impact)
        {
            SignalPath::Report snapshot;
            snapshot.steps.push_back ({ SignalPath::Stage::master, "0 dB", impact });
            const auto menu = SignalPath::menu (anchor, snapshot);
            juce::PopupMenu::MenuItemIterator items (menu);
            if (! items.next() || ! items.getItem().customComponent) return -1;
            auto& diagram = *items.getItem().customComponent;
            diagram.setLookAndFeel (&adapter);
            int w = 0, h = 0;
            diagram.getIdealSize (w, h);
            diagram.setSize (w, h);
            auto pixels = diagram.createComponentSnapshot (diagram.getLocalBounds());
            int count = 0;
            for (int x = 0; x < w; ++x)
                for (int y = 0; y < h; ++y)
                    if (pixels.getPixelAt (x, y) == juce::Colours::magenta) ++count;
            return count;
        };
        styles[Target::popupMenu].slotStyles = { { "signal.change", "marker" } };
        expect (diagramPixels (SignalPath::Impact::mayAlterSamples) > 0);
        expectEquals (diagramPixels (SignalPath::Impact::neutral), 0);
        styles[Target::popupMenu].slotStyles.emplace ("signal.output", "marker");
        expect (diagramPixels (SignalPath::Impact::neutral) > 0);

        beginTest ("An inherited default progress bar has a visible moving ring and a still reduced-motion frame");
        SkinValidationReport report;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = package ? SkinCompiler::compile (*package, {}, report) : nullptr;
        if (! foundation) { expect (false, report.toText()); return; }
        const auto* inherited = foundation->resolveStyle (Target::progressBar, "progressBar.default");
        if (! inherited) { expect (false, "Missing fallback progress renderer"); return; }
        styles[Target::progressBar] = *inherited;
        auto frame = [&] (double phase)
        {
            SkinRenderContext ctx;
            ctx.bounds = ctx.contentBounds = { 0, 0, 32, 32 };
            ctx.extraLookup = [phase] (std::string_view path) -> std::optional<SkinExpressionValue>
            {
                if (path == "progress.circular" || path == "progress.indeterminate") return true;
                if (path == "progress.phase") return phase;
                return std::nullopt;
            };
            juce::Image pixels (juce::Image::ARGB, 32, 32, true);
            juce::Graphics g (pixels);
            adapter.drawCustomComponent (g, progress, Target::progressBar, std::move (ctx));
            return pixels;
        };
        const auto start = frame (0.0), opposite = frame (0.5);
        juce::Image still (juce::Image::ARGB, 32, 32, true);
        juce::Graphics stillGraphics (still);
        adapter.drawProgressBar (stillGraphics, progress, 32, 32, -1.0, {});
        int moved = 0, lit = 0;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x)
            {
                const auto first = start.getPixelAt (x, y);
                if (first != opposite.getPixelAt (x, y)) ++moved;
                if (first.getAlpha() > 160 && still.getPixelAt (x, y) == first) ++lit;
            }
        expect (moved > 20 && lit > 20);
        expect (still.getPixelAt (16, 16).isTransparent());

        beginTest ("An artwork overlay stays at its final opacity after scrolling through virtual rows");
        {
            double now = 0.0;
            auto previewSkin = std::make_shared<CompiledSkin> (*foundation);
            const auto animated = SkinSchemaValidator::validate (SkinSchemaDocument::render, juce::JSON::parse (R"json({
              "apiVersion":1,"target":"surface","layers":[
                {"id":"face","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF00FFFF"}],
              "transitions":{"previewEnter":{"durationMs":100,"easing":"linear",
                "properties":["face.opacity"],"from":{"face.opacity":0}}}
            })json"), "overlay.json", report);
            const auto program = animated ? SkinRenderCompiler::compileProgram (*animated, {}, report) : std::nullopt;
            if (! program) { expect (false, report.toText()); return; }
            previewSkin->renderers["surface.overlay"].renderer = *program;
            previewSkin->renderers.at ("artwork.default").slotStyles["frame.overlay"] = "surface.overlay";
            previewSkin->renderers.at ("table.default").slotStyles["row.surface"] = "surface.overlay";
            SkinSession preview (previewSkin, true, [&] { return now; });
            JuceSkinAdapter look ([&] (const juce::Component&, Target target, const juce::String& style)
            {
                return JuceSkinAdapter::RuntimeBinding { previewSkin->resolveStyle (target, style),
                                                        &preview.animations(), &preview, false, &preview };
            }, renderer);
            AlbumArtworkComponent cover;
            cover.setSize (80, 80);
            cover.setLookAndFeel (&look);
            const auto colour = [&]()
            {
                juce::Image pixels (juce::Image::ARGB, 80, 80, true);
                juce::Graphics g (pixels);
                cover.paint (g);
                return pixels.getPixelAt (40, 40);
            };
            expect (colour() != juce::Colours::magenta);
            now = 100;
            expect (colour() == juce::Colours::magenta);
            juce::Component table;
            table.setSize (16, 16);
            juce::Image cell (juce::Image::ARGB, 16, 16, true);
            juce::Graphics g (cell);
            for (int i = 0; i < 1500; ++i)
                look.drawCustomSlot (g, table, Target::table, "row.surface", Target::surface, {}, juce::String (i));
            now = 200;
            expect (colour() == juce::Colours::magenta);
            expect (! preview.runtimeReport().hasErrors(), preview.runtimeReport().toText());
            cover.setLookAndFeel (nullptr);
        }

        beginTest ("The published example reaches the two-line path bar and both plugin column layouts");
        juce::TemporaryFile storage;
        const auto demo = SkinPackage::captureSnapshot (juce::File (MOONWAKE_SOURCE_DIR)
            .getChildFile ("docs/skin-api/examples/CompleteThirdParty"), storage.getFile(), report);
        const auto skin = demo ? SkinCompiler::compile (*demo, foundation, report) : nullptr;
        if (! skin) { expect (false, report.toText()); return; }
        for (const int width : { 1040, 1240 })
        {
            const juce::Rectangle<float> bounds (static_cast<float> (width), width == 1040 ? 700.f : 800.f);
            const auto studio = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::studio),
                bounds, 1.f, report, WorkspaceMode::studio, skin.get());
            const auto* views = studio ? studio->component ("console.views") : nullptr;
            expect (views && views->visible && views->bounds.getHeight() >= ConsoleLayout::sideHeader, report.toText());
            SkinLayoutState state;
            state.settingsSection = SettingsSection::plugins;
            const auto settings = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::settings),
                bounds, 1.f, report, WorkspaceMode::studio, skin.get(), state);
            const auto* list = settings ? settings->component ("settings.plugins.knownList") : nullptr;
            const auto* style = list ? skin->resolveStyle (Target::pluginList, list->style) : nullptr;
            if (! style) { expect (false, report.toText()); continue; }
            SkinRenderContext ctx;
            ctx.bounds = ctx.contentBounds = list->bounds.withPosition (0, 0);
            const auto layout = resolveSkinRowLayout (style->renderer, ctx, report);
            if (! layout) { expect (false, report.toText()); continue; }
            const auto status = layout->slots.find ("row.status");
            expect ((status != layout->slots.end() && ! status->second.isEmpty()) == (width == 1240));
        }
    }
};
SkinHostContractTests skinHostContractTests;
}

namespace
{
class SkinPopupMenuValueTests final : public juce::UnitTest
{
public:
    SkinPopupMenuValueTests() : UnitTest ("Skin popup menu values", "ui") {}

    void runTest() override
    {
        beginTest ("Menu navigation controls the highlighted row independently of the pointer and checkmark");
        SkinValidationReport report;
        const auto font = SkinSchemaValidator::validate (SkinSchemaDocument::tokens, juce::JSON::parse (
            R"({"fonts":{"body":{"families":["sans-serif"],"weight":400}}})"), "tokens.json", report);
        const auto tokens = font ? SkinTokenStore::compile (*font, nullptr, report) : std::nullopt;
        if (! tokens) { expect (false, report.toText()); return; }

        struct Row final : juce::PopupMenu::CustomComponent
        {
            void getIdealSize (int& w, int& h) override { w = 240; h = 32; }
        } row;
        row.setSize (240, 32);
        SkinRenderStyleEntry style;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
        {
            return JuceSkinAdapter::RuntimeBinding { &style };
        }, renderer);
        auto menu = juce::JSON::parse (R"json({"apiVersion":1,"target":"popupMenu","layers":[
            {"id":"highlight","type":"rect","frame":{"anchor":"bounds"},"fill":"#0000FFFF",
             "visible":{"$expr":"menu.part == 'item' and menu.itemIndex == 1 and state.hover and not state.selected"}},
            {"id":"check","type":"rect","frame":{"x":0,"y":0,"width":5,"height":32},"fill":"#FF0000FF",
             "visible":{"$expr":"state.selected and icon.name == 'checked' and not state.hover"}},
            {"id":"label","type":"text","text":{"$context":"text.primary"},"color":"#FFFFFFFF",
             "frame":{"x":8,"y":0,"width":{"$expr":"bounds.width - 8 - menu.itemIndex * 24"},"height":32},
             "font":{"$ref":"fonts.body"},"fontSize":14,"align":"left","maxLines":1,"overflow":"ellipsis"}
        ]})json");
        const auto paint = [&] (bool highlighted, bool ticked, const juce::String& rate)
        {
            juce::Image image (juce::Image::ARGB, 240, 32, true);
            juce::Graphics g (image);
            adapter.drawPopupMenuBackground (g, 240, 32);
            adapter.drawPopupMenuSectionHeader (g, row.getLocalBounds(), "Playback mode");
            adapter.drawPopupMenuItem (g, row.getLocalBounds(), false, true, false, false, false, "Original", {}, nullptr, nullptr);
            image.clear (image.getBounds());
            row.setHighlighted (highlighted);
            expect (! row.isMouseOver (true));
            adapter.drawPopupMenuValue (g, row, ticked, "Vinyl", rate);
            return image;
        };
        for (const auto separate : { false, true })
        {
            if (separate)
                menu["layers"].getArray()->add (juce::JSON::parse (R"json({
                    "id":"rate","type":"text","text":{"$context":"text.secondary"},"color":"#00FF00FF",
                    "frame":{"x":120,"y":0,"width":96,"height":32},"font":{"$ref":"fonts.body"},
                    "fontSize":14,"align":"right","maxLines":1,"overflow":"ellipsis"
                })json"));
            const auto valid = SkinSchemaValidator::validate (SkinSchemaDocument::render, menu, "menu.json", report);
            const auto program = valid ? SkinRenderCompiler::compileProgram (*valid, *tokens, report) : std::nullopt;
            if (! program) { expect (false, report.toText()); return; }
            style.renderer = *program;
            const auto active = paint (true, false, "1.0000x");
            expect (active.getPixelAt (2, 16) == juce::Colours::blue);
            const auto checked = paint (false, true, "1.0000x");
            expect (checked.getPixelAt (2, 16) == juce::Colours::red);
            const auto changed = paint (false, true, "1.3500x");
            int labelPixels = 0, ratePixels = 0;
            bool outsideValueColumn = false, wrongColour = false;
            for (int y = 0; y < 32; ++y)
                for (int x = 8; x < 240; ++x)
                {
                    const auto pixel = checked.getPixelAt (x, y);
                    if (x < 120 && ! pixel.isTransparent()) ++labelPixels;
                    if (x >= 216 && ! pixel.isTransparent()) outsideValueColumn = true;
                    if (pixel == changed.getPixelAt (x, y)) continue;
                    if (x < 120 || x >= 216) outsideValueColumn = true;
                    if (! pixel.isTransparent())
                    {
                        if ((pixel.getRed() == 0) != separate) wrongColour = true;
                        ++ratePixels;
                    }
                }
            expect (labelPixels > 0 && ratePixels > 0 && ! outsideValueColumn && ! wrongColour,
                    separate ? "Secondary text uses its own column" : "The rate shares the primary label frame");
        }
    }
};
SkinPopupMenuValueTests skinPopupMenuValueTests;
}
