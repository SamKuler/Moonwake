#include "skin/PlayerComponentCatalog.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinRenderer.h"

namespace
{
class NavigationAlignmentTests final : public juce::UnitTest
{
public:
    NavigationAlignmentTests() : UnitTest ("Navigation alignment", "skin") {}
    void runTest() override
    {
        SkinValidationReport report;
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-navigation-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto resources = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Resources/Skins");
        const auto base = SkinPackage::captureSnapshot (resources.getChildFile ("Foundation"), root.getChildFile ("foundation"), report);
        const auto foundation = base ? SkinCompiler::compile (*base, {}, report) : nullptr;
        const auto package = SkinPackage::captureSnapshot (resources.getChildFile ("Default"), root.getChildFile ("default"), report);
        const auto skin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        beginTest ("The built-in navigation skin compiles");
        expect (skin != nullptr, report.toText());
        if (! skin) return;

        beginTest ("Returns share the page heading and precede the header actions");
        for (const auto entry : { SkinLayoutEntry::online, SkinLayoutEntry::collection })
            for (const auto workspace : { WorkspaceMode::listening, WorkspaceMode::studio })
                for (bool dark : { false, true })
                    for (int width : { 1040, 1240 })
                        for (int input : { 0, 1, 2 })
                        {
                            SkinLayoutState state;
                            state.navigationCanGoBack = true;
                            state.darkAppearance = dark;
                            state.liveInput = input > 0;
                            state.systemAudio = state.systemMediaAvailable = input == 2;
                            SkinValidationReport geometry;
                            const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry),
                                { 0, 0, static_cast<float> (width), width == 1040 ? 700.f : 800.f },
                                1, geometry, workspace, skin.get(), state);
                            expect (layout.has_value(), geometry.toText());
                            if (! layout) continue;
                            const auto* back = layout->component ("library.back");
                            const auto* title = layout->component (entry == SkinLayoutEntry::online ? "library.online.toolbar" : "library.breadcrumb");
                            const auto* fullscreen = layout->component ("player.fullscreen");
                            expect (back && title && fullscreen);
                            if (! back || ! title || ! fullscreen) continue;
                            expectWithinAbsoluteError (back->bounds.getCentreY(), title->bounds.getCentreY(), 0.5f,
                                                       skinLayoutEntryName (entry) + " return and title share a baseline");
                            expect (back->bounds.getRight() <= title->bounds.getX());
                            expect (back->focusOrder < fullscreen->focusOrder, "Return is first in the header keyboard order");
                            if (entry == SkinLayoutEntry::online)
                            {
                                const auto* panel = layout->component ("library.online.panel");
                                expect (panel != nullptr && title->bounds.getRight() <= fullscreen->bounds.getX());
                                if (panel) expect (panel->bounds.getY() - back->bounds.getBottom() <= 48.f,
                                                   "Online content follows the header without a separate return row");
                            }
                        }

        beginTest ("Primary header actions stay centred and inside their hit targets across player pages");
        for (auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::studio, SkinLayoutEntry::effects,
                            SkinLayoutEntry::settings, SkinLayoutEntry::library, SkinLayoutEntry::collection,
                            SkinLayoutEntry::online, SkinLayoutEntry::immersive })
            for (auto view : { ListeningView::deck, ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer })
            {
                if (entry != SkinLayoutEntry::listening && entry != SkinLayoutEntry::immersive && view != ListeningView::deck) continue;
                for (bool dark : { false, true })
                    for (int width : { 1040, 1240 })
                        for (int input : { 0, 1, 2 })
                        {
                            SkinLayoutState state;
                            state.listeningView = view;
                            state.darkAppearance = dark;
                            state.liveInput = input > 0;
                            state.systemAudio = state.systemMediaAvailable = input == 2;
                            const juce::Rectangle<float> bounds { 0, 0, static_cast<float> (width), width == 1040 ? 700.f : 800.f };
                            SkinValidationReport geometry;
                            const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry), bounds,
                                1, geometry, entry == SkinLayoutEntry::studio ? WorkspaceMode::studio : WorkspaceMode::listening,
                                skin.get(), state);
                            expect (layout.has_value(), geometry.toText());
                            if (! layout) continue;
                            const auto* headerAction = layout->component ("player.fullscreen");
                            expect (headerAction != nullptr);
                            if (! headerAction) continue;
                            const auto* notice = layout->component ("app.status");
                            expect (notice != nullptr);
                            if (notice != nullptr)
                            {
                                expect (notice->bounds.getY() >= headerAction->bounds.getBottom()
                                     && notice->bounds.getY() < bounds.getHeight() / 4,
                                        "Notifications appear below the top controls");
                                expect (bounds.contains (notice->bounds) && notice->bounds.getWidth() < bounds.getWidth() / 2,
                                        "Notifications occupy a compact area within the window");
                                const auto* actions = layout->component ("app.statusActions");
                                expect (actions && notice->bounds.contains (actions->bounds),
                                        "Notification actions belong inside the notice, clear of the toolbar behind it");
                                if (actions)
                                    expectWithinAbsoluteError (actions->bounds.getCentreY(), notice->bounds.getCentreY(), .01f);
                            }
                            const auto* mini = layout->component ("player.mini");
                            const auto* appearance = layout->component ("player.appearance");
                            expect (mini != nullptr && appearance != nullptr);
                            if (mini && appearance)
                            {
                                for (const auto* action : { headerAction, mini, appearance })
                                {
                                    expectWithinAbsoluteError (action->bounds.getWidth(), 32.0f, 0.01f);
                                    expectWithinAbsoluteError (action->bounds.getHeight(), 32.0f, 0.01f);
                                }
                                expectWithinAbsoluteError (mini->bounds.getX() - headerAction->bounds.getRight(), 8.0f, 0.01f);
                                expectWithinAbsoluteError (appearance->bounds.getX() - mini->bounds.getRight(), 8.0f, 0.01f);
                            }
                            if (const auto* add = layout->component ("library.add");
                                add && juce::approximatelyEqual (add->bounds.getCentreY(), headerAction->bounds.getCentreY()))
                                expectWithinAbsoluteError (headerAction->bounds.getCentreX() - add->bounds.getCentreX(), 40.0f, 0.01f);
                            if (const auto* create = layout->component ("library.newPlaylist"))
                            {
                                expectWithinAbsoluteError (create->bounds.getWidth(), 32.0f, 0.01f);
                                expectWithinAbsoluteError (create->bounds.getHeight(), 32.0f, 0.01f);
                            }
                            for (const auto* id : { "player.fullscreen", "player.mini", "player.appearance", "library.back", "effects.close" })
                                if (const auto* action = layout->component (id))
                                {
                                    expect (bounds.contains (action->bounds) && action->clipBounds.contains (action->bounds), id);
                                    expect (action->bounds.getWidth() >= 28 && action->bounds.getHeight() >= 28, id);
                                    expectWithinAbsoluteError (action->bounds.getCentreY(), headerAction->bounds.getCentreY(), 0.5f,
                                                               juce::String (id) + " stays on the shared header centre");
                                }
                        }
            }

        beginTest ("Mini-player menu and restore actions stay aligned and reachable");
        for (bool expanded : { false, true })
            for (bool dark : { false, true })
                for (int input : { 0, 1, 2 })
                {
                    SkinLayoutState state;
                    state.miniExpanded = expanded;
                    state.darkAppearance = dark;
                    state.liveInput = input > 0;
                    state.systemAudio = state.systemMediaAvailable = input == 2;
                    const juce::Rectangle<float> bounds { 0, 0, 480, expanded ? 560.f : 200.f };
                    SkinValidationReport geometry;
                    const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::mini), bounds,
                        1, geometry, WorkspaceMode::listening, skin.get(), state);
                    expect (layout.has_value(), geometry.toText());
                    if (! layout) continue;
                    const auto* options = layout->component ("player.mini.options");
                    const auto* restore = layout->component ("player.restore");
                    expect (options && restore);
                    if (! options || ! restore) continue;
                    for (const auto* action : { options, restore })
                    {
                        expect (bounds.contains (action->bounds) && action->clipBounds.contains (action->bounds));
                        expect (action->bounds.getWidth() >= 28 && action->bounds.getHeight() >= 28);
                    }
                    expectWithinAbsoluteError (options->bounds.getCentreY(), restore->bounds.getCentreY(), 0.5f);
                    expect (! options->bounds.intersects (restore->bounds));
                }

        beginTest ("Arrow and menu glyph geometry stays centred in normal, focused and disabled states");
        SkinRenderer renderer;
        struct Sink final : SkinRuntimeFaultSink
        {
            bool fault = false;
            void reportRenderFault (const SkinDiagnostic&, SkinRenderStatus status) override { fault |= status != SkinRenderStatus::ok; }
        } sink;
        const auto collectGlyphs = [] (const juce::Image& image)
        {
            juce::Rectangle<int> pixels;
            std::vector<juce::Rectangle<int>> glyphs;
            bool occupied = false;
            for (int x = 0; x < image.getWidth(); ++x)
            {
                juce::Rectangle<int> column;
                for (int y = 0; y < image.getHeight(); ++y)
                    if (image.getPixelAt (x, y).getAlpha() > 8) column = column.getUnion ({ x, y, 1, 1 });
                if (column.isEmpty()) { occupied = false; continue; }
                pixels = pixels.getUnion (column);
                if (! occupied) glyphs.emplace_back();
                glyphs.back() = glyphs.back().getUnion (column);
                occupied = true;
            }
            return std::pair { pixels, glyphs };
        };
        const auto expectCircularMoreDots = [this] (const std::vector<juce::Rectangle<int>>& glyphs,
                                                    const juce::String& label)
        {
            expectEquals (static_cast<int> (glyphs.size()), 3, label);
            for (const auto& glyph : glyphs)
                expect (std::abs (glyph.getWidth() - glyph.getHeight()) <= 1, label + " uses circular dots");
        };
        const auto morePathData = PlayerComponentCatalog::fallbackIconPathData ("more");
        const auto morePath = PlayerComponentCatalog::fallbackIconPath ("more");
        expect (morePath != nullptr && morePathData.isNotEmpty());
        struct ButtonCase { const char* suffix; juce::String glyph; };
        for (const auto* theme : { "listening", "studio" })
            for (const auto& [suffix, glyph] : { ButtonCase { "TaskIcon", "back" }, ButtonCase { "TaskIcon", "forward" },
                                                ButtonCase { "RoomBack", {} }, ButtonCase { "AmbientBack", {} },
                                                ButtonCase { "ActionMore", "more" }, ButtonCase { "ActionPreset", "more" },
                                                ButtonCase { "TaskIcon", "more" } })
                for (int state : { 0, 1, 2 })
                {
                    const auto name = "textButton." + juce::String (theme) + suffix;
                    const auto* style = skin->resolveStyle (SkinRenderTarget::textButton, name);
                    expect (style != nullptr, name);
                    if (! style) continue;
                    auto definition = style->renderer;
                    std::erase_if (definition.baseLayers, [] (const auto& layer) { return layer.primitive != SkinPrimitive::path; });
                    juce::Image image (juce::Image::ARGB, 128, 64, true, juce::SoftwareImageType());
                    juce::Graphics graphics (image);
                    graphics.addTransform (juce::AffineTransform::scale (2));
                    SkinRenderContext context;
                    const bool isCenteredIcon = glyph.isNotEmpty();
                    context.bounds = context.contentBounds = { 0, 0, isCenteredIcon ? 32.f : 64.f, 32 };
                    context.scaleFactor = 2;
                    context.state.enabled = state != 2;
                    context.state.focused = state == 1;
                    if (isCenteredIcon)
                    {
                        context.iconName = glyph;
                        context.iconPathData = PlayerComponentCatalog::fallbackIconPathData (glyph);
                        context.iconPath = PlayerComponentCatalog::fallbackIconPath (glyph);
                    }
                    renderer.setAssetCache (style->assets);
                    renderer.draw (graphics, definition, context, false, sink);
                    const auto [pixels, glyphs] = collectGlyphs (image);
                    expect (! pixels.isEmpty(), name);
                    expectWithinAbsoluteError (pixels.getCentreY(), 32, 1, name + " vertical centre");
                    const auto expectedX = isCenteredIcon ? 32 : 20;
                    expectWithinAbsoluteError (pixels.getCentreX(), expectedX, 1, name + " horizontal centre");
                    if (glyph == "more")
                        expectCircularMoreDots (glyphs, name);
                }
        struct IconSurfaceCase
        {
            const CompiledSkin* pack = nullptr;
            juce::String styleName;
            juce::Rectangle<float> bounds;
        };
        for (const auto& iconCase : {
                 IconSurfaceCase { skin.get(), "surface.listeningIcon", { 8.f, 8.f, 16.f, 16.f } },
                 IconSurfaceCase { skin.get(), "surface.studioIcon", { 8.f, 8.f, 16.f, 16.f } },
                 IconSurfaceCase { foundation.get(), "surface.icon", { 6.f, 6.f, 20.f, 20.f } }
             })
        {
            const auto* style = iconCase.pack->resolveStyle (SkinRenderTarget::surface, iconCase.styleName);
            expect (style != nullptr, iconCase.styleName);
            if (! style) continue;
            juce::Image image (juce::Image::ARGB, 64, 64, true, juce::SoftwareImageType());
            juce::Graphics graphics (image);
            graphics.addTransform (juce::AffineTransform::scale (2));
            SkinRenderContext context;
            context.bounds = context.contentBounds = iconCase.bounds;
            context.scaleFactor = 2;
            context.iconName = "more";
            context.iconPathData = morePathData;
            context.iconPath = morePath;
            renderer.setAssetCache (style->assets);
            renderer.draw (graphics, style->renderer, context, false, sink);
            const auto [pixels, glyphs] = collectGlyphs (image);
            expect (! pixels.isEmpty(), iconCase.styleName);
            expectWithinAbsoluteError (pixels.getCentreX(), 32, 1, iconCase.styleName + " horizontal centre");
            expectWithinAbsoluteError (pixels.getCentreY(), 32, 1, iconCase.styleName + " vertical centre");
            expectCircularMoreDots (glyphs, iconCase.styleName);
        }
        beginTest ("Section links centre their captions inside the full button");
        for (const auto* theme : { "onlineCatalog.listening", "onlineCatalog.studio" })
        {
            const auto* link = skin->resolveSlotStyle (skin->renderers.at (theme), "section.link", SkinRenderTarget::textButton);
            expect (link != nullptr);
            if (! link) continue;
            auto label = link->renderer;
            std::erase_if (label.baseLayers, [] (const auto& layer) { return layer.primitive != SkinPrimitive::text; });
            renderer.setAssetCache (link->assets);
            for (const auto* caption : { "View history", "Open library", "Clear all" })
            {
                juce::Image image (juce::Image::ARGB, 224, 64, true, juce::SoftwareImageType());
                juce::Graphics graphics (image);
                graphics.addTransform (juce::AffineTransform::scale (2));
                SkinRenderContext context;
                context.bounds = context.contentBounds = { 0, 0, 112, 32 };
                context.scaleFactor = 2;
                context.primaryText = caption;
                context.state.hover = true;
                renderer.draw (graphics, label, context, false, sink);
                const auto ink = collectGlyphs (image).first;
                expectWithinAbsoluteError (ink.getCentreX(), image.getWidth() / 2, 2, juce::String (theme) + " " + caption);
            }
        }
        expect (! sink.fault);
    }
};
static NavigationAlignmentTests navigationAlignmentTests;
}
