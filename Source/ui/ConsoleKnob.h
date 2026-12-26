#pragma once

#include "i18n/TranslationManager.h"
#include "skin/SkinRenderDefinition.h"
#include <juce_gui_basics/juce_gui_basics.h>

class ConsoleKnob final : public juce::Component
{
public:
    enum class Scale { linear, bipolar, logarithmic };
    ConsoleKnob (const juce::String& name, double low, double high, double home, Scale,
                 const juce::String& unit, int decimalPlaces, bool withReadout = true);
    ~ConsoleKnob() override;
    void setValue (double, bool replaceDraft = false);
    [[nodiscard]] static std::optional<double> parseValue (juce::String, const juce::String& unit,
                                                           const juce::Slider& control);
    [[nodiscard]] double getValue() const { return dial.getValue(); }
    void setAccent (juce::Colour);
    void setHelp (const juce::String& text)
    {
        setDescription (text);
        dial.setTooltip (text + I18n::tr ("studio.doubleClickToResetLabel"));
        readout.setTooltip (text);
    }
    void useInlineReadout();
    void applySkin (const juce::Component& owner, SkinRenderTarget target,
                    juce::StringRef knobSlot, juce::StringRef fieldSlot, juce::StringRef labelSlot);
    void resized() override;
    std::function<void (double)> onChange;

private:
    class Dial final : public juce::Slider
    {
    public:
        void paint (juce::Graphics&) override;
        bool bipolar = false;
        juce::Colour accent;
    } dial;
    juce::TextEditor readout;
    juce::Label caption;
    juce::String suffix;
    int decimals;
    bool readoutVisible;
    [[nodiscard]] juce::String displayText() const;
    void updateReadout();
    void commit();
};
