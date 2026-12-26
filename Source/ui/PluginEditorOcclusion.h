#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <optional>

// ChangeBroadcaster outlives Component's deletion notifications so observers can detach.
class PluginEditorOcclusion final : public juce::ChangeBroadcaster, public juce::Component,
                                    private juce::ComponentListener
{
public:
    PluginEditorOcclusion() { setInterceptsMouseClicks (false, false); }
    ~PluginEditorOcclusion() override
    {
        if (tooltip != nullptr) tooltip->removeComponentListener (this);
    }

    void watchTooltip (juce::TooltipWindow& window)
    {
        if (tooltip != nullptr) tooltip->removeComponentListener (this);
        tooltip = &window;
        tooltip->addComponentListener (this);
        tooltipChanged();
    }

    [[nodiscard]] juce::RectangleList<int> tooltipRegionsIn (const juce::Component& editor)
    {
        juce::RectangleList<int> result;
        if (tooltip == nullptr || ! tooltip->isShowing() || tooltip->getPeer() != editor.getPeer()
            || ! editor.getLocalBounds().intersects (editor.getLocalArea (tooltip, tooltip->getLocalBounds())))
            return result;

        // Keep transparent corners over the plug-in. All editors share one mask per tip.
        if (! tooltipMask)
            tooltip->createComponentSnapshot (tooltip->getLocalBounds()).createSolidAreaMask (tooltipMask.emplace(), 0.5f);
        for (const auto& area : *tooltipMask)
            result.add (editor.getLocalArea (tooltip, area));
        return result;
    }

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
    void tooltipChanged()
    {
        tooltipMask.reset();
        sendSynchronousChangeMessage();
    }
    void componentMovedOrResized (juce::Component& c, bool, bool) override
    {
        if (c.isVisible()) tooltipChanged();
    }
    void componentVisibilityChanged (juce::Component&) override { tooltipChanged(); }
    void componentBeingDeleted (juce::Component&) override
    {
        tooltip = nullptr;
        tooltipChanged();
    }

    juce::TooltipWindow* tooltip = nullptr;
    std::optional<juce::RectangleList<int>> tooltipMask;
    juce::RectangleList<int> regions;
};
