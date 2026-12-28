#include "LyricsComponent.h"
#include "i18n/TranslationManager.h"

#include "JuceSkinAdapter.h"
#include "UiContentTransition.h"

#include <cmath>
#include <utility>

LyricsComponent::LyricsComponent()
{
    setWantsKeyboardFocus (true);
    I18n::bind (*this, [this]
    {
        setTitle (I18n::tr ("help.settings.lyrics"));
        setDescription (I18n::tr ("help.lyrics.instructions"));
        refreshTranslatedStatus();
        repaint();
    });
}

LyricsComponent::~LyricsComponent() { stopTimer(); }

bool LyricsComponent::compact() const
{
    return getProperties().getWithDefault (JuceSkinAdapter::presentationProperty, "document").toString() == "line";
}

bool LyricsComponent::reduceMotion() const
{
    const auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    return adapter && adapter->reduceMotionFor (*this, SkinRenderTarget::lyrics);
}

void LyricsComponent::setDocument (std::shared_ptr<const LyricsDocument> next, juce::String trackIdentity,
                                   std::optional<double> initialPosition, double endPosition)
{
    if (document == next && documentTrackIdentity == trackIdentity && ! initialPosition
        && juce::exactlyEqual (playbackEndPosition, endPosition)) return;
    stopTimer();
    if (annotationTransition) annotationTransition->finish();
    followResumeTime = 0;
    document = std::move (next);
    documentTrackIdentity = std::move (trackIdentity);
    if (initialPosition) playbackPosition = *initialPosition;
    playbackEndPosition = endPosition;
    activeLine = visibleLineAt (playbackPosition);
    keyboardLine = hoveredLine = -1;
    setMouseCursor (juce::MouseCursor::NormalCursor);
    scrollPosition = targetScroll = 0;
    setFollowing (true);
    rebuildRows();
    updateFollowPosition (false);
    repaint();
}

int LyricsComponent::visibleLineAt (double seconds) const
{
    auto index = document ? document->activeLineAt (seconds) : -1;
    if (index >= 0 && index == static_cast<int> (document->lines.size()) - 1)
    {
        const auto& last = document->lines.back();
        auto end = playbackEndPosition;
        if (! last.words.empty() && last.words.back().endSeconds > last.words.back().startSeconds)
            end = last.words.back().endSeconds;
        const auto hasVisibleText = last.text.isNotEmpty()
            || (showTranslation && last.translation.isNotEmpty())
            || (showRomanization && last.romanization.isNotEmpty());
        if (hasVisibleText && end > last.timeSeconds && seconds >= end)
            return static_cast<int> (document->lines.size());
    }
    while (index >= 0)
    {
        const auto& line = document->lines[static_cast<size_t> (index)];
        if (line.hasOriginalCue()
            || (showTranslation && line.translation.isNotEmpty())
            || (showRomanization && line.romanization.isNotEmpty())) break;
        --index;
    }
    return index;
}

void LyricsComponent::suspendPlaybackUpdates()
{
    if (playbackSuspended) return;
    playbackSuspended = true;
    // Manual browsing shares this timer and keeps its original idle deadline.
    if (following) stopTimer();
}

void LyricsComponent::setPlaybackPosition (double seconds, const juce::String& trackIdentity, double endPosition)
{
    if (documentTrackIdentity != trackIdentity) return;
    const auto resumed = std::exchange (playbackSuspended, false);
    if (! resumed && juce::exactlyEqual (playbackPosition, seconds) && juce::exactlyEqual (playbackEndPosition, endPosition)) return;
    playbackPosition = seconds;
    playbackEndPosition = endPosition;
    const auto next = visibleLineAt (seconds);
    if (activeLine == next && ! resumed)
    {
        if (! document || ! juce::isPositiveAndBelow (activeLine, static_cast<int> (document->lines.size()))) return;
        if (document->lines[static_cast<size_t> (activeLine)].words.empty()
            && (! desktopLineOverflows || reduceMotion())) return;
        if (displayedCueCount > 0 || compact()) repaint();
        else if (juce::isPositiveAndBelow (activeLine, static_cast<int> (rows.size())))
        {
            const auto& row = rows[static_cast<size_t> (activeLine)];
            repaint (juce::Rectangle<float> (0, row.y - scrollPosition, static_cast<float> (getWidth()), row.height)
                         .expanded (0, row.parts.empty() ? 0.0f : row.parts.front().glyphOutset).getSmallestIntegerContainer());
        }
        return;
    }
    const auto firstChanged = juce::jmax (0, juce::jmin (activeLine, next));
    const auto afterLastChanged = juce::jmin (static_cast<int> (rows.size()), juce::jmax (activeLine, next));
    for (int index = firstChanged; index < afterLastChanged; ++index)
        for (auto& part : rows[static_cast<size_t> (index)].parts) part.blurredText = {};
    activeLine = next;
    updateFollowPosition (! resumed);
    repaint();
}

bool LyricsComponent::setStatus (juce::String title, juce::String detail)
{
    statusTitleId.clear();
    statusDetailText = {};
    return setStatusText (std::move (title), std::move (detail));
}

void LyricsComponent::setTranslatedStatus (juce::String titleId, std::function<juce::String()> detail)
{
    statusTitleId = std::move (titleId);
    statusDetailText = std::move (detail);
    refreshTranslatedStatus();
}

void LyricsComponent::refreshTranslatedStatus()
{
    if (statusTitleId.isNotEmpty())
        setStatusText (I18n::tr (statusTitleId), statusDetailText ? statusDetailText() : juce::String {});
}

bool LyricsComponent::setStatusText (juce::String title, juce::String detail)
{
    if (statusTitle == title && statusDetail == detail) return false;
    statusTitle = std::move (title);
    statusDetail = std::move (detail);
    repaint();
    return true;
}

void LyricsComponent::setDisplayedCueCount (int count)
{
    const auto next = juce::jmax (0, count);
    if (next == displayedCueCount) return;
    displayedCueCount = next;
    rebuildRows();
    repaint();
}

void LyricsComponent::setFollowing (bool next)
{
    if (following == next) return;
    following = next;
    followResumeTime = 0;
    stopTimer();
    if (following) keyboardLine = -1;
    updateFollowPosition (! playbackSuspended);
    repaint();
    if (onFollowingChanged) onFollowingChanged (following);
}

void LyricsComponent::setSeekEnabled (bool enabled)
{
    if (seekEnabled == enabled) return;
    seekEnabled = enabled;
    updateHoveredLine();
    repaint();
}

void LyricsComponent::setFontFamily (juce::String family)
{
    auto next = getAppearance();
    next.fontFamily = std::move (family);
    setAppearance (next);
}

void LyricsComponent::setAppearance (LyricsAppearance next, std::optional<AppearanceMetrics> previewDefaults)
{
    next = next.normalised();
    if (next.fontFamily != appearance.fontFamily && next.fontFamily.isNotEmpty()
        && ! juce::Font::findAllTypefaceNames().contains (next.fontFamily)) next.fontFamily.clear();
    auto size = next.textSizePoints, gap = next.lineGapPoints;
    if (previewDefaults)
    {
        if (! size) size = previewDefaults->textSizePoints * next.textScale;
        if (! gap) gap = previewDefaults->lineGapPoints * next.lineSpacingScale;
    }
    if (appearance == next && size == textSizePoints && gap == lineGapPoints) return;
    if (appearance.fontFamily != next.fontFamily) fontFaces.clear();
    appearance = std::move (next);
    textSizePoints = size;
    lineGapPoints = gap;
    if (annotationTransition) annotationTransition->finish();
    rebuildRows();
    repaint();
}

void LyricsComponent::setContentOpacity (float opacity)
{
    if (juce::exactlyEqual (contentOpacity, opacity)) return;
    contentOpacity = opacity;
    repaint();
}

juce::Font LyricsComponent::textFont (const SkinFontValue& requested, float size) const
{
    auto effective = requested;
    effective.source.clear();
    effective.families.removeString (appearance.fontFamily);
    effective.families.insert (0, appearance.fontFamily);
    const auto found = std::find_if (fontFaces.begin(), fontFaces.end(),
        [&] (const auto& face) { return face.matches (effective); });
    if (found != fontFaces.end()) return SkinFontResolver::makeFont (*found, size);
    fontFaces.push_back (SkinFontResolver::resolve (effective, {}, effective.families));
    return SkinFontResolver::makeFont (fontFaces.back(), size);
}

const char* LyricsComponent::roleName (Role role)
{
    switch (role)
    {
        case Role::original: return "original";
        case Role::romanization: return "romanization";
        case Role::translation: return "translation";
    }
    return "original";
}

juce::String LyricsComponent::slotFor (Role role) const
{
    if (! compact() && role != Role::original)
        if (const auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
        {
            const auto slot = "line." + juce::String (roleName (role));
            if (adapter->hasSlotStyle (*this, SkinRenderTarget::lyrics, slot)) return slot;
        }
    return "line.text";
}

bool LyricsComponent::hasTranslation() const
{
    return document && (document->plainTranslation.isNotEmpty()
        || std::any_of (document->lines.begin(), document->lines.end(), [] (const auto& line) { return line.translation.isNotEmpty(); }));
}

bool LyricsComponent::hasRomanization() const
{
    return document && (document->plainRomanization.isNotEmpty()
        || std::any_of (document->lines.begin(), document->lines.end(), [] (const auto& line) { return line.romanization.isNotEmpty(); }));
}

void LyricsComponent::setAnnotationsVisible (bool translation, bool romanization)
{
    if (showTranslation == translation && showRomanization == romanization) return;
    const auto change = [&]
    {
        showTranslation = translation;
        showRomanization = romanization;
        activeLine = visibleLineAt (playbackPosition);
        rebuildRows();
        repaint();
    };
    if (annotationTransition && ! compact()) annotationTransition->replace (getLocalBounds(), change);
    else change();
}

juce::String LyricsComponent::rowText (int index) const
{
    if (! juce::isPositiveAndBelow (index, static_cast<int> (rows.size()))) return {};
    juce::StringArray text;
    for (const auto& part : rows[static_cast<size_t> (index)].parts) text.add (part.text);
    return text.joinIntoString ("\n");
}

SkinRenderContext LyricsComponent::baseContextFor (int index, juce::Rectangle<float> bounds, int part,
                                                    const char* presentation) const
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = bounds;
    context.state.selected = index >= 0 && index == activeLine && document
        && index < static_cast<int> (document->lines.size());
    context.state.hover = index >= 0 && index == hoveredLine;
    const auto focusedLine = keyboardLine >= 0 ? keyboardLine : juce::jmax (0, activeLine);
    context.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (*this) && part <= 0
        && ((index >= 0 && index == focusedLine) || (index < 0 && rows.empty()));
    context.state.enabled = isEnabled();
    auto role = Role::original;
    if (juce::isPositiveAndBelow (index, static_cast<int> (rows.size())))
    {
        const auto& row = rows[static_cast<size_t> (index)];
        context.primaryText = row.text;
        if (juce::isPositiveAndBelow (part, static_cast<int> (row.parts.size())))
        {
            context.primaryText = row.parts[static_cast<size_t> (part)].text;
            role = row.parts[static_cast<size_t> (part)].role;
        }
    }
    else if (document && juce::isPositiveAndBelow (index, static_cast<int> (document->lines.size())))
        context.primaryText = document->lines[static_cast<size_t> (index)].text;
    context.extraLookup = [this, index, role, presentation] (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "lyrics.synced") return document && document->isSynced();
        if (path == "lyrics.following") return following;
        if (path == "lyrics.hasText") return ! rows.empty() || (document && document->isSynced());
        if (path == "lyrics.presentation") return juce::String (presentation ? presentation
            : displayedCueCount > 0 ? "desktop" : compact() ? "line" : "document");
        if (path == "lyrics.showTranslation") return showTranslation;
        if (path == "lyrics.showRomanization") return showRomanization;
        if (path == "line.role") return juce::String (roleName (role));
        if (path == "line.synced") return document && document->isSynced() && juce::isPositiveAndBelow (index, static_cast<int> (document->lines.size()));
        if (path == "line.index") return static_cast<double> (index);
        if (path == "line.active") return index >= 0 && index == activeLine && document
            && index < static_cast<int> (document->lines.size());
        if (path == "line.past") return index >= 0 && index < activeLine;
        if (path == "line.timeSeconds") return document && document->isSynced() && index >= 0
            && index < static_cast<int> (document->lines.size()) ? document->lines[static_cast<size_t> (index)].timeSeconds : 0.0;
        return extraContext ? extraContext (path) : std::nullopt;
    };
    return context;
}

SkinRenderContext LyricsComponent::contextFor (int index, juce::Rectangle<float> bounds, int part) const
{
    auto context = baseContextFor (index, bounds, part);
    context.textScale = appearance.textScale;
    if (appearance.fontFamily.isNotEmpty())
        context.textFont = [this] (const SkinFontValue& font, float size) { return textFont (font, size); };
    applyTextSize (context);
    return context;
}

void LyricsComponent::applyTextSize (SkinRenderContext& context) const
{
    if (! textSizePoints) return;
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (! adapter) return;
    auto original = context;
    original.textScale = 1.0f;
    const auto lookup = original.extraLookup;
    original.extraLookup = [lookup] (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "line.role") return juce::String ("original");
        return lookup ? lookup (path) : std::nullopt;
    };
    if (const auto style = adapter->slotTextStyleFor (*this, SkinRenderTarget::lyrics, "line.text", original))
        context.textScale = *textSizePoints / style->font.getHeight();
}

std::optional<LyricsComponent::AppearanceMetrics> LyricsComponent::getAppearanceMetrics() const
{
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (! adapter) return std::nullopt;
    const auto defaults = getSkinMetrics (*adapter);
    if (! defaults) return std::nullopt;
    return AppearanceMetrics { textSizePoints.value_or (defaults->textSizePoints * appearance.textScale),
                               lineGapPoints.value_or (defaults->lineGapPoints * appearance.lineSpacingScale) };
}

std::optional<LyricsComponent::AppearanceMetrics> LyricsComponent::getSkinMetrics (
    const JuceSkinAdapter& adapter, const juce::Component* playbackView, std::optional<double> playbackTime) const
{
    const auto& owner = playbackView ? *playbackView : *this;
    const auto bounds = owner.getLocalBounds().toFloat();
    const bool singleLine = owner.getProperties()[JuceSkinAdapter::presentationProperty].toString() == "line";
    const auto* presentation = playbackView ? (singleLine ? "line" : "document") : nullptr;
    const auto controls = adapter.controlStyleFor (owner, SkinRenderTarget::lyrics,
        baseContextFor (-1, bounds, -1, presentation));
    if (! controls || ! controls->lineGap || ! controls->padding) return std::nullopt;

    const auto current = playbackTime ? visibleLineAt (*playbackTime) : activeLine;
    const auto index = document && juce::isPositiveAndBelow (current, static_cast<int> (document->lines.size())) ? current : 0;
    const auto area = bounds.reduced (*controls->padding, displayedCueCount > 0 || singleLine ? *controls->padding : 0.0f);
    auto context = baseContextFor (index, area, -1, presentation);
    context.state.selected = true;
    context.extraLookup = [lookup = context.extraLookup] (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "line.active") return true;
        if (path == "line.past") return false;
        return lookup (path);
    };
    const auto text = adapter.slotTextStyleFor (owner, SkinRenderTarget::lyrics, "line.text", context);
    if (! text) return std::nullopt;
    return AppearanceMetrics { text->font.getHeight(), *controls->lineGap };
}

void LyricsComponent::rebuildRows()
{
    rows.clear();
    documentHeight = 0;
    desktopLineOverflows = false;
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (adapter == nullptr || getWidth() <= 0) return;
    const auto controls = adapter->controlStyleFor (*this, SkinRenderTarget::lyrics, contextFor (-1, getLocalBounds().toFloat()));
    if (! controls || ! controls->padding || ! controls->lineGap || ! controls->followAnchor || ! controls->followDurationMs) return;
    padding = *controls->padding;
    lineGap = lineGapPoints.value_or (*controls->lineGap * appearance.lineSpacingScale);
    followAnchor = *controls->followAnchor;
    followDurationMs = *controls->followDurationMs;
    const auto metric = [&] (const char* key, float fallback, float minimum, float maximum)
    {
        return juce::jlimit (minimum, maximum, adapter->metricTokenFor (*this, SkinRenderTarget::lyrics, key, fallback));
    };
    if (displayedCueCount > 0)
    {
        desktopLineHeightRatio = metric ("metrics.lyrics.desktop.lineHeightRatio", 1.28f, 1.0f, 2.5f);
        futureOpacity = metric ("metrics.lyrics.desktop.futureOpacity", 0.68f, 0.0f, 1.0f);
        pendingOpacity = metric ("metrics.lyrics.desktop.wordPendingOpacity", 0.65f, 0.0f, 1.0f);
        wordLift = metric ("metrics.lyrics.desktop.wordLift", 0.0f, 0.0f, 12.0f);
    }
    else
    {
        annotationGapRatio = metric ("metrics.lyrics.annotationGapRatio", 0.25f, 0.0f, 2.0f);
        pendingOpacity = metric ("metrics.lyrics.wordPendingOpacity", 0.52f, 0.0f, 1.0f);
        wordLift = metric ("metrics.lyrics.wordLift", 2.0f, 0.0f, 12.0f);
        if (compact())
        {
            pendingOpacity = metric ("metrics.lyrics.line.wordPendingOpacity", pendingOpacity, 0.0f, 1.0f);
            wordLift = metric ("metrics.lyrics.line.wordLift", wordLift, 0.0f, 12.0f);
        }
        blurDistance = metric ("metrics.lyrics.blurDistance", 0.44f, 0.05f, 1.0f);
        if (appearance.blur == LyricsAppearance::Blur::deep) blurDistance *= 0.27f / 0.44f;
        blurContrastLoss = metric ("metrics.lyrics.blurContrastLoss", 0.36f, 0.0f, 1.0f);
        blurContrastRate = metric ("metrics.lyrics.blurContrastRate", 6.0f, 0.0f, 20.0f);
    }
    const auto radius = controls->inactiveBlurRadius.value_or (0.0f);
    switch (appearance.blur)
    {
        case LyricsAppearance::Blur::off:      inactiveBlurRadius = 0; break;
        case LyricsAppearance::Blur::subtle:   inactiveBlurRadius = radius * 0.45f; break;
        case LyricsAppearance::Blur::standard:
        case LyricsAppearance::Blur::deep:     inactiveBlurRadius = radius; break;
    }
    rebuildEdgeMasks (controls->edgeFadeHeight.value_or (0.0f));
    if (! document) return;
    const auto makeRow = [&] (const juce::String& original, const juce::String& romanization, const juce::String& translation)
    {
        Row row { original, 0, 0, {} };
        const auto append = [&] (const juce::String& text, Role role)
        { if (text.isNotEmpty()) row.parts.push_back ({ text, role, 0, 0 }); };
        append (original, Role::original);
        if (showRomanization) append (romanization, Role::romanization);
        if (showTranslation) append (translation, Role::translation);
        rows.push_back (std::move (row));
    };
    if (document->isSynced())
        for (const auto& line : document->lines) makeRow (line.text, line.romanization, line.translation);
    else if (document->plainText.isNotEmpty())
        for (const auto& text : juce::StringArray::fromLines (document->plainText)) makeRow (text, {}, {});
    if (document->isSynced() && document->untimedOriginal.isNotEmpty()) makeRow (document->untimedOriginal, {}, {});
    if (showRomanization && document->plainRomanization.isNotEmpty()) makeRow ({}, document->plainRomanization, {});
    if (showTranslation && document->plainTranslation.isNotEmpty()) makeRow ({}, {}, document->plainTranslation);

    if (displayedCueCount > 0) return;
    const auto width = juce::jmax (1.0f, static_cast<float> (getWidth()) - padding * 2);
    float blankHeight = 0;
    auto y = document->isSynced() && ! compact() ? static_cast<float> (getHeight()) * followAnchor : padding;
    if (document->isSynced() && ! compact())
        if (const auto style = adapter->slotTextStyleFor (*this, SkinRenderTarget::lyrics, "line.text",
                                                        contextFor (-1, { padding, 0, width, 1 })))
            blankHeight = std::ceil (style->font.getHeight());
    if (document->isSynced() && ! compact()) y += blankHeight + lineGap;
    for (size_t i = 0; i < rows.size(); ++i)
    {
        if (document->isSynced() && ! compact() && i == document->lines.size())
            y += blankHeight + lineGap;
        auto& row = rows[i];
        row.y = y;
        for (size_t part = 0; part < row.parts.size(); ++part)
        {
            auto& segment = row.parts[part];
            segment.y = row.height;
            for (const auto selected : { false, true })
            {
                auto context = contextFor (static_cast<int> (i), { padding, 0, width, static_cast<float> (getHeight()) }, static_cast<int> (part));
                context.state.selected = selected;
                const auto lookup = context.extraLookup;
                context.extraLookup = [lookup, selected] (std::string_view path) -> std::optional<SkinExpressionValue>
                {
                    if (path == "line.active") return selected;
                    return lookup (path);
                };
                applyTextSize (context);
                if (segment.role == Role::original)
                    segment.glyphOutset = juce::jmax (segment.glyphOutset, std::ceil ((wordLift + 1.0f) * context.textScale));
                if (const auto style = adapter->slotTextStyleFor (*this, SkinRenderTarget::lyrics, slotFor (segment.role), context))
                {
                    const juce::detail::ShapedText shaped (segment.text, juce::detail::ShapedText::Options {}
                        .withFont (style->font).withWordWrapWidth (juce::jmax (1.0f, style->bounds.getWidth()))
                        .withTrailingWhitespacesShouldFit (false));
                    const auto lines = juce::jmax (size_t (1), shaped.getLineTextRanges().getRanges().size());
                    segment.requiresBatches |= lines > static_cast<size_t> (style->maxLines);
                    segment.height = juce::jmax (segment.height, std::ceil (style->font.getHeight() * static_cast<float> (lines)));
                }
            }
            row.height += segment.height;
            if (part + 1 < row.parts.size()) row.height += lineGap * annotationGapRatio;
        }
        // Source breaks occupy a row; hidden annotation-only cues remain collapsed.
        if (row.parts.empty() && document->isSynced() && i < document->lines.size())
        {
            const auto& line = document->lines[i];
            if (line.originalBreak || (line.text.isEmpty() && line.translation.isEmpty() && line.romanization.isEmpty()))
                row.height = blankHeight;
        }
        if (row.parts.empty() && ! document->isSynced())
            if (const auto style = adapter->slotTextStyleFor (*this, SkinRenderTarget::lyrics, "line.text", contextFor (static_cast<int> (i), { padding, 0, width, 1 })))
                row.height = style->font.getHeight();
        y += row.height + (row.height > 0 ? lineGap : 0);
    }
    documentHeight = y + (document->isSynced() && ! compact()
        ? static_cast<float> (getHeight()) * (1.0f - followAnchor) : padding);
    scrollPosition = juce::jlimit (0.0f, maximumScroll(), scrollPosition);
    updateFollowPosition (false);
    updateHoveredLine();
}

void LyricsComponent::rebuildEdgeMasks (float requestedHeight)
{
    const auto height = compact() ? 0.0f : juce::jmin (requestedHeight * contextFor (-1, getLocalBounds().toFloat()).textScale, static_cast<float> (getHeight()) * 0.25f);
    if (juce::approximatelyEqual (height, edgeFadeHeight)
        && (height <= 0 || topEdgeMask.getHeight() == getHeight())) return;
    edgeFadeHeight = height;
    topEdgeMask = bottomEdgeMask = {};
    if (height <= 0) return;

    // One alpha column per edge is stretched across the viewport and reused while scrolling.
    topEdgeMask = juce::Image (juce::Image::SingleChannel, 1, getHeight(), true);
    bottomEdgeMask = juce::Image (juce::Image::SingleChannel, 1, getHeight(), true);
    juce::Image::BitmapData top (topEdgeMask, juce::Image::BitmapData::writeOnly);
    juce::Image::BitmapData bottom (bottomEdgeMask, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < getHeight(); ++y)
    {
        // Zero slope at both ends keeps large, soft glyphs from revealing the viewport cut.
        const auto t = juce::jlimit (0.0f, 1.0f, static_cast<float> (y) / height);
        const auto alpha = static_cast<juce::uint8> (juce::roundToInt (255.0f * t * t * (3.0f - 2.0f * t)));
        *top.getPixelPointer (0, y) = alpha;
        *bottom.getPixelPointer (0, getHeight() - 1 - y) = alpha;
    }
}

float LyricsComponent::maximumScroll() const
{
    return juce::jmax (0.0f, documentHeight - static_cast<float> (getHeight()));
}

void LyricsComponent::updateFollowPosition (bool animate)
{
    if (! following || compact() || displayedCueCount > 0 || rows.empty() || ! document || ! document->isSynced()) return;
    targetScroll = activeLine >= 0 && activeLine < static_cast<int> (rows.size())
        ? juce::jlimit (0.0f, maximumScroll(), rows[static_cast<size_t> (activeLine)].y
            - static_cast<float> (getHeight()) * followAnchor)
        : 0.0f;
    if (activeLine == static_cast<int> (document->lines.size()))
    {
        const auto& last = rows[document->lines.size() - 1];
        targetScroll = juce::jlimit (0.0f, maximumScroll(), last.y + last.height
            + (last.height > 0 ? lineGap : 0) - static_cast<float> (getHeight()) * followAnchor);
    }
    if (! animate || followDurationMs <= 0 || reduceMotion())
    {
        stopTimer();
        scrollPosition = targetScroll;
        updateHoveredLine();
        focusActivation = activeLine >= 0 ? 1.0f : 0.0f;
        return;
    }
    lastAnimationTime = juce::Time::getMillisecondCounterHiRes();
    startTimerHz (60);
}

void LyricsComponent::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (! following)
    {
        const auto remaining = followResumeTime - now;
        if (remaining > 0)
            startTimer (juce::jmax (1, static_cast<int> (std::ceil (remaining))));
        else
            setFollowing (true);
        return;
    }
    const auto elapsed = juce::jmax (0.0, now - lastAnimationTime);
    lastAnimationTime = now;
    const auto progress = static_cast<float> (1.0 - std::exp (-5.0 * elapsed / juce::jmax (1.0f, followDurationMs)));
    scrollPosition += (targetScroll - scrollPosition) * progress;
    const float targetFocus = activeLine >= 0 ? 1.0f : 0.0f;
    focusActivation += (targetFocus - focusActivation) * progress;
    if (std::abs (targetScroll - scrollPosition) < 0.25f && std::abs (targetFocus - focusActivation) < 0.002f)
    {
        scrollPosition = targetScroll;
        focusActivation = targetFocus;
        stopTimer();
    }
    updateHoveredLine();
    repaint();
}

void LyricsComponent::resized() { rebuildRows(); }
void LyricsComponent::lookAndFeelChanged()
{
    fontFaces.clear();
    annotationTransition.reset();
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
        annotationTransition = std::make_unique<UiContentTransition> (*this, *adapter, SkinRenderTarget::lyrics);
    rebuildRows();
    repaint();
}
void LyricsComponent::focusGained (FocusChangeType) { repaint(); }
void LyricsComponent::focusLost (FocusChangeType) { repaint(); }
void LyricsComponent::enablementChanged()
{
    updateHoveredLine();
    for (auto& row : rows)
        for (auto& part : row.parts) part.blurredText = {};
    repaint();
}

void LyricsComponent::applyWordAnimation (SkinRenderContext& context, int index, int textOffset) const
{
    if (index != activeLine || ! document
        || ! juce::isPositiveAndBelow (index, static_cast<int> (document->lines.size()))) return;
    const auto& line = document->lines[static_cast<size_t> (index)];
    if (line.words.empty()) return;
    const float pending = pendingOpacity;
    const auto count = context.primaryText.length();
    // A very long cue can span multiple skin text layers. Keep one clock across the batches.
    const auto localProgress = [count, textOffset] (juce::Range<int> characters, double fraction)
    {
        const auto visible = characters.getIntersectionWith ({ textOffset, textOffset + count });
        const auto elapsed = fraction * characters.getLength() + characters.getStart() - visible.getStart();
        return static_cast<float> (juce::jlimit (0.0, 1.0, elapsed / juce::jmax (1, visible.getLength())));
    };
    const auto lift = reduceMotion() ? 0.0f : wordLift * context.textScale;
    context.primaryGlyphOutset = lift;
    context.primaryGlyphStyle = [this, index, textOffset, lift, pending, localProgress] (int character)
    {
        const auto& timedWords = document->lines[static_cast<size_t> (index)].words;
        const auto found = std::lower_bound (timedWords.begin(), timedWords.end(), character + textOffset,
            [] (const auto& word, int position) { return word.characters.getEnd() <= position; });
        if (found == timedWords.end() || ! found->characters.contains (character + textOffset))
            return SkinRenderContext::GlyphStyle {};
        const auto duration = found->endSeconds - found->startSeconds;
        const auto progress = duration > 0.0
            ? juce::jlimit (0.0, 1.0, (playbackPosition - found->startSeconds) / duration)
            : (playbackPosition >= found->startSeconds ? 1.0 : 0.0);
        return SkinRenderContext::GlyphStyle { found->characters - textOffset, localProgress (found->characters, progress), pending,
            lift * static_cast<float> (std::sin (juce::MathConstants<double>::pi * progress)) };
    };
}

void LyricsComponent::drawPart (juce::Graphics& graphics, int index, int part,
                                juce::Rectangle<float> bounds, bool inactive)
{
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (! adapter) return;
    const auto& segment = rows[static_cast<size_t> (index)].parts[static_cast<size_t> (part)];
    const auto slot = slotFor (segment.role);
    auto context = contextFor (index, bounds, part);
    if (inactive)
    {
        context.state.selected = context.state.hover = context.state.focused = false;
        const auto lookup = context.extraLookup;
        context.extraLookup = [lookup] (std::string_view path) -> std::optional<SkinExpressionValue>
        {
            if (path == "line.active") return false;
            return lookup (path);
        };
        applyTextSize (context);
    }
    if (! inactive && segment.role == Role::original) applyWordAnimation (context, index);
   #if JUCE_MAC
    // The software renderer can lack outlines for fallback fonts used by timed
    // lyrics. Rasterise just the visible glyphs with Core Graphics in that case.
    if (context.primaryGlyphStyle && dynamic_cast<juce::LowLevelGraphicsSoftwareRenderer*> (&graphics.getInternalContext()) != nullptr
        && context.primaryText.getNumBytesAsUTF8() != static_cast<size_t> (context.primaryText.length()))
    {
        const auto clip = graphics.getClipBounds().getIntersection (
            bounds.expanded (0, segment.glyphOutset).getSmallestIntegerContainer());
        if (clip.isEmpty()) return;
        if (static_cast<int64_t> (clip.getWidth()) * clip.getHeight() <= 4096 * 4096)
        {
            juce::Image layer (juce::Image::ARGB, clip.getWidth(), clip.getHeight(), true, juce::NativeImageType {});
            if (auto target = layer.createLowLevelContext();
                target && dynamic_cast<juce::LowLevelGraphicsSoftwareRenderer*> (target.get()) == nullptr)
            {
                {
                    juce::Graphics native (*target);
                    native.setOrigin (-clip.getX(), -clip.getY());
                    drawPart (native, index, part, bounds, inactive);
                }
                target.reset();
                graphics.drawImageAt (layer, clip.getX(), clip.getY());
                return;
            }
        }
    }
   #endif
    if (segment.requiresBatches)
        if (const auto textStyle = adapter->slotTextStyleFor (*this, SkinRenderTarget::lyrics, slot, context))
        {
            const juce::detail::ShapedText shaped (context.primaryText, juce::detail::ShapedText::Options {}
                .withFont (textStyle->font).withWordWrapWidth (juce::jmax (1.0f, textStyle->bounds.getWidth()))
                .withTrailingWhitespacesShouldFit (false));
            const auto& lines = shaped.getLineTextRanges().getRanges();
            const auto maximumLines = static_cast<size_t> (textStyle->maxLines);
            if (lines.size() > maximumLines)
            {
                const auto fullText = context.primaryText;
                for (size_t start = 0; start < lines.size(); start += maximumLines)
                {
                    const auto end = juce::jmin (lines.size(), start + maximumLines);
                    context.primaryText = fullText.substring (static_cast<int> (lines[start].getStart()),
                        static_cast<int> (lines[end - 1].getEnd())).trimEnd();
                    if (! inactive && segment.role == Role::original)
                        applyWordAnimation (context, index, static_cast<int> (lines[start].getStart()));
                    context.bounds = context.contentBounds = bounds.withY (bounds.getY()
                        + static_cast<float> (start) * textStyle->font.getHeight())
                        .withHeight (std::ceil (static_cast<float> (end - start) * textStyle->font.getHeight()));
                    if (graphics.clipRegionIntersects (context.bounds.getSmallestIntegerContainer()))
                        adapter->drawCustomSlot (graphics, *this, SkinRenderTarget::lyrics, slot, SkinRenderTarget::label,
                            context, (inactive ? "blur:" : "line:") + juce::String (index) + ":" + roleName (segment.role) + ":" + juce::String (static_cast<int> (start)));
                }
                return;
            }
        }
    adapter->drawCustomSlot (graphics, *this, SkinRenderTarget::lyrics, slot, SkinRenderTarget::label,
                            std::move (context), (inactive ? "blur:" : "line:") + juce::String (index) + ":" + roleName (segment.role));
}

void LyricsComponent::drawBlurredPart (juce::Graphics& graphics, int index, int part,
                                       juce::Rectangle<float> bounds, float amount)
{
    if (inactiveBlurRadius <= 0.0f || amount <= 0.002f || bounds.getHeight() > static_cast<float> (getHeight()))
    {
        drawPart (graphics, index, part, bounds);
        return;
    }
    auto& segment = rows[static_cast<size_t> (index)].parts[static_cast<size_t> (part)];
    const auto margin = std::ceil (inactiveBlurRadius * 3.0f);
    const auto imageBounds = bounds.expanded (margin);
    if (segment.blurredText.isNull())
    {
        // Soft imagery uses logical resolution; the sharp layer retains native Retina text.
        segment.blurredText = juce::Image (juce::Image::ARGB,
            juce::jmax (1, static_cast<int> (std::ceil (imageBounds.getWidth()))),
            juce::jmax (1, static_cast<int> (std::ceil (imageBounds.getHeight()))), true);
        {
            juce::Graphics buffer (segment.blurredText);
            drawPart (buffer, index, part, bounds.withPosition (margin, margin), true);
        }
        // Keep native font fallback glyphs, then filter predictable CPU-backed pixels.
        segment.blurredText = juce::SoftwareImageType().convert (segment.blurredText);
        segment.blurredText.getPixelData()->applyGaussianBlurEffect (inactiveBlurRadius);
    }
    const auto contrast = 1.0f - blurContrastLoss * juce::jmin (1.0f, amount * blurContrastRate);
    if (amount < 0.998f)
    {
        graphics.beginTransparencyLayer (contrast * (1.0f - amount));
        drawPart (graphics, index, part, bounds);
        graphics.endTransparencyLayer();
    }
    juce::Graphics::ScopedSaveState saved (graphics);
    graphics.setOpacity (contrast * amount);
    graphics.drawImage (segment.blurredText, imageBounds);
}

void LyricsComponent::paint (juce::Graphics& graphics)
{
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (! adapter) return;
    const auto blendContent = contentOpacity < 1.0f;
    if (blendContent) graphics.beginTransparencyLayer (contentOpacity);
    const juce::ScopeGuard contentLayer { [&graphics, blendContent]
    {
        if (blendContent) graphics.endTransparencyLayer();
    } };
    adapter->drawCustomComponent (graphics, *this, SkinRenderTarget::lyrics, contextFor (-1, getLocalBounds().toFloat()));
    if (displayedCueCount > 0)
    {
        desktopLineOverflows = false;
        const auto area = getLocalBounds().toFloat().reduced (padding);
        const auto first = document && document->isSynced() && std::isfinite (playbackPosition) ? activeLine : 0;
        if (rows.empty() || first < 0)
        {
            auto status = contextFor (-1, area);
            status.primaryText = rows.empty() ? statusTitle : I18n::tr ("help.lyrics.intro");
            adapter->drawCustomSlot (graphics, *this, SkinRenderTarget::lyrics, "empty.title", SkinRenderTarget::label, status);
            return;
        }
        const auto limit = static_cast<int> (document->isSynced() ? document->lines.size() : rows.size());
        if (first >= limit || rows[static_cast<size_t> (first)].parts.empty()) return;
        struct Segment { int cue, part; float width, height; bool rtl; };
        std::vector<Segment> visible;
        float height = 0;
        const auto append = [&] (int cue, int part)
        {
            const auto& segment = rows[static_cast<size_t> (cue)].parts[static_cast<size_t> (part)];
            auto context = contextFor (cue, area, part);
            const auto style = adapter->slotTextStyleFor (*this, SkinRenderTarget::lyrics, slotFor (segment.role), context);
            if (! style) return false;
            const float h = std::ceil (style->font.getHeight() * desktopLineHeightRatio);
            if (! visible.empty() && height + h > area.getHeight()) return false;
            const juce::detail::ShapedText shaped (segment.text, juce::detail::ShapedText::Options {}.withFont (style->font));
            auto widths = shaped.getMinimumRequiredWidthForLines();
            const float w = widths.empty() ? 0.0f : std::ceil (widths.front()) + 2.0f;
            std::vector<juce::Range<juce::int64>> leadingGlyphs;
            shaped.getGlyphRanges ({ 0, 1 }, leadingGlyphs);
            const auto rtl = ! leadingGlyphs.empty() && ! shaped.isLtr (leadingGlyphs.front().getStart());
            visible.push_back ({ cue, part, w, h, rtl });
            if (cue == activeLine && document->isSynced() && w > area.getWidth()) desktopLineOverflows = true;
            height += h + lineGap;
            return true;
        };
        if (! append (first, 0)) return;
        const auto& current = rows[static_cast<size_t> (first)].parts;
        for (int part = 1; part < static_cast<int> (current.size()); ++part) append (first, part);
        int cues = 1;
        for (int cue = first + 1; cue < limit && cues < displayedCueCount; ++cue)
        {
            const auto& parts = rows[static_cast<size_t> (cue)].parts;
            if (parts.empty() || parts.front().role != Role::original) continue;
            if (! append (cue, 0)) break;
            ++cues;
        }
        juce::Graphics::ScopedSaveState saved (graphics);
        graphics.reduceClipRegion (area.getSmallestIntegerContainer());
        double progress = 0;
        if (desktopLineOverflows && ! reduceMotion())
        {
            const auto& cue = document->lines[static_cast<size_t> (first)];
            auto end = first + 1 < limit ? document->lines[static_cast<size_t> (first + 1)].timeSeconds : playbackEndPosition;
            if (! cue.words.empty() && std::isfinite (cue.words.back().endSeconds)
                && cue.words.back().endSeconds > cue.words.back().startSeconds
                && cue.words.back().endSeconds > cue.timeSeconds) end = cue.words.back().endSeconds;
            if (end > cue.timeSeconds) progress = juce::jlimit (0.0, 1.0, (playbackPosition - cue.timeSeconds) / (end - cue.timeSeconds));
        }
        auto y = area.getCentreY() - (height - lineGap) * 0.5f;
        for (const auto& line : visible)
        {
            const auto width = juce::jmax (area.getWidth(), line.width);
            auto fraction = line.cue == activeLine ? progress : 0.0;
            if (line.rtl) fraction = 1.0 - fraction;
            const auto x = area.getX() - static_cast<float> (fraction) * (width - area.getWidth());
            juce::Graphics::ScopedSaveState partState (graphics);
            if (line.cue != first) graphics.beginTransparencyLayer (futureOpacity);
            drawPart (graphics, line.cue, line.part, { x, y, width, line.height });
            if (line.cue != first) graphics.endTransparencyLayer();
            y += line.height + lineGap;
        }
        return;
    }
    if (rows.empty())
    {
        juce::Graphics::ScopedSaveState saved (graphics);
        const auto scale = contextFor (-1, getLocalBounds().toFloat()).textScale;
        graphics.addTransform (juce::AffineTransform::scale (scale));
        auto context = contextFor (-1, getLocalBounds().toFloat().reduced (padding) / scale);
        context.textScale = 1.0f;
        context.primaryText = statusTitle;
        context.secondaryText = statusDetail;
        adapter->drawCustomSlot (graphics, *this, SkinRenderTarget::lyrics, "empty.title", SkinRenderTarget::label, context);
        if (! compact())
        {
            const auto title = adapter->slotTextStyleFor (*this, SkinRenderTarget::lyrics, "empty.title", context);
            const auto detail = adapter->slotTextStyleFor (*this, SkinRenderTarget::lyrics, "empty.detail", context);
            if (title && detail)
            {
                const auto gap = juce::jmax (0.0f, detail->bounds.getY() - title->bounds.getBottom());
                const auto adjusted = lineGapPoints ? *lineGapPoints / scale : gap * appearance.lineSpacingScale;
                graphics.addTransform (juce::AffineTransform::translation (0, adjusted - gap));
            }
            adapter->drawCustomSlot (graphics, *this, SkinRenderTarget::lyrics, "empty.detail", SkinRenderTarget::label, context);
        }
        return;
    }
    if (compact())
    {
        const auto index = document->isSynced() && std::isfinite (playbackPosition) ? activeLine : 0;
        if (document->isSynced() && index >= static_cast<int> (document->lines.size())) return;
        if (juce::isPositiveAndBelow (index, static_cast<int> (rows.size())) && ! rows[static_cast<size_t> (index)].parts.empty())
            drawPart (graphics, index, 0, getLocalBounds().toFloat().reduced (padding));
        return;
    }
    juce::Graphics::ScopedSaveState saved (graphics);
    graphics.reduceClipRegion (getLocalBounds());
    const auto maskTransform = juce::AffineTransform::scale (static_cast<float> (getWidth()), 1.0f);
    if (scrollPosition > 0.5f && topEdgeMask.isValid())
        graphics.reduceClipRegion (topEdgeMask, maskTransform);
    if (scrollPosition < maximumScroll() - 0.5f && bottomEdgeMask.isValid())
        graphics.reduceClipRegion (bottomEdgeMask, maskTransform);
    const auto width = juce::jmax (0.0f, static_cast<float> (getWidth()) - 2 * padding);
    const auto blurOutset = std::ceil (inactiveBlurRadius * 3.0f);
    const auto visibleBounds = getLocalBounds().toFloat().expanded (blurOutset);
    const auto clip = graphics.getClipBounds().toFloat().expanded (blurOutset);
    const auto anchor = static_cast<float> (getHeight()) * followAnchor;
    const auto focusDistance = juce::jmax (1.0f, static_cast<float> (getHeight()) * blurDistance);
    for (size_t i = 0; i < rows.size(); ++i)
    {
        auto& row = rows[i];
        const juce::Rectangle<float> bounds (padding, row.y - scrollPosition, width, row.height);
        if (bounds.expanded (0, row.parts.empty() ? 0.0f : row.parts.front().glyphOutset).intersects (visibleBounds))
            for (size_t part = 0; part < row.parts.size(); ++part)
            {
                const auto& segment = row.parts[part];
                const auto partBounds = bounds.withY (bounds.getY() + segment.y).withHeight (segment.height);
                const auto inkBounds = partBounds.expanded (0, segment.glyphOutset);
                if (inkBounds.intersects (visibleBounds) && inkBounds.intersects (clip))
                {
                    const auto focusedLine = keyboardLine >= 0 ? keyboardLine : juce::jmax (0, activeLine);
                    const bool inspect = static_cast<int> (i) == hoveredLine
                        || (JuceSkinAdapter::hasVisibleKeyboardFocus (*this) && static_cast<int> (i) == focusedLine);
                    const auto distance = std::abs (bounds.getY() - anchor);
                    const auto t = juce::jlimit (0.0f, 1.0f, distance / focusDistance);
                    const auto softness = t * t * (3.0f - 2.0f * t);
                    const auto amount = following && document->isSynced() && ! inspect
                        ? 1.0f - focusActivation * (1.0f - softness) : 0.0f;
                    drawBlurredPart (graphics, static_cast<int> (i), static_cast<int> (part), partBounds, amount);
                }
            }
        else
            for (auto& part : row.parts) part.blurredText = {};
    }
}

bool LyricsComponent::seekToLine (int index)
{
    if (! seekEnabled || ! document || ! document->isSynced() || ! onSeek
        || ! juce::isPositiveAndBelow (index, static_cast<int> (document->lines.size()))
        || ! juce::isPositiveAndBelow (index, static_cast<int> (rows.size()))
        || rows[static_cast<size_t> (index)].parts.empty()) return false;
    const auto time = document->lines[static_cast<size_t> (index)].timeSeconds;
    if (! onSeek (time)) return false;
    setPlaybackPosition (time, documentTrackIdentity, playbackEndPosition);
    setFollowing (true);
    return true;
}

int LyricsComponent::rowAt (juce::Point<float> position) const
{
    if (! getLocalBounds().toFloat().contains (position)) return -1;
    if (compact()) return activeLine;
    if (position.x < padding || position.x >= static_cast<float> (getWidth()) - padding) return -1;
    for (size_t i = 0; i < rows.size(); ++i)
        if (position.y + scrollPosition >= rows[i].y && position.y + scrollPosition < rows[i].y + rows[i].height)
            return static_cast<int> (i);
    return -1;
}

void LyricsComponent::scrollTo (float position)
{
    setFollowing (false);
    scrollPosition = targetScroll = juce::jlimit (0.0f, maximumScroll(), position);
    updateHoveredLine();
    if (document && document->isSynced())
    {
        constexpr int browseIdleMs = 5000;
        followResumeTime = juce::Time::getMillisecondCounterHiRes() + browseIdleMs;
        startTimer (browseIdleMs);
    }
    repaint();
}

void LyricsComponent::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    if (compact() || rows.empty() || juce::approximatelyEqual (wheel.deltaY, 0.0f)) return;
    scrollTo (scrollPosition - wheel.deltaY * static_cast<float> (getHeight()));
}

void LyricsComponent::mouseDown (const juce::MouseEvent& event)
{
    if (! event.mods.isLeftButtonDown()) return;
    if (compact() && onOpenDocument && onOpenDocument()) return;
    seekToLine (rowAt (event.position));
}

void LyricsComponent::mouseMove (const juce::MouseEvent& event)
{
    mousePosition = event.position;
    updateHoveredLine();
}

void LyricsComponent::mouseEnter (const juce::MouseEvent& event) { mouseMove (event); }

void LyricsComponent::updateHoveredLine()
{
    const auto candidate = mousePosition ? rowAt (*mousePosition) : -1;
    const auto next = isEnabled() && seekEnabled && onSeek && document && document->isSynced()
        && juce::isPositiveAndBelow (candidate, static_cast<int> (document->lines.size())) ? candidate : -1;
    if (next == hoveredLine) return;
    hoveredLine = next;
    setMouseCursor (next >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    repaint();
}

void LyricsComponent::mouseExit (const juce::MouseEvent&)
{
    mousePosition.reset();
    updateHoveredLine();
}

bool LyricsComponent::keyPressed (const juce::KeyPress& key)
{
    if (compact() && key == juce::KeyPress::returnKey && onOpenDocument && onOpenDocument()) return true;
    if (rows.empty()) return false;
    if (key == juce::KeyPress::returnKey && seekEnabled && document && document->isSynced())
    {
        const auto index = keyboardLine >= 0 ? keyboardLine : activeLine;
        seekToLine (index);
        return true;
    }
    if (compact()) return false;
    if (key == juce::KeyPress::homeKey)
    {
        if (document && document->isSynced()) { setFollowing (true); updateFollowPosition (true); }
        else scrollTo (0);
        return true;
    }
    if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey)
    {
        const auto start = keyboardLine >= 0 ? keyboardLine : juce::jmax (0, activeLine);
        const auto direction = key == juce::KeyPress::upKey ? -1 : 1;
        for (auto next = start + direction; juce::isPositiveAndBelow (next, static_cast<int> (rows.size())); next += direction)
            if (! rows[static_cast<size_t> (next)].parts.empty())
            {
                keyboardLine = next;
                scrollTo (rows[static_cast<size_t> (next)].y - static_cast<float> (getHeight()) * followAnchor);
                break;
            }
        return true;
    }
    if (key == juce::KeyPress::pageUpKey || key == juce::KeyPress::pageDownKey)
    {
        scrollTo (scrollPosition + (key == juce::KeyPress::pageUpKey ? -1 : 1) * static_cast<float> (getHeight()));
        return true;
    }
    return false;
}

std::unique_ptr<juce::AccessibilityHandler> LyricsComponent::createAccessibilityHandler()
{
    class Value final : public juce::AccessibilityTextValueInterface
    {
    public:
        explicit Value (std::function<juce::String()> getter) : getText (std::move (getter)) {}
        bool isReadOnly() const override { return true; }
        juce::String getCurrentValueAsString() const override { return getText(); }
        void setValueAsString (const juce::String&) override {}
    private:
        std::function<juce::String()> getText;
    };
    auto value = std::make_unique<Value> ([this]
    {
        if (! document || rows.empty()) return statusTitle + ". " + statusDetail;
        if (document->isSynced())
        {
            const auto index = keyboardLine >= 0 ? keyboardLine : activeLine;
            return index >= 0 ? rowText (index) : I18n::tr ("help.lyrics.notStarted");
        }
        juce::StringArray text;
        for (size_t i = 0; i < rows.size(); ++i) text.add (rowText (static_cast<int> (i)));
        return text.joinIntoString ("\n");
    });
    juce::AccessibilityActions actions;
    if (compact())
        actions.addAction (juce::AccessibilityActionType::press, [this]
        { keyPressed (juce::KeyPress (juce::KeyPress::returnKey)); });
    return std::make_unique<juce::AccessibilityHandler> (*this,
        compact() ? juce::AccessibilityRole::button : juce::AccessibilityRole::staticText,
        std::move (actions), juce::AccessibilityHandler::Interfaces (std::move (value)));
}
