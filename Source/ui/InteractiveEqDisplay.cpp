#include "InteractiveEqDisplay.h"
#include "JuceSkinAdapter.h"
#include "ConsolePalette.h"
#include "EqControls.h"

#include <cmath>

namespace
{
constexpr std::array<const char*, 5> bandTokens {
    "colors.console.eqLowShelf", "colors.console.eqPeak1", "colors.console.eqPeak2",
    "colors.console.eqPeak3", "colors.console.eqHighShelf" };
constexpr std::array<const char*, 5> lightBandTokens {
    "colors.console.eqLightLowShelf", "colors.console.eqLightPeak1", "colors.console.eqLightPeak2",
    "colors.console.eqLightPeak3", "colors.console.eqLightHighShelf" };
}

InteractiveEqDisplay::InteractiveEqDisplay()
{
    setTitle ("Equalizer response");
    setDescription (juce::String::fromUTF8 ("Keys 1–5 select bands. Drag to change frequency and gain, or resonance for a pass filter. Option-drag or scroll to adjust Q. Shift for fine adjustment."));
    setWantsKeyboardFocus (true);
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
    if (! juce::isPositiveAndBelow (i, 5) || selected == i) return;
    selected = i;
    cancelGesture();
    repaint();
}

juce::Rectangle<float> InteractiveEqDisplay::plot() const
{
    const auto inset = ownerTarget == SkinRenderTarget::surface ? 12.f : 23.f;
    return getLocalBounds().toFloat().withTrimmedLeft (29).withTrimmedRight (12)
                                     .withTrimmedTop (inset).withTrimmedBottom (21);
}

float InteractiveEqDisplay::xForHz (double hz) const
{
    const auto p = plot();
    const auto pos = std::log (juce::jlimit (20.0, 20000.0, hz) / 20.0) / std::log (1000.0);
    return p.getX() + static_cast<float> (pos) * p.getWidth();
}

float InteractiveEqDisplay::yForDb (double db) const
{
    const auto p = plot();
    return p.getCentreY() - static_cast<float> (juce::jlimit (-18.0, 18.0, db) / 36.0) * p.getHeight();
}

juce::Point<float> InteractiveEqDisplay::bandPosition (int index) const
{
    const auto& band = eq.bands[static_cast<size_t> (juce::jlimit (0, 4, index))];
    // A second-order pass filter has magnitude Q at its cutoff.
    return { xForHz (band.frequencyHz), yForDb (band.usesGain() ? band.gainDb : juce::Decibels::gainToDecibels (band.q)) };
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
    context.state.enabled = isEnabled();
    context.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (*this);
    const bool inspector = ownerTarget == SkinRenderTarget::surface;
    const ConsolePalette colours (*this);
    auto ink = findColour (juce::Label::textColourId);
    auto grid = ink.withAlpha (0.24f);
    juce::Font font { juce::FontOptions {} };
    if (skinOwner)
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&skinOwner->getLookAndFeel()))
        {
            adapter->drawCustomSlot (g, *skinOwner, ownerTarget, surfaceSlot, SkinRenderTarget::surface, context, "eq-display");
            if (auto style = adapter->slotTextStyleFor (*skinOwner, ownerTarget, labelSlot(), context))
            {
                font = style->font;
                if (!style->colour.isTransparent()) ink = style->colour;
            }
            font = adapter->fontForTokens (*skinOwner, ownerTarget, "fonts.workspaceControl", "metrics.textCaption", font);
            grid = ink.withMultipliedAlpha (0.11f);
        }
    const auto p = plot();
    if (p.getWidth() < 25 || p.getHeight() < 4) return;
    if (inspector && !colours.ink.isTransparent())
    {
        ink = colours.ink;
        grid = colours.grid;
    }
    g.setFont (font);
    for (const int db : { -18, -12, -6, 0, 6, 12, 18 })
    {
        const auto y = yForDb (db);
        g.setColour (db == 0 ? ink.withMultipliedAlpha (0.30f) : grid);
        g.drawHorizontalLine (juce::roundToInt (y), p.getX(), p.getRight());
        if (db == 0 || std::abs (db) == 18 || p.getHeight() >= 120.0f)
        {
            g.setColour (ink.withMultipliedAlpha (0.68f));
            g.drawText ((db > 0 ? "+" : "") + juce::String (db), juce::Rectangle<float> (0, y - 6.0f, p.getX() - 7.0f, 12.0f),
                        juce::Justification::centredRight);
        }
    }
    for (const int hz : { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 })
    {
        const auto x = xForHz (hz);
        g.setColour (grid);
        g.drawVerticalLine (juce::roundToInt (x), p.getY(), p.getBottom());
        if (hz == 20 || hz == 100 || hz == 1000 || hz == 10000 || (hz == 20000 && p.getWidth() >= 300))
        {
            const auto label = hz >= 1000 ? juce::String (hz / 1000) + "k" : juce::String (hz);
            g.setColour (ink.withMultipliedAlpha (0.68f));
            const auto labelX = juce::jmin (x - 12.5f, p.getRight() - 18.0f);
            g.drawText (label, juce::Rectangle<float> (labelX, p.getBottom() + 6.0f, 25.0f, 12.0f),
                        juce::Justification::centred);
        }
    }
    const auto pathFor = [&] (const OutputEqualizerResponse& response)
    {
        juce::Path result;
        bool first = true;
        for (const auto& point : response.points)
        {
            const auto x = xForHz (point.frequencyHz);
            const auto y = yForDb (point.gainDb);
            if (first) result.startNewSubPath (x, y);
            else result.lineTo (x, y);
            first = false;
            if (point.frequencyHz >= maximumOutputEqFrequencyHz) break;
        }
        return result;
    };
    std::array<juce::Colour, bandTokens.size()> palette;
    for (size_t i = 0; i < palette.size(); ++i)
        palette[i] = bandColour (static_cast<int> (i), ink);
    // Paint the active band last so coincident nodes retain their selection ring.
    const auto paintOrder = [this] (int i) { return (selected + 1 + i) % static_cast<int> (bandTokens.size()); };
    for (int i = 0; i < 5; ++i)
    {
        const auto index = paintOrder (i);
        const auto& response = bandResponses[static_cast<size_t> (index)];
        if (response.points.empty()) continue;
        auto tint = pathFor (response);
        tint.lineTo (xForHz (response.nyquistHz), p.getCentreY());
        tint.lineTo (p.getX(), p.getCentreY());
        tint.closeSubPath();
        const auto opacity = eq.bypassed ? 0.05f : (index == selected ? 0.24f : 0.14f);
        g.setColour (palette[static_cast<size_t> (index)].withMultipliedAlpha (opacity));
        g.fillPath (tint);
    }
    const auto curve = pathFor (composite);
    if (eq.bypassed)
    {
        constexpr float lengths[] = { 4, 3 };
        juce::Path dashed;
        juce::PathStrokeType (1.4f).createDashedStroke (dashed, curve, lengths, 2);
        g.setColour (ink.withMultipliedAlpha (0.40f));
        g.fillPath (dashed);
    }
    else
    {
        g.setColour (inspector && !colours.accentInk.isTransparent() ? colours.accentInk : ink);
        g.strokePath (curve, juce::PathStrokeType (inspector ? 1.9f : 1.65f, juce::PathStrokeType::curved));
    }
    if (inspector && skinOwner)
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&skinOwner->getLookAndFeel()))
            g.setFont (adapter->fontForTokens (*skinOwner, ownerTarget, "fonts.workspaceSemibold", "metrics.textCaption", font));
    for (int i = 0; i < 5; ++i)
    {
        const auto index = paintOrder (i);
        const bool isSelected = index == selected;
        const float radius = inspector ? 6.5f : isSelected ? 5.0f : 3.8f;
        const auto dot = juce::Rectangle<float> (radius * 2, radius * 2).withCentre (bandPosition (index));
        const auto colour = palette[static_cast<size_t> (index)].withMultipliedAlpha (eq.bypassed ? 0.46f : 1.0f);
        if (isSelected)
        {
            g.setColour (ink.withMultipliedAlpha (eq.bypassed ? 0.4f : 0.9f));
            g.drawEllipse (dot.expanded (inspector ? 3.25f : 1.5f), 1.4f);
        }
        g.setColour (colour);
        const bool bypassed = eq.bands[static_cast<size_t> (index)].bypassed;
        if (bypassed)
        {
            if (inspector)
            {
                g.setColour (colours.sink);
                g.fillEllipse (dot);
                g.setColour (colour);
            }
            g.drawEllipse (dot.reduced (0.7f), 1.4f);
        }
        else g.fillEllipse (dot);
        if (inspector)
        {
            g.setColour ((bypassed ? ink : colour.contrasting()).withMultipliedAlpha (eq.bypassed ? .6f : 1.f));
            g.drawText (juce::String (index + 1), dot, juce::Justification::centred, false);
        }
    }
    if (inspector) return;
    const auto& band = eq.bands[static_cast<size_t> (selected)];
    const auto hz = band.frequencyHz >= 1000.0 ? juce::String (band.frequencyHz / 1000, 2) + " kHz" : juce::String (band.frequencyHz, 0) + " Hz";
    const auto gain = band.usesGain() ? (band.gainDb > 0 ? "+" : "") + juce::String (band.gainDb, 1) + " dB   " : juce::String();
    const auto text = EqControls::typeName (band.type) + "   " + hz + "   " + gain + "Q " + juce::String (band.q, 2);
    auto header = getLocalBounds().removeFromTop (18).reduced (8, 0);
    if (eq.bypassed || band.bypassed)
    {
        g.setColour (ink.withMultipliedAlpha (0.65f));
        g.drawFittedText (eq.bypassed ? "EQ OFF" : "BAND OFF", header.removeFromRight (48), juce::Justification::centredRight, 1);
    }
    g.setColour (palette[static_cast<size_t> (selected)]);
    g.fillEllipse (static_cast<float> (header.getX()), static_cast<float> (header.getCentreY()) - 3.0f, 6.0f, 6.0f);
    header.removeFromLeft (11);
    g.setColour (ink.withMultipliedAlpha (0.88f));
    g.drawFittedText (text, header, juce::Justification::centredLeft, 1);
}

int InteractiveEqDisplay::nearestBand (juce::Point<float> point) const
{
    int result = selected;
    auto distance = point.getDistanceSquaredFrom (bandPosition (selected));
    for (int i = 0; i < 5; ++i)
    {
        const auto candidate = point.getDistanceSquaredFrom (bandPosition (i));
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
    const auto target = nearestBand (e.position);
    pickBand (target);
    dragging = selected == target;
    originalBand = eq.bands[static_cast<size_t> (selected)];
    dragStart = e.position;
}

void InteractiveEqDisplay::mouseDrag (const juce::MouseEvent& e)
{
    const auto p = plot();
    if (!dragging || p.isEmpty()) return;
    const auto delta = (e.position - dragStart) * (e.mods.isShiftDown() ? 0.12f : 1.0f);
    auto band = originalBand;
    if (e.mods.isAltDown()) band.q *= std::exp ((delta.x - delta.y) * 0.022);
    else
    {
        band.frequencyHz *= std::pow (1000.0, delta.x / p.getWidth());
        const auto shift = 36.0 * delta.y / p.getHeight();
        if (band.usesGain()) band.gainDb -= shift;
        else band.q *= juce::Decibels::decibelsToGain (-shift);
    }
    edit (band);
}

void InteractiveEqDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto target = nearestBand (e.position);
    pickBand (target);
    if (selected != target) return;
    auto band = eq.bands[static_cast<size_t> (selected)];
    if (band.usesGain()) band.gainDb = 0;
    else band.q = OutputEqBand{}.q;
    edit (band);
}

void InteractiveEqDisplay::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (wheel.isInertial)
    {
        juce::Component::mouseWheelMove (e, wheel);
        return;
    }
    const auto target = nearestBand (e.position);
    const bool inViewport = findParentComponentOfClass<juce::Viewport>() != nullptr;
    const float hitRadius = inViewport ? 10.0f : 14.0f;
    const bool directNodeHit = e.position.getDistanceFrom (bandPosition (target)) <= hitRadius;
    if (! e.mods.isAltDown() && ! directNodeHit)
    {
        juce::Component::mouseWheelMove (e, wheel);
        return;
    }
    pickBand (target);
    if (selected != target) return;
    auto band = eq.bands[static_cast<size_t> (selected)];
    band.q *= std::exp (wheel.deltaY * (e.mods.isShiftDown() ? 0.12 : 1.0));
    edit (band);
}

bool InteractiveEqDisplay::keyPressed (const juce::KeyPress& key)
{
    const auto code = key.getKeyCode();
    if (code >= '1' && code <= '5' && !key.getModifiers().isAnyModifierKeyDown())
    {
        pickBand (code - '1');
        return true;
    }
    auto band = eq.bands[static_cast<size_t> (selected)];
    const auto step = key.getModifiers().isShiftDown() ? 0.1 : 1.0;
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        if (band.usesGain()) band.gainDb = 0;
        else band.q = OutputEqBand{}.q;
    }
    else if (key.getKeyCode() == juce::KeyPress::upKey || key.getKeyCode() == juce::KeyPress::downKey)
    {
        const auto delta = key.getKeyCode() == juce::KeyPress::upKey ? step : -step;
        if (band.usesGain()) band.gainDb += delta;
        else band.q *= juce::Decibels::decibelsToGain (delta);
    }
    else if (key.getKeyCode() == juce::KeyPress::leftKey) band.frequencyHz *= std::pow (2.0, -step / 12.0);
    else if (key.getKeyCode() == juce::KeyPress::rightKey) band.frequencyHz *= std::pow (2.0, step / 12.0);
    else return false;
    edit (band);
    return true;
}
