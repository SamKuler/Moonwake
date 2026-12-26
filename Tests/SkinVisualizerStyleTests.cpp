#include "fixtures/TestComponentPeer.h"
#include "fixtures/VisualiserTestAudio.h"
#include "skin/SkinRenderCompiler.h"
#include "ui/AudioVisualiserDashboard.h"
#include "ui/AudioVisualiserWindow.h"

namespace
{
juce::Image body (juce::Component& component)
{
    juce::Image image (juce::Image::ARGB, component.getWidth(), component.getHeight(), true, juce::SoftwareImageType());
    juce::Graphics graphics (image);
    component.paint (graphics);
    return image;
}

int changedPixels (const juce::Image& before, const juce::Image& after)
{
    juce::Image::BitmapData first (before, juce::Image::BitmapData::readOnly);
    juce::Image::BitmapData second (after, juce::Image::BitmapData::readOnly);
    int changed = 0;
    for (int y = 0; y < first.height; ++y)
        for (int x = 0; x < first.width; ++x)
            if (first.getPixelColour (x, y) != second.getPixelColour (x, y)) ++changed;
    return changed;
}

template <typename Component>
Component* firstChild (juce::Component& parent)
{
    for (auto* child : parent.getChildren())
        if (auto* component = dynamic_cast<Component*> (child)) return component;
    return nullptr;
}

std::shared_ptr<SkinSession> styled (const CompiledSkin& base, const juce::String& json, SkinValidationReport& report)
{
    const auto document = SkinSchemaValidator::validate (SkinSchemaDocument::tokens,
        juce::JSON::parse (json), "tokens.json", report);
    if (! document) return {};
    auto tokens = SkinTokenStore::compile (*document, &base.tokens, report);
    if (! tokens) return {};
    auto skin = std::make_shared<CompiledSkin> (base);
    skin->tokens = std::move (*tokens);
    auto session = std::make_shared<SkinSession> (skin, false);
    session->animations().setReduceMotionEnabled (true);
    return session;
}

class SkinVisualizerStyleTests final : public juce::UnitTest
{
public:
    SkinVisualizerStyleTests() : UnitTest ("Skin visualizer styles", "skin") {}

    void runTest() override
    {
        beginTest ("Standalone and embedded hosts paint one translucent background each");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (temp.getFile(), report)) { expect (false, report.toText()); return; }
        auto base = std::make_shared<CompiledSkin> (*manager.activeSession()->compiledSkin());
        const auto addStyle = [&] (const juce::String& name, const juce::String& fill, int padding = 10, int gap = 0)
        {
            const bool panel = name.startsWith ("visualizer.");
            auto raw = juce::JSON::parse (R"({
              "apiVersion":1, "target":"visualizer",
              "layers":[{"id":"field","type":"rect","frame":{"anchor":"bounds"}}],
              "controlStyle":{"traceWidth":2,"gridColour":"#606A77",
                "leftColour":"#00FFFF","rightColour":"#FF7733",
                "energyLow":"#171717","energyMid":"#AAAAAA","energyHigh":"#FFFFFF"}
            })");
            if (panel)
            {
                auto* controls = raw["controlStyle"].getDynamicObject();
                controls->setProperty ("padding", padding);
                controls->setProperty ("itemGap", gap);
            }
            else
            {
                raw.getDynamicObject()->setProperty ("target", "surface");
                raw.getDynamicObject()->removeProperty ("controlStyle");
            }
            raw.getProperty ("layers", {})[0].getDynamicObject()->setProperty ("fill", fill);
            const auto document = SkinSchemaValidator::validate (SkinSchemaDocument::render, raw, "render.json", report);
            if (! document) return false;
            const auto program = SkinRenderCompiler::compileProgram (*document, base->tokens, report);
            if (! program) return false;
            auto& entry = base->renderers[name];
            if (panel) entry = base->renderers.at ("visualizer.default");
            entry.renderer = *program;
            return true;
        };
        if (! addStyle ("visualizer.bay", "#FF00FF80") || ! addStyle ("visualizer.raft", "#00FF00FF")
            || ! addStyle ("visualizer.flush", "#000000", 0, 0) || ! addStyle ("visualizer.inset", "#000000", 8, 8)
            || ! addStyle ("visualizer.wide", "#000000", 0, 24)
            || ! addStyle ("surface.tools", "#00FFFF80") || ! addStyle ("surface.clear", "#00000000"))
        {
            expect (false, report.toText());
            return;
        }
        auto& slots = base->renderers.at ("visualizer.bay").slotStyles;
        slots["plot.surface"] = "surface.clear";
        slots["toolbar.surface"] = "surface.tools";
        slots["plot.window"] = "visualizer.raft";
        slots["panel.emptyAction"] = "textButton.listening";
        base->renderers.at ("visualizer.raft").slotStyles["plot.window"] = "visualizer.bay";
        auto& listening = base->layouts.at (SkinLayoutEntry::listening);
        listening.breakpoints.clear();
        SkinLayoutNode node;
        node.nodeType = SkinLayoutNodeType::component;
        node.common.style = "visualizer.bay";
        node.payload = SkinComponentLayout { "visualizer.view", {}, 1 };
        listening.base.nodeType = SkinLayoutNodeType::stack;
        listening.base.common.style = "surface.listeningCanvas";
        listening.base.payload = SkinStackLayout { { node } };

        auto session = styled (*base, R"({"metrics":{
            "visualizer.toolbarHeight":46,"visualizer.toolbarActionSize":40,"visualizer.toolbarGap":7,
            "visualizer.headerHeight":40,"visualizer.bay.headerHeight":52,
            "visualizer.flush.dividerHitWidth":24,"visualizer.inset.dividerHitWidth":24,
            "visualizer.dividerHitWidth":4,"visualizer.emptyActionWidth":205,"visualizer.emptyActionHeight":44,
            "visualizer.raft.windowInset":24}})", report);
        if (! session) { expect (false, report.toText()); return; }
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser);
        TestUiRoot host;
        host.setLookAndFeel (&adapter);
        host.setSize (1000, 600);
        {
            AudioVisualiserToolbar navigation (feed, adapter);
            AudioVisualiserDashboard dashboard (feed, adapter, &navigation);
            for (juce::Component* component : std::initializer_list<juce::Component*> { &navigation, &dashboard })
            {
                component->getProperties().set (JuceSkinAdapter::styleProperty, "visualizer.bay");
                host.addAndMakeVisible (component);
            }
            dashboard.setSize (920, 460);
            navigation.setSize (420, 38);
            for (auto colour : { body (dashboard).getPixelAt (450, 200), body (navigation).getPixelAt (200, 18) })
            {
                expectWithinAbsoluteError (int (colour.getAlpha()), 128, 1);
                expect (colour.getRed() > 250 && colour.getGreen() == 0);
            }
            auto* tools = dashboard.toolbar();
            expect (tools && tools != &navigation && tools->getHeight() == 46);
            const auto embedded = body (*tools).getPixelAt (200, 18);
            expect (embedded.getRed() == 0 && embedded.getGreen() > 250);
            expectWithinAbsoluteError (int (embedded.getAlpha()), 128, 1);
            auto* add = firstChild<juce::TextButton> (dashboard);
            expect (add && add->isVisible() && add->getWidth() == 205 && add->getHeight() == 44
                    && add->getProperties()[JuceSkinAdapter::styleProperty].toString() == "textButton.listening");
            auto* first = firstChild<juce::Button> (*tools);
            expect (first && first->getWidth() == 40);

            dashboard.getProperties().set (JuceSkinAdapter::presentationProperty, "plotsOnly");
            auto* viewport = firstChild<juce::Viewport> (dashboard);
            if (! viewport || ! viewport->getViewedComponent()) { expect (false); return; }
            auto& content = *viewport->getViewedComponent();
            checkSplitTargets (dashboard, content, "visualizer.flush", 0, 0, 24);
            checkSplitTargets (dashboard, content, "visualizer.inset", 8, 8, 24);
            checkSplitTargets (dashboard, content, "visualizer.wide", 0, 24, 8);
            checkSplitTargets (dashboard, content, "visualizer.bay", 10, 0, 8);

            beginTest ("The same header drives actions and hit testing, and theme changes retain a user split");
            const auto split = VisualiserLayoutNode::split (VisualiserSplitAxis::horizontal, { "a" }, { "b" }, 0.57);
            dashboard.setPanels ({ { "a", VisualiserPlot::spectrum, {} }, { "b", VisualiserPlot::waveform, {} } }, split);
            expect (dashboard.toolbar() == &navigation && ! tools->isVisible());
            auto* chart = firstChild<AudioVisualiserComponent> (content);
            auto* divider = firstChild<juce::StretchableLayoutResizerBar> (content);
            if (! chart || ! divider) { expect (false); return; }
            auto* options = firstChild<juce::Button> (*chart);
            expect (options && options->getHeight() == 52 && divider->getWidth() == 8);
            expect (body (*chart).getPixelAt (2, 2).isTransparent());
            dashboard.setSize (1040, 550);
            expect (dashboard.layout() == split);
            expect (options && content.getComponentAt (chart->getPosition().translated (options->getBounds().getCentreX(), 44)) == options);

            beginTest ("A floating host resolves a single plot.window override and lays out its own client inset");
            AudioVisualiserWindow window ({ { "floating", VisualiserPlot::spectrum, {} }, {} }, feed, renderer);
            window.setSize (720, 400);
            window.applySkin (session, {});
            auto* detached = window.getContentComponent();
            expect (detached && detached->getX() == 24 && body (window).getPixelAt (12, 80) == juce::Colours::lime);
            auto* detachedOptions = firstChild<juce::Button> (*detached);
            expect (detachedOptions && detachedOptions->getHeight() == 40);
            slots.erase ("plot.window");
            slots.erase ("toolbar.surface");
            auto legacy = std::make_shared<SkinSession> (base, false);
            window.applySkin (legacy, {});
            expect (detached->getX() == 12 && detachedOptions && detachedOptions->getHeight() == 32);
            session = legacy;
            dashboard.getProperties().remove (JuceSkinAdapter::presentationProperty);
            dashboard.sendLookAndFeelChange();
            expect (dashboard.layout() == split && dashboard.toolbar() == tools && body (*tools).getPixelAt (10, 10).isTransparent());
        }

        beginTest ("Changing the theme ramp recolours both frozen history lanes without replacing the source frame");
        const auto normal = session;
        const auto ramp = styled (*base, R"({"gradients":{"visualizer.bay.energy":{"type":"linear","angle":0,
            "stops":[{"position":0,"color":"#FF00FF"},{"position":0.3,"color":"#FFFF00"},
                     {"position":0.7,"color":"#FF4400"},{"position":1,"color":"#00FF00"}]}}})", report);
        if (! ramp) { expect (false, report.toText()); return; }
        normal->animations().setReduceMotionEnabled (true);
        AudioVisualiserDisplay display (feed);
        VisualiserOptions options;
        options.historySeconds = 5;
        options.separateSpectrogramChannels = true;
        options.separateSpectrumChannels = true;
        options.peakHold = true;
        options.stereo = StereoMode::fan;
        display.setOptions (options);
        AudioVisualiserComponent plot (display, adapter, VisualiserPlot::spectrogram);
        plot.getProperties().set (JuceSkinAdapter::styleProperty, "visualizer.bay");
        host.addAndMakeVisible (plot);
        plot.setSize (820, 440);
        host.addToDesktop (0);
        host.setVisible (true);
        plot.refreshVisibility();
        juce::AudioBuffer<float> pcm (2, 4096);
        for (int sample = 0; sample < pcm.getNumSamples(); ++sample)
        {
            const auto phase = juce::MathConstants<double>::twoPi * sample / 64.0;
            pcm.setSample (0, sample, static_cast<float> (0.6 * std::sin (phase)));
            pcm.setSample (1, sample, static_cast<float> (0.3 * std::sin (phase * 2)));
        }
        for (int i = 0; i < 4; ++i) analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
        const auto frame = VisualiserTestAudio::waitForSamples (analyser, analyser.snapshot().nextInputSample);
        expect (! frame.history.empty() && frame.droppedFrames == 0);
        feed.poll();
        display.setFrozen (true);
        const auto* frozen = &display.snapshot();
        const auto render = [&] (const std::shared_ptr<SkinSession>& replacement)
        {
            session = replacement;
            plot.sendLookAndFeelChange();
            return body (plot);
        };
        const auto original = render (normal);
        const auto themed = render (ramp);
        for (int y : { 100, 300 })
            expect (changedPixels (original.getClippedImage ({ 650, y, 150, 80 }),
                                   themed.getClippedImage ({ 650, y, 150, 80 })) > 200);
        expectEquals (changedPixels (original, render (normal)), 0);
        expect (display.isFrozen() && &display.snapshot() == frozen && display.options() == options);
        for (auto preset : { SignalPalette::inferno, SignalPalette::viridis, SignalPalette::ice })
        {
            options.palettes[0] = preset;
            display.setOptions (options);
            const auto explicitPalette = render (normal);
            expectEquals (changedPixels (explicitPalette, render (ramp)), 0);
            expect (changedPixels (original, explicitPalette) > 0);
        }

        beginTest ("Grid, spectrum, envelope and polar markers change independently of the frozen readings");
        const auto checkStyle = [&] (VisualiserPlot type, const juce::String& json)
        {
            const auto variant = styled (*base, json, report);
            if (! variant) { expect (false, report.toText()); return; }
            plot.setPlot (type);
            const auto geometry = plot.minimumPlotSize();
            const auto before = render (normal);
            const auto after = render (variant);
            expect (changedPixels (before, after) > 100, json);
            expect (plot.minimumPlotSize() == geometry);
            expectEquals (changedPixels (before, render (normal)), 0);
            expect (display.isFrozen() && frozen == &display.snapshot() && display.options() == options);
        };
        checkStyle (VisualiserPlot::spectrum, R"({"metrics":{"visualizer.gridWidth":4}})");
        checkStyle (VisualiserPlot::spectrum, R"({"metrics":{"visualizer.curveFillTop":1}})");
        checkStyle (VisualiserPlot::spectrum, R"({"metrics":{"visualizer.peakDash":0,"visualizer.peakWidth":5}})");
        checkStyle (VisualiserPlot::waveform, R"({"metrics":{"visualizer.envelopeFill":1}})");
        checkStyle (VisualiserPlot::stereo, R"({"colors":{"visualizer.marker":"#FFFF00"},"metrics":{"visualizer.markerRadius":5}})");
        host.setVisible (false);
        host.removeFromDesktop();
        host.setLookAndFeel (nullptr);
    }

private:
    void checkSplitTargets (AudioVisualiserDashboard& dashboard, juce::Component& content,
                            const juce::String& style, int padding, int gap, int hitWidth)
    {
        dashboard.getProperties().set (JuceSkinAdapter::styleProperty, style);
        const auto drag = [&] (juce::Point<int> point, juce::Point<int> delta, juce::Component* expected)
        {
            auto* hit = content.getComponentAt (point);
            expect (hit == expected);
            if (hit != expected) return;
            const auto start = hit->getLocalPoint (&content, point);
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent down (juce::Desktop::getInstance().getMainMouseSource(), start.toFloat(),
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, hit, hit, now, start.toFloat(), now, 1, false);
            hit->mouseDown (down);
            hit->mouseDrag (down.withNewPosition (start + delta));
            hit->mouseUp (down.withNewPosition (start + delta));
        };
        for (auto axis : { VisualiserSplitAxis::horizontal, VisualiserSplitAxis::vertical })
        {
            const bool columns = axis == VisualiserSplitAxis::horizontal;
            beginTest (style + (columns ? " column" : " row") + " dividers preserve header actions and title drags");
            dashboard.setPanels ({ { "a", VisualiserPlot::spectrum, {} }, { "b", VisualiserPlot::waveform, {} } },
                                 VisualiserLayoutNode::split (axis, { "a" }, { "b" }));
            auto* a = dynamic_cast<AudioVisualiserComponent*> (content.findChildWithID ("a"));
            auto* b = dynamic_cast<AudioVisualiserComponent*> (content.findChildWithID ("b"));
            auto* divider = firstChild<juce::StretchableLayoutResizerBar> (content);
            if (! a || ! b || ! divider) { expect (false); return; }
            expectEquals (columns ? b->getX() - a->getRight() : b->getY() - a->getBottom(), gap);
            expectEquals (columns ? divider->getWidth() : divider->getHeight(), std::max (gap, hitWidth));
            expectEquals (columns ? a->getRight() - divider->getX() : a->getBottom() - divider->getY(),
                          std::max (0, hitWidth - gap) / 2);
            for (auto* chart : { a, b })
            {
                int actions = 0;
                for (auto* child : chart->getChildren())
                    if (auto* button = dynamic_cast<juce::Button*> (child); button && button->isVisible())
                    {
                        ++actions;
                        const auto bounds = content.getLocalArea (button, button->getLocalBounds());
                        expect (content.getComponentAt (bounds.getX(), bounds.getY()) == button);
                        expect (content.getComponentAt (bounds.getRight() - 1, bounds.getY()) == button);
                        expect (content.getComponentAt (bounds.getRight() - 1, bounds.getBottom() - 1) == button);
                    }
                expectEquals (actions, 2);
            }
            bool titleDragged = false;
            const juce::ScopedValueSetter<decltype (b->onPanelDrag)> listen (b->onPanelDrag,
                [&] (const auto&) { titleDragged = true; });
            drag (b->getPosition().translated (padding, 0), { 12, 0 }, b);
            expect (titleDragged);
            if (padding > 0 && gap < hitWidth)
                expect (content.getComponentAt (b->getPosition()) == divider);
            const auto bounds = divider->getBounds();
            const auto handle = columns ? juce::Point<int> (bounds.getX(), bounds.getCentreY())
                                        : juce::Point<int> (bounds.getCentreX(), bounds.getY());
            const int before = columns ? a->getWidth() : a->getHeight();
            drag (handle, columns ? juce::Point<int> (12, 0) : juce::Point<int> (0, 12), divider);
            expectEquals (columns ? a->getWidth() : a->getHeight(), before + 12);
        }
    }
};

static SkinVisualizerStyleTests skinVisualizerStyleTests;
}
