#pragma once

#include "JuceSkinAdapter.h"
#include "i18n/TranslationManager.h"

#include <cmath>

class NotificationLabel final : public juce::Label
{
public:
    NotificationLabel() { setRepaintsOnMouseActivity (true); }

    void setSeverity (bool isError)
    {
        // These tokens are part of the skin contract, independent of the spoken description.
        severity = isError ? "Error" : "Success";
        refreshDescription();
    }

    void clearSeverity() { severity.clear(); setDescription ({}); }
    const juce::String& skinSeverity() const noexcept { return severity; }
    void refreshDescription()
    {
        if (severity.isNotEmpty())
            setDescription (severity == "Error" ? I18n::tr ("player.error") : I18n::tr ("player.success"));
    }

    juce::Point<int> fit (const JuceSkinAdapter& skin, juce::Point<int> base, juce::Point<int> limit)
    {
        SkinRenderContext context;
        context.primaryText = getText();
        context.secondaryText = skinSeverity();
        const auto content = [&] (juce::Point<int> size)
        {
            return getBorderSize().subtractedFrom (juce::Rectangle<int> (size.x, size.y)).toFloat();
        };
        const auto measure = [&] (juce::Point<int> size)
        {
            context.bounds = juce::Rectangle<int> (size.x, size.y).toFloat();
            context.contentBounds = content (size);
            return skin.textStyleFor (*this, SkinRenderTarget::label, context);
        };
        auto style = measure (base);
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
            if (auto wider = measure ({ limit.x, base.y }); wider && wider->bounds.getWidth() > style->bounds.getWidth())
            {
                size.x = limit.x;
                style = wider;
                wrap();
            }
        }
        if (limit.y > base.y && visibleHeight() > style->bounds.getHeight())
        {
            const auto height = juce::jlimit (base.y, limit.y, static_cast<int> (std::ceil (visibleHeight() + style->verticalInset)));
            if (auto taller = measure ({ size.x, height }); taller && ! taller->bounds.isEmpty())
            {
                size.y = height;
                const auto rewrap = ! juce::approximatelyEqual (taller->bounds.getWidth(), style->bounds.getWidth())
                                 || taller->font != style->font;
                style = taller;
                if (rewrap) wrap();
            }
        }
        const auto textArea = style->bounds;
        pageSize = juce::jlimit (1, style->maxLines, static_cast<int> (textArea.getHeight() / style->font.getHeight()));
        firstLine = juce::jlimit (0, lastStart(), firstLine);
        scrollPosition = static_cast<float> (firstLine);
        thumb = style->colour.withMultipliedAlpha (0.45f);
        const auto width = juce::jlimit (1.f, 24.f, skin.metricTokenFor (*this, SkinRenderTarget::label, "metrics.notice.thumbWidth", 2.f));
        const auto gap = juce::jlimit (0.f, 24.f, skin.metricTokenFor (*this, SkinRenderTarget::label, "metrics.notice.thumbGap", 3.f));
        textRight = textArea.getRight();
        thumbArea = juce::Rectangle<float> (textRight + gap, textArea.getY(), width, textArea.getHeight())
                        .getIntersection (content (size));
        setTooltip (lastStart() > 0 ? I18n::tr ("player.scrollToRead") : I18n::tr ("player.clickToCopy"));
        repaint();
        return size;
    }

    int lineCount() const { return lines.size(); }
    juce::String displayText() const
    {
        return lines.isEmpty() ? getText() : lines.joinIntoString ("\n", firstLine, pageSize);
    }

    juce::Rectangle<float> textViewport (juce::Rectangle<float> content) const
    {
        if (hasThumb()) content.setRight (juce::jmin (content.getRight(), textRight));
        return content;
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
        if (! hasThumb()) return;
        const auto fraction = static_cast<float> (pageSize) / static_cast<float> (lines.size());
        const auto progress = static_cast<float> (firstLine) / static_cast<float> (lastStart());
        const auto height = juce::jmin (thumbArea.getHeight(), juce::jmax (8.f, thumbArea.getHeight() * fraction));
        const auto bounds = thumbArea.withHeight (height).translated (0, (thumbArea.getHeight() - height) * progress);
        if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
            skin && skin->hasSlotStyle (*this, SkinRenderTarget::label, "notice.thumb"))
        {
            juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (bounds.getSmallestIntegerContainer());
            SkinRenderContext context;
            context.bounds = context.contentBounds = bounds;
            skin->drawCustomSlot (g, *this, SkinRenderTarget::label, "notice.thumb", SkinRenderTarget::surface, context);
            return;
        }
        g.setColour (thumb);
        g.fillRoundedRectangle (bounds, 1.f);
    }

private:
    void textWasChanged() override
    {
        lines.clear();
        firstLine = 0;
        scrollPosition = 0;
    }
    int lastStart() const { return juce::jmax (0, lines.size() - pageSize); }
    bool hasThumb() const { return lastStart() > 0 && ! thumbArea.isEmpty(); }
    juce::String severity;
    juce::StringArray lines;
    juce::Rectangle<float> thumbArea;
    float textRight = 0;
    juce::Colour thumb;
    int firstLine = 0, pageSize = 1;
    float scrollPosition = 0;
};
