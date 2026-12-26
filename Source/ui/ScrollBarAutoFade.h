#pragma once

#include "UiValueAnimation.h"
#include <juce_gui_basics/juce_gui_basics.h>

class ScrollBarAutoFade final : private juce::Timer,
                                private juce::ScrollBar::Listener,
                                private juce::MouseListener,
                                private juce::ComponentListener,
                                private juce::FocusChangeListener
{
public:
    using Duration = std::function<int (juce::StringRef, int)>;
    ScrollBarAutoFade (juce::ScrollBar& component, std::function<bool()> reduceMotionToUse,
                       Duration durationToUse = [] (juce::StringRef, int fallback) { return fallback; },
                       std::function<juce::String()> easingToUse = {})
        : bar (&component), reduceMotion (std::move (reduceMotionToUse)), duration (std::move (durationToUse)),
          easing (std::move (easingToUse))
    {
        hadFocus = bar->hasKeyboardFocus (true);
        bar->addListener (this);
        bar->addMouseListener (this, true);
        bar->addComponentListener (this);
        juce::Desktop::getInstance().addFocusChangeListener (this);
        reveal();
    }

    ~ScrollBarAutoFade() override
    {
        stopTimer();
        fade.cancel();
        juce::Desktop::getInstance().removeFocusChangeListener (this);
        if (bar != nullptr)
        {
            bar->removeListener (this);
            bar->removeMouseListener (this);
            bar->removeComponentListener (this);
            bar->setAlpha (1.0f);
        }
    }

    [[nodiscard]] juce::ScrollBar* component() const noexcept { return bar.getComponent(); }
    [[nodiscard]] bool isActive() const noexcept { return isTimerRunning() || fade.isRunning(); }

private:
    bool interacting() const
    {
        return bar != nullptr && (bar->isMouseOverOrDragging (true) || bar->hasKeyboardFocus (true));
    }

    void reveal()
    {
        stopTimer();
        fade.cancel();
        if (bar == nullptr) return;
        // Alpha leaves the viewport's gutter, visibility and pointer hit area intact.
        bar->setAlpha (1.0f);
        const auto delay = duration ("durations.scrollBar.delay", 900);
        if (bar->isShowing() && delay > 0) startTimer (delay);
    }

    void timerCallback() override
    {
        stopTimer();
        if (bar == nullptr || ! bar->isShowing() || interacting()) return;
        const auto safe = bar;
        if (easing) fade.setEasing (easing());
        fade.start (bar->getAlpha(), 0.0f, duration ("durations.scrollBar.fade", 220),
            [safe] (float value) { if (safe != nullptr) safe->setAlpha (value); }, {}, reduceMotion);
    }

    void scrollBarMoved (juce::ScrollBar*, double) override { reveal(); }
    void mouseEnter (const juce::MouseEvent&) override { reveal(); }
    void mouseExit (const juce::MouseEvent&) override { reveal(); }
    void mouseDown (const juce::MouseEvent&) override { reveal(); }
    void mouseUp (const juce::MouseEvent&) override { reveal(); }
    void mouseDrag (const juce::MouseEvent&) override { reveal(); }
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override { reveal(); }

    void globalFocusChanged (juce::Component*) override
    {
        const auto focused = bar != nullptr && bar->hasKeyboardFocus (true);
        if (focused == hadFocus) return;
        hadFocus = focused;
        reveal();
    }

    void componentVisibilityChanged (juce::Component&) override { reveal(); }
    void componentParentHierarchyChanged (juce::Component&) override { reveal(); }
    void componentMovedOrResized (juce::Component&, bool, bool resized) override
    {
        if (resized) reveal();
    }
    void componentBeingDeleted (juce::Component&) override
    {
        // ScrollBar's listener storage has already been destroyed at this point.
        bar = nullptr;
        stopTimer();
        fade.cancel();
    }

    juce::Component::SafePointer<juce::ScrollBar> bar;
    std::function<bool()> reduceMotion;
    Duration duration;
    std::function<juce::String()> easing;
    UiValueAnimation fade;
    bool hadFocus = false;
};
