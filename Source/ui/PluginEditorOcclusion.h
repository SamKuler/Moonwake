#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>

// ChangeBroadcaster outlives Component's deletion notifications so observers can detach.
class PluginEditorOcclusion final : public juce::ChangeBroadcaster, public juce::Component
{
public:
    PluginEditorOcclusion() { setInterceptsMouseClicks (false, false); }

    // Input regions use parent coordinates; stored regions use this component's coordinates.
    void setRegions (juce::RectangleList<int> next)
    {
        next.consolidate();
        const auto bounds = next.getBounds();
        next.offsetAll (-bounds.getPosition());
        if (getBounds() == bounds && std::equal (regions.begin(), regions.end(), next.begin(), next.end()))
            return;
        regions = std::move (next);
        setBounds (bounds);
        setVisible (! regions.isEmpty());
        sendSynchronousChangeMessage();
    }

    [[nodiscard]] const juce::RectangleList<int>& getRegions() const noexcept { return regions; }

private:
    juce::RectangleList<int> regions;
};
