#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class AppTooltipWindow final : public juce::TooltipWindow
{
public:
    explicit AppTooltipWindow (juce::Component& content)
        : TooltipWindow (nullptr, 600), owner (content) {}
    juce::String getTipFor (juce::Component& component) override
    {
        return owner.getPeer() != nullptr && component.getPeer() == owner.getPeer()
            ? TooltipWindow::getTipFor (component) : juce::String {};
    }
private:
    juce::Component& owner;
};
