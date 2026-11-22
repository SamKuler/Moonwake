#include "ui/ScrollBarAutoFade.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace
{
class ScrollBarAutoFadeTests final : public juce::UnitTest
{
public:
    ScrollBarAutoFadeTests() : UnitTest ("ScrollBarAutoFade", "ui") {}

    void runTest() override
    {
        beginTest ("idle fade preserves scrolling geometry and scrolling reveals the thumb");
        juce::Component window, content;
        juce::Viewport viewport;
        window.setBounds (juce::Rectangle<int> (160, 120).withPosition (
            juce::Desktop::getMousePosition() - juce::Point<int> (200, 200)));
        window.addAndMakeVisible (viewport);
        viewport.setBounds (window.getLocalBounds());
        viewport.setScrollBarThickness (12);
        viewport.setViewedComponent (&content, false);
        content.setSize (120, 2000);
        window.addToDesktop (juce::ComponentPeer::windowIsTemporary);
        window.setVisible (true);
        auto& bar = viewport.getVerticalScrollBar();
        const auto gutter = bar.getBounds();
        const auto visibleArea = viewport.getViewArea();
        const auto waitUntil = [] (const std::function<bool()>& ready)
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1800;
            while (! ready() && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            return ready();
        };
        {
            ScrollBarAutoFade fade (bar, [] { return false; });
            expect (waitUntil ([&] { return bar.getAlpha() == 0.0f; }));
            expect (bar.isVisible());
            expect (bar.getBounds() == gutter);
            expect (viewport.getViewArea() == visibleArea);
            expect (viewport.getComponentAt (gutter.getCentre()) == &bar,
                    "A transparent scrollbar retains its pointer hit area.");
            viewport.setViewPosition (0, 200);
            expectEquals (viewport.getViewPositionY(), 200);
            expectEquals (bar.getAlpha(), 1.0f);
            expect (fade.isActive());
        }
        expectEquals (bar.getAlpha(), 1.0f);

        beginTest ("reduced motion hides after the idle delay and stops its timer");
        {
            ScrollBarAutoFade fade (bar, [] { return true; });
            expect (waitUntil ([&] { return bar.getAlpha() == 0.0f; }));
            expect (! fade.isActive());
            expect (bar.isVisible() && bar.getBounds() == gutter);
        }
        beginTest ("deleting a scrollbar cancels pending fading safely");
        auto transient = std::make_unique<juce::ScrollBar> (true);
        window.addAndMakeVisible (*transient);
        transient->setBounds (0, 0, 12, 80);
        transient->setRangeLimits (0, 1000);
        transient->setCurrentRange (0, 100);
        auto fade = std::make_unique<ScrollBarAutoFade> (*transient, [] { return false; });
        expect (fade->isActive());
        transient.reset();
        expect (fade->component() == nullptr);
        expect (! fade->isActive());
        window.removeFromDesktop();
    }
};

static ScrollBarAutoFadeTests scrollBarAutoFadeTests;
}
