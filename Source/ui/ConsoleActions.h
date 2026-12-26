#pragma once

#include "SourcePanelActions.h"

namespace ConsoleActions
{
inline int width (const juce::Button& button, int textWidth)
{
    return isIconOnlyAction (button) ? 32 : textWidth;
}

// The skin supplies the button material. The host can change its glyph as the action changes.
class Toolbar
{
public:
    Toolbar (JuceSkinAdapter& skin, const juce::Component& mixer, bool light)
        : adapter (skin), owner (mixer), style (light ? "textButton.listeningIconNeutral" : "textButton.studioIconNeutral") {}

    void apply (juce::Button& button, const char* material, const char* fallback = "strip.action",
                const char* glyph = nullptr) const
    {
        constexpr auto target = SkinRenderTarget::channelMixer;
        if (adapter.hasSlotStyle (owner, target, "view.icon"))
        {
            const auto text = adapter.hasSlotStyle (owner, target, fallback) ? fallback : "strip.action";
            adapter.applyActionIcon (button, owner, target, "view.icon", text, material);
        }
        else
        {
            auto& properties = button.getProperties();
            const auto slot = "icon." + juce::String (material);
            properties.set (JuceSkinAdapter::styleProperty, style);
            if (! adapter.hasSlotStyle (button, SkinRenderTarget::textButton, slot))
                properties.set (JuceSkinAdapter::styleProperty, "textButton.iconNeutral");
            const bool icon = adapter.hasSlotStyle (button, SkinRenderTarget::textButton, slot);
            if (! icon) adapter.applySlotStyle (button, owner, target, fallback, "strip.action");
            properties.set (SkinComponentBindings::iconNameProperty, icon ? material : "");
            properties.set (SkinComponentBindings::iconPresentationProperty, icon ? "only" : "text");
        }
        if (glyph) setActionGlyph (button, glyph);
    }

private:
    JuceSkinAdapter& adapter;
    const juce::Component& owner;
    const juce::String style;
};
}
