#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// A surface can expose several actions within one JUCE component.
class PointerTooltipClient : public juce::SettableTooltipClient
{
public:
    // Local coordinates. A narrow drag handle can use its surrounding panel.
    virtual juce::Rectangle<int> tooltipArea() const = 0;
};
