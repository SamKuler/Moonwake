#pragma once

#include "JuceSkinAdapter.h"

#include <juce_gui_basics/juce_gui_basics.h>

class AppTooltipWindow final : public juce::TooltipWindow
{
public:
    explicit AppTooltipWindow (juce::Component& content)
        : TooltipWindow (&content, 600), owner (content)
    {
        setOpaque (false);
        setInterceptsMouseClicks (false, false);
    }
    juce::String getTipFor (juce::Component& component) override
    {
        const auto tip = owner.getPeer() != nullptr && component.getPeer() == owner.getPeer()
            ? TooltipWindow::getTipFor (component) : juce::String {};
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
            adapter->setTooltipTarget (tip.isNotEmpty() ? &component : nullptr, &owner);
        return tip;
    }
    void mouseExit (const juce::MouseEvent&) override { hideTip(); }
private:
    juce::Component& owner;
};
