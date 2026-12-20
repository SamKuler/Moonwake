#include "ui/AudioVisualiserDashboard.h"
#include "ui/AudioVisualiserWindow.h"
#include "ui/SkinInputScope.h"
#include "ui/SkinLayoutHost.h"
#include "fixtures/SkinTestControl.h"
#include "fixtures/TestComponentPeer.h"
#include "skin/SkinManager.h"
#include "state/VisualiserPreferences.h"

namespace
{
class DashboardTestRoot final : public juce::Component
{
public:
    juce::Colour background;
    void paint (juce::Graphics& graphics) override { graphics.fillAll (background); }
private:
    juce::ComponentPeer* createNewPeer (const juce::DesktopWindowOptions& options) override { return new TestComponentPeer (*this, options); }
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

class VisualiserDashboardLifetimeTests final : public juce::UnitTest
{
public:
    VisualiserDashboardLifetimeTests() : UnitTest ("Visualiser dashboard lifetime", "skin") {}
    void runTest() override
    {
        beginTest ("Closing the dashboard releases navigation actions without querying the retired layout");
        int layoutQueries = 0, windowRequests = 0;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            if (target == SkinRenderTarget::visualizer && style == "default") ++layoutQueries;
            return JuceSkinAdapter::RuntimeBinding {};
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser);
        juce::Component host;
        AudioVisualiserToolbar navigation (feed, adapter);
        host.addAndMakeVisible (navigation);
        navigation.setSize (800, 32);
        {
            AudioVisualiserDashboard page (feed, adapter, &navigation);
            host.addAndMakeVisible (page);
            page.setSize (800, 500);
            page.setWindowAction ("Manage windows", "Manage analysis windows", "openWindow", [&] { ++windowRequests; });
            auto* window = dashboardButton (navigation, "Manage windows");
            expect (window != nullptr);
            if (! window) return;
            window->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expectEquals (windowRequests, 1);
            expect (layoutQueries > 0);
            window->triggerClick();
            layoutQueries = 0;
        }
        expectEquals (layoutQueries, 0);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        expectEquals (windowRequests, 1);
    }
};
static VisualiserDashboardLifetimeTests visualiserDashboardLifetimeTests;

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
        AudioVisualiser analyser, input;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        input.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser, &input);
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
                for (int i = 0; i < count; ++i)
                {
                    auto panel = makeVisualiserPanel (visualiserPlots[static_cast<size_t> (i) % visualiserPlots.size()]);
                    panel.options.historySeconds = panel.options.overviewSeconds = 30;
                    panels.push_back (std::move (panel));
                }
                dashboard.setPanels (panels);
                dashboard.refreshVisibility();
                const auto plots = dashboardPlots (dashboard);
                expectEquals (static_cast<int> (plots.size()), count);
                expectEquals (notifications, 0, "State restoration does not publish a user edit");
                if (! plots.empty())
                {
                    const auto image = plots.front()->createComponentSnapshot (plots.front()->getLocalBounds());
                    const int x = image.getWidth() / 2;
                    expect (image.getPixelAt (x, 0) == image.getPixelAt (x, 2), "Idle plot surfaces have no persistent top rule");
                }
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
            const auto save = [&] (const juce::String& suffix)
            {
                if (capture.isEmpty()) return;
                const juce::File folder (capture);
                expect (folder.createDirectory().wasOk());
                auto stream = folder.getChildFile ("dashboard-" + juce::String (dark ? "dark-" : "light-") + juce::String (size.x) + suffix + ".png").createOutputStream();
                expect (stream && stream->setPosition (0) && stream->truncate().wasOk() && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (host.getLocalBounds()), *stream));
            };
            save ({});
            auto* tap = dashboardButton (*dashboard.toolbar(), "Visualizer source (Output)");
            expect (tap && tap->isShowing() && tap->getWidth() >= 32);
            if (tap)
            {
                const auto bounds = tap->getBounds();
                for (auto* sibling : dashboard.toolbar()->getChildren())
                    if (sibling != tap && sibling->isVisible()) expect (! bounds.intersects (sibling->getBounds()));
                const auto panels = dashboard.panels();
                tap->onClick();
                expect (input.beginBlock() != 0 && analyser.beginBlock() == 0);
                feedSignal (input, feed, 1800);
                expect (! feed.snapshot (VisualiserTap::input).history.empty() && tap->getBounds() == bounds);
                save ("-input");
                tap->onClick();
                expect (input.beginBlock() == 0 && analyser.beginBlock() != 0);
                expect (dashboard.panels() == panels);
                expectEquals (notifications, 2, "One persisted edit per page action");
                notifications = 0;
                if (capture.isNotEmpty())
                {
                    auto inputPlot = makeVisualiserPanel (VisualiserPlot::spectrum);
                    inputPlot.options.tap = VisualiserTap::input;
                    dashboard.setPanels ({ inputPlot, makeVisualiserPanel (VisualiserPlot::spectrum) });
                    feedSignal (input, feed, 1800);
                    feedSignal (analyser, feed, 440);
                    save ("-mixed");
                    dashboard.setPanels (panels);
                }
            }
        }

        beginTest ("A mixed page and a detached display retain independent sources");
        {
            auto before = makeVisualiserPanel (VisualiserPlot::spectrum);
            auto after = makeVisualiserPanel (VisualiserPlot::waveform);
            before.options.tap = VisualiserTap::input;
            dashboard.setPanels ({ before, after });
            AudioVisualiserDisplay detached (feed);
            auto* mixed = dashboardButton (*dashboard.toolbar(), "Visualizer source (Mixed)");
            expect (mixed && mixed->isShowing());
            expect (dashboard.panels()[0].options.tap == VisualiserTap::input
                    && dashboard.panels()[1].options.tap == VisualiserTap::output);
            expect (input.beginBlock() != 0 && analyser.beginBlock() != 0);
            auto* tools = dashboard.toolbar();
            tools->onPageTap (VisualiserTap::input);
            expect (detached.tap() == VisualiserTap::output);
            expect (dashboard.panels()[1].options.tap == VisualiserTap::input);
            expect (dashboardButton (*tools, "Visualizer source (Input)") != nullptr);
            expectEquals (notifications, 1);
            notifications = 0;
        }

        beginTest ("A page source change leaves a detached Monitor window on its device feed");
        {
            AudioVisualiser master, source, monitor;
            master.prepare (48000, toAudioChannelSet (OutputLayout::fiveOne));
            source.prepare (48000, juce::AudioChannelSet::stereo());
            monitor.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed allSources (master, &source, &monitor);
            AudioVisualiserDashboard page (allSources, adapter);
            host.addAndMakeVisible (page);
            page.setBounds (host.getLocalBounds());
            auto before = makeVisualiserPanel (VisualiserPlot::spectrum);
            before.options.tap = VisualiserTap::input;
            page.setPanels ({ before, makeVisualiserPanel (VisualiserPlot::waveform) });
            page.refreshVisibility();
            int edits = 0;
            page.onPanelsChanged = [&] (const auto&) { ++edits; };
            auto* tools = page.toolbar();
            tools->onPageTap (VisualiserTap::monitor);
            expect (master.beginBlock() == 0 && source.beginBlock() == 0 && monitor.beginBlock() != 0);
            expectEquals (edits, 1);
            auto* button = dashboardButton (*tools, "Visualizer source (Monitor)");
            expect (button && button->isShowing());
            const auto bounds = button ? button->getBounds() : juce::Rectangle<int> {};
            page.addPanel (VisualiserPlot::stereo);
            expect (page.panels().size() == 3 && page.panels().back().options.tap == VisualiserTap::monitor);
            VisualiserPanelState requested;
            page.onOpenWindow = [&] (const auto& panel) { requested = panel; };
            const auto views = dashboardPlots (page);
            if (! views.empty()) views.front()->onOpenWindow();
            expect (requested.options.tap == VisualiserTap::monitor);
            AudioVisualiserWindow window ({ requested, {} }, allSources, renderer);
            tools->onPageTap (VisualiserTap::output);
            expect (master.beginBlock() != 0 && monitor.beginBlock() == 0);
            expect (window.state().panel.options.tap == VisualiserTap::monitor);
            expect (button && button->getBounds() == bounds);
            auto next = window.state().panel.options;
            next.tap = VisualiserTap::input;
            window.setOptions (next);
            expect (window.state().panel.options.tap == VisualiserTap::input);
            for (const auto& panel : page.panels()) expect (panel.options.tap == VisualiserTap::output);
            expectEquals (edits, 3);
        }

        beginTest ("Duplicate panels have stable independent settings, type changes, and copied window requests");
        auto initial = makeVisualiserPanel (VisualiserPlot::spectrogram);
        initial.options.tap = VisualiserTap::input;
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
            // The dashboard fixture uses a peer without a native accessibility tree.
            auto accessible = static_cast<juce::Component*> (freezePage)->createAccessibilityHandler();
            expect (accessible && accessible->getRole() == juce::AccessibilityRole::toggleButton
                    && accessible->getCurrentState().isCheckable() && ! accessible->getCurrentState().isChecked());
            const auto liveButton = imageFingerprint (freezePage->createComponentSnapshot (freezePage->getLocalBounds()));
            freezePage->onClick();
            expectEquals (counter.count, 1);
            expect (freezePage->getToggleState());
            expect (accessible && accessible->getCurrentState().isChecked());
            expect (imageFingerprint (freezePage->createComponentSnapshot (freezePage->getLocalBounds())) != liveButton);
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
        textTools.slotStyles.erase ("toolbar.freezeIcon");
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
        textToolbar.setBounds (0, 0, 600, 32);
        auto* managedWindow = dashboardButton (textToolbar, "Open window");
        expect (managedWindow && ! managedWindow->isVisible(), "The add menu owns normal window creation");
        textToolbar.setWindowAction ("Return to player", "Return to player", "restore", [] {});
        expect (managedWindow && managedWindow->isVisible(), "A dedicated return action stays in the toolbar");
        textToolbar.setWindowAction ("Open window", "Open an analysis window", "openWindow", [] {});
        textToolbar.setSize (350, 32);
        auto* legacyFreeze = dashboardButton (textToolbar, "Freeze all panels on this page");
        auto* iconAdd = dashboardButton (textToolbar, "Add analysis panel");
        expect (legacyFreeze && iconAdd && legacyFreeze->getWidth() > iconAdd->getWidth(),
                "Skins with action icons and a text freeze toggle retain room for its caption");
        textTools.slotStyles.erase ("toolbar.actionIcon");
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
            const auto mouse = [plot] (juce::Point<float> position, juce::ModifierKeys mods = {})
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent { juce::Desktop::getInstance().getMainMouseSource(), position, mods,
                    0, 0, 0, 0, 0, plot, plot, now, { 120, 100 }, now, 1, false };
            };
            const auto down = mouse ({ 120, 100 }, juce::ModifierKeys::leftButtonModifier);
            plot->mouseDown (down);
            const auto duplicate = plot->onDuplicate, remove = plot->onRemove;
            std::vector<std::function<void()>> queuedWindowActions;
            for (auto* tools : { local, &navigation })
                queuedWindowActions.push_back (dashboardButton (*tools, "Open fixture")->onClick);
            const auto initialPanels = restoringPage.panels();
            restoringPage.setEditingEnabled (false);
            juce::MouseWheelDetails disabledWheel;
            disabledWheel.deltaY = 0.5f;
            plot->mouseWheelMove (mouse ({ 140, 120 }), disabledWheel);
            expect (restoringPage.panels() == initialPanels, "A disabled plot rejects wheel edits");
            // Stop at a broken editing boundary before exercising a popup entry point.
            if (restoringPage.panels() != initialPanels) return;
            plot->mouseDrag (mouse ({ 180, 140 }, juce::ModifierKeys::leftButtonModifier));
            expect (restoringPage.panels() == initialPanels, "Disabling cancels a camera drag already in progress");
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
            expect (windowRequests == 0 && edits == 0 && restoringPage.panels() == initialPanels);
            expect (! plot->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (! restoringPage.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (! dashboardPlots (restoringPage)[1]->isVisible(), "Disabled keyboard input preserves the expanded plot");
            plot->mouseDown (mouse ({ 140, 120 }, juce::ModifierKeys::rightButtonModifier));
            expect (juce::Component::getCurrentlyModalComponent() == nullptr, "Disabled context clicks leave the menu closed");
            duplicate();
            remove();
            for (const auto& action : queuedWindowActions) action();
            restoringPage.addPanel (VisualiserPlot::waveform);
            expect (windowRequests == 0 && edits == 0 && restoringPage.panels() == initialPanels,
                    "Commands captured before restore are rejected while editing is disabled");

            auto restored = initialPanels;
            restored.front().options.waterfallCamera.zoom = 1.4f;
            restored.push_back (makeVisualiserPanel (VisualiserPlot::waveform));
            restoringPage.setPanels (restored);
            expect (restoringPage.panels() == restored && edits == 0, "State restoration remains available without a user edit notification");
            restoringPage.setEditingEnabled (true);
            plot->mouseWheelMove (mouse ({ 140, 120 }), disabledWheel);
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

class VisualiserPanelDragImageTests final : public juce::UnitTest
{
public:
    VisualiserPanelDragImageTests() : UnitTest ("Visualiser panel drag image", "skin") {}
    void runTest() override
    {
        beginTest ("A panel title keeps its size and native detail across displays");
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
        AudioVisualiser master, monitor;
        master.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (master, nullptr, &monitor);
        AudioVisualiserDisplay display (feed);
        juce::Component host;
        host.setLookAndFeel (&adapter);
        AudioVisualiserComponent plot (display, adapter, VisualiserPlot::spectrum);
        plot.getProperties().set (JuceSkinAdapter::styleProperty, "visualizer.studio");
        plot.onExpand = [] {};
        host.addAndMakeVisible (plot);
        plot.setSize (485, 240);

        juce::Displays::Display standard {}, fractional {}, retina {};
        standard.scale = 1.0;
        fractional.scale = 1.25;
        retina.scale = 2.0;
        const auto header = plot.getLocalBounds().withHeight (32);
        const auto low = plot.createPanelDragImage ({ standard });
        const auto high = plot.createPanelDragImage ({ standard, retina });
        const auto scaled = plot.createPanelDragImage ({ fractional });
        for (const auto& drag : { low, high, scaled })
            expect (drag.getScaledBounds() == header.toDouble(), "The drag image keeps its logical bounds and centre");

        const auto source = plot.createComponentSnapshot (plot.getLocalBounds(), true, 2.0f);
        const auto reference = source.getClippedImage (header * 2);
        expect (low.getImage().getBounds() == header);
        expect (scaled.getImage().getWidth() >= header.getWidth() * fractional.scale);
        expectEquals (imageFingerprint (high.getImage()), imageFingerprint (reference),
                      "The title and both actions match the original Retina panel pixel for pixel");
        expect (imageFingerprint (high.getImage()) != imageFingerprint (
            low.getImage().rescaled (reference.getWidth(), reference.getHeight())));

        const auto path = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_DRAG_CAPTURES", {});
        if (path.isEmpty()) return;
        const juce::File folder (path);
        expect (folder.createDirectory().wasOk());
        juce::Image pair (juce::Image::ARGB, reference.getWidth(), reference.getHeight() * 2, true);
        {
            juce::Graphics graphics (pair);
            graphics.drawImageAt (reference, 0, 0);
            graphics.drawImageAt (high.getImage(), 0, reference.getHeight());
        }
        auto stream = folder.getChildFile ("spectrum-header-drag-2x.png").createOutputStream();
        expect (stream && stream->setPosition (0) && stream->truncate().wasOk()
                && juce::PNGImageFormat().writeImageToStream (pair, *stream));
    }
} visualiserPanelDragImageTests;

class VisualiserPanelDraggingTests final : public juce::UnitTest
{
public:
    VisualiserPanelDraggingTests() : UnitTest ("Visualiser panel dragging", "ui") {}
    void runTest() override
    {
        beginTest ("The visualizer fixture resolves its skin and audio feed");
        juce::TemporaryFile temporary;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temporary.getFile(), report), report.toText());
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
        host.background = *session->compiledSkin()->tokens.find<juce::Colour> ("colors.listening.background");
        host.setBounds (40, 50, 1240, 800);
        host.addToDesktop (0);
        host.setVisible (true);
        const auto pump = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (220); };
        const auto capture = [&] (juce::Component& component, const juce::String& name)
        {
            const auto path = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_DRAG_CAPTURES", {});
            if (path.isEmpty()) return;
            juce::File folder (path);
            expect (folder.createDirectory().wasOk());
            auto stream = folder.getChildFile (name + ".png").createOutputStream();
            expect (stream && stream->setPosition (0) && stream->truncate().wasOk() && juce::PNGImageFormat().writeImageToStream (
                component.createComponentSnapshot (component.getLocalBounds()), *stream));
        };
        const auto choose = [&] (const juce::String& title, juce::Component* previous = nullptr)
        {
            juce::Component* menu = nullptr;
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000;
            while (juce::Time::getMillisecondCounterHiRes() < deadline)
            {
                menu = juce::Component::getCurrentlyModalComponent();
                if (menu && menu != previous) break;
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            }
            if (menu && menu != previous)
                for (auto* child : menu->getChildren())
                    if (auto* handler = child->getAccessibilityHandler(); handler && handler->getTitle() == title)
                    {
                        if (title == "Open in new window") capture (*menu, "add-destination");
                        if (title == "Full range (Nyquist)") capture (*menu, "frequency-limit-menu");
                        if (handler->getActions().invoke (juce::AccessibilityActionType::press)) return menu;
                    }
            expect (false, "The add menu exposes " + title);
            juce::PopupMenu::dismissAllActiveMenus();
            return static_cast<juce::Component*> (nullptr);
        };
        beginTest ("The add menu chooses a chart and its page or window destination");
        std::vector<VisualiserPanelState> windowRequests;
        dashboard.onOpenWindow = [&] (const auto& panel) { windowRequests.push_back (panel); };
        dashboard.setWindowAction ("Analysis windows", "Manage analysis windows", "openWindow", [] {});
        dashboard.setBounds (host.getLocalBounds());
        dashboard.toolbar()->showAddPanelMenu();
        auto* submenu = choose ("Waveform");
        choose ("Add to this page", submenu);
        pump();
        expect (dashboard.panels().size() == 1 && dashboard.panels()[0].plot == VisualiserPlot::waveform);
        dashboard.toolbar()->showAddPanelMenu();
        submenu = choose ("Stereo image");
        choose ("Open in new window", submenu);
        pump();
        expect (windowRequests.size() == 1 && windowRequests[0].plot == VisualiserPlot::stereo);
        expect (dashboard.panels().size() == 1, "A new-window selection leaves the page's existing panels intact");

        beginTest ("Frequency limit menus select and retain full-range spectrum and history projections");
        const std::vector frequencyPanels { makeVisualiserPanel (VisualiserPlot::spectrogram), makeVisualiserPanel (VisualiserPlot::spectrum) };
        dashboard.setPanels (frequencyPanels);
        for (const auto& entry : frequencyPanels)
        {
            auto* options = dashboardButton (dashboard, juce::String (visualiserPlotTitles[static_cast<size_t> (entry.plot)]) + " options");
            expect (options != nullptr);
            if (! options) continue;
            options->onClick();
            auto* limits = choose ("Frequency limit");
            choose ("Full range (Nyquist)", limits);
            pump();
        }
        expectEquals (dashboard.panels()[0].options.historyFrequency.maximumHz, 0);
        expectEquals (dashboard.panels()[1].options.spectrumFrequency.maximumHz, 0);
        VisualiserWorkspaceState fullRangeState { dashboard.panels(), {}, dashboard.layout() };
        juce::ValueTree fullRangeDocument ("MoonwakeState");
        fullRangeDocument.appendChild (storeVisualiserWorkspace (fullRangeState), nullptr);
        expect (readVisualiserWorkspace (fullRangeDocument) == fullRangeState);
        analyser.prepare (96000, juce::AudioChannelSet::stereo());
        dashboard.refreshVisibility();
        juce::AudioBuffer<float> highTone (2, 16384);
        for (int ch = 0; ch < 2; ++ch)
            for (int n = 0; n < highTone.getNumSamples(); ++n)
                highTone.setSample (ch, n, static_cast<float> (0.5 * std::sin (juce::MathConstants<double>::twoPi * 30000.0 * n / 96000.0)));
        analyser.push (highTone, 0, highTone.getNumSamples(), analyser.beginBlock());
        pump(); feed.poll();
        capture (host, "full-range-96khz-30khz-tone");
        analyser.prepare (48000, juce::AudioChannelSet::stereo()); feed.poll();

        beginTest ("Title dragging preserves panel identity, options and saved order");
        const auto pointer = [&] (juce::Point<int> position, bool down)
        {
            host.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position.toFloat(),
                down ? juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys {},
                0, 0, juce::Time::currentTimeMillis());
        };
        const auto title = [&] (AudioVisualiserComponent& plot)
            { return host.getLocalPoint (&plot, juce::Point<int> (60, 15)); };
        const auto start = [&] (AudioVisualiserComponent& plot)
        {
            const auto point = title (plot);
            pointer (point, false);
            pointer (point, true);
            pointer (point + juce::Point<int> (12, 0), true);
            expect (dashboard.isDragAndDropActive(), "The real pointer crossed the title drag threshold");
        };
        auto first = makeVisualiserPanel (VisualiserPlot::spectrum);
        first.options.spectrum = SpectrumMode::bars;
        first.options.bands = 64;
        first.options.spectrumFrequency.scale = VisualiserScale::mel;
        first.options.palettes[1] = SignalPalette::ice;
        const auto second = makeVisualiserPanel (VisualiserPlot::waveform);
        const std::vector initial { first, second };
        std::vector<VisualiserPanelState> published;
        dashboard.onPanelsChanged = [&] (const auto& panels) { published = panels; };
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
            for (const bool appearance : { false, true })
            {
                dark = appearance;
                host.background = *session->compiledSkin()->tokens.find<juce::Colour> (
                    dark ? "colors.studio.background" : "colors.listening.background");
                host.setSize (size.x, size.y);
                dashboard.setBounds (host.getLocalBounds());
                dashboard.setPanels (initial);
                auto plots = dashboardPlots (dashboard);
                expectEquals (static_cast<int> (plots.size()), 2);
                if (plots.size() != 2) return;
                start (*plots[0]);
                const auto end = host.getLocalPoint (plots[1], juce::Point<int> { plots[1]->getWidth() - 20, 100 });
                pointer (end, true);
                capture (host, "insertion-" + juce::String (size.x) + (dark ? "-dark" : "-light"));
                pointer (end, false);
                pump();
                expect (dashboard.panels() == std::vector<VisualiserPanelState> { second, first });
                expect (published == dashboard.panels());
                VisualiserWorkspaceState saved;
                saved.panels = published;
                juce::ValueTree document ("MoonwakeState");
                document.appendChild (storeVisualiserWorkspace (saved), nullptr);
                expect (readVisualiserWorkspace (document).panels == published);
            }

        beginTest ("Docking below the right panel creates a full-height left panel");
        const auto third = makeVisualiserPanel (VisualiserPlot::stereo);
        dashboard.setPanels ({ first, second, third });
        const auto byId = [&] (const juce::String& id)
        {
            for (auto* plot : dashboardPlots (dashboard)) if (plot->getComponentID() == id) return plot;
            return static_cast<AudioVisualiserComponent*> (nullptr);
        };
        start (*byId (third.id));
        const auto dropBelow = host.getLocalPoint (byId (second.id),
            juce::Point<int> { byId (second.id)->getWidth() / 2, byId (second.id)->getHeight() - 12 });
        pointer (dropBelow, true);
        pointer (dropBelow, false);
        pump();
        const auto leftBounds = byId (first.id)->getBounds();
        const auto upperBounds = byId (second.id)->getBounds();
        const auto lowerBounds = byId (third.id)->getBounds();
        expectEquals (leftBounds.getY(), upperBounds.getY());
        expectEquals (leftBounds.getBottom(), lowerBounds.getBottom(), "Left panel spans both right panels");
        expectEquals (upperBounds.getX(), lowerBounds.getX(), "Both right panels occupy the same column");
        expect (leftBounds.getRight() < upperBounds.getX());
        expect (upperBounds.getBottom() < lowerBounds.getY());

        beginTest ("Nested layouts resize, expand and restore at both supported window sizes");
        const auto fourth = makeVisualiserPanel (VisualiserPlot::spectrogram);
        const auto dockAt = [&] (const juce::String& sourceId, const juce::String& targetId, bool below)
        {
            start (*byId (sourceId));
            auto* targetPlot = byId (targetId);
            const auto endpoint = host.getLocalPoint (targetPlot, below
                ? juce::Point<int> { targetPlot->getWidth() / 2, targetPlot->getHeight() - 12 }
                : juce::Point<int> { targetPlot->getWidth() - 12, targetPlot->getHeight() / 2 });
            pointer (endpoint, true);
            capture (host, below ? "split-preview-below" : "split-preview-right");
            pointer (endpoint, false);
            pump();
        };
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
        for (const bool appearance : { false, true })
        {
            dark = appearance;
            host.background = *session->compiledSkin()->tokens.find<juce::Colour> (
                dark ? "colors.studio.background" : "colors.listening.background");
            host.setSize (size.x, size.y);
            // Match the normal analysis page's outer margins and navigation height.
            dashboard.setBounds (20, 64, size.x - 40, size.y - 96);
            const auto suffix = juce::String (size.x) + (dark ? "-dark" : "-light");
            dashboard.setPanels ({ first, second, third });
            feedSignal (analyser, feed, 440);
            dockAt (third.id, second.id, true);
            expectEquals (byId (first.id)->getBottom(), byId (third.id)->getBottom());
            expectEquals (byId (second.id)->getX(), byId (third.id)->getX());
            capture (host, "left-one-right-two-" + suffix);
            auto* divider = byId (first.id)->getParentComponent()->findChildWithID ("visualizer.split");
            expect (divider != nullptr);
            if (! divider) return;
            const int oldWidth = byId (first.id)->getWidth();
            const auto handlePoint = host.getLocalPoint (divider, divider->getLocalBounds().getCentre());
            pointer (handlePoint, false);
            pointer (handlePoint, true);
            pointer (handlePoint + juce::Point<int> (60, 0), true);
            pointer (handlePoint + juce::Point<int> (60, 0), false);
            pump();
            expect (byId (first.id)->getWidth() > oldWidth, "Dragging the divider adjusts both columns");
            divider->grabKeyboardFocus();
            expect (divider->keyPressed (juce::KeyPress (juce::KeyPress::leftKey)));
            capture (host, "split-focused-" + suffix);
            const auto layoutBeforeExpand = dashboard.layout();
            const auto boundsBeforeExpand = byId (first.id)->getBounds();
            byId (first.id)->onExpand();
            expect (! byId (second.id)->isVisible() && ! divider->isVisible());
            expect (dashboard.restoreGrid());
            expect (dashboard.layout() == layoutBeforeExpand && byId (first.id)->getBounds() == boundsBeforeExpand);
            dashboard.setEditingEnabled (false);
            expect (! divider->keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
            expect (dashboard.layout() == layoutBeforeExpand);
            capture (host, "split-disabled-" + suffix);
            dashboard.setEditingEnabled (true);

            VisualiserWorkspaceState persisted { dashboard.panels(), {}, dashboard.layout() };
            juce::ValueTree savedLayout ("MoonwakeState");
            savedLayout.appendChild (storeVisualiserWorkspace (persisted), nullptr);
            const auto reopened = readVisualiserWorkspace (juce::ValueTree::fromXml (*savedLayout.createXml()));
            dashboard.setPanels (reopened.panels, reopened.layout);
            expect (dashboard.layout() == layoutBeforeExpand && byId (first.id)->getBounds() == boundsBeforeExpand);
            dashboard.setSize (size.x + 120, size.y + 40);
            expect (dashboard.layout() == layoutBeforeExpand, "Window resizing preserves the stored split proportions");
            dashboard.setBounds (20, 64, size.x - 40, size.y - 96);
            expect (byId (first.id)->getBounds() == boundsBeforeExpand);

            dashboard.setPanels ({ first, second, third, fourth });
            feedSignal (analyser, feed, 440);
            dockAt (third.id, second.id, false);
            const auto aBounds = byId (first.id)->getBounds();
            const auto bBounds = byId (second.id)->getBounds();
            const auto cBounds = byId (third.id)->getBounds();
            const auto dBounds = byId (fourth.id)->getBounds();
            expect (aBounds.getY() == bBounds.getY() && bBounds.getY() == cBounds.getY());
            expect (aBounds.getRight() < bBounds.getX() && bBounds.getRight() < cBounds.getX());
            expect (dBounds.getX() == aBounds.getX() && dBounds.getRight() == cBounds.getRight());
            expect (dBounds.getY() > aBounds.getBottom());
            for (auto* plot : dashboardPlots (dashboard))
            {
                const auto minimum = plot->minimumPlotSize();
                expect (plot->getWidth() >= minimum.x && plot->getHeight() >= minimum.y);
                expect (dashboard.getLocalBounds().contains (dashboard.getLocalArea (plot, plot->getLocalBounds())),
                        "All four plots fit the normal analysis page without scrolling");
            }
            capture (host, "top-three-bottom-one-" + suffix);
            const auto layoutBeforeRemove = dashboard.layout();
            dashboard.removePanel (third.id);
            expect (dashboard.layout() && visualiserLayoutPanels (*dashboard.layout()).size() == 3);
            expect (byId (first.id)->getY() == byId (second.id)->getY());
            expect (byId (fourth.id)->getWidth() == byId (fourth.id)->getParentComponent()->getWidth());
            expect (dashboard.layout() != layoutBeforeRemove);
        }
        dashboard.setBounds (host.getLocalBounds());

        beginTest ("Clicks and cancelled outside drags leave the page unchanged");
        dashboard.setPanels (initial);
        auto plots = dashboardPlots (dashboard);
        const auto point = title (*plots[0]);
        pointer (point, false);
        pointer (point, true);
        pointer (point + juce::Point<int> (3, 0), true);
        expect (! dashboard.isDragAndDropActive());
        pointer (point, false);
        start (*plots[0]);
        pointer ({ 60, 10 }, true);
        pointer ({ 60, 10 }, false);
        pump();
        expect (dashboard.panels() == initial, "Dropping in the toolbar keeps the original panel order");
        int detached = 0;
        dashboard.onDetachPanel = [&] (const auto&, const auto&, auto) { ++detached; return true; };
        start (*plots[0]);
        const juce::Point<int> outside { host.getWidth() + 100, 130 };
        pointer (outside, true);
        auto* drag = juce::Component::getCurrentlyFocusedComponent();
        expect (drag != nullptr, "The drag image receives Escape while the pointer is held");
        if (drag && drag->getPeer()) drag->getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey));
        pointer (outside, false);
        pump();
        expectEquals (detached, 0);
        expect (dashboard.panels() == initial);

        beginTest ("Outside release keeps the source until the destination accepts its frozen presentation");
        std::unique_ptr<AudioVisualiserDisplay> destination;
        bool accept = false;
        uint64_t frozenSample = 0;
        dashboard.onDetachPanel = [&] (const VisualiserPanelState& panel, const AudioVisualiserDisplay& source, auto)
        {
            ++detached;
            expect (panel == first);
            expect (source.isFrozen());
            frozenSample = source.snapshot().nextInputSample;
            if (! accept) return false;
            destination = std::make_unique<AudioVisualiserDisplay> (feed);
            destination->copyPresentationFrom (source);
            expect (destination->options() == source.options());
            expect (destination->isFrozen());
            expect (&destination->snapshot() == &source.snapshot());
            expect (std::equal (source.spectrum().begin(), source.spectrum().end(), destination->spectrum().begin()));
            expect (std::equal (source.peakSpectrum().begin(), source.peakSpectrum().end(), destination->peakSpectrum().begin()));
            return true;
        };
        auto* freeze = dashboardButton (dashboard, "Freeze all panels on this page");
        expect (freeze != nullptr);
        feedSignal (analyser, feed, 400);
        if (freeze) freeze->onClick();
        feedSignal (analyser, feed, 1200);
        plots = dashboardPlots (dashboard);
        start (*plots[0]);
        pointer (outside, true);
        pointer (outside, false);
        pump();
        expectEquals (detached, 1);
        expect (dashboard.panels() == initial);
        accept = true;
        start (*plots[0]);
        pointer (outside, true);
        pointer (outside, false);
        pump();
        expectEquals (detached, 2);
        expect (dashboard.panels() == std::vector<VisualiserPanelState> { second });
        expect (destination != nullptr);
        if (destination)
        {
            feedSignal (analyser, feed, 2400);
            expect (destination->snapshot().nextInputSample == frozenSample);
            expect (destination->isFrozen() && destination->options() == first.options);
        }

        beginTest ("Dragging by a scroll edge advances the page without changing panel state");
        auto many = initial;
        for (int i = 0; i < 28; ++i) many.push_back (makeVisualiserPanel (VisualiserPlot::spectrum));
        dashboard.setPanels (many);
        juce::Viewport* scroll = nullptr;
        for (auto* child : dashboard.getChildren())
            if (auto* value = dynamic_cast<juce::Viewport*> (child)) scroll = value;
        expect (scroll != nullptr);
        if (scroll)
        {
            expect (scroll->getViewedComponent()->getHeight() > scroll->getMaximumVisibleHeight(),
                    "The edge-scroll fixture contains more panels than the viewport can display");
            scroll->setViewPosition (0, 0);
            plots = dashboardPlots (dashboard);
            start (*plots[0]);
            const auto edge = host.getLocalPoint (scroll, juce::Point<int> { 100, scroll->getHeight() - 2 });
            pointer (edge, true);
            pump();
            expect (scroll->getViewPositionY() > 0);
            if (auto* active = juce::Component::getCurrentlyFocusedComponent(); active && active->getPeer())
                active->getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey));
            pointer (edge, false);
            pump();
            expect (dashboard.panels() == many);
        }
        beginTest ("A real detached window owns the moved instance and its saved placement");
        dashboard.setPanels (initial);
        feedSignal (analyser, feed, 800);
        if (freeze && ! freeze->getToggleState()) freeze->onClick();
        AudioVisualiserWindows windows (feed, renderer);
        SkinLayoutState layoutState;
        layoutState.darkAppearance = dark;
        dashboard.onDetachPanel = [&] (const auto& panel, const auto& source, auto position)
            { return windows.openDetached (panel, source, position, session, layoutState); };
        plots = dashboardPlots (dashboard);
        const auto source = std::find_if (plots.begin(), plots.end(),
            [&] (const auto* plot) { return plot->getComponentID() == first.id; });
        expect (source != plots.end());
        if (source == plots.end()) return;
        start (**source);
        pointer (outside, true);
        pointer (outside, false);
        pump();
        expect (dashboard.panels() == std::vector<VisualiserPanelState> { second });
        expectEquals (static_cast<int> (windows.records().size()), 1);
        if (! windows.records().empty())
        {
            const auto record = windows.records().front();
            expect (record.panel == first && record.placement.bounds.isNotEmpty());
            expect (windows.isOpen (first.id));
            auto& window = windows.open (record, session, layoutState);
            expect (window.isFrozen(), "The accepted window retains the frozen display");
            VisualiserWorkspaceState saved { dashboard.panels(), windows.records() };
            juce::ValueTree document ("MoonwakeState");
            document.appendChild (storeVisualiserWorkspace (saved), nullptr);
            expect (readVisualiserWorkspace (document) == saved);
            capture (window, "detached-frozen");
        }
        windows.closeAll();
        host.removeFromDesktop();
        host.setLookAndFeel (nullptr);
    }
};
static VisualiserPanelDraggingTests visualiserPanelDraggingTests;

class VisualiserWindowFocusTests final : public juce::UnitTest
{
public:
    VisualiserWindowFocusTests() : UnitTest ("Visualizer window focus", "ui") {}
    void runTest() override
    {
        beginTest ("Window activation and mouse input keep focus quiet until keyboard navigation");
        AudioVisualiser analyser;
        AudioVisualiserFeed feed (analyser);
        SkinRenderer renderer;
        TestUiRoot host;
        host.setSize (640, 480);
        host.addToDesktop (0);
        host.setVisible (true);
        AudioVisualiserWindow window ({ makeVisualiserPanel (VisualiserPlot::spectrum), {} }, feed, renderer);
        host.addAndMakeVisible (window);
        window.setBounds (20, 20, 440, 300);
        auto* options = dashboardButton (window, "Spectrum options");
        expect (options != nullptr);
        if (options != nullptr)
        {
            options->grabKeyboardFocus();
            expect (options->hasKeyboardFocus (true));
            expect (! JuceSkinAdapter::hasVisibleKeyboardFocus (*options), "Activating a window does not imply keyboard navigation");
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
            expect (static_cast<bool> (window.getProperties()[JuceSkinAdapter::focusVisibleProperty]));
            options->grabKeyboardFocus();
            expect (JuceSkinAdapter::hasVisibleKeyboardFocus (*options));
            const auto time = juce::Time::currentTimeMillis();
            const auto point = host.getLocalPoint (&window, juce::Point<int> (100, 110)).toFloat();
            auto* peer = host.getPeer();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, juce::ModifierKeys::leftButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time + 2);
            options->grabKeyboardFocus();
            expect (! JuceSkinAdapter::hasVisibleKeyboardFocus (*options), "Mouse activation clears the keyboard-only treatment");
        }
        host.removeChildComponent (&window);
        host.removeFromDesktop();
    }
};
static VisualiserWindowFocusTests visualiserWindowFocusTests;

class VisualiserSplitControlsTests final : public juce::UnitTest
{
public:
    VisualiserSplitControlsTests() : UnitTest ("Visualiser split controls", "ui") {}
    void runTest() override
    {
        beginTest ("The split-control fixture resolves panel bounds");
        SkinRenderStyleEntry style;
        style.renderer.target = SkinRenderTarget::visualizer;
        style.renderer.controlStyle.emplace();
        auto& gap = style.renderer.controlStyle->properties["itemGap"];
        for (const auto& descriptor : skinControlStylePropertyDescriptors (SkinRenderTarget::visualizer))
            if (descriptor.path == "itemGap") gap.descriptor = &descriptor;
        gap.value = SkinCompiledRenderValue (8.0);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String&)
        {
            return JuceSkinAdapter::RuntimeBinding { target == SkinRenderTarget::visualizer ? &style : nullptr };
        }, renderer);
        AudioVisualiser analyser;
        AudioVisualiserFeed feed (analyser);
        DashboardTestRoot host;
        host.setLookAndFeel (&adapter);
        AudioVisualiserDashboard dashboard (feed, adapter);
        host.addAndMakeVisible (dashboard);
        host.setSize (1240, 800);
        dashboard.setBounds (host.getLocalBounds());
        host.addToDesktop (0);
        host.setVisible (true);
        const auto panels = defaultVisualiserPanels();
        const auto layout = VisualiserLayoutNode::split (VisualiserSplitAxis::horizontal, { panels[0].id },
            VisualiserLayoutNode::split (VisualiserSplitAxis::vertical, { panels[1].id }, { panels[2].id }));
        dashboard.setPanels ({ panels[0], panels[1], panels[2] }, layout);
        auto plots = dashboardPlots (dashboard);
        auto* content = plots.front()->getParentComponent();
        auto* divider = content->findChildWithID ("visualizer.split");
        expect (divider != nullptr);
        if (! divider) return;

        beginTest ("Consecutive keyboard adjustments retain splitter focus");
        divider->grabKeyboardFocus();
        const int beforeKeys = plots.front()->getWidth();
        host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::leftKey));
        expect (divider->hasKeyboardFocus (false), "Layout preserves the focused handle");
        expectEquals (plots.front()->getWidth(), beforeKeys - 8);
        host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::leftKey));
        expectEquals (plots.front()->getWidth(), beforeKeys - 16);

        beginTest ("Accessibility exposes reachable resize limits and disabled state");
        auto accessible = divider->createAccessibilityHandler();
        auto* value = accessible->getValueInterface();
        expect (value != nullptr && value->getRange().isValid());
        if (value)
        {
            const auto previous = value->getCurrentValue();
            value->setValue (previous + 8.0);
            expectWithinAbsoluteError (value->getCurrentValue(), previous + 8.0, 1.0);
            dashboard.setEditingEnabled (false);
            const auto disabledLayout = dashboard.layout();
            expect (value->isReadOnly());
            value->setValue (previous);
            expect (dashboard.layout() == disabledLayout);
            dashboard.setEditingEnabled (true);
        }
        accessible.reset();

        beginTest ("Zero-gap skins retain a draggable divider without changing panel spacing");
        gap.value = SkinCompiledRenderValue (0.0);
        dashboard.resized();
        expect (divider->getWidth() >= 8);
        expectEquals (plots[0]->getRight(), plots[1]->getX());
        const auto pointer = [&] (juce::Point<int> position, bool down)
        {
            host.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position.toFloat(),
                down ? juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys {},
                0, 0, juce::Time::currentTimeMillis());
        };
        const auto handle = host.getLocalPoint (divider, divider->getLocalBounds().getCentre());
        const int beforeDrag = plots.front()->getWidth();
        pointer (handle, false); pointer (handle, true);
        pointer (handle + juce::Point<int> (30, 0), true);
        pointer (handle + juce::Point<int> (30, 0), false);
        expect (plots.front()->getWidth() > beforeDrag);

        beginTest ("Divider ink follows hover, resizing and panel dragging while resting gaps stay clear");
        SkinInputScope inputScope (host, false);
        const auto inkAlpha = [] (juce::Component& component)
        {
            juce::Image image (juce::Image::ARGB, component.getWidth(), component.getHeight(), true);
            juce::Graphics graphics (image);
            component.paint (graphics);
            return static_cast<int> (image.getPixelAt (image.getWidth() / 2, image.getHeight() / 2).getAlpha());
        };
        const juce::Point<int> away (20, 20);
        pointer (away, false);
        expectEquals (inkAlpha (*divider), 0, "Idle dividers leave the gap transparent");
        auto dividerPoint = host.getLocalPoint (divider, divider->getLocalBounds().getCentre());
        {
            // Resolve JUCE's live hover check in the synthetic peer's coordinate space.
            const auto originalPosition = host.getPosition();
            juce::ScopeGuard restoreHost ([&] { host.setTopLeftPosition (originalPosition); });
            host.setTopLeftPosition (juce::Desktop::getMousePosition() - dividerPoint);
            pointer (dividerPoint, false);
            expect (inkAlpha (*divider) > 0, "Hover reveals the resize handle");
        }
        pointer (dividerPoint, true);
        pointer (away, true);
        expect (inkAlpha (*divider) > 0, "Resizing stays visible when the pointer leaves the handle");
        pointer (away, false);
        pointer (away, false);
        expectEquals (inkAlpha (*divider), 0, "Mouse focus does not leave a persistent line after resizing");
        dashboard.setEditingEnabled (false);
        expectEquals (inkAlpha (*divider), 0);
        dashboard.setEditingEnabled (true);

        const auto titlePoint = host.getLocalPoint (plots.front(), juce::Point<int> (60, 15));
        pointer (titlePoint, false); pointer (titlePoint, true);
        pointer (titlePoint + juce::Point<int> (12, 0), true);
        expect (dashboard.isDragAndDropActive());
        expect (inkAlpha (*divider) > 0, "Moving a panel reveals all workspace dividers");
        auto* innerDivider = content->findChildWithID ("visualizer.split.1");
        expect (innerDivider && inkAlpha (*innerDivider) > 0);
        pointer ({ -30, -30 }, true); pointer ({ -30, -30 }, false);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (220);
        expect (! dashboard.isDragAndDropActive());
        expectEquals (inkAlpha (*divider), 0, "Ending a panel drag clears the guide lines");
        divider->grabKeyboardFocus();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::rightKey));
        expect (inkAlpha (*divider) > 0, "Keyboard navigation retains a visible focus cue");

        beginTest ("Duplicating a nested panel keeps its copy next to the source");
        gap.value = SkinCompiledRenderValue (8.0);
        dashboard.setPanels ({ panels[0], panels[1], panels[2] }, layout);
        dashboard.duplicatePanel (panels[1].id);
        AudioVisualiserComponent* original = nullptr;
        AudioVisualiserComponent* duplicate = nullptr;
        for (auto* plot : dashboardPlots (dashboard))
        {
            if (plot->getComponentID() == panels[1].id) original = plot;
            if (plot->getComponentID() == dashboard.panels()[2].id) duplicate = plot;
        }
        expect (original && duplicate);
        if (original && duplicate)
        {
            expectEquals (original->getY(), duplicate->getY());
            expectEquals (original->getHeight(), duplicate->getHeight());
            expect (original->getRight() < duplicate->getX());
            dashboard.removePanel (duplicate->getComponentID());
            expect (dashboard.layout() == std::optional<VisualiserLayoutNode> (layout));
        }
        host.removeFromDesktop();
        host.setLookAndFeel (nullptr);
    }
} visualiserSplitControlsTests;

class VisualiserAppearanceContinuityTests final : public juce::UnitTest
{
public:
    VisualiserAppearanceContinuityTests() : UnitTest ("Visualiser appearance continuity", "ui") {}
    void runTest() override
    {
        beginTest ("Prepare a real skin host with visible analysis panels");
        juce::TemporaryFile temporary;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temporary.getFile(), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser);
        DashboardTestRoot host;
        host.setLookAndFeel (&adapter);
        AudioVisualiserToolbar toolbar (feed, adapter);
        AudioVisualiserDashboard dashboard (feed, adapter, &toolbar);
        dashboard.setPanels (defaultVisualiserPanels());
        double progress = 0;
        std::vector<std::unique_ptr<juce::Component>> controls;
        SkinComponentBindings bindings;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            juce::Component* component = nullptr;
            if (descriptor.id == "visualizer.view") component = &dashboard;
            else if (descriptor.id == "visualizer.toolbar") component = &toolbar;
            else
            {
                controls.push_back (makeSkinTestControl (descriptor.kind, progress));
                component = controls.back().get();
            }
            host.addAndMakeVisible (component);
            expect (bindings.bind (descriptor.id, *component, report), report.toText());
        }
        SkinLayoutHost layout (manager, bindings);
        host.setSize (1240, 800);
        host.addToDesktop (0);
        host.setVisible (true);
        SkinLayoutState state;
        state.listeningView = ListeningView::visualizer;
        const auto apply = [&]
        {
            expect (layout.apply (SkinLayoutEntry::listening, host.getLocalBounds(), 1, report,
                                  WorkspaceMode::listening, state), report.toText());
            dashboard.sendLookAndFeelChange();
        };
        apply();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
        dashboard.refreshVisibility();
        feedSignal (analyser, feed, 1000);
        expect (feed.visibleConsumers() > 0 && ! feed.snapshot().history.empty());
        const auto identity = dashboardPlots (dashboard);

        beginTest ("Theme changes preserve the capture ticket and accumulated samples with animations on or off");
        for (const bool reducedMotion : { false, true })
        {
            session->animations().setReduceMotionEnabled (reducedMotion);
            for (int change = 0; change < 4; ++change)
            {
                const auto ticket = analyser.beginBlock();
                const auto previous = feed.snapshotPtr();
                state.darkAppearance = ! state.darkAppearance;
                apply();
                expectEquals (analyser.beginBlock(), ticket, "A presentation change must not suspend the analyser");
                juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
                expectEquals (analyser.beginBlock(), ticket);
                expect (dashboardPlots (dashboard) == identity, "Theme changes retain the display instances");
                expect (feed.snapshot().history.size() >= previous->history.size());
                feedSignal (analyser, feed, 1000);
                expect (feed.snapshot().nextInputSample > previous->nextInputSample);
                expectEquals (feed.snapshot().droppedFrames, previous->droppedFrames);
            }
        }
        beginTest ("Lyrics and other pages keep recording while hidden charts stop UI updates");
        for (const auto page : { ListeningView::lyrics, ListeningView::deck })
        {
            auto* freeze = dashboardButton (toolbar, "Freeze all panels on this page");
            const bool frozen = page == ListeningView::deck;
            if (frozen && freeze) freeze->onClick();
            const auto heldImage = imageFingerprint (identity.front()->createComponentSnapshot (identity.front()->getLocalBounds()));
            const auto ticket = analyser.beginBlock();
            const auto before = feed.snapshotPtr();
            state.listeningView = page;
            apply();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
            expectEquals (feed.visibleConsumers(), size_t { 0 });
            expectEquals (analyser.beginBlock(), ticket, "Page navigation preserves the recording session");
            const auto hiddenFrame = feed.snapshotPtr();
            juce::AudioBuffer<float> hiddenTone (2, 16384);
            for (int ch = 0; ch < 2; ++ch)
                for (int n = 0; n < hiddenTone.getNumSamples(); ++n)
                    hiddenTone.setSample (ch, n, static_cast<float> (0.5 * std::sin (juce::MathConstants<double>::twoPi * 5000.0 * n / 48000.0)));
            analyser.push (hiddenTone, 0, hiddenTone.getNumSamples(), analyser.beginBlock());
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            expect (feed.snapshotPtr() == hiddenFrame, "Hidden plots do not keep polling immutable UI snapshots");
            state.listeningView = ListeningView::visualizer;
            apply();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
            expectEquals (analyser.beginBlock(), ticket);
            const auto& after = feed.snapshot();
            expectEquals (after.nextInputSample, before->nextInputSample + static_cast<uint64_t> (hiddenTone.getNumSamples()));
            expect (after.history.size() > before->history.size(), "History contains the interval spent on the other page");
            expectEquals (after.droppedFrames, before->droppedFrames);
            const auto peak = std::max_element (after.spectrumPower.begin(), after.spectrumPower.end());
            const auto frequency = static_cast<double> (peak - after.spectrumPower.begin()) * after.sampleRate / AudioVisualiserSnapshot::fftSize;
            expectWithinAbsoluteError (frequency, 5000.0, after.sampleRate / AudioVisualiserSnapshot::fftSize);
            if (frozen)
            {
                expect (freeze && freeze->getToggleState());
                expect (imageFingerprint (identity.front()->createComponentSnapshot (identity.front()->getLocalBounds())) == heldImage,
                        "Returning from another page retains the frozen display while shared recording advances");
                if (freeze) freeze->onClick();
            }
        }
        beginTest ("Hiding the player window suspends background capture until it is restored");
        host.getPeer()->setVisible (false);
        dashboard.refreshVisibility();
        expectEquals (analyser.beginBlock(), uint64_t { 0 });
        host.getPeer()->setVisible (true);
        dashboard.refreshVisibility();
        expect (analyser.beginBlock() != 0);
        beginTest ("Removing every recording panel releases the background analyser");
        dashboard.setPanels ({});
        expectEquals (analyser.beginBlock(), uint64_t { 0 });
        layout.clear();
        host.removeFromDesktop();
        host.setLookAndFeel (nullptr);
    }
} visualiserAppearanceContinuityTests;

}
