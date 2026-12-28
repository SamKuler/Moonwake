#include "ConsoleKnob.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "JuceSkinAdapter.h"
#include "ConsolePalette.h"

#include <cmath>

ConsoleKnob::ConsoleKnob (const juce::String& name, double low, double high, double home, Scale scale,
                          const juce::String& unit, int decimalPlaces, bool withReadout, NameMode nameMode)
    : suffix (unit), decimals (decimalPlaces), readoutVisible (withReadout)
{
    I18n::bind (*this, [this, name, nameMode]
    {
        const auto title = nameMode == NameMode::automatic && name.startsWith ("studio.") ? I18n::tr (name) : name;
        setTitle (title);
        dial.setTitle (title);
        if (getDescription().isEmpty()) dial.setTooltip (title + I18n::tr ("studio.doubleClickToReset"));
        if (readoutVisible)
        {
            caption.setText (title, juce::dontSendNotification);
            readout.setTitle (title + I18n::tr ("studio.value"));
            if (renderedText.isNotEmpty() && ! readout.hasKeyboardFocus (true)) updateReadout();
        }
    });
    dial.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    dial.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    dial.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    juce::NormalisableRange<double> range (low, high);
    if (scale == Scale::logarithmic)
        range = { low, high, [] (double a, double b, double t) { return a * std::pow (b / a, t); },
                             [] (double a, double b, double value) { return std::log (value / a) / std::log (b / a); } };
    else if (scale == Scale::bipolar)
        range.setSkewForCentre (0.0);
    dial.setNormalisableRange (range);
    configureInput (dial, suffix);
    dial.setDoubleClickReturnValue (true, home);
    dial.setValue (home, juce::dontSendNotification);
    dial.setExplicitFocusOrder (1);
    dial.onValueChange = [this] { updateReadout(); if (onChange) onChange (dial.getValue()); };
    addAndMakeVisible (dial);
    if (readoutVisible)
    {
        caption.setJustificationType (juce::Justification::centred);
        caption.setInterceptsMouseClicks (false, false);
        readout.setExplicitFocusOrder (2);
        readout.setJustification (juce::Justification::centred);
        readout.setSelectAllWhenFocused (true);
        readout.onReturnKey = [this] { commit(); };
        readout.onFocusLost = [this] { commit(); };
        readout.onEscapeKey = [this] { updateReadout(); };
        addAndMakeVisible (caption);
        addAndMakeVisible (readout);
        updateReadout();
    }
}

ConsoleKnob::~ConsoleKnob()
{
    dial.onValueChange = {};
    readout.onFocusLost = {};
}

void ConsoleKnob::setValue (double value, bool replaceDraft)
{
    dial.setValue (value, juce::dontSendNotification);
    if (readoutVisible && (replaceDraft || ! readout.hasKeyboardFocus (true))) updateReadout();
}

juce::String ConsoleKnob::displayText() const
{
    const auto value = dial.getValue();
    if (dial.textFromValueFunction) return dial.textFromValueFunction (value);
    if (suffix == "Hz" && value >= 1000.0)
        return I18n::decimal (value / 1000.0, 2) + " kHz";
    const auto number = I18n::decimal (value, decimals);
    if (suffix.isEmpty() || suffix == "%" || suffix == juce::String::charToString (0xb0)) return number + suffix;
    return number + " " + suffix;
}

void ConsoleKnob::updateReadout()
{
    if (! readoutVisible) return;
    renderedText = displayText();
    if (readout.getText() != renderedText) readout.setText (renderedText, false);
    if (!readout.hasKeyboardFocus (true)) readout.setCaretPosition (0);
}

std::optional<double> ConsoleKnob::parseValue (juce::String text, const juce::String& unit,
                                               const juce::Slider& control)
{
    text = text.trim();
    double multiplier = 1.0;
    if (unit == "Hz" && text.endsWithIgnoreCase ("kHz"))
    {
        multiplier = 1000.0;
        text = text.dropLastCharacters (3).trimEnd();
    }
    else if (unit.isNotEmpty() && text.endsWithIgnoreCase (unit))
        text = text.dropLastCharacters (unit.length()).trimEnd();
    const auto number = I18n::parseNumber (text, true);
    if (! number) return std::nullopt;
    const double parsed = multiplier * *number;
    if (!std::isfinite (parsed)
        || parsed < control.getMinimum() || parsed > control.getMaximum())
        return std::nullopt;
    return parsed;
}

void ConsoleKnob::configureInput (juce::Slider& slider, juce::String unit)
{
    // JUCE's accessibility interface writes through getValueFromText even on
    // sliders without a text box. Invalid input must not become zero dB.
    slider.valueFromTextFunction = [&slider, unit] (const juce::String& text)
    {
        return parseValue (text, unit, slider).value_or (slider.getValue());
    };
}

void ConsoleKnob::commit()
{
    const auto text = readout.getText().trim();
    if (text == renderedText || text == displayText()) return updateReadout();
    if (dial.valueFromTextFunction)
    {
        const auto value = dial.valueFromTextFunction (text);
        if (! text.isEmpty() && std::isfinite (value) && value >= dial.getMinimum() && value <= dial.getMaximum())
            dial.setValue (value, juce::sendNotificationSync);
    }
    updateReadout();
}

void ConsoleKnob::setAccent (juce::Colour colour)
{
    if (colour.isTransparent()) dial.removeColour (juce::Slider::rotarySliderFillColourId);
    else dial.setColour (juce::Slider::rotarySliderFillColourId, colour);
}

void ConsoleKnob::applySkin (const juce::Component& owner, SkinRenderTarget target, juce::StringRef knobSlot,
                             juce::StringRef fieldSlot, juce::StringRef labelSlot, bool fillSlot)
{
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
    {
        inspector = target == SkinRenderTarget::surface;
        explicitDialFrame = fillSlot;
        dial.getProperties().set ("moonwakeRotaryInspector", inspector);
        if (! knobSlot.isEmpty()) adapter->applySlotStyle (dial, owner, target, knobSlot);
        else if (dial.getProperties().set (JuceSkinAdapter::styleProperty, "rotarySlider.consoleKnob"))
        {
            dial.resized();
            dial.repaint();
        }
        if (readoutVisible)
        {
            adapter->applySlotStyle (readout, owner, target, fieldSlot);
            adapter->configureTextEditor (readout);
            adapter->applySlotStyle (caption, owner, target, labelSlot);
            const auto alpha = adapter->metricTokenFor (owner, target, "metrics.console.dialCaptionOpacity", inspector ? .65f : 1.f);
            caption.setAlpha (juce::jlimit (0.f, 1.f, alpha));
        }
        resized();
    }
}

void ConsoleKnob::Dial::paint (juce::Graphics& g)
{
    juce::Slider::paint (g);
    // Before complete rotary renderers, ConsoleKnob supplied the moving indicator.
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (! adapter || adapter->ownsRotaryIndicator (*this)) return;
    const bool inInspector = static_cast<bool> (getProperties()["moonwakeRotaryInspector"]);
    const auto bounds = getLocalBounds().toFloat();
    const auto centre = bounds.getCentre();
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * (inInspector ? .405f : .37f);
    if (radius < 4.0f) return;
    const auto params = getRotaryParameters();
    const auto position = static_cast<float> (valueToProportionOfLength (getValue()));
    const auto zero = getMinimum() < 0 && getMaximum() > 0 ? static_cast<float> (valueToProportionOfLength (0.0)) : 0.0f;
    const auto angle = [&] (float p) { return juce::jmap (p, params.startAngleRadians, params.endAngleRadians); };
    const auto colour = findColour (juce::Slider::rotarySliderFillColourId);
    auto tick = adapter->colourTokenFor (*this, SkinRenderTarget::rotarySlider,
                                          "colors.console.dialTick", juce::Colours::lightslategrey);
    auto pointer = adapter->colourTokenFor (*this, SkinRenderTarget::rotarySlider,
                                             "colors.console.dialPointer", juce::Colours::whitesmoke);
    if (inInspector)
    {
        const ConsolePalette palette (*this);
        if (!palette.ink.isTransparent())
        {
            pointer = palette.ink;
            tick = palette.tick;
        }
    }
    const auto opacity = isEnabled() ? 1.0f : 0.4f;
    const auto arcWidth = juce::jlimit (1.5f, 2.5f, radius * (inInspector ? .14f : .09f));
    const juce::PathStrokeType stroke (arcWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    if (radius >= 12.0f)
    {
        juce::Path scale;
        scale.addCentredArc (centre.x, centre.y, radius, radius, 0, angle (0), angle (1), true);
        g.setColour (tick.withMultipliedAlpha (inInspector ? opacity : opacity * .28f));
        g.strokePath (scale, stroke);
    }
    g.setColour (colour.withMultipliedAlpha (opacity));
    if (juce::exactlyEqual (position, zero))
        g.fillEllipse (juce::Rectangle<float> (arcWidth, arcWidth).withCentre (centre.getPointOnCircumference (radius, angle (zero))));
    else
    {
        juce::Path arc;
        arc.addCentredArc (centre.x, centre.y, radius, radius, 0,
                           angle (juce::jmin (position, zero)), angle (juce::jmax (position, zero)), true);
        g.strokePath (arc, stroke);
    }
    juce::Path indicator;
    indicator.startNewSubPath (centre.getPointOnCircumference (radius * 0.30f, angle (position)));
    indicator.lineTo (centre.getPointOnCircumference (radius * 0.72f, angle (position)));
    g.setColour (pointer.withMultipliedAlpha (opacity));
    g.strokePath (indicator, juce::PathStrokeType (juce::jlimit (1.25f, 2.5f, radius * (inInspector ? .14f : .10f)),
                                                  juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void ConsoleKnob::useInlineReadout()
{
    caption.setVisible (false);
    dial.setScrollWheelEnabled (false);
    resized();
}

void ConsoleKnob::resized()
{
    if (explicitDialFrame)
    {
        dial.setBounds (getLocalBounds());
        return;
    }
    auto area = getLocalBounds().reduced (0, 1);
    if (readoutVisible && ! caption.isVisible())
    {
        dial.setBounds (area.removeFromLeft (area.getHeight()));
        readout.setBounds (area.reduced (0, 2));
        return;
    }
    const auto centreCaption = [this] (juce::Rectangle<int> row)
    {
        // Centre the full label frame, including the renderer's text insets.
        float inset = 0.0f;
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&caption.getLookAndFeel()))
        {
            SkinRenderContext context;
            context.bounds = row.toFloat();
            if (auto style = adapter->textStyleFor (caption, SkinRenderTarget::label, context))
            {
                if (caption.getFont() != style->font) caption.setFont (style->font);
                inset = style->horizontalInset;
            }
        }
        const auto text = juce::GlyphArrangement::getStringWidth (caption.getFont(), caption.getText());
        const int width = juce::jmin (row.getWidth(), static_cast<int> (std::ceil (text + inset)) + 2);
        caption.setBounds (row.withSizeKeepingCentre (width, row.getHeight()));
    };
    // A tall insert editor keeps the dial above its value even when the processor
    // exposes just one or two parameters. Short Pre and EQ rows use side labels.
    const bool stacked = inspector && (area.getHeight() >= 64 || area.getWidth() < 86);
    if (readoutVisible && !stacked && area.getWidth() > area.getHeight() * 3 / 2)
    {
        const int gap = inspector ? 3 : 0;
        const int fieldWidth = juce::jlimit (56, 78, area.getWidth() * (inspector ? 67 : 60) / 100);
        const int diameter = juce::jmin (area.getHeight(), area.getWidth() - fieldWidth - gap);
        auto group = area.withSizeKeepingCentre (diameter + gap + fieldWidth, area.getHeight());
        dial.setBounds (group.removeFromLeft (diameter).withSizeKeepingCentre (diameter, diameter));
        group.removeFromLeft (gap);
        auto stack = group.withSizeKeepingCentre (fieldWidth, juce::jmin (38, group.getHeight()));
        centreCaption (stack.removeFromTop (15));
        readout.setBounds (stack.reduced (0, 1));
        return;
    }
    if (readoutVisible)
    {
        centreCaption (area.removeFromTop (juce::jmin (15, area.getHeight() / 4)));
        const int fieldHeight = inspector && area.getHeight() < 46 ? 16 : 22;
        readout.setBounds (area.removeFromBottom (juce::jmin (fieldHeight, area.getHeight() / 2)).reduced (1, 0));
    }
    const int diameter = juce::jmin (area.getHeight(), area.getWidth());
    dial.setBounds (area.withSizeKeepingCentre (diameter, diameter));
}
