#pragma once

#include "ui/JuceSkinAdapter.h"
#include "skin/SkinComponentBindings.h"

inline int sourcePanelLength (const JuceSkinAdapter& skin, const juce::Component& owner,
                              SkinRenderTarget target, juce::StringRef token, int fallback, int minimum, int maximum)
{
    const auto value = skin.metricTokenFor (owner, target, token, static_cast<float> (fallback));
    return juce::roundToInt (juce::jlimit (static_cast<float> (minimum), static_cast<float> (maximum), value));
}

inline bool paintSourceSurface (juce::Graphics& g, JuceSkinAdapter& skin, const juce::Component& owner,
                                SkinRenderTarget target, juce::StringRef slot, juce::Rectangle<int> bounds,
                                bool hover = false, bool dragging = false)
{
    if (bounds.isEmpty() || ! g.clipRegionIntersects (bounds) || ! skin.hasSlotStyle (owner, target, slot)) return false;
    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (bounds);
    SkinRenderContext context;
    context.bounds = context.contentBounds = bounds.toFloat();
    context.state.enabled = owner.isEnabled();
    context.state.hover = hover;
    context.state.pressed = context.state.dragging = dragging;
    return skin.drawCustomSlot (g, owner, target, slot, SkinRenderTarget::surface, context);
}

inline bool isIconOnlyAction (const juce::Button& button)
{
    return button.getProperties()[SkinComponentBindings::iconPresentationProperty].toString() == "only";
}

inline void setActionGlyph (juce::Button& button, const juce::String& glyph)
{
    if (button.getProperties().set (SkinComponentBindings::iconGlyphProperty, glyph))
        button.repaint();
}

inline int sourceTextActionWidth (JuceSkinAdapter& skin, juce::Button& button, int height,
                                  int minimumInset, const juce::String& caption = {})
{
    SkinRenderContext context;
    context.bounds = { 0, 0, 256.0f, static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.primaryText = caption.isNotEmpty() ? caption : button.getButtonText();
    const auto target = dynamic_cast<juce::ToggleButton*> (&button) ? SkinRenderTarget::toggleButton : SkinRenderTarget::textButton;
    const auto style = skin.textStyleFor (button, target, context);
    const auto font = style ? style->font : button.getLookAndFeel().getPopupMenuFont();
    const int inset = style ? juce::roundToInt (context.bounds.getWidth() - style->bounds.getWidth()) : 0;
    return juce::GlyphArrangement::getStringWidthInt (font, context.primaryText)
        + juce::jmax (minimumInset, inset);
}

inline int sourceActionWidth (JuceSkinAdapter& skin, juce::Button& button, int height,
                              const juce::String& caption = {})
{
    return isIconOnlyAction (button) ? juce::jmax (32, height)
                                    : sourceTextActionWidth (skin, button, height, height, caption);
}

inline void placeSourceActions (JuceSkinAdapter& skin, juce::Rectangle<int>& line, int gap,
                                std::initializer_list<juce::Button*> buttons, bool trailing = false)
{
    juce::FlexBox group;
    int preferred = 0;
    for (auto* button : buttons)
    {
        const int width = sourceActionWidth (skin, *button, line.getHeight());
        auto item = juce::FlexItem (*button).withWidth (static_cast<float> (width));
        const int margin = group.items.isEmpty() ? 0 : gap;
        item.margin.left = static_cast<float> (margin);
        group.items.add (item);
        preferred += width + margin;
    }
    auto bounds = trailing ? line.removeFromRight (preferred) : line.removeFromLeft (preferred);
    group.performLayout (bounds);
}
