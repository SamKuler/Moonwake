#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class RackIconButton final : public juce::Button
{
public:
    using SkinPainter = std::function<bool (juce::Graphics&, bool, bool)>;

    explicit RackIconButton (juce::String nameToUse)
        : Button (std::move (nameToUse))
    {
    }

    void setModelToggleState (bool value)
    {
        // Restored values remain visible while this button or its rack is disabled.
        getToggleStateValue() = value;
        setToggleState (value, juce::dontSendNotification);
        repaint();
    }

    void enablementChanged() override
    {
        juce::Button::enablementChanged();
        // Synchronize JUCE's click state before the first interaction after loading.
        if (isEnabled()) setToggleState (getToggleState(), juce::dontSendNotification);
    }

    void setSkinPainter (SkinPainter painterToUse)
    {
        skinPainter = std::move (painterToUse);
    }

    void paintButton (juce::Graphics& g, bool isMouseOverButton, bool isButtonDown) override
    {
        if (skinPainter)
            static_cast<void> (skinPainter (g, isMouseOverButton, isButtonDown));
    }

    void focusGained (FocusChangeType cause) override
    {
        juce::Button::focusGained (cause);
        if (onFocusGained) onFocusGained();
    }
    std::function<void()> onFocusGained;

private:
    SkinPainter skinPainter;
};
