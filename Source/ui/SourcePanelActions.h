#pragma once

#include "ui/JuceSkinAdapter.h"

inline void placeSourceActions (JuceSkinAdapter& skin, juce::Rectangle<int>& line, int gap,
                                std::initializer_list<juce::Button*> buttons, bool trailing = false)
{
    juce::FlexBox group;
    int preferred = 0;
    for (auto* button : buttons)
    {
        SkinRenderContext context;
        context.bounds = { 0, 0, 256.0f, static_cast<float> (line.getHeight()) };
        context.contentBounds = context.bounds;
        context.primaryText = button->getButtonText();
        const auto target = dynamic_cast<juce::ToggleButton*> (button) ? SkinRenderTarget::toggleButton : SkinRenderTarget::textButton;
        const auto style = skin.textStyleFor (*button, target, context);
        const auto font = style ? style->font : button->getLookAndFeel().getPopupMenuFont();
        const int inset = style ? juce::roundToInt (context.bounds.getWidth() - style->bounds.getWidth()) : 0;
        const int width = juce::GlyphArrangement::getStringWidthInt (font, button->getButtonText())
            + juce::jmax (line.getHeight(), inset);
        auto item = juce::FlexItem (*button).withWidth (static_cast<float> (width));
        const int margin = group.items.isEmpty() ? 0 : gap;
        item.margin.left = static_cast<float> (margin);
        group.items.add (item);
        preferred += width + margin;
    }
    auto bounds = trailing ? line.removeFromRight (preferred) : line.removeFromLeft (preferred);
    group.performLayout (bounds);
}
