#include "InteractiveEqDisplay.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "JuceSkinAdapter.h"
#include "ConsolePalette.h"
#include "EqControls.h"
#include "skin/SkinTokenStore.h"

#include <cmath>

namespace
{
constexpr std::array<const char*, outputEqBandCount> bandTokens {
    "colors.console.eqLowShelf", "colors.console.eqPeak1", "colors.console.eqPeak2",
    "colors.console.eqPeak3", "colors.console.eqPeak4", "colors.console.eqPeak5", "colors.console.eqPeak6",
    "colors.console.eqHighShelf" };
constexpr std::array<const char*, outputEqBandCount> lightBandTokens {
    "colors.console.eqLightLowShelf", "colors.console.eqLightPeak1", "colors.console.eqLightPeak2",
    "colors.console.eqLightPeak3", "colors.console.eqLightPeak4", "colors.console.eqLightPeak5", "colors.console.eqLightPeak6",
    "colors.console.eqLightHighShelf" };

float xForHz (juce::Rectangle<float> plot, double hz)
{
    const auto pos = std::log (hz / 20.0) / std::log (1000.0);
    return plot.getX() + static_cast<float> (pos) * plot.getWidth();
}

float yForDb (juce::Rectangle<float> plot, double db)
{
    return plot.getCentreY() - static_cast<float> (db / 36.0) * plot.getHeight();
}

struct HandleGeometry
{
    HandleGeometry (const EqPlotStyle& style, bool inspector)
        : radius (style.metric ("handleRadius", inspector ? 6.5f : 3.8f)),
          selectedRadius (style.metric ("selectedRadius", inspector ? 6.5f : 5.f)),
          ringGap (style.metric ("ringGap", inspector ? 3.25f : 1.5f)),
          ringWidth (style.metric ("ringWidth", 1.4f))
    {}

    float radius, selectedRadius, ringGap, ringWidth;
};
}

EqPlotStyle::EqPlotStyle (const juce::Component& owner, SkinRenderTarget target)
{
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
        tokens = adapter->tokensFor (owner, target);
}

juce::Colour EqPlotStyle::colour (juce::StringRef name, juce::Colour fallback) const
{
    if (tokens)
        if (auto* value = tokens->find<juce::Colour> ("colors.eq." + juce::String (name))) return *value;
    return fallback;
}

float EqPlotStyle::metric (juce::StringRef name, float fallback) const
{
    if (tokens)
        if (auto* value = tokens->find<double> ("metrics.eq." + juce::String (name)))
            return static_cast<float> (juce::jlimit (0., 100000., *value));
    return fallback;
}

void EqPlotStyle::drawSurface (juce::Graphics& g, JuceSkinAdapter& adapter, const juce::Component& owner,
                               SkinRenderTarget target, juce::StringRef slot, const SkinRenderContext& context)
{
    adapter.drawCustomSlot (g, owner, target, slot, SkinRenderTarget::surface, context);
    if (! context.state.focused || adapter.slotUsesContext (owner, target, slot, SkinRenderTarget::surface, "state.focused"))
        return;

    const auto radius = adapter.metricTokenFor (owner, target, "metrics.panelRadius", 5.f);
    g.setColour (adapter.colourTokenFor (owner, target, "colors.focus", owner.findColour (juce::Label::textColourId)));
    g.drawRoundedRectangle (context.bounds.reduced (1.25f), radius, 1.5f);
}

juce::Path EqPlotStyle::responsePath (juce::Rectangle<float> plot, const OutputEqualizerResponse& response)
{
    juce::Path result;
    bool first = true;
    for (const auto& point : response.points)
    {
        const auto x = xForHz (plot, point.frequencyHz);
        const auto y = yForDb (plot, point.gainDb);
        if (first) result.startNewSubPath (x, y);
        else result.lineTo (x, y);
        first = false;
        if (point.frequencyHz >= maximumOutputEqFrequencyHz) break;
    }
    return result;
}

void EqPlotStyle::drawHorizontalLine (juce::Graphics& g, float y, float left, float right, float thickness)
{
    g.fillRect (left, std::round (y) + (1.f - thickness) * .5f, right - left, thickness);
}

void EqPlotStyle::drawVerticalLine (juce::Graphics& g, float x, float top, float bottom, float thickness)
{
    g.fillRect (std::round (x) + (1.f - thickness) * .5f, top, thickness, bottom - top);
}

InteractiveEqDisplay::InteractiveEqDisplay()
{
    I18n::bind (*this, [this]
    {
        setTitle (I18n::tr ("studio.equalizerResponse"));
        setDescription (I18n::tr ("studio.consoleEqKeys"));
        repaint();
    });
    setWantsKeyboardFocus (true);
    setRepaintsOnMouseActivity (true);
    setEqualizer ({}, 48000.0);
}

void InteractiveEqDisplay::applySkin (juce::Component& owner, SkinRenderTarget target, juce::String slot)
{
    skinOwner = &owner;
    ownerTarget = target;
    surfaceSlot = std::move (slot);
}

void InteractiveEqDisplay::setEqualizer (const OutputEqualizer& value, double sampleRate)
{
    const auto effectiveRate = sampleRate > 40.0 ? sampleRate : 48000.0;
    const bool rateChanged = !juce::exactlyEqual (rate, effectiveRate);
    if (eq == value && !rateChanged) return;
    if (rateChanged || eq.bands != value.bands)
    {
        auto active = value;
        active.bypassed = false;
        composite = calculateOutputEqualizerResponse (active, effectiveRate);
        for (size_t i = 0; i < value.bands.size(); ++i)
        {
            if (!rateChanged && eq.bands[i] == value.bands[i]) continue;
            if (!value.bands[i].isActive())
            {
                bandResponses[i].points.clear();
                continue;
            }
            OutputEqualizer isolated;
            isolated.bands[i] = value.bands[i];
            bandResponses[i] = calculateOutputEqualizerResponse (isolated, effectiveRate);
        }
    }
    eq = value;
    rate = effectiveRate;
    repaint();
}

void InteractiveEqDisplay::setSelectedBand (int i)
{
    if (! juce::isPositiveAndBelow (i, outputEqBandCount) || selected == i) return;
    selected = i;
    cancelGesture();
    repaint();
}

juce::Rectangle<float> InteractiveEqDisplay::plot() const
{
    const EqPlotStyle style (skinOwner ? *skinOwner : *this, ownerTarget);
    const auto top = style.metric ("insetTop", ownerTarget == SkinRenderTarget::surface ? 12.f : 23.f);
    const auto area = getLocalBounds().toFloat().withTrimmedLeft (style.metric ("insetLeft", 29))
                                                .withTrimmedRight (style.metric ("insetRight", 12))
                                                .withTrimmedTop (top).withTrimmedBottom (style.metric ("insetBottom", 21));
    if (area.getWidth() < 25 || area.getHeight() < 4) return {};
    return area;
}

juce::Point<float> InteractiveEqDisplay::bandPosition (int index) const
{
    return bandPosition (index, plot());
}

juce::Point<float> InteractiveEqDisplay::bandPosition (int index, juce::Rectangle<float> p) const
{
    const auto& band = eq.bands[static_cast<size_t> (juce::jlimit (0, outputEqBandCount - 1, index))];
    const auto cutoff = band.usesQ() ? band.q : 1.0 / juce::MathConstants<double>::sqrt2;
    const auto db = band.usesGain() ? band.gainDb : juce::Decibels::gainToDecibels (cutoff);
    return p.getConstrainedPoint ({ xForHz (p, band.frequencyHz), yForDb (p, db) });
}

const char* InteractiveEqDisplay::labelSlot() const
{
    return ownerTarget == SkinRenderTarget::outputCalibration ? "calibration.eqBandLabel" : "inspector.label";
}

juce::Colour InteractiveEqDisplay::bandColour (int i, juce::Colour ink) const
{
    const auto fallback = findColour (juce::Slider::rotarySliderFillColourId);
    auto* adapter = skinOwner ? dynamic_cast<JuceSkinAdapter*> (&skinOwner->getLookAndFeel()) : nullptr;
    if (!adapter) return fallback;
    if (ink.isTransparent())
        if (const auto style = adapter->slotTextStyleFor (*skinOwner, ownerTarget, labelSlot(), {}))
            ink = style->colour;
    const auto index = static_cast<size_t> (i);
    const auto base = adapter->colourTokenFor (*skinOwner, ownerTarget, bandTokens[index], fallback);
    if (!ink.isTransparent() && ink.getPerceivedBrightness() < 0.5f)
        return adapter->colourTokenFor (*skinOwner, ownerTarget, lightBandTokens[index], base);
    return base;
}

void InteractiveEqDisplay::paint (juce::Graphics& g)
{
    SkinRenderContext context;
    context.bounds = getLocalBounds().toFloat();
    context.state = JuceSkinAdapter::stateFor (*this, isMouseOver(), isMouseButtonDown(), eq.bypassed);
    const bool inspector = ownerTarget == SkinRenderTarget::surface;
    const ConsolePalette colours (*this);
    const EqPlotStyle style (skinOwner ? *skinOwner : *this, ownerTarget);
    auto* adapter = skinOwner ? dynamic_cast<JuceSkinAdapter*> (&skinOwner->getLookAndFeel()) : nullptr;
    auto ink = findColour (juce::Label::textColourId);
    auto grid = ink.withAlpha (0.24f);
    juce::Font font { juce::FontOptions {} };
    if (adapter)
    {
        EqPlotStyle::drawSurface (g, *adapter, *skinOwner, ownerTarget, surfaceSlot, context);
        if (auto text = adapter->slotTextStyleFor (*skinOwner, ownerTarget, labelSlot(), context))
        {
            font = text->font;
            if (!text->colour.isTransparent()) ink = text->colour;
        }
        font = adapter->fontForTokens (*skinOwner, ownerTarget, "fonts.workspaceControl", "metrics.textCaption", font);
        grid = ink.withMultipliedAlpha (0.11f);
    }
    const auto p = plot();
    if (p.isEmpty()) return;
    if (inspector && !colours.ink.isTransparent())
    {
        ink = colours.ink;
        grid = colours.grid;
    }
    const auto plotFont = [&] (const char* face, const char* size, juce::Font fallback)
    {
        if (adapter) fallback = adapter->fontForTokens (*skinOwner, ownerTarget, face, "metrics.textCaption", fallback);
        return fallback.withHeight (juce::jlimit (1.f, 256.f, style.metric (size, fallback.getHeight())));
    };
    const auto labelFont = plotFont ("fonts.eq.label", "labelSize", font);
    const auto labelHeight = juce::jmax (12.f, labelFont.getHeight());
    const auto labelColour = style.colour ("label", ink.withMultipliedAlpha (.68f));
    const auto axis = style.colour ("axis", ink.withMultipliedAlpha (.30f));
    const auto axisWidth = style.metric ("axisWidth", 1.f);
    const auto gridWidth = style.metric ("gridWidth", 1.f);
    grid = style.colour ("grid", grid);
    g.setFont (labelFont);
    for (const int db : { -18, -12, -6, 0, 6, 12, 18 })
    {
        const auto y = yForDb (p, db);
        g.setColour (db == 0 ? axis : grid);
        EqPlotStyle::drawHorizontalLine (g, y, p.getX(), p.getRight(), db == 0 ? axisWidth : gridWidth);
        if (db == 0 || std::abs (db) == 18 || p.getHeight() >= 120.0f)
        {
            g.setColour (labelColour);
            g.drawText ((db > 0 ? "+" : "") + juce::String (db),
                        juce::Rectangle<float> (0, y - labelHeight * .5f, p.getX() - 7.f, labelHeight), juce::Justification::centredRight);
        }
    }
    for (const int hz : { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 })
    {
        const auto x = xForHz (p, hz);
        g.setColour (grid);
        EqPlotStyle::drawVerticalLine (g, x, p.getY(), p.getBottom(), gridWidth);
        if (hz == 20 || hz == 100 || hz == 1000 || hz == 10000 || (hz == 20000 && p.getWidth() >= 300))
        {
            const auto label = hz >= 1000 ? juce::String (hz / 1000) + "k" : juce::String (hz);
            g.setColour (labelColour);
            const auto labelWidth = juce::jmax (25.f, juce::GlyphArrangement::getStringWidth (labelFont, label) + 2.f);
            const auto labelX = juce::jmin (x - labelWidth * .5f, p.getRight() + 7.f - labelWidth);
            g.drawText (label, juce::Rectangle<float> (labelX, p.getBottom() + 6.0f, labelWidth, labelHeight),
                        juce::Justification::centred);
        }
    }
    std::array<juce::Colour, bandTokens.size()> palette;
    for (size_t i = 0; i < palette.size(); ++i)
        palette[i] = bandColour (static_cast<int> (i), ink);
    // Paint the active band last so coincident nodes retain their selection ring.
    const auto paintOrder = [this] (int i) { return (selected + 1 + i) % static_cast<int> (bandTokens.size()); };
    const auto opacity = [&] (const char* key, float fallback) { return juce::jmin (1.f, style.metric (key, fallback)); };
    const auto bandOpacity = opacity ("bandOpacity", .14f);
    const auto selectionOpacity = opacity ("selectedBandOpacity", .24f);
    const auto bypassOpacity = opacity ("bypassBandOpacity", .05f);
    {
        // Clip the response at the axes. Handles on the boundary remain fully visible.
        juce::Graphics::ScopedSaveState clip (g);
        g.reduceClipRegion (p.toNearestInt());
        for (int i = 0; i < outputEqBandCount; ++i)
        {
            const auto index = paintOrder (i);
            const auto& response = bandResponses[static_cast<size_t> (index)];
            if (response.points.empty()) continue;
            auto tint = EqPlotStyle::responsePath (p, response);
            tint.lineTo (tint.getCurrentPosition().x, p.getCentreY());
            tint.lineTo (p.getX(), p.getCentreY());
            tint.closeSubPath();
            const auto alpha = eq.bypassed ? bypassOpacity : (index == selected ? selectionOpacity : bandOpacity);
            const auto colour = palette[static_cast<size_t> (index)].withMultipliedAlpha (alpha);
            juce::ColourGradient shade (colour.withMultipliedAlpha (.08f), p.getTopLeft(),
                                        colour.withMultipliedAlpha (.08f), p.getBottomLeft(), false);
            shade.addColour (0.5, colour);
            g.setGradientFill (shade);
            g.fillPath (tint);
        }
        const auto curve = EqPlotStyle::responsePath (p, composite);
        if (eq.bypassed)
        {
            constexpr float lengths[] = { 4, 3 };
            juce::Path dashed;
            juce::PathStrokeType (style.metric ("bypassWidth", 1.4f)).createDashedStroke (dashed, curve, lengths, 2);
            g.setColour (style.colour ("bypassTrace", ink.withMultipliedAlpha (.40f)));
            g.fillPath (dashed);
        }
        else
        {
            g.setColour (style.colour ("trace", inspector && !colours.accentInk.isTransparent() ? colours.accentInk : ink));
            g.strokePath (curve, juce::PathStrokeType (style.metric ("traceWidth", inspector ? 1.9f : 1.65f),
                                                      juce::PathStrokeType::curved));
        }
    }
    const HandleGeometry handles (style, inspector);
    const auto bypassHandleOpacity = opacity ("bypassHandleOpacity", .46f);
    const auto bypassHandle = style.colour ("bypassHandle", inspector ? colours.sink : juce::Colours::transparentBlack);
    const auto outline = style.metric ("handleOutline", 1.4f);
    if (inspector)
    {
        if (adapter) font = adapter->fontForTokens (*skinOwner, ownerTarget, "fonts.workspaceSemibold", "metrics.textCaption", font);
        g.setFont (plotFont ("fonts.eq.handle", "handleSize", font));
    }
    for (int i = 0; i < outputEqBandCount; ++i)
    {
        const auto index = paintOrder (i);
        const bool isSelected = index == selected;
        const float radius = isSelected ? handles.selectedRadius : handles.radius;
        const auto dot = juce::Rectangle<float> (radius * 2, radius * 2).withCentre (bandPosition (index, p));
        const auto colour = palette[static_cast<size_t> (index)].withMultipliedAlpha (eq.bypassed ? bypassHandleOpacity : 1.0f);
        if (isSelected)
        {
            g.setColour (style.colour (eq.bypassed ? "bypassRing" : "ring", ink.withMultipliedAlpha (eq.bypassed ? .4f : .9f)));
            g.drawEllipse (dot.expanded (handles.ringGap), handles.ringWidth);
        }
        g.setColour (colour);
        const bool bypassed = eq.bands[static_cast<size_t> (index)].bypassed;
        if (bypassed)
        {
            if (! bypassHandle.isTransparent())
            {
                g.setColour (bypassHandle);
                g.fillEllipse (dot);
                g.setColour (colour);
            }
            g.drawEllipse (dot.reduced (outline * .5f), outline);
        }
        else g.fillEllipse (dot);
        if (inspector)
        {
            g.setColour (style.colour ("handleText", (bypassed ? ink : colour.contrasting()).withMultipliedAlpha (eq.bypassed ? .6f : 1.f)));
            g.drawText (juce::String (index + 1), dot, juce::Justification::centred, false);
        }
    }
    if (inspector) return;
    auto header = getLocalBounds().removeFromTop (juce::roundToInt (style.metric ("readoutHeight", 18))).reduced (8, 0);
    if (header.isEmpty()) return;
    g.setFont (plotFont ("fonts.eq.readout", "readoutSize", font));
    const auto& band = eq.bands[static_cast<size_t> (selected)];
    const auto hz = band.frequencyHz >= 1000.0 ? I18n::decimal (band.frequencyHz / 1000, 2) + " kHz" : juce::String (band.frequencyHz, 0) + " Hz";
    const auto value = band.usesGain() ? (band.gainDb > 0 ? "+" : "") + I18n::decimal (band.gainDb, 1) + " dB"
                                       : juce::String (band.slopeDbPerOctave) + " dB/oct";
    const auto text = EqControls::typeName (band.type) + "   " + hz + "   " + value
                    + (band.usesQ() ? "   Q " + I18n::decimal (band.q, 2) : juce::String());
    if (eq.bypassed || band.bypassed)
    {
        g.setColour (style.colour ("bypassText", ink.withMultipliedAlpha (.65f)));
        g.drawFittedText (eq.bypassed ? I18n::tr ("studio.eqOff") : I18n::tr ("studio.bandOff"), header.removeFromRight (juce::roundToInt (style.metric ("bypassTextWidth", 48))),
                          juce::Justification::centredRight, 1);
    }
    g.setColour (palette[static_cast<size_t> (selected)]);
    g.fillEllipse (static_cast<float> (header.getX()), static_cast<float> (header.getCentreY()) - 3.0f, 6.0f, 6.0f);
    header.removeFromLeft (11);
    g.setColour (style.colour ("readout", ink.withMultipliedAlpha (.88f)));
    g.drawFittedText (text, header, juce::Justification::centredLeft, 1);
}

int InteractiveEqDisplay::nearestBand (juce::Point<float> point, juce::Rectangle<float> p) const
{
    int result = selected;
    auto distance = point.getDistanceSquaredFrom (bandPosition (selected, p));
    for (int i = 0; i < outputEqBandCount; ++i)
    {
        const auto candidate = point.getDistanceSquaredFrom (bandPosition (i, p));
        if (candidate < distance) { distance = candidate; result = i; }
    }
    return result;
}

void InteractiveEqDisplay::pickBand (int i)
{
    setSelectedBand (i);
    if (onSelect) onSelect (i);
}

void InteractiveEqDisplay::edit (OutputEqBand band)
{
    band.frequencyHz = juce::jlimit (minimumOutputEqFrequencyHz, maximumOutputEqFrequencyHz, band.frequencyHz);
    band.gainDb = juce::jlimit (minimumOutputEqGainDb, maximumOutputEqGainDb, band.gainDb);
    band.q = juce::jlimit (minimumOutputEqQ, maximumOutputEqQ, band.q);
    auto value = eq;
    value.bands[static_cast<size_t> (selected)] = band;
    setEqualizer (value, rate);
    if (onEdit) onEdit (value);
}

void InteractiveEqDisplay::mouseDown (const juce::MouseEvent& e)
{
    const auto p = plot();
    if (p.isEmpty()) return cancelGesture();
    const auto target = nearestBand (e.position, p);
    pickBand (target);
    dragging = selected == target;
    originalBand = eq.bands[static_cast<size_t> (selected)];
    dragStart = e.position;
}

void InteractiveEqDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (!dragging) return;
    const auto p = plot();
    if (p.isEmpty()) return cancelGesture();
    const auto delta = (e.position - dragStart) * (e.mods.isShiftDown() ? 0.12f : 1.0f);
    auto band = originalBand;
    if (e.mods.isAltDown())
    {
        if (!band.usesQ()) return;
        band.q *= std::exp ((delta.x - delta.y) * 0.022);
    }
    else
    {
        band.frequencyHz *= std::pow (1000.0, delta.x / p.getWidth());
        const auto shift = 36.0 * delta.y / p.getHeight();
        if (band.usesGain()) band.gainDb -= shift;
        else if (band.usesQ()) band.q *= juce::Decibels::decibelsToGain (-shift);
    }
    edit (band);
}

void InteractiveEqDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto p = plot();
    if (p.isEmpty()) return;
    const auto target = nearestBand (e.position, p);
    pickBand (target);
    if (selected != target) return;
    auto band = eq.bands[static_cast<size_t> (selected)];
    if (band.usesGain()) band.gainDb = 0;
    else if (band.usesQ()) band.q = OutputEqBand{}.q;
    else return;
    edit (band);
}

void InteractiveEqDisplay::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const auto p = plot();
    if (wheel.isInertial || p.isEmpty())
    {
        juce::Component::mouseWheelMove (e, wheel);
        return;
    }
    const auto target = nearestBand (e.position, p);
    const bool inViewport = findParentComponentOfClass<juce::Viewport>() != nullptr;
    const EqPlotStyle style (skinOwner ? *skinOwner : *this, ownerTarget);
    const HandleGeometry handles (style, ownerTarget == SkinRenderTarget::surface);
    const auto ring = handles.ringWidth > 0.f ? handles.ringGap + handles.ringWidth * .5f : 0.f;
    const auto visibleRadius = target == selected ? handles.selectedRadius + ring : handles.radius;
    const auto hitRadius = juce::jmax (visibleRadius, style.metric ("hitRadius", inViewport ? 10.f : 14.f));
    const bool directNodeHit = e.position.getDistanceFrom (bandPosition (target, p)) <= hitRadius;
    if (! e.mods.isAltDown() && ! directNodeHit)
    {
        juce::Component::mouseWheelMove (e, wheel);
        return;
    }
    pickBand (target);
    if (selected != target) return;
    auto band = eq.bands[static_cast<size_t> (selected)];
    if (!band.usesQ()) return;
    band.q *= std::exp (wheel.deltaY * (e.mods.isShiftDown() ? 0.12 : 1.0));
    edit (band);
}

bool InteractiveEqDisplay::keyPressed (const juce::KeyPress& key)
{
    if (plot().isEmpty()) return false;
    const auto code = key.getKeyCode();
    if (code >= '1' && code < '1' + outputEqBandCount && !key.getModifiers().isAnyModifierKeyDown())
    {
        pickBand (code - '1');
        return true;
    }
    auto band = eq.bands[static_cast<size_t> (selected)];
    const auto step = key.getModifiers().isShiftDown() ? 0.1 : 1.0;
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        if (band.usesGain()) band.gainDb = 0;
        else if (band.usesQ()) band.q = OutputEqBand{}.q;
        else return false;
    }
    else if (key.getKeyCode() == juce::KeyPress::upKey || key.getKeyCode() == juce::KeyPress::downKey)
    {
        const auto delta = key.getKeyCode() == juce::KeyPress::upKey ? step : -step;
        if (band.usesGain()) band.gainDb += delta;
        else if (band.usesQ()) band.q *= juce::Decibels::decibelsToGain (delta);
        else return false;
    }
    else if (key.getKeyCode() == juce::KeyPress::leftKey) band.frequencyHz *= std::pow (2.0, -step / 12.0);
    else if (key.getKeyCode() == juce::KeyPress::rightKey) band.frequencyHz *= std::pow (2.0, step / 12.0);
    else return false;
    edit (band);
    return true;
}
