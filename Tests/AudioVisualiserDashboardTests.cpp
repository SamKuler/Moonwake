#include "ui/AudioVisualiserDashboard.h"
#include "fixtures/TestComponentPeer.h"
#include "skin/SkinManager.h"

namespace
{
class DashboardTestRoot final : public juce::Component
{
public:
    juce::Colour background;
    void paint (juce::Graphics& graphics) override { graphics.fillAll (background); }
private:
    juce::ComponentPeer* createNewPeer (int flags, void*) override { return new TestComponentPeer (*this, flags); }
};

std::vector<AudioVisualiserComponent*> dashboardPlots (juce::Component& root)
{
    std::vector<AudioVisualiserComponent*> result;
    for (auto* child : root.getChildren())
    {
        if (auto* plot = dynamic_cast<AudioVisualiserComponent*> (child)) result.push_back (plot);
        else
        {
            auto nested = dashboardPlots (*child);
            result.insert (result.end(), nested.begin(), nested.end());
        }
    }
    return result;
}

juce::Button* dashboardButton (juce::Component& root, const juce::String& title)
{
    for (auto* child : root.getChildren())
    {
        if (auto* button = dynamic_cast<juce::Button*> (child); button && button->getTitle() == title) return button;
        if (auto* found = dashboardButton (*child, title)) return found;
    }
    return nullptr;
}

uint64_t imageFingerprint (const juce::Image& image)
{
    uint64_t hash = 1469598103934665603ULL;
    juce::Image::BitmapData data (image, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < data.height; ++y)
        for (int x = 0; x < data.width; ++x) hash = (hash ^ data.getPixelColour (x, y).getARGB()) * 1099511628211ULL;
    return hash;
}

void feedSignal (AudioVisualiser& analyser, AudioVisualiserFeed& feed, double hz)
{
    juce::AudioBuffer<float> pcm (2, 4096);
    for (int block = 0; block < 8; ++block)
    {
        for (int n = 0; n < pcm.getNumSamples(); ++n)
        {
            const auto t = (block * pcm.getNumSamples() + n) / 48000.0;
            pcm.setSample (0, n, static_cast<float> (0.65 * std::sin (juce::MathConstants<double>::twoPi * hz * t)));
            pcm.setSample (1, n, static_cast<float> (0.43 * std::sin (juce::MathConstants<double>::twoPi * hz * t + 0.8)));
        }
        analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
        juce::Thread::sleep (2);
    }
    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
    feed.poll();
}

class AudioVisualiserDashboardTests final : public juce::UnitTest
{
public:
    AudioVisualiserDashboardTests() : UnitTest ("AudioVisualiserDashboard", "skin") {}
    void runTest() override
    {
        beginTest ("Adaptive panel counts use real minima and a stable scrollbar gutter in both appearances");
        const auto temporary = juce::File ("/tmp").getChildFile ("moonwake-dashboard-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { temporary.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        const auto initialised = manager.initialise (temporary, report);
        expect (initialised, report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        bool dark = false;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
        {
            const auto style = target == SkinRenderTarget::visualizer && (name.isEmpty() || name == "default")
                ? juce::String (dark ? "visualizer.studio" : "visualizer.listening") : name;
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser);
        DashboardTestRoot host;
        host.setLookAndFeel (&adapter);
        AudioVisualiserDashboard dashboard (feed, adapter);
        host.addAndMakeVisible (dashboard);
        host.setSize (1240, 800);
        host.addToDesktop (0);
        host.setVisible (true);
        dashboard.setBounds (host.getLocalBounds());
        auto* viewport = [&]() -> juce::Viewport*
        {
            for (auto* child : dashboard.getChildren()) if (auto* view = dynamic_cast<juce::Viewport*> (child)) return view;
            return nullptr;
        }();
        expect (viewport != nullptr);
        if (! viewport) return;
        int notifications = 0;
        dashboard.onPanelsChanged = [&] (const auto&) { ++notifications; };
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
        for (const bool appearance : { false, true })
        {
            dark = appearance;
            host.background = *session->compiledSkin()->tokens.find<juce::Colour> (dark ? "colors.studio.background" : "colors.listening.background");
            host.setSize (size.x, size.y);
            dashboard.setBounds (host.getLocalBounds());
            for (const int count : { 1, 2, 3, 5 })
            {
                std::vector<VisualiserPanelState> panels;
                for (int i = 0; i < count; ++i) panels.push_back (makeVisualiserPanel (visualiserPlots[static_cast<size_t> (i) % visualiserPlots.size()]));
                dashboard.setPanels (panels);
                dashboard.refreshVisibility();
                const auto plots = dashboardPlots (dashboard);
                expectEquals (static_cast<int> (plots.size()), count);
                expectEquals (notifications, 0, "State restoration does not publish a user edit");
                for (size_t i = 0; i < plots.size(); ++i)
                {
                    const auto minimum = plots[i]->minimumPlotSize();
                    expect (plots[i]->getWidth() >= minimum.x && plots[i]->getHeight() >= minimum.y);
                    expect (viewport->getViewedComponent()->getLocalBounds().contains (plots[i]->getBounds()));
                    for (size_t j = 0; j < i; ++j) expect (! plots[i]->getBounds().intersects (plots[j]->getBounds()));
                }
            }
            feedSignal (analyser, feed, 440);
            const auto capture = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_DASHBOARD_CAPTURES", {});
            if (capture.isNotEmpty())
            {
                const juce::File folder (capture);
                expect (folder.createDirectory().wasOk());
                auto stream = folder.getChildFile ("dashboard-" + juce::String (dark ? "dark-" : "light-") + juce::String (size.x) + ".png").createOutputStream();
                expect (stream && stream->setPosition (0) && stream->truncate().wasOk() && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (host.getLocalBounds()), *stream));
            }
        }

        beginTest ("Duplicate panels have stable independent settings, type changes, and copied window requests");
        auto initial = makeVisualiserPanel (VisualiserPlot::spectrogram);
        initial.options.spectrogram = SpectrogramMode::waterfall;
        initial.options.palettes[0] = SignalPalette::inferno;
        initial.options.waterfallCamera = { 0.5f, 0.3f, 1.2f };
        dashboard.setPanels ({ initial });
        dashboard.duplicatePanel (initial.id);
        expectEquals (notifications, 1);
        expectEquals (static_cast<int> (dashboard.panels().size()), 2);
        expect (dashboard.panels()[0].id != dashboard.panels()[1].id);
        expect (dashboard.panels()[0].options == dashboard.panels()[1].options);
        const auto firstId = dashboard.panels()[0].id, secondId = dashboard.panels()[1].id;
        auto plots = dashboardPlots (dashboard);
        auto* first = plots[0];
        const auto point = juce::Point<float> (120, 100);
        const juce::MouseEvent event { juce::Desktop::getInstance().getMainMouseSource(), point, {}, 0, 0, 0, 0, 0,
                                      first, first, juce::Time::getCurrentTime(), point, juce::Time::getCurrentTime(), 1, false };
        juce::MouseWheelDetails wheel;
        wheel.deltaY = 0.5f;
        first->mouseWheelMove (event, wheel);
        expect (dashboard.panels()[0].options.waterfallCamera.zoom > dashboard.panels()[1].options.waterfallCamera.zoom);
        expect (dashboard.panels()[1].options == initial.options, "Editing the original camera leaves its duplicate unchanged");
        VisualiserPanelState requested;
        dashboard.onOpenWindow = [&] (const auto& panel) { requested = panel; };
        first->onOpenWindow();
        expect (requested == dashboard.panels()[0]);
        plots[1]->setPlot (VisualiserPlot::waveform);
        plots[1]->onPlotChanged (VisualiserPlot::waveform);
        expect (dashboard.panels()[0].plot == VisualiserPlot::spectrogram && dashboard.panels()[1].plot == VisualiserPlot::waveform);
        expect (dashboard.panels()[0].id == firstId && dashboard.panels()[1].id == secondId);

        beginTest ("Removing an expanded panel restores reachable grid content and empty state can add again");
        first->onExpand();
        expect (first->isVisible() && ! plots[1]->isVisible());
        expect (first->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
        expect (plots[0]->isVisible() && plots[1]->isVisible());
        first->onExpand();
        dashboard.removePanel (firstId);
        expect (dashboard.panels().size() == 1 && dashboard.panels()[0].id == secondId);
        expect (dashboardPlots (dashboard)[0]->isVisible());
        expect (! dashboard.restoreGrid());
        dashboard.removePanel (secondId);
        expect (dashboard.panels().empty() && feed.visibleConsumers() == 0);
        auto* emptyAdd = dashboardButton (dashboard, "Add analysis panel");
        expect (emptyAdd && emptyAdd->isVisible());
        dashboard.addPanel (VisualiserPlot::stereo);
        expect (dashboard.panels().size() == 1 && dashboardPlots (dashboard)[0]->isVisible());

        beginTest ("Scrolling subscribes visible tiles only and holds the content width across scrollbar changes");
        std::vector<VisualiserPanelState> many;
        for (int i = 0; i < 40; ++i) many.push_back (makeVisualiserPanel (VisualiserPlot::spectrum));
        dashboard.setPanels (many);
        dashboard.refreshVisibility();
        const auto firstWidth = viewport->getViewedComponent()->getWidth();
        expect (viewport->getVerticalScrollBar().isVisible());
        expect (feed.visibleConsumers() > 0 && feed.visibleConsumers() < many.size());
        viewport->setViewPosition (0, viewport->getViewedComponent()->getHeight());
        dashboard.refreshVisibility();
        expect (feed.visibleConsumers() > 0 && feed.visibleConsumers() < many.size());
        const auto tail = dashboardPlots (dashboard).back();
        expect (viewport->getViewArea().intersects (tail->getBounds()));
        many.resize (3);
        dashboard.setPanels (many);
        expect (! viewport->getVerticalScrollBar().isVisible());
        expectEquals (viewport->getViewedComponent()->getWidth(), firstWidth);
        auto traverser = dashboard.createKeyboardFocusTraverser();
        const auto stops = traverser->getAllComponents (&dashboard);
        for (auto* plot : dashboardPlots (dashboard))
            for (auto* child : plot->getChildren())
                if (dynamic_cast<juce::Button*> (child) && child->isVisible()) expect (std::find (stops.begin(), stops.end(), child) != stops.end());

        beginTest ("Single plots render independently frozen and cleared frames from one shared analyser");
        dashboard.setVisible (false);
        dashboard.refreshVisibility();
        AudioVisualiserDisplay left (feed), right (feed);
        AudioVisualiserComponent leftPlot (left, adapter, VisualiserPlot::spectrogram);
        AudioVisualiserComponent rightPlot (right, adapter, VisualiserPlot::spectrogram);
        host.addAndMakeVisible (leftPlot);
        host.addAndMakeVisible (rightPlot);
        leftPlot.setBounds (0, 0, 600, 380);
        rightPlot.setBounds (610, 0, 600, 380);
        leftPlot.refreshVisibility();
        rightPlot.refreshVisibility();
        expectEquals (static_cast<int> (feed.visibleConsumers()), 2);
        feedSignal (analyser, feed, 440);
        expect (! left.history().empty() && ! right.history().empty());
        left.setFrozen (true);
        const auto held = imageFingerprint (leftPlot.createComponentSnapshot (leftPlot.getLocalBounds()));
        const auto previousRight = imageFingerprint (rightPlot.createComponentSnapshot (rightPlot.getLocalBounds()));
        feedSignal (analyser, feed, 7000);
        expect (imageFingerprint (leftPlot.createComponentSnapshot (leftPlot.getLocalBounds())) == held);
        expect (imageFingerprint (rightPlot.createComponentSnapshot (rightPlot.getLocalBounds())) != previousRight);
        left.clear();
        expect (left.history().empty() && ! right.history().empty());
        expect (imageFingerprint (leftPlot.createComponentSnapshot (leftPlot.getLocalBounds())) != held);
        expect (imageFingerprint (rightPlot.createComponentSnapshot (rightPlot.getLocalBounds())) != previousRight);
        beginTest ("Page freeze and clear share one capture and preserve other display states");
        dashboard.setPanels (defaultVisualiserPanels());
        dashboard.setVisible (true);
        dashboard.refreshVisibility();
        struct CaptureCounter : AudioVisualiserFeed::Consumer
        {
            int count = 0;
            void feedChanged() override { ++count; }
        } counter;
        feed.addConsumer (counter);
        auto* freezePage = dashboardButton (*dashboard.toolbar(), "Freeze all panels on this page");
        auto* clearPage = dashboardButton (*dashboard.toolbar(), "Clear all panels on this page");
        expect (freezePage && clearPage);
        if (freezePage && clearPage)
        {
            freezePage->onClick();
            expectEquals (counter.count, 1);
            expect (freezePage->getToggleState());
            expect (left.isFrozen() && ! right.isFrozen());
            const auto externalHistory = right.history().size();
            clearPage->onClick();
            expectEquals (counter.count, 2);
            expectEquals (static_cast<int> (right.history().size()), static_cast<int> (externalHistory));
            freezePage->onClick();
            expectEquals (counter.count, 3);
            expect (! freezePage->getToggleState() && left.isFrozen() && ! right.isFrozen());
        }
        feed.removeConsumer (counter);
        dashboard.setVisible (false);
        dashboard.refreshVisibility();
        leftPlot.setVisible (false);
        leftPlot.refreshVisibility();
        expectEquals (static_cast<int> (feed.visibleConsumers()), 1);
        rightPlot.setVisible (false);
        rightPlot.refreshVisibility();
        expectEquals (static_cast<int> (feed.visibleConsumers()), 0);
        beginTest ("Text-only third-party toolbar fits the public minimum and keeps every action reachable");
        auto textSkin = std::make_shared<CompiledSkin> (*session->compiledSkin());
        auto& textTools = textSkin->renderers.at ("visualizer.default");
        textTools.slotStyles.erase ("toolbar.actionIcon");
        textTools.slotStyles.erase ("toolbar.window");
        auto textSession = std::make_shared<SkinSession> (textSkin, false);
        JuceSkinAdapter textAdapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
        {
            return JuceSkinAdapter::RuntimeBinding { textSkin->resolveStyle (target, name), &textSession->animations(),
                textSession.get(), false, textSession.get() };
        }, renderer);
        AudioVisualiserToolbar textToolbar (feed, textAdapter);
        textToolbar.setLookAndFeel (&textAdapter);
        textToolbar.setPanelActions ([] (auto) {}, [] {}, [] {}, [] { return false; });
        textToolbar.setWindowAction ("Open window", "Open an analysis window", "openWindow", [] {});
        host.addAndMakeVisible (textToolbar);
        textToolbar.setBounds (0, 0, 350, 32);
        for (const int gap : { 8, 24 })
        for (const int rate : { 48000, 192000 })
        {
            textTools.renderer.controlStyle->properties.at ("itemGap").value = SkinCompiledRenderValue (static_cast<double> (gap));
            analyser.prepare (rate, juce::AudioChannelSet::create5point1());
            feed.poll();
            textToolbar.refresh();
            textToolbar.resized();
            std::vector<juce::Rectangle<int>> regions;
            for (auto* child : textToolbar.getChildren())
            {
                if (! child->isVisible()) continue;
                const auto bounds = child->getBounds();
                expect (textToolbar.getLocalBounds().contains (bounds) && bounds.getWidth() >= 32 && bounds.getHeight() == 32);
                for (const auto& region : regions) expect (! region.intersects (bounds));
                regions.push_back (bounds);
                juce::String value;
                auto type = SkinRenderTarget::label;
                if (auto* button = dynamic_cast<juce::Button*> (child))
                {
                    value = button->getButtonText();
                    type = dynamic_cast<juce::ToggleButton*> (button) ? SkinRenderTarget::toggleButton : SkinRenderTarget::textButton;
                }
                else if (auto* label = dynamic_cast<juce::Label*> (child)) value = label->getText();
                SkinRenderContext context;
                context.bounds = context.contentBounds = child->getLocalBounds().toFloat();
                context.primaryText = value;
                if (const auto resolved = textAdapter.textStyleFor (*child, type, context))
                    expect (juce::GlyphArrangement::getStringWidth (resolved->font, value) <= resolved->bounds.getWidth(), value);
            }
            for (const auto* title : { "Add analysis panel", "Freeze all panels on this page", "Clear all panels on this page" })
            {
                auto* action = dashboardButton (textToolbar, title);
                expect (action && action->isVisible() && action->isEnabled());
            }
        }
        beginTest ("Restore disables real dashboard editing paths in external and local toolbar presentations");
        textToolbar.setVisible (false);
        analyser.prepare (48000, juce::AudioChannelSet::quadraphonic());
        feed.poll();
        for (const bool external : { false, true })
        {
            AudioVisualiserToolbar navigation (feed, adapter);
            AudioVisualiserDashboard restoringPage (feed, adapter, &navigation);
            auto* local = restoringPage.toolbar();
            host.addAndMakeVisible (navigation);
            host.addAndMakeVisible (restoringPage);
            navigation.setBounds (0, 0, 800, 32);
            navigation.setVisible (external);
            if (external) restoringPage.getProperties().set (JuceSkinAdapter::presentationProperty, "plotsOnly");
            restoringPage.setBounds (0, 40, 1000, 700);
            auto waterfall = makeVisualiserPanel (VisualiserPlot::spectrogram);
            waterfall.options.spectrogram = SpectrogramMode::waterfall;
            restoringPage.setPanels ({ waterfall, makeVisualiserPanel (VisualiserPlot::stereo) });
            restoringPage.refreshVisibility();
            int edits = 0, windowRequests = 0;
            restoringPage.onPanelsChanged = [&] (const auto&) { ++edits; };
            restoringPage.setWindowAction ("Open fixture", "Open fixture", "openWindow", [&] { ++windowRequests; });
            auto* plot = dashboardPlots (restoringPage).front();
            auto* expand = dashboardButton (*plot, "Expand Spectrogram");
            expect (expand != nullptr);
            if (! expand) return;
            expand->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expect (! dashboardPlots (restoringPage)[1]->isVisible());
            const auto mouse = [plot] (juce::Point<float> point, juce::ModifierKeys mods = {})
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent { juce::Desktop::getInstance().getMainMouseSource(), point, mods,
                    0, 0, 0, 0, 0, plot, plot, now, { 120, 100 }, now, 1, false };
            };
            const auto down = mouse ({ 120, 100 }, juce::ModifierKeys::leftButtonModifier);
            plot->mouseDown (down);
            const auto duplicate = plot->onDuplicate, remove = plot->onRemove;
            std::vector<std::function<void()>> queuedWindowActions;
            for (auto* tools : { local, &navigation })
                queuedWindowActions.push_back (dashboardButton (*tools, "Open fixture")->onClick);
            const auto initial = restoringPage.panels();
            restoringPage.setEditingEnabled (false);
            juce::MouseWheelDetails wheel;
            wheel.deltaY = 0.5f;
            plot->mouseWheelMove (mouse ({ 140, 120 }), wheel);
            expect (restoringPage.panels() == initial, "A disabled plot rejects wheel edits");
            // Stop at a broken editing boundary before exercising a popup entry point.
            if (restoringPage.panels() != initial) return;
            plot->mouseDrag (mouse ({ 180, 140 }, juce::ModifierKeys::leftButtonModifier));
            expect (restoringPage.panels() == initial, "Disabling cancels a camera drag already in progress");
            for (auto* tools : { local, &navigation })
            {
                for (auto* child : tools->getChildren())
                {
                    if (auto* button = dynamic_cast<juce::Button*> (child)) button->triggerClick();
                }
            }
            expand->triggerClick();
            auto* options = dashboardButton (*plot, "Spectrogram options");
            expect (options != nullptr);
            if (options) options->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expect (juce::Component::getCurrentlyModalComponent() == nullptr, "Disabled actions leave popup menus closed");
            expect (windowRequests == 0 && edits == 0 && restoringPage.panels() == initial);
            expect (! plot->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (! restoringPage.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (! dashboardPlots (restoringPage)[1]->isVisible(), "Disabled keyboard input preserves the expanded plot");
            plot->mouseDown (mouse ({ 140, 120 }, juce::ModifierKeys::rightButtonModifier));
            expect (juce::Component::getCurrentlyModalComponent() == nullptr, "Disabled context clicks leave the menu closed");
            duplicate();
            remove();
            for (const auto& action : queuedWindowActions) action();
            restoringPage.addPanel (VisualiserPlot::waveform);
            expect (windowRequests == 0 && edits == 0 && restoringPage.panels() == initial,
                    "Commands captured before restore are rejected while editing is disabled");

            auto restored = initial;
            restored.front().options.waterfallCamera.zoom = 1.4f;
            restored.push_back (makeVisualiserPanel (VisualiserPlot::waveform));
            restoringPage.setPanels (restored);
            expect (restoringPage.panels() == restored && edits == 0, "State restoration remains available without a user edit notification");
            restoringPage.setEditingEnabled (true);
            plot->mouseWheelMove (mouse ({ 140, 120 }), wheel);
            expect (edits == 1 && restoringPage.panels().front().options.waterfallCamera.zoom > 1.4f);
            expect (plot->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (dashboardPlots (restoringPage)[1]->isVisible());
            for (auto* tools : { local, &navigation }) dashboardButton (*tools, "Open fixture")->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expectEquals (windowRequests, 2);
            duplicate();
            expectEquals (static_cast<int> (restoringPage.panels().size()), static_cast<int> (restored.size()) + 1);
            remove();
            expect (std::none_of (restoringPage.panels().begin(), restoringPage.panels().end(),
                [&] (const auto& panel) { return panel.id == waterfall.id; }));
            restoringPage.addPanel (VisualiserPlot::spectrum);
            expect (restoringPage.panels().back().plot == VisualiserPlot::spectrum);
        }
        textToolbar.setLookAndFeel (nullptr);
        host.removeFromDesktop();
        host.setLookAndFeel (nullptr);
    }
};
static AudioVisualiserDashboardTests audioVisualiserDashboardTests;

class VisualiserHistoryLayoutTests final : public juce::UnitTest
{
public:
    VisualiserHistoryLayoutTests() : UnitTest ("Visualiser history layout", "skin") {}
    void runTest() override
    {
        beginTest ("Ultrawide resizing and temporary peer invisibility retain live spectrum and spectrogram history");
        juce::TemporaryFile temporary;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temporary.getFile(), report), report.toText());
        const auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, name),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        for (auto plot : { VisualiserPlot::spectrogram, VisualiserPlot::spectrum })
        {
            AudioVisualiser analyser;
            analyser.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (analyser);
            AudioVisualiserDisplay live (feed), held (feed);
            auto options = live.options(); options.peakHold = true;
            live.setOptions (options); held.setOptions (options);
            TestUiRoot root;
            root.setLookAndFeel (&adapter);
            AudioVisualiserComponent livePlot (live, adapter, plot), heldPlot (held, adapter, plot);
            root.addAndMakeVisible (livePlot); root.addAndMakeVisible (heldPlot);
            root.setSize (1240, 800);
            livePlot.setBounds (root.getLocalBounds()); heldPlot.setBounds (root.getLocalBounds());
            root.addToDesktop (0); root.setVisible (true);
            livePlot.refreshVisibility(); heldPlot.refreshVisibility();
            feedSignal (analyser, feed, 750);
            held.setFrozen (true);
            const auto* frozenFrame = &held.snapshot();
            const auto historySize = live.history().size();
            expect (historySize > 0 && *std::max_element (live.peakSpectrum().begin(), live.peakSpectrum().end()) > 0.01f);
            struct Size { int width, height; float scale; };
            for (const auto size : { Size { 3440, 1440, 1.f }, Size { 1720, 720, 2.f },
                                    Size { 5120, 1440, 1.f }, Size { 2560, 720, 2.f }, Size { 2293, 960, 1.5f } })
            {
                root.getPeer()->setVisible (false);
                livePlot.refreshVisibility(); heldPlot.refreshVisibility();
                expect (analyser.beginBlock() == 0);
                root.setSize (0, 0);
                livePlot.setBounds (root.getLocalBounds()); heldPlot.setBounds (root.getLocalBounds());
                root.setSize (size.width, size.height);
                livePlot.setBounds (root.getLocalBounds()); heldPlot.setBounds (root.getLocalBounds());
                root.getPeer()->setVisible (true);
                livePlot.refreshVisibility(); heldPlot.refreshVisibility();
                expect (analyser.beginBlock() != 0);
                expectEquals (live.history().size(), historySize);
                expect (&held.snapshot() == frozenFrame && held.isFrozen() && live.options() == options);
                const auto liveImage = livePlot.createComponentSnapshot (livePlot.getLocalBounds(), true, size.scale);
                const auto heldImage = heldPlot.createComponentSnapshot (heldPlot.getLocalBounds(), true, size.scale);
                expectEquals (imageFingerprint (liveImage), imageFingerprint (heldImage),
                              "Restored live charts retain the same measured signal at each physical pixel scale");
            }
            live.clear();
            expect (live.history().empty() && ! held.history().empty());
            expect (imageFingerprint (livePlot.createComponentSnapshot (livePlot.getLocalBounds()))
                != imageFingerprint (heldPlot.createComponentSnapshot (heldPlot.getLocalBounds())));
            root.removeFromDesktop(); root.setLookAndFeel (nullptr);
        }
    }
} visualiserHistoryLayoutTests;
}
