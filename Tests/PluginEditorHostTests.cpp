#include "ui/PluginEditorHost.h"
#include "ui/JuceSkinAdapter.h"
#include "skin/SkinManager.h"

#if JUCE_MAC
 #import <AppKit/AppKit.h>
 #import <QuartzCore/QuartzCore.h>
 #include "ui/AppTooltipWindow.h"
 #include "ui/SkinLayoutHost.h"
 #include "fixtures/SkinTestControl.h"
#endif

namespace
{
class EditorProbe final : public juce::AudioProcessor
{
public:
    explicit EditorProbe (bool native = true, bool cocoa = false) : nativeEditor (native), cocoaEditor (cocoa)
    {
        gain = new juce::AudioParameterFloat (juce::ParameterID { "gain", 1 }, "Gain", 0.0f, 1.0f, 0.5f);
        addParameter (gain);
    }
    const juce::String getName() const override { return "Editor probe"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override { return nativeEditor; }
    juce::AudioProcessorEditor* createEditor() override
    {
        ++creations;
        if (! nativeEditor) return nullptr;
        struct NativeEditor final : juce::AudioProcessorEditor
        {
            NativeEditor (juce::AudioProcessor& owner, [[maybe_unused]] bool cocoa) : AudioProcessorEditor (owner)
            {
                addAndMakeVisible (firstControl);
                addAndMakeVisible (control);
                firstControl.setExplicitFocusOrder (1);
                control.setExplicitFocusOrder (2);
               #if JUCE_MAC
                if (cocoa)
                {
                    auto* view = [[NSButton alloc] initWithFrame:NSMakeRect (0, 0, 640, 320)];
                    nativeView.setView (view);
                    [view release];
                    addAndMakeVisible (nativeView);
                }
               #endif
            }
            void paint (juce::Graphics& graphics) override { graphics.fillAll (juce::Colours::black); }
            void resized() override
            {
                control.setBounds (getWidth() - 80, getHeight() - 40, 72, 28);
                firstControl.setBounds (8, 8, 72, 28);
               #if JUCE_MAC
                nativeView.setBounds (getLocalBounds());
               #endif
            }
            juce::TextButton firstControl { "First parameter" }, control { "Last parameter" };
           #if JUCE_MAC
            juce::NSViewComponent nativeView;
           #endif
        };
        auto* editor = new NativeEditor (*this, cocoaEditor);
        editor->setSize (640, 320);
        return editor;
    }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
    juce::AudioParameterFloat* gain = nullptr;
    int creations = 0;
private:
    bool nativeEditor;
    bool cocoaEditor;
};

class SkinDockedEditorTests final : public juce::UnitTest
{
public:
    SkinDockedEditorTests() : UnitTest ("Skin docked editor", "ui") {}
    void runTest() override
    {
        beginTest ("Rack padding changes the viewport and keeps the processor editor at its native size");
        juce::TemporaryFile storage;
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (storage.getFile(), report)) { expect (false, report.toText()); return; }
        auto skin = std::make_shared<CompiledSkin> (*manager.activeSession()->compiledSkin());
        auto tokens = juce::JSON::parse (R"({"metrics":{"effects.editorPadding":12,"effects.editorAlignment":1},"colors":{"effects.editorBackground":"#876543FF"}})");
        auto doc = SkinSchemaValidator::validate (SkinSchemaDocument::tokens, tokens, "tokens.json", report);
        auto compiled = doc ? SkinTokenStore::compile (*doc, &skin->tokens, report) : std::nullopt;
        if (! compiled) { expect (false, report.toText()); return; }
        skin->tokens = *compiled;
        SkinSession session (skin, false);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), nullptr, &session, false, &session };
        }, renderer);
        EditorProbe processor;
        PluginEditorHost host (processor);
        host.setLookAndFeel (&adapter);
        host.fitToRack (800);
        host.setSize (800, host.requiredHeight (800));
        expectEquals (host.getHeight(), 344);
        auto* viewport = dynamic_cast<juce::Viewport*> (host.getChildComponent (0));
        if (! viewport) { expect (false, "Missing editor viewport"); return; }
        expect (viewport->getBounds() == juce::Rectangle<int> (148, 12, 640, 320));
        host.fitToRack (650);
        host.setSize (650, host.requiredHeight (650));
        expectEquals (host.getHeight(), 344 + viewport->getScrollBarThickness());
        expectEquals (viewport->getWidth(), 626);
        expectEquals (processor.creations, 1);
        expectEquals (processor.getActiveEditor()->getWidth(), 640);
        host.setLookAndFeel (nullptr);
        expectEquals (host.requiredHeight (650), 320);

        beginTest ("A detached row keeps the same processor while a skin preview is applied and cancelled");
        auto* const editor = processor.getActiveEditor();
        JuceSkinAdapter original ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            const auto active = manager.activeSession();
            return JuceSkinAdapter::RuntimeBinding { active->compiledSkin()->resolveStyle (target, style),
                                                    nullptr, active.get(), false, active.get() };
        }, renderer);
        const auto colour = juce::ResizableWindow::backgroundColourId;
        host.applySkin (original);
        const auto previous = host.findColour (colour);
        host.applySkin (adapter);
        expect (host.findColour (colour) == juce::Colour (0xff876543));
        host.applySkin (original);
        expect (host.findColour (colour) == previous);
        expect (processor.getActiveEditor() == editor && processor.creations == 1);

        beginTest ("Expanded racks use the Studio insert well and keep padding around the native editor");
        host.setLookAndFeel (&original);
        host.fitToRack (850);
        host.setSize (850, host.requiredHeight (850));
        expect (viewport->getY() > 0 && viewport->getBottom() < host.getHeight());
        expect (viewport->getWidth() == editor->getWidth() && ! viewport->getHorizontalScrollBar().isVisible());
        host.setLookAndFeel (nullptr);
        for (const auto dark : { false, true })
        {
            juce::Component rack;
            rack.getProperties().set (JuceSkinAdapter::styleProperty, dark ? "effectChain.studio" : "effectChain.listening");
            const auto* well = skin->tokens.find<juce::Colour> (dark ? "colors.console.dark.well" : "colors.console.light.well");
            juce::Image image (juce::Image::ARGB, 850, host.getHeight(), true);
            juce::Graphics g (image);
            SkinRenderContext context;
            context.bounds = context.contentBounds = image.getBounds().toFloat();
            expect (original.drawCustomSlot (g, rack, SkinRenderTarget::effectChain, "editor.background",
                                             SkinRenderTarget::surface, context, "editor"));
            expect (well && image.getPixelAt (50, image.getHeight() / 2) == *well);
        }

        beginTest ("The format at the end of a manufacturer byline remains readable at both rack widths");
        for (const auto width : { 850, 1036 })
        for (const auto dark : { false, true })
        {
            juce::Component rack;
            rack.getProperties().set (JuceSkinAdapter::styleProperty, dark ? "effectChain.studio" : "effectChain.listening");
            rack.setSize (width, 400);
            const auto row = original.rowLayoutFor (rack, SkinRenderTarget::effectChain);
            if (! row || ! row->slots.contains ("slot.name")) { expect (false, "Missing rack name"); return; }
            const auto label = row->slots.at ("slot.name").toNearestInt();
            const auto paint = [&] (const juce::String& format)
            {
                juce::Image result (juce::Image::ARGB, label.getWidth(), label.getHeight(), true);
                juce::Graphics graphics (result);
                SkinRenderContext context;
                context.bounds = context.contentBounds = result.getBounds().toFloat();
                context.extraLookup = [&] (std::string_view key) -> std::optional<SkinExpressionValue>
                {
                    if (key == "slot.name") return SkinExpressionValue (juce::String ("Room"));
                    if (key == "slot.byline") return SkinExpressionValue (juce::String ("Studio Sound Research Group  /  ") + format);
                    return std::nullopt;
                };
                expect (original.drawCustomSlot (graphics, rack, SkinRenderTarget::effectChain, "slot.name",
                                                 SkinRenderTarget::label, context, "name"));
                return result;
            };
            const auto full = paint ("AudioUnit"), prefix = paint ("AudioUni");
            int differingPixels = 0;
            for (int y = 0; y < label.getHeight(); ++y)
                for (int x = 0; x < label.getWidth(); ++x)
                    if (full.getPixelAt (x, y) != prefix.getPixelAt (x, y)) ++differingPixels;
            expect (differingPixels > 0, "The final format glyph was clipped at " + juce::String (width));
        }
    }
};
SkinDockedEditorTests skinDockedEditorTests;

class PluginEditorHostTests final : public juce::UnitTest
{
public:
    PluginEditorHostTests() : UnitTest ("PluginEditorHost", "ui") {}
    void runTest() override
    {
        beginTest ("dock and floating transitions keep one editor and live parameter values");
        EditorProbe processor;
        {
            PluginEditorHost host (processor);
            host.setBounds (0, 0, 400, host.requiredHeight (400));
            auto* editor = processor.getActiveEditor();
            expect (editor != nullptr);
            expect (host.requiredHeight (400) > 320, "Wide editors retain native size and gain a horizontal scrollbar");
            expectEquals (host.requiredHeight (800), 320);
            processor.gain->setValueNotifyingHost (0.7f);
            for (int pass = 0; pass < 3; ++pass)
            {
                host.showWindow();
                expect (host.isFloating());
                expectEquals (host.requiredHeight (400), 0);
                expect (processor.getActiveEditor() == editor);
                host.dock();
                expect (! host.isFloating());
                expect (processor.getActiveEditor() == editor);
            }
            expectEquals (processor.creations, 1);
            expectWithinAbsoluteError (processor.gain->get(), 0.7f, 0.0001f);
            if (editor != nullptr)
            {
                int notifications = 0;
                host.onSizeChanged = [&] { ++notifications; };
                editor->setSize (900, 500);
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
                while (notifications == 0 && juce::Time::getMillisecondCounterHiRes() < deadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                expect (notifications > 0, "The asynchronous editor resize must reach the rack");
                expect (host.requiredHeight (400) > 500);
                host.onSizeChanged = {};
                juce::DocumentWindow container ("Editor focus test", juce::Colours::black, juce::DocumentWindow::closeButton);
                container.setUsingNativeTitleBar (true);
                container.setContentNonOwned (&host, true);
                container.setVisible (true);
                container.toFront (true);
                editor->getChildComponent (0)->grabKeyboardFocus();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                auto* viewport = dynamic_cast<juce::Viewport*> (host.getChildComponent (0));
                expect (viewport != nullptr && viewport->getViewPositionX() == 0);
                editor->getChildComponent (0)->moveKeyboardFocusToSibling (true);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                expect (viewport != nullptr && viewport->getViewPositionX() > 0,
                        "Keyboard focus must reveal controls beyond the horizontal viewport");
                container.clearContentComponent();
            }
            host.showWindow(); // Also exercise destruction while the editor is floating.
        }
        expect (processor.getActiveEditor() == nullptr);

       #if JUCE_MAC
        beginTest ("Tab enters and leaves docked editors in both directions");
        {
            EditorProbe tabProcessor;
            PluginEditorHost host (tabProcessor);
            juce::TextButton before ("Before rack"), after ("After rack");
            juce::Component frame;
            frame.setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
            frame.setSize (700, 440);
            frame.addAndMakeVisible (before);
            frame.addAndMakeVisible (host);
            frame.addAndMakeVisible (after);
            before.setBounds (0, 0, 100, 30);
            host.setBounds (0, 40, 650, 320);
            after.setBounds (0, 380, 100, 30);
            before.setExplicitFocusOrder (1);
            host.setExplicitFocusOrder (2);
            after.setExplicitFocusOrder (3);
            juce::DocumentWindow container ("Editor Tab test", juce::Colours::black, juce::DocumentWindow::closeButton);
            container.setUsingNativeTitleBar (true);
            container.setContentNonOwned (&frame, true);
            container.setVisible (true);
            container.toFront (true);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            auto* editor = tabProcessor.getActiveEditor();
            auto* first = editor->getChildComponent (0);
            auto* last = editor->getChildComponent (1);
            before.grabKeyboardFocus();
            before.moveKeyboardFocusToSibling (true);
            expect (first->hasKeyboardFocus (false));
            editor->getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
            expect (last->hasKeyboardFocus (false));
            editor->getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
            expect (after.hasKeyboardFocus (false));
            after.moveKeyboardFocusToSibling (false);
            expect (last->hasKeyboardFocus (false));
            editor->getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0));
            expect (first->hasKeyboardFocus (false));
            editor->getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0));
            expect (before.hasKeyboardFocus (false));
            host.showWindow();
            first->grabKeyboardFocus();
            editor->getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0));
            expect (last->hasKeyboardFocus (false), "Floating windows retain their own Tab traversal");
            host.dock();
            container.clearContentComponent();
        }

        beginTest ("A native view in the Studio mixer area follows queue animation, clipping and hit testing");
        {
            juce::TemporaryFile scratch;
            SkinManager manager;
            SkinValidationReport report;
            expect (manager.initialise (scratch.getFile(), report), report.toText());
            if (! manager.activeSession()) return;
            manager.activeSession()->animations().setReduceMotionEnabled (false);
            juce::Component page;
            EditorProbe probe (true, true);
            PluginEditorHost dock (probe);
            auto* editor = probe.getActiveEditor();
            editor->setSize (1200, 320);
            double progress = 0;
            std::vector<std::unique_ptr<juce::Component>> controls;
            SkinComponentBindings bindings;
            for (const auto& d : PlayerComponentCatalog::descriptors())
            {
                juce::Component* c = &dock;
                // The queue resizes the Studio mixer. The effects rack has its own page.
                if (d.id != "console.mixer") { controls.push_back (makeSkinTestControl (d.kind, progress)); c = controls.back().get(); }
                page.addAndMakeVisible (c); expect (bindings.bind (d.id, *c, report), report.toText());
            }
            SkinLayoutHost layout (manager, bindings);
            page.setSize (1040, 700);
            juce::DocumentWindow window ("Studio native editor", juce::Colours::black, juce::DocumentWindow::closeButton);
            window.setContentNonOwned (&page, true); window.setVisible (true);
            auto* native = dynamic_cast<juce::NSViewComponent*> (editor->getChildComponent (2));
            expect (native != nullptr);
            if (! native) return;
            auto apply = [&] (bool queue)
            {
                SkinLayoutState state; state.queueOpen = queue;
                expect (layout.apply (SkinLayoutEntry::studio, page.getLocalBounds(), 1, report, WorkspaceMode::studio, state), report.toText());
                dock.fitToRack (dock.getWidth()); dock.setOccludingOverlay (layout.occludingOverlay());
            };
            AppTooltipWindow tooltip (page);
            layout.occludingOverlay()->watchTooltip (tooltip);
            auto check = [&] (juce::String stage, PluginEditorOcclusion* extra = nullptr)
            {
                auto* view = static_cast<NSView*> (native->getView());
                NSView* clip = view;
                while (clip && ! [clip isKindOfClass:NSClassFromString (@"MoonwakePluginClipView")]) clip = [clip superview];
                expect (clip != nil, stage);
                if (! clip) return;
                auto visible = dock.getLocalArea (&page, page.getLocalBounds()).getIntersection (dock.getLocalBounds());
                auto* overlay = extra ? extra : layout.occludingOverlay();
                auto* rootView = static_cast<NSView*> (window.getPeer()->getNativeHandle());
                [clip displayIfNeeded];
                [[clip layer] displayIfNeeded];
                [CATransaction flush];
                const int y = 64;
                const auto tipImage = tooltip.isShowing() ? tooltip.createComponentSnapshot (tooltip.getLocalBounds()) : juce::Image{};
                int insideHits = 0, excluded = 0;
                for (int x = visible.getX() + 8; x < visible.getRight() - 2; x += 23)
                {
                    const auto pt = juce::Point<int> (x, y);
                    const auto pagePoint = window.getLocalPoint (&dock, pt);
                    const auto local = [clip convertPoint:NSMakePoint (pagePoint.x + 0.5, pagePoint.y + 0.5) fromView:rootView];
                    const bool blocked = overlay->isShowing() && overlay->getRegions().containsPoint (overlay->getLocalPoint (&dock, pt));
                    const auto tipPoint = tooltip.getLocalPoint (&dock, pt);
                    const bool coveredByTip = tipImage.getBounds().contains (tipPoint)
                        && tipImage.getPixelAt (tipPoint.x, tipPoint.y).getAlpha() >= 128;
                    if ((blocked || coveredByTip) && NSPointInRect (local, [clip bounds])) ++excluded;
                    const bool expected = ! blocked && NSPointInRect (local, [clip bounds]);
                    const auto hit = [clip hitTest:[clip convertPoint:local toView:[clip superview]]];
                    if (hit != nil) ++insideHits;
                    expect ((hit != nil) == expected, stage + " native hit");
                    if (auto* mask = static_cast<CAShapeLayer*> ([[clip layer] mask]))
                    {
                        const auto ptInLayer = [clip convertPointToLayer:local];
                        const auto origin = [[clip layer] bounds].origin;
                        expect (CGPathContainsPoint ([mask path], nullptr, CGPointMake (ptInLayer.x - origin.x,
                            ptInLayer.y - origin.y), false) == (expected && ! coveredByTip), stage + " drawing mask at x=" + juce::String (x)
                            + " in " + juce::String (dock.getWidth()) + " px rack, overlay x="
                            + juce::String (dock.getLocalArea (overlay, overlay->getLocalBounds()).getX()));
                    }
                }
                if (excluded > 0) expect ([[clip layer] mask] != nil, stage + " partial occlusion requires a drawing mask");
                if (extra || tooltip.isShowing()) expect (excluded > 0, stage + " samples the excluded native region");
                expect (insideHits > 0, stage + " editor remains interactive");
            };
            apply (false); layout.finishAnimations();
            const int closedWidth = dock.getWidth();
            expect (dock.isShowing() && closedWidth > 0 && dock.getHeight() > 64);
            PluginEditorOcclusion partial;
            page.addAndMakeVisible (partial);
            auto area = page.getLocalArea (&dock, dock.getLocalBounds()).withTrimmedLeft (closedWidth / 2);
            partial.setRegions (juce::RectangleList<int> (area));
            dock.setOccludingOverlay (&partial);
            check ("partial native coverage", &partial);
            dock.setOccludingOverlay (layout.occludingOverlay());
            partial.setVisible (false);
            beginTest ("A tooltip masks native drawing while preserving editor input and restores pixels on move and hide");
            tooltip.displayTip (dock.localPointToGlobal (juce::Point<int> (24, 24)), "Enable effect");
            expect (tooltip.isShowing());
            // Include a transparent corner and the opaque centre in the native mask samples.
            const auto tip = page.getLocalPoint (&dock, juce::Point<int> (31, 64));
            tooltip.setBounds (tip.x, tip.y, 120, 32);
            check ("tooltip over editor");
            tooltip.setTopLeftPosition (tip.translated (138, 0));
            check ("tooltip moved");
            tooltip.hideTip();
            check ("tooltip dismissed");
            apply (true); juce::MessageManager::getInstance()->runDispatchLoopUntil (30); check ("opening");
            layout.finishAnimations(); check ("open");
            expect (dock.getWidth() < closedWidth);
            auto* inner = dynamic_cast<juce::Viewport*> (dock.getChildComponent (0));
            expect (inner && inner->getHorizontalScrollBar().isVisible());
            if (inner)
            {
                inner->setViewPosition (1200, 0);
                expectEquals (inner->getViewArea().getRight(), editor->getWidth());
                check ("scrolled to right edge");
            }
            apply (false); juce::MessageManager::getInstance()->runDispatchLoopUntil (30); check ("closing");
            layout.finishAnimations(); check ("closed");
            expectEquals (dock.getWidth(), closedWidth);
            window.clearContentComponent(); layout.clear();
        }

        beginTest ("native views obey both rack clipping axes while scrolling, resizing and changing peers");
        {
            EditorProbe cocoa (true, true);
            PluginEditorHost host (cocoa);
            juce::Viewport rack;
            juce::Component content;
            juce::DocumentWindow container ("Native clip test", juce::Colours::black, juce::DocumentWindow::closeButton);
            container.setUsingNativeTitleBar (true);
            content.setSize (420, 800);
            content.addAndMakeVisible (host);
            host.setBounds (20, 40, 360, host.requiredHeight (360));
            rack.setViewedComponent (&content, false);
            rack.setSize (420, 240);
            container.setContentNonOwned (&rack, true);
            container.setVisible (true);
            auto* editor = cocoa.getActiveEditor();
            auto* native = dynamic_cast<juce::NSViewComponent*> (editor->getChildComponent (2));
            expect (native != nullptr);
            auto checkClip = [&] (const juce::String& stage)
            {
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                auto bounds = native->getLocalBounds();
                for (auto* parent = native->getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
                    bounds = bounds.getIntersection (native->getLocalArea (parent, parent->getLocalBounds()));
                if (! host.isFloating())
                    for (juce::Component* parent = &host; parent != nullptr; parent = parent->getParentComponent())
                        bounds = bounds.getIntersection (native->getLocalArea (parent, parent->getLocalBounds()));
                auto* view = static_cast<NSView*> (native->getView());
                const auto visible = NSIntersectionRect ([view visibleRect], [view bounds]);
                if (! host.isFloating())
                {
                    auto* rootView = static_cast<NSView*> (container.getPeer()->getNativeHandle());
                    const auto actualOrigin = [view convertPoint:NSZeroPoint toView:rootView];
                    const auto expectedOrigin = container.getLocalArea (&host, host.getLocalBounds()).getPosition();
                    auto* innerViewport = dynamic_cast<juce::Viewport*> (host.getChildComponent (0));
                    expectWithinAbsoluteError (actualOrigin.x, static_cast<double> (expectedOrigin.x - innerViewport->getViewPositionX()), 1.0, stage + " native x stays aligned with rack");
                    expectWithinAbsoluteError (actualOrigin.y, static_cast<double> (expectedOrigin.y), 1.0, stage + " native y stays aligned with rack");
                }
                expectWithinAbsoluteError (visible.size.width, static_cast<double> (bounds.getWidth()), 1.0, stage + " width");
                expectWithinAbsoluteError (visible.size.height, static_cast<double> (bounds.getHeight()), 1.0, stage + " height");
                if (! bounds.isEmpty())
                {
                    const auto outside = NSMakePoint (bounds.getRight() + 10, bounds.getCentreY());
                    auto* peerView = [[view window] contentView];
                    expect ([peerView hitTest:[view convertPoint:outside toView:peerView]] != view,
                            "Clipped native controls must not capture clicks outside the viewport");
                }
            };
            checkClip ("initial");
            // AU editors may deliver or replace their native view after construction.
            native->setView (nullptr);
            auto* replacement = [[NSButton alloc] initWithFrame:NSMakeRect (0, 0, 640, 320)];
            native->setView (replacement);
            [replacement release];
            checkClip ("replacement");
            rack.setViewPosition (0, 120);
            checkClip ("scroll");
            rack.setSize (300, 180);
            checkClip ("resize");
            host.showWindow();
            checkClip ("float");
            host.dock();
            checkClip ("redock");
            host.setVisible (false);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect ([static_cast<NSView*> (native->getView()) isHiddenOrHasHiddenAncestor]);
            container.clearContentComponent();
            rack.setViewedComponent (nullptr, false);
        }
       #endif

        beginTest ("resizable rack editors negotiate width within plug-in limits and restore floating dimensions");
        {
            EditorProbe resizable;
            PluginEditorHost host (resizable);
            auto* editor = resizable.getActiveEditor();
            editor->setResizable (true, false);
            editor->setResizeLimits (300, 180, 1400, 1000);
            resizable.gain->setValueNotifyingHost (0.6f);
            int notifications = 0;
            host.onSizeChanged = [&] { ++notifications; };
            host.fitToRack (500);
            expectEquals (editor->getWidth(), 500);
            expectEquals (editor->getHeight(), 320);
            expectEquals (host.requiredHeight (500), 320);
            expectEquals (notifications, 0, "Host fitting must not recursively relayout the rack");
            host.fitToRack (400);
            expectEquals (editor->getWidth(), 400);
            expectEquals (editor->getHeight(), 320);
            host.showWindow();
            expectEquals (editor->getWidth(), 640);
            expectEquals (editor->getHeight(), 320);
            host.fitToRack (400);
            expectEquals (editor->getWidth(), 640, "A hidden rack must not resize a floating editor");
            host.dock();
            host.fitToRack (1600);
            expectEquals (editor->getWidth(), 1400, "Rack fitting honors the plug-in maximum width");
            expectEquals (host.requiredHeight (1600), 320);
            host.fitToRack (250);
            expectEquals (editor->getWidth(), 300, "Rack fitting honors the plug-in minimum width");
            expectEquals (editor->getHeight(), 320);
            expect (host.requiredHeight (250) > 320, "An editor wider than the rack retains horizontal scrolling");
            editor->getConstrainer()->setSizeLimits (300, 180, 500, 300);
            host.showWindow();
            expectEquals (editor->getWidth(), 500, "Floating restoration honors updated plug-in limits");
            expectEquals (editor->getHeight(), 300);
            expectEquals (resizable.creations, 1);
            expectWithinAbsoluteError (resizable.gain->get(), 0.6f, 0.0001f);
        }

        beginTest ("plug-in size requests finish before a coalesced rack fit");
        {
            EditorProbe resizingProcessor;
            PluginEditorHost host (resizingProcessor);
            auto* editor = resizingProcessor.getActiveEditor();
            editor->setResizable (true, false);
            editor->setResizeLimits (300, 180, 1400, 1000);
            host.fitToRack (400);
            // Model a native view whose request commits its inner bounds after setSize returns.
            struct NativeLayout final : juce::ComponentListener
            {
                explicit NativeLayout (juce::Component& value) : editor (value)
                { editor.addComponentListener (this); }
                ~NativeLayout() override { editor.removeComponentListener (this); }
                void request (int width, int height)
                {
                    const juce::ScopedValueSetter<bool> inRequest (requesting, true);
                    editor.setSize (width, height);
                    inner.setSize (width, height);
                }
                void componentMovedOrResized (juce::Component&, bool, bool resized) override
                { if (resized && ! requesting) inner.setSize (editor.getWidth(), editor.getHeight()); }
                juce::Component& editor;
                juce::Component inner;
                bool requesting = false;
            } native (*editor);
            int notifications = 0;
            host.onSizeChanged = [&]
            {
                ++notifications;
                expect (! native.requesting, "Native resize must commit before the host fits the rack");
                host.fitToRack (400);
            };
            native.request (900, 600);
            native.request (1000, 700);
            expectEquals (notifications, 0);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expectEquals (notifications, 1, "A burst of plug-in requests produces one layout");
            expectEquals (editor->getWidth(), 1000);
            expectEquals (editor->getHeight(), 700);
            expectEquals (native.inner.getWidth(), editor->getWidth());
            expectEquals (native.inner.getHeight(), editor->getHeight());
            expect (host.requiredHeight (400) > 700, "Accepted native dimensions retain horizontal scrolling");
            host.onSizeChanged = {};
        }

        beginTest ("asynchronous plug-in constraints settle without repeated rack resizing");
        {
            EditorProbe constrainedProcessor;
            PluginEditorHost host (constrainedProcessor);
            auto* editor = constrainedProcessor.getActiveEditor();
            editor->setResizable (true, false);
            editor->setResizeLimits (100, 100, 1600, 1600);
            host.fitToRack (760);
            int notifications = 0;
            host.onSizeChanged = [&]
            {
                ++notifications;
                host.fitToRack (760);
            };
            // Model a plug-in that accepts onSize, then requests its actual minimum.
            editor->setSize (902, 295);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expectEquals (notifications, 1);
            for (int pass = 0; pass < 8; ++pass)
            {
                host.fitToRack (760);
                expectEquals (editor->getWidth(), 902);
                expectEquals (editor->getHeight(), 295);
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expectEquals (notifications, 1, "Same-width rack layouts preserve the accepted reply without another resize cycle");
            expect (host.requiredHeight (760) > 295, "The asynchronous minimum remains readable at native size");
            host.showWindow();
            host.dock();
            host.fitToRack (760);
            expectEquals (editor->getWidth(), 760, "Redocking negotiates the current rack width again");
            expectEquals (editor->getHeight(), 295);
            for (const auto width : { 761, 762, 1000, 760 })
            {
                host.fitToRack (width);
                expectEquals (editor->getWidth(), width, "A changed rack width negotiates a new editor size");
                expectEquals (editor->getHeight(), 295);
                expectEquals (host.requiredHeight (width), 295);
            }
            host.onSizeChanged = {};
        }

        beginTest ("native width-only requests refresh viewport width at unchanged host bounds");
        {
            EditorProbe widthProcessor;
            PluginEditorHost host (widthProcessor);
            auto* editor = widthProcessor.getActiveEditor();
            host.setBounds (0, 0, 760, 320);
            auto* viewport = dynamic_cast<juce::Viewport*> (host.getChildComponent (0));
            expect (viewport != nullptr);
            host.onSizeChanged = [&] { host.fitToRack (760); };
            for (const auto width : { 700, 500 })
            {
                editor->setSize (width, 320);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                if (viewport != nullptr)
                {
                    expectEquals (viewport->getWidth(), width);
                    expectEquals (viewport->getX(), (760 - width) / 2);
                    expect (! viewport->getHorizontalScrollBar().isVisible());
                    expectEquals (viewport->getMaximumVisibleHeight(), 320);
                }
            }
            host.onSizeChanged = {};
        }

        beginTest ("floating resize supplies docked height and remains restorable");
        {
            EditorProbe floatingProcessor;
            PluginEditorHost host (floatingProcessor);
            auto* editor = floatingProcessor.getActiveEditor();
            editor->setResizable (true, false);
            editor->setResizeLimits (300, 180, 1400, 1000);
            host.fitToRack (400);
            host.showWindow();
            auto* floatingWindow = dynamic_cast<juce::ResizableWindow*> (editor->getTopLevelComponent());
            expect (floatingWindow != nullptr);
            if (floatingWindow != nullptr)
            {
                floatingWindow->setBoundsConstrained (floatingWindow->getBounds().withSize (40, 40));
                expectEquals (editor->getWidth(), 300, "Floating frame delegates the editor's minimum width");
                expectEquals (editor->getHeight(), 180, "Native titlebar is excluded from the editor's minimum height");
            }
            editor->setSize (800, 600);
            host.dock();
            host.fitToRack (400);
            expectEquals (editor->getWidth(), 400);
            expectEquals (editor->getHeight(), 600);
            expectEquals (host.requiredHeight (400), 600);
            host.showWindow();
            expectEquals (editor->getWidth(), 800);
            expectEquals (editor->getHeight(), 600);
            expectEquals (floatingProcessor.creations, 1);
        }

       #if JUCE_MAC
        beginTest ("native height requests are measurable after the resize callback at unchanged rack width");
        {
            EditorProbe heightProcessor;
            PluginEditorHost host (heightProcessor);
            auto* editor = heightProcessor.getActiveEditor();
            editor->setResizable (true, false);
            editor->setResizeLimits (300, 180, 1400, 1000);
            host.fitToRack (400);
            int measuredHeight = 0, notifications = 0;
            host.onSizeChanged = [&]
            {
                ++notifications;
                host.fitToRack (400);
                measuredHeight = host.requiredHeight (400);
            };
            editor->setSize (640, 480);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expectEquals (notifications, 1);
            auto* viewport = dynamic_cast<juce::Viewport*> (host.getChildComponent (0));
            expect (viewport != nullptr);
            if (viewport != nullptr)
            {
                expectEquals (measuredHeight, 480 + viewport->getScrollBarThickness());
                expectEquals (host.requiredHeight (400), measuredHeight);
            }
            host.onSizeChanged = {};
        }

        beginTest ("fixed native editors retain one-to-one clipping, hit and focus coordinates in wide racks");
        {
            EditorProbe cocoa (true, true);
            PluginEditorHost host (cocoa);
            host.fitToRack (900);
            host.setBounds (0, 0, 900, host.requiredHeight (900));
            juce::Viewport rack;
            rack.setScrollBarsShown (false, false);
            rack.setViewedComponent (&host, false);
            rack.setSize (900, 240);
            juce::DocumentWindow container ("Native editor coordinates", juce::Colours::black, juce::DocumentWindow::closeButton);
            container.setUsingNativeTitleBar (true);
            container.setContentNonOwned (&rack, true);
            container.setVisible (true);
            auto* editor = cocoa.getActiveEditor();
            auto* native = dynamic_cast<juce::NSViewComponent*> (editor->getChildComponent (2));
            expect (native != nullptr);
            for (const auto scroll : { 0, 100 })
            {
                rack.setViewPosition (0, scroll);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                auto* view = static_cast<NSView*> (native->getView());
                auto* rootView = static_cast<NSView*> (container.getPeer()->getNativeHandle());
                const auto visible = NSIntersectionRect ([view visibleRect], [view bounds]);
                const auto painted = [view convertRect:visible toView:rootView];
                expectWithinAbsoluteError (painted.size.width, 640.0, 1.0);
                expectWithinAbsoluteError (painted.size.height, 240.0, 1.0);
                const auto inside = NSMakePoint (NSMidX (visible), NSMidY (visible));
                const auto outside = NSMakePoint (NSMidX (visible), NSMaxY (visible) + 10);
                expect ([rootView hitTest:[view convertPoint:inside toView:rootView]] == view);
                expect ([rootView hitTest:[view convertPoint:outside toView:rootView]] != view);
            }
            rack.setViewPosition (0, 0);
            juce::Rectangle<int> focusedArea;
            host.onEditorFocusChanged = [&] (juce::Rectangle<int> bounds)
            {
                focusedArea = bounds;
                if (bounds.getBottom() > rack.getViewArea().getBottom())
                    rack.setViewPosition (0, bounds.getBottom() - rack.getHeight());
            };
            editor->getChildComponent (0)->grabKeyboardFocus();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            editor->getChildComponent (0)->moveKeyboardFocusToSibling (true);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (editor->getChildComponent (1)->hasKeyboardFocus (false));
            expectWithinAbsoluteError (static_cast<float> (focusedArea.getBottom()), 308.0f, 1.0f,
                                       "Focus coordinates retain the native control geometry.");
            expect (rack.getViewArea().contains (focusedArea), "The bottom control must be fully revealed.");
            expect (rack.getViewPositionY() >= 68);
            host.onEditorFocusChanged = {};
            container.clearContentComponent();
            rack.setViewedComponent (nullptr, false);
        }

        beginTest ("OpenGL editors retain native size through narrow racks and visibility changes");
        {
            EditorProbe cocoa (true, true);
            PluginEditorHost host (cocoa);
            auto* editor = cocoa.getActiveEditor();
            auto* native = dynamic_cast<juce::NSViewComponent*> (editor->getChildComponent (2));
            JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wdeprecated-declarations")
            auto* view = [[NSOpenGLView alloc] initWithFrame:NSMakeRect (0, 0, 640, 320)];
            JUCE_END_IGNORE_WARNINGS_GCC_LIKE
            native->setView (view);
            [view release];
            juce::DocumentWindow container ("Native OpenGL editor", juce::Colours::black, juce::DocumentWindow::closeButton);
            container.setUsingNativeTitleBar (true);
            host.fitToRack (900);
            host.setSize (900, 450);
            container.setContentNonOwned (&host, true);
            container.setVisible (true);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expectEquals (editor->getWidth(), 640);
            expectEquals (host.requiredHeight (900), 320);
            auto* rootView = static_cast<NSView*> (container.getPeer()->getNativeHandle());
            const auto painted = [view convertRect:[view bounds] toView:rootView];
            expectWithinAbsoluteError (painted.size.width, 640.0, 1.0);
            expectWithinAbsoluteError (painted.size.height, 320.0, 1.0);
            host.fitToRack (320);
            host.setSize (320, host.requiredHeight (320));
            auto* viewport = dynamic_cast<juce::Viewport*> (host.getChildComponent (0));
            expectEquals (viewport->getViewedComponent()->getWidth(), 640);
            expectEquals (host.requiredHeight (320), 320 + viewport->getScrollBarThickness());
            viewport->setViewPosition (320, 0);
            expectEquals (viewport->getViewPositionX(), 320);
            native->setView (nullptr);
            host.setVisible (false);
            host.fitToRack (320);
            expectEquals (viewport->getViewedComponent()->getWidth(), 640,
                          "Removing the hidden native surface preserves the editor size policy.");
            host.setVisible (true);
            host.showWindow();
            expectEquals (editor->getWidth(), 640);
            expectEquals (editor->getHeight(), 320);
            host.dock();
            host.fitToRack (900);
            expectEquals (host.requiredHeight (900), 320);
            container.clearContentComponent();
        }

        beginTest ("fixed-size editors retain readable height and regain their original floating dimensions");
        {
            EditorProbe fixed;
            PluginEditorHost host (fixed);
            auto* editor = fixed.getActiveEditor();
            expect (! editor->isResizable());
            host.setBounds (0, 0, 900, 450);
            host.fitToRack (900);
            expectEquals (editor->getWidth(), 640);
            expectEquals (editor->getHeight(), 320);
            expectEquals (host.requiredHeight (900), 320);
            expectEquals (host.getChildComponent (0)->getWidth(), 640);
            expectEquals (host.getChildComponent (0)->getX(), 130, "A fixed native editor is centered in a wider rack");
            host.fitToRack (320);
            host.setSize (320, host.requiredHeight (320));
            auto* viewport = dynamic_cast<juce::Viewport*> (host.getChildComponent (0));
            expect (viewport != nullptr);
            if (viewport != nullptr)
            {
                expectEquals (host.requiredHeight (320), 320 + viewport->getScrollBarThickness());
                expect (viewport->getHorizontalScrollBar().isVisible());
                viewport->setViewPosition (320, 0);
                expectEquals (viewport->getViewPositionX(), 320);
            }
            host.showWindow();
            expectEquals (editor->getWidth(), 640);
            expectEquals (editor->getHeight(), 320);
            expectEquals (fixed.creations, 1);
        }
       #endif

        beginTest ("processors without a native editor use JUCE parameter controls");
        EditorProbe generic (false);
        {
            PluginEditorHost host (generic);
            expect (host.requiredHeight (500) > 0);
            host.showWindow();
            host.dock();
            expectEquals (generic.creations, 1);
        }
    }
} pluginEditorHostTests;
} // namespace
