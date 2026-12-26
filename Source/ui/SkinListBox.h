#pragma once

#include "JuceSkinAdapter.h"

class SkinListBox : public juce::ListBox
{
public:
    void mouseEnter (const juce::MouseEvent& event) override { mouseMove (event); }
    void mouseMove (const juce::MouseEvent& event) override
    {
        movePointer (event.getEventRelativeTo (this).getPosition());
    }
    void mouseDrag (const juce::MouseEvent& event) override { mouseMove (event); }
    void mouseExit (const juce::MouseEvent&) override
    {
        pressedRow = -1;
        movePointer ({ -1, -1 });
    }
    void mouseDown (const juce::MouseEvent& event) override
    {
        mouseMove (event);
        if (isEnabled() && event.mods.isLeftButtonDown() && ! event.mods.isPopupMenu())
        {
            pressedRow = rowUnderPointer();
            if (pressedRow >= 0) repaintRow (pressedRow);
        }
    }
    void mouseUp (const juce::MouseEvent& event) override
    {
        mouseMove (event);
        if (pressedRow >= 0) repaintRow (pressedRow);
        pressedRow = -1;
        if (event.eventComponent == this) juce::ListBox::mouseUp (event);
    }
    void enablementChanged() override
    {
        pressedRow = -1;
        repaint();
    }
    void visibilityChanged() override
    {
        if (! isVisible())
        {
            pointer = { -1, -1 };
            pressedRow = -1;
        }
        juce::ListBox::visibilityChanged();
    }
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    void focusOfChildComponentChanged (FocusChangeType) override { repaint(); }

protected:
    SkinListBox (const juce::String& title, JuceSkinAdapter* skin, SkinRenderTarget listTarget)
        : juce::ListBox (title), adapter (skin), target (listTarget)
    {
        getViewport()->addMouseListener (this, true);
    }

    ~SkinListBox() override { getViewport()->removeMouseListener (this); }

    [[nodiscard]] SkinControlState readOnlyRowState (int row, bool available) const
    {
        SkinControlState state;
        state.enabled = isEnabled() && available;
        state.hover = state.enabled && row == rowUnderPointer();
        return state;
    }

    [[nodiscard]] SkinControlState rowState (int row, bool selected, bool available = true) const
    {
        auto state = readOnlyRowState (row, available);
        state.selected = selected;
        state.pressed = state.hover && row == pressedRow;
        state.focused = state.enabled && selected && JuceSkinAdapter::hasVisibleKeyboardFocus (*this, true);
        return state;
    }

    bool drawSlot (juce::Graphics& graphics, const SkinResolvedRowLayout& layout,
                   const juce::String& slot, const juce::String& text,
                   const juce::String& key, const SkinRenderContext* row = nullptr) const
    {
        const auto frame = layout.slots.find (slot);
        if (frame == layout.slots.end() || frame->second.isEmpty()) return false;
        SkinRenderContext context;
        context.bounds = context.contentBounds = frame->second;
        context.primaryText = text;
        if (row != nullptr)
        {
            context.state = row->state;
            context.extraLookup = row->extraLookup;
        }
        else context.state.enabled = isEnabled();
        return adapter->drawCustomSlot (graphics, *this, target, slot,
            slot == "row.surface" ? SkinRenderTarget::surface : SkinRenderTarget::label,
            std::move (context), key);
    }

    JuceSkinAdapter* const adapter;

private:
    // Resolve in list coordinates so a stationary pointer follows the visible row as the viewport scrolls.
    int rowUnderPointer() const
    {
        auto* viewport = getViewport();
        const auto contentPoint = viewport->getViewedComponent()->getLocalPoint (this, pointer);
        return viewport->getViewArea().contains (contentPoint) ? getRowContainingPosition (pointer.x, pointer.y) : -1;
    }

    void movePointer (juce::Point<int> next)
    {
        const auto before = rowUnderPointer();
        pointer = next;
        const auto after = rowUnderPointer();
        if (before == after) return;
        if (before >= 0) repaintRow (before);
        if (after >= 0) repaintRow (after);
    }

    const SkinRenderTarget target;
    juce::Point<int> pointer { -1, -1 };
    int pressedRow = -1;
};
