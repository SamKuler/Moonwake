#pragma once

#include "JuceSkinAdapter.h"

// Tracks input before the focused control consumes it; controls keep their native key handling.
class SkinInputScope final : private juce::MouseListener,
                             private juce::KeyListener,
                             private juce::FocusChangeListener
{
public:
    explicit SkinInputScope (juce::Component& rootToUse) : root (rootToUse)
    {
        root.getProperties().set (JuceSkinAdapter::focusVisibleProperty, false);
        root.addKeyListener (this);
        auto& desktop = juce::Desktop::getInstance();
        // Popup menus receive clicks outside the page and can return focus to their opener.
        desktop.addGlobalMouseListener (this);
        desktop.addFocusChangeListener (this);
        watchFocusedComponent();
    }

    ~SkinInputScope() override
    {
        auto& desktop = juce::Desktop::getInstance();
        desktop.removeGlobalMouseListener (this);
        desktop.removeFocusChangeListener (this);
        if (focused != nullptr) focused->removeKeyListener (this);
        root.removeKeyListener (this);
    }

    std::function<void()> onKeyboardActivity;

private:
    void setKeyboardInput (bool value)
    {
        if (static_cast<bool> (root.getProperties()[JuceSkinAdapter::focusVisibleProperty]) == value) return;
        root.getProperties().set (JuceSkinAdapter::focusVisibleProperty, value);
        root.repaint();
    }

    void mouseDown (const juce::MouseEvent&) override
    {
        setKeyboardInput (false);
        watchFocusedComponent();
    }

    void mouseUp (const juce::MouseEvent&) override { watchFocusedComponent(); }

    bool keyPressed (const juce::KeyPress&, juce::Component*) override
    {
        setKeyboardInput (true);
        if (onKeyboardActivity) onKeyboardActivity();
        return false;
    }

    void globalFocusChanged (juce::Component*) override { watchFocusedComponent(); }

    void watchFocusedComponent()
    {
        auto* next = juce::Component::getCurrentlyFocusedComponent();
        if (next == &root || ! root.isParentOf (next)) next = nullptr;
        if (focused == next) return;
        if (focused != nullptr) focused->removeKeyListener (this);
        focused = next;
        if (focused != nullptr) focused->addKeyListener (this);
    }

    juce::Component& root;
    juce::Component::SafePointer<juce::Component> focused;

    JUCE_DECLARE_NON_COPYABLE (SkinInputScope)
};
