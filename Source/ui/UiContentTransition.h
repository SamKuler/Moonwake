#pragma once

#include "JuceSkinAdapter.h"
#include "UiMotionImage.h"
#include "UiValueAnimation.h"

class UiContentTransition final : public juce::Component, private juce::ComponentListener
{
public:
    UiContentTransition (juce::Component& component, JuceSkinAdapter& skin, SkinRenderTarget renderTarget)
        : owner (component), adapter (skin), target (renderTarget)
    {
        setInterceptsMouseClicks (false, false);
        setAccessible (false);
        owner.addChildComponent (*this);
        owner.addComponentListener (this);
    }

    ~UiContentTransition() override
    {
        owner.removeComponentListener (this);
        animation.cancel();
    }

    void replace (juce::Rectangle<int> area, const std::function<void()>& change)
    {
        if (changing) { change(); return; }
        const juce::ScopedValueSetter<bool> guard (changing, true);
        const auto originalBounds = owner.getLocalBounds();
        area = area.getIntersection (originalBounds);
        const auto duration = adapter.pageFadeDurationFor (owner, target);
        if (duration <= 0 || ! owner.isShowing() || area.isEmpty())
        {
            finish();
            change();
            return;
        }
        // Include the ancestor backdrop and any unfinished fade. The outgoing
        // composite can then fade over live content without a translucent flash.
        auto* root = owner.getTopLevelComponent();
        const auto rootArea = root->getLocalArea (&owner, area);
        auto outgoing = root->createComponentSnapshot (rootArea, true, UiMotionImage::snapshotScale (*root, rootArea));
        finish();
        change();
        // A mode change can resize its own window to fit new controls and readouts.
        if (owner.getLocalBounds() != originalBounds) return;
        image = std::move (outgoing);
        setBounds (area);
        setAlpha (1.0f);
        setVisible (true);
        toFront (false);
        animation.start (1.0f, 0.0f, duration, [this] (float alpha)
        {
            if (! owner.isShowing() || adapter.pageFadeDurationFor (owner, target) <= 0) finish();
            else setAlpha (alpha);
        }, [this] { finish(); });
    }

    void finish()
    {
        animation.cancel();
        setVisible (false);
        image = {};
    }

    void paint (juce::Graphics& graphics) override
    {
        graphics.drawImage (image, getLocalBounds().toFloat());
    }

private:
    void componentMovedOrResized (juce::Component&, bool, bool resized) override
    {
        if (resized && ! changing) finish();
    }
    void componentVisibilityChanged (juce::Component&) override
    {
        if (! owner.isShowing()) finish();
    }
    void componentParentHierarchyChanged (juce::Component&) override { if (! changing) finish(); }

    juce::Component& owner;
    JuceSkinAdapter& adapter;
    SkinRenderTarget target;
    UiValueAnimation animation;
    juce::Image image;
    bool changing = false;
};
