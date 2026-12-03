#include "ui/settings/MusicSourcesPanel.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestComponentPeer.h"
#include "ui/AudioVisualiserDashboard.h"
#include "app/PlayerController.h"
#include "skin/SkinManager.h"

namespace
{
struct MotionHost final : juce::Component
{
    void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xfff2f0eb)); }
    juce::ComponentPeer* createNewPeer (const juce::DesktopWindowOptions& options) override { return new TestComponentPeer (*this, options); }
};
template<class T> T* motionControl (juce::Component& root, const juce::String& title)
{
    for (auto* child : root.getChildren())
    {
        if (auto* result = dynamic_cast<T*> (child); result && (child->getTitle() == title || child->getName() == title)) return result;
        if (auto* result = motionControl<T> (*child, title)) return result;
    }
    return nullptr;
}
double motionDifference (const juce::Image& a, const juce::Image& b)
{
    if (a.getBounds() != b.getBounds()) return 1e12;
    double difference = 0;
    for (int y = 0; y < a.getHeight(); ++y)
        for (int x = 0; x < a.getWidth(); ++x)
        {
            const auto p = a.getPixelAt (x, y), q = b.getPixelAt (x, y);
            difference += std::abs (p.getRed() - q.getRed()) + std::abs (p.getGreen() - q.getGreen()) + std::abs (p.getBlue() - q.getBlue());
        }
    return difference;
}
void pumpMotion (int milliseconds)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (milliseconds);
}
class SourcePanelMotionTests final : public juce::UnitTest
{
public:
    SourcePanelMotionTests() : UnitTest ("Source panel motion", "ui") {}
    void runTest() override
    {
        beginTest ("Prepare an offscreen source page");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-motion-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        const auto session = manager.activeSession();
        if (! session) return;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget t, const juce::String& style)
        {
            const auto name = style == "default" && t == SkinRenderTarget::musicSources ? juce::String ("sources.settings") : style;
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (t, name),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        PlayerController player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"), root.getChildFile ("audio"),
                                 MusicSourceStore (root.getChildFile ("sources.xml")));
        MotionHost host;
        host.setLookAndFeel (&adapter);
        host.setSize (700, 650);
        host.addToDesktop (0);
        host.setVisible (true);
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel panel (player.musicSources(), adapter, folders);
        host.addAndMakeVisible (panel);
        panel.setBounds (host.getLocalBounds());
        auto* area = motionControl<juce::ComboBox> (panel, "Music Sources");
        expect (area != nullptr);
        if (! area) return;
        area->setSelectedId (1, juce::sendNotificationSync);
        pumpMotion (300);
        const auto capture = [&] { return host.createComponentSnapshot (host.getLocalBounds(), true, UiMotionImage::snapshotScale (host, host.getLocalBounds())); };
        const auto duration = adapter.pageFadeDurationFor (panel, SkinRenderTarget::musicSources);
        expect (duration > 0);
        beginTest ("Music source navigation preserves the outgoing frame and reaches a real mixed frame");
        const auto before = capture();
        area->setSelectedId (2, juce::sendNotificationSync);
        const auto start = capture();
        pumpMotion (juce::jmax (20, duration / 4));
        const auto middle = capture();
        pumpMotion (duration + 50);
        const auto end = capture();
        const auto full = motionDifference (before, end);
        expect (full > 10000);
        expect (motionDifference (start, before) < full * 0.05, "Navigation starts from the previous content");
        expect (motionDifference (middle, before) > full * 0.05 && motionDifference (middle, end) > full * 0.05,
                "The intermediate image contains both pages");
        beginTest ("Repeated model refreshes preserve an active transition");
        area->setSelectedId (1, juce::sendNotificationSync);
        pumpMotion (juce::jmax (20, duration / 4));
        const auto pending = capture();
        panel.refresh();
        expect (motionDifference (pending, capture()) < full * 0.05);
        beginTest ("Interrupted navigation starts at the currently composited frame");
        const auto interrupted = capture();
        area->setSelectedId (2, juce::sendNotificationSync);
        expect (motionDifference (interrupted, capture()) < full * 0.05);
        pumpMotion (duration + 50);
        beginTest ("Reduced motion changes page immediately");
        session->animations().setReduceMotionEnabled (true);
        area->setSelectedId (1, juce::sendNotificationSync);
        const auto reduced = capture();
        pumpMotion (duration + 50);
        expect (motionDifference (reduced, capture()) < 10);
        expect (motionDifference (before, reduced) < full * 0.05);
        beginTest ("Cache maintenance keeps viewport and control geometry stable through completion");
        panel.setSize (700, 320);
        area->setSelectedId (3, juce::sendNotificationSync);
        auto* viewport = motionControl<juce::Viewport> (panel, "Music source settings");
        auto* budget = motionControl<juce::ComboBox> (panel, "Audio cache budget");
        expect (viewport && budget);
        if (viewport && budget)
        {
            auto* feedback = motionControl<juce::Label> (panel, "Source task status");
            auto* busyProgress = motionControl<juce::ProgressBar> (panel, "Source task progress");
            expect (feedback && busyProgress);
            expect (player.musicSources().view().busy);
            expect (busyProgress && ! busyProgress->isShowing(), "Cache refresh uses inline feedback without a transient progress box");
            const auto feedbackBounds = feedback ? panel.getLocalArea (feedback, feedback->getLocalBounds()) : juce::Rectangle<int> {};
            const auto workingViewport = viewport->getBounds();
            const auto workingBudget = panel.getLocalArea (budget, budget->getLocalBounds());
            const bool compactNavigation = area->isVisible();
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
            while (player.musicSources().view().busy && juce::Time::getMillisecondCounterHiRes() < deadline) pumpMotion (10);
            panel.refresh();
            expect (! player.musicSources().view().busy);
            expect (viewport->getBounds() == workingViewport, "Task completion preserves the content viewport");
            expect (panel.getLocalArea (budget, budget->getLocalBounds()) == workingBudget);
            expect (area->isVisible() == compactNavigation);
            if (feedback) expect (panel.getLocalArea (feedback, feedback->getLocalBounds()) == feedbackBounds,
                                 "Cache feedback retains its baseline and width when the operation completes");
            expect (busyProgress && ! busyProgress->isShowing());
        }
        beginTest ("Visualizer grid focus uses a mixed frame and preserves full component opacity");
        panel.setVisible (false);
        AudioVisualiserFeed feed (player.getVisualiser());
        AudioVisualiserDashboard visualizer (feed, adapter);
        visualizer.setPanels (defaultVisualiserPanels());
        host.addAndMakeVisible (visualizer);
        visualizer.setBounds (host.getLocalBounds());
        visualizer.refreshVisibility();
        session->animations().setReduceMotionEnabled (false);
        pumpMotion (duration + 50);
        auto* expand = motionControl<juce::TextButton> (visualizer, "Expand Spectrogram");
        if (! expand)
            for (auto* child : visualizer.getChildren())
                if (auto* button = dynamic_cast<juce::TextButton*> (child); button && button->getExplicitFocusOrder() == 6)
                    expand = button;
        expect (expand != nullptr);
        if (expand)
        {
            const auto grid = capture();
            expand->onClick();
            const auto startFocus = capture();
            pumpMotion (juce::jmax (20, duration / 4));
            const auto middleFocus = capture();
            pumpMotion (duration + 50);
            const auto focused = capture();
            const auto difference = motionDifference (grid, focused);
            expect (difference > 10000);
            expect (motionDifference (grid, startFocus) < difference * 0.05);
            expect (motionDifference (middleFocus, grid) > difference * 0.05 && motionDifference (middleFocus, focused) > difference * 0.05);
            expectWithinAbsoluteError (visualizer.getAlpha(), 1.0f, 0.001f);
            beginTest ("Visualizer mode changes crossfade while audio updates preserve the current transition");
            auto panels = visualizer.panels();
            panels.front().options.spectrogram = SpectrogramMode::waterfall;
            const auto priorMode = capture();
            visualizer.setPanels (panels);
            const auto startMode = capture();
            pumpMotion (juce::jmax (20, duration / 4));
            const auto middleMode = capture();
            visualizer.resized();
            const auto afterUpdate = capture();
            pumpMotion (duration + 50);
            const auto finalMode = capture();
            const auto modeDifference = motionDifference (priorMode, finalMode);
            expect (modeDifference > 1000);
            expect (motionDifference (priorMode, startMode) < modeDifference * 0.05);
            expect (motionDifference (middleMode, finalMode) > modeDifference * 0.05);
            expect (motionDifference (middleMode, afterUpdate) < modeDifference * 0.05);
            session->animations().setReduceMotionEnabled (true);
            visualizer.restoreGrid();
            const auto reducedGrid = capture();
            pumpMotion (duration + 50);
            expect (motionDifference (reducedGrid, capture()) < 10);
        }
        host.removeFromDesktop();
        host.setLookAndFeel (nullptr);
    }
};
class ContentTransitionTests final : public juce::UnitTest
{
public:
    ContentTransitionTests() : UnitTest ("Content transition", "ui") {}
    void runTest() override
    {
        beginTest ("Crossfade blends the old composite with live content and permits pointer input");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-transition-" + juce::Uuid().toString());
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root, report), report.toText());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto session = manager.activeSession();
        if (! session) return;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget t, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (t, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        MotionHost host;
        host.setSize (240, 200);
        host.addToDesktop (0);
        host.setVisible (true);
        struct Content final : juce::Component
        {
            juce::Colour colour = juce::Colours::red;
            void paint (juce::Graphics& g) override { g.fillAll (colour); }
        } content;
        host.addAndMakeVisible (content);
        content.setBounds (20, 20, 160, 160);
        juce::TextButton action { "Action" };
        content.addAndMakeVisible (action);
        action.setBounds (5, 5, 70, 25);
        UiContentTransition transition (content, adapter, SkinRenderTarget::musicSources);
        const auto capture = [&] { return host.createComponentSnapshot (host.getLocalBounds()).getPixelAt (120, 120); };
        const auto duration = adapter.pageFadeDurationFor (content, SkinRenderTarget::musicSources);
        expect (duration > 0);
        transition.replace (content.getLocalBounds(), [&] { content.colour = juce::Colours::blue; content.repaint(); });
        expect (capture().getRed() > 250 && capture().getBlue() < 5);
        expect (content.getComponentAt (20, 15) == &action);
        pumpMotion (juce::jmax (20, duration / 4));
        const auto mixed = capture();
        expect (mixed.getRed() > 10 && mixed.getBlue() > 10 && mixed.getAlpha() == 255);
        beginTest ("Interrupted crossfade preserves the current mixed frame");
        transition.replace (content.getLocalBounds(), [&] { content.colour = juce::Colours::green; content.repaint(); });
        const auto interrupted = capture();
        expect (std::abs (interrupted.getRed() - mixed.getRed()) < 4 && std::abs (interrupted.getBlue() - mixed.getBlue()) < 4);
        pumpMotion (duration + 50);
        expect (capture() == juce::Colours::green && ! transition.isVisible());
        beginTest ("Reduced motion during a transition releases the snapshot at the current state");
        transition.replace (content.getLocalBounds(), [&] { content.colour = juce::Colours::red; content.repaint(); });
        session->animations().setReduceMotionEnabled (true);
        pumpMotion (30);
        expect (! transition.isVisible() && capture() == juce::Colours::red);
        beginTest ("Hiding or resizing content releases the outgoing snapshot");
        session->animations().setReduceMotionEnabled (false);
        transition.replace (content.getLocalBounds(), [&] { content.colour = juce::Colours::blue; });
        content.setVisible (false);
        expect (! transition.isVisible());
        content.setVisible (true);
        transition.replace (content.getLocalBounds(), [&] { content.colour = juce::Colours::red; });
        content.setSize (150, 150);
        expect (! transition.isVisible());
        host.removeFromDesktop();
    }
};
static ContentTransitionTests contentTransitionTests;
static SourcePanelMotionTests sourcePanelMotionTests;
}
