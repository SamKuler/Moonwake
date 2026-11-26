#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class SkinScrollViewport final : public juce::Viewport,
                                 private juce::FocusChangeListener
{
public:
    explicit SkinScrollViewport (const juce::String& name)
        : juce::Viewport (name), wheelListener (*this)
    {
        setWantsKeyboardFocus (false);
        setInterceptsMouseClicks (true, true);
        juce::Desktop::getInstance().addFocusChangeListener (this);
        juce::Desktop::getInstance().addGlobalMouseListener (&wheelListener);
    }

    ~SkinScrollViewport() override
    {
        juce::Desktop::getInstance().removeGlobalMouseListener (&wheelListener);
        juce::Desktop::getInstance().removeFocusChangeListener (this);
    }

    static void revealInViewports (juce::Component& component)
    {
        // Inner viewports move first so outer viewports see the updated position.
        for (auto* ancestor = component.getParentComponent(); ancestor != nullptr;
             ancestor = ancestor->getParentComponent())
            if (auto* viewport = dynamic_cast<SkinScrollViewport*> (ancestor))
                viewport->reveal (component);
    }

    void watchNestedViewports()
    {
        wheelListener.clear();
        if (auto* content = getViewedComponent()) wheelListener.observe (*content);
    }

private:
    class NestedWheelListener final : public juce::MouseListener,
                                      private juce::ComponentListener
    {
    public:
        explicit NestedWheelListener (SkinScrollViewport& viewport) : owner (viewport) {}
        ~NestedWheelListener() override { clear(); }
        void clear()
        {
            for (const auto& observed : contents)
                if (observed.component != nullptr) observed.component->removeComponentListener (this);
            contents.clear();
        }
        void observe (juce::Component& component)
        {
            if (auto* viewport = dynamic_cast<juce::Viewport*> (&component))
                if (auto* content = viewport->getViewedComponent())
                {
                    contents.push_back ({ content, -1 });
                    content->addComponentListener (this);
                }
            for (auto* child : component.getChildren()) observe (*child);
        }
        bool movedDuringWheel (const juce::Viewport& viewport) const
        {
            // Global listeners run after the target. A wheel event that moved the
            // inner viewport to its limit must not also move the outer page.
            for (const auto& observed : contents)
                if (observed.component == viewport.getViewedComponent())
                    return observed.wheel == juce::Desktop::getInstance().getMouseWheelMoveCounter();
            return false;
        }
        void mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
        {
            owner.forwardWheelAtBoundary (event, wheel);
        }
    private:
        void componentMovedOrResized (juce::Component& component, bool moved, bool) override
        {
            if (moved)
                for (auto& observed : contents)
                    if (observed.component == &component)
                        observed.wheel = juce::Desktop::getInstance().getMouseWheelMoveCounter();
        }
        struct ObservedContent
        {
            juce::Component::SafePointer<juce::Component> component;
            int wheel;
        };
        SkinScrollViewport& owner;
        std::vector<ObservedContent> contents;
    };

    static juce::Point<int> wheelDirection (juce::Viewport& viewport,
                                           const juce::MouseEvent& event,
                                           const juce::MouseWheelDetails& wheel)
    {
        const auto horizontal = viewport.getHorizontalScrollBar().isVisible();
        const auto vertical = viewport.getVerticalScrollBar().isVisible();
        const auto direction = [] (float delta) { return delta > 0.0f ? -1 : delta < 0.0f ? 1 : 0; };
        if (horizontal && vertical && wheel.deltaX != 0.0f && wheel.deltaY != 0.0f)
            return { direction (wheel.deltaX), direction (wheel.deltaY) };
        if (horizontal && (wheel.deltaX != 0.0f || event.mods.isShiftDown() || ! vertical))
            return { direction (wheel.deltaX != 0.0f ? wheel.deltaX : wheel.deltaY), 0 };
        return { 0, vertical ? direction (wheel.deltaY) : 0 };
    }

    static bool canMove (const juce::Viewport& viewport, juce::Point<int> direction)
    {
        const auto* content = viewport.getViewedComponent();
        if (content == nullptr) return false;
        const auto view = viewport.getViewArea();
        return (direction.x < 0 && view.getX() > 0)
            || (direction.x > 0 && view.getRight() < content->getWidth())
            || (direction.y < 0 && view.getY() > 0)
            || (direction.y > 0 && view.getBottom() < content->getHeight());
    }

    void forwardWheelAtBoundary (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
    {
        if (! isShowing() || event.eventComponent == nullptr
            || event.eventComponent->isCurrentlyBlockedByAnotherModalComponent()
            || ! isParentOf (event.eventComponent)
            || event.mods.isAltDown() || event.mods.isCtrlDown() || event.mods.isCommandDown()) return;
        auto* nested = event.eventComponent;
        while (nested != nullptr && dynamic_cast<juce::Viewport*> (nested) == nullptr)
            nested = nested->getParentComponent();
        if (nested == nullptr || nested == this) return;
        auto* page = nested->getParentComponent();
        while (page != nullptr && dynamic_cast<SkinScrollViewport*> (page) == nullptr)
            page = page->getParentComponent();
        if (page != this) return;

        // Native viewports consume wheel events at their limits. Route only that
        // blocked case; ordinary bubbling and a child's remaining range stay native.
        bool blocked = false;
        for (auto* current = nested; current != this; current = current->getParentComponent())
            if (auto* viewport = dynamic_cast<juce::Viewport*> (current))
            {
                const auto direction = wheelDirection (*viewport, event, wheel);
                if (direction.isOrigin()) continue;
                if (wheelListener.movedDuringWheel (*viewport)) return;
                if (canMove (*viewport, direction)) return;
                blocked = true;
                break;
            }
        if (! blocked) return;
        for (juce::Component* current = this; current != nullptr; current = current->getParentComponent())
            if (auto* viewport = dynamic_cast<juce::Viewport*> (current))
                if (canMove (*viewport, wheelDirection (*viewport, event, wheel)))
                {
                    viewport->mouseWheelMove (event.getEventRelativeTo (viewport), wheel);
                    return;
                }
    }

    NestedWheelListener wheelListener;

    void globalFocusChanged (juce::Component* focused) override
    {
        if (focused == nullptr || ! isShowing() || ! isParentOf (focused)) return;
        auto* nearest = focused->getParentComponent();
        while (nearest != nullptr && dynamic_cast<SkinScrollViewport*> (nearest) == nullptr)
            nearest = nearest->getParentComponent();
        if (nearest != this) return;

        revealInViewports (*focused);
    }

    void reveal (juce::Component& focused)
    {
        const auto* content = getViewedComponent();
        if (content == nullptr) return;
        const auto target = content->getLocalArea (&focused, focused.getLocalBounds());
        const auto view = getViewArea();
        const auto offset = [] (int start, int size, int viewStart, int viewSize)
        {
            if (start < viewStart || size > viewSize) return start;
            if (start + size > viewStart + viewSize) return start + size - viewSize;
            return viewStart;
        };
        setViewPosition (offset (target.getX(), target.getWidth(), view.getX(), view.getWidth()),
                         offset (target.getY(), target.getHeight(), view.getY(), view.getHeight()));
    }
};
