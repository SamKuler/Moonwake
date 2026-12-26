#pragma once

#include "JuceSkinAdapter.h"
#include "i18n/TranslationManager.h"

#include <cmath>

class NotificationLabel final : public juce::Label
{
public:
    juce::Point<int> fit (const JuceSkinAdapter& skin, juce::Point<int> base, juce::Point<int> limit)
    {
        SkinRenderContext context;
        context.primaryText = getText();
        context.secondaryText = getDescription();
        const auto measure = [&] (int width)
        {
            context.bounds = juce::Rectangle<int> (width, base.y).toFloat();
            context.contentBounds = getBorderSize().subtractedFrom (context.bounds.toNearestInt()).toFloat();
            return skin.textStyleFor (*this, SkinRenderTarget::label, context);
        };
        auto style = measure (base.x);
        lines.clear();
        if (! style || style->bounds.isEmpty())
        {
            setTooltip (getText() + "\n" + I18n::tr ("player.clickToCopy"));
            return base;
        }

        const auto wrap = [&]
        {
            const juce::detail::ShapedText shaped (context.primaryText, juce::detail::ShapedText::Options {}
                .withFont (style->font).withWordWrapWidth (style->bounds.getWidth())
                .withAllowBreakingInsideWord().withTrailingWhitespacesShouldFit (false));
            lines.clear();
            for (auto range : shaped.getLineTextRanges().getRanges())
                lines.add (context.primaryText.substring (static_cast<int> (range.getStart()),
                                                         static_cast<int> (range.getEnd())).trimEnd());
        };
        wrap();
        auto size = base;
        const auto visibleHeight = [&]
        {
            return static_cast<float> (juce::jmin (style->maxLines, lines.size())) * style->font.getHeight();
        };
        if (limit.x > base.x && visibleHeight() > style->bounds.getHeight())
        {
            if (auto wider = measure (limit.x); wider && wider->bounds.getWidth() > style->bounds.getWidth())
            {
                size.x = limit.x;
                style = wider;
                wrap();
            }
        }
        const auto inset = style->verticalInset;
        const auto lineHeight = style->font.getHeight();
        if (visibleHeight() > style->bounds.getHeight())
            size.y = juce::jlimit (base.y, limit.y, static_cast<int> (std::ceil (visibleHeight() + 2 * inset)));
        const auto innerHeight = static_cast<float> (size.y) - inset;
        pageSize = juce::jlimit (1, style->maxLines, static_cast<int> (innerHeight / lineHeight));
        firstLine = juce::jlimit (0, lastStart(), firstLine);
        scrollPosition = static_cast<float> (firstLine);
        thumb = style->colour.withMultipliedAlpha (0.45f);
        thumbArea = { style->bounds.getRight() + 3.0f, inset, 2.0f, innerHeight - inset };
        setTooltip (lastStart() > 0 ? I18n::tr ("player.scrollToRead") : I18n::tr ("player.clickToCopy"));
        repaint();
        return size;
    }

    int lineCount() const { return lines.size(); }
    juce::String displayText() const
    {
        return lines.isEmpty() ? getText() : lines.joinIntoString ("\n", firstLine, pageSize);
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (lastStart() == 0) return;
        scrollPosition = juce::jlimit (0.0f, static_cast<float> (lastStart()), scrollPosition - wheel.deltaY * 10.0f);
        firstLine = juce::roundToInt (scrollPosition);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        juce::Label::paint (g);
        if (lastStart() == 0) return;
        const auto fraction = static_cast<float> (pageSize) / static_cast<float> (lines.size());
        const auto progress = static_cast<float> (firstLine) / static_cast<float> (lastStart());
        const auto height = juce::jmax (8.f, thumbArea.getHeight() * fraction);
        const auto offset = (thumbArea.getHeight() - height) * progress;
        g.setColour (thumb);
        g.fillRoundedRectangle (thumbArea.withHeight (height).translated (0, offset), 1.f);
    }

private:
    void textWasChanged() override
    {
        lines.clear();
        firstLine = 0;
        scrollPosition = 0;
    }
    int lastStart() const { return juce::jmax (0, lines.size() - pageSize); }
    juce::StringArray lines;
    juce::Rectangle<float> thumbArea;
    juce::Colour thumb;
    int firstLine = 0, pageSize = 1;
    float scrollPosition = 0;
};
