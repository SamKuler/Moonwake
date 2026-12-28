#pragma once

#include "i18n/TranslationManager.h"
#include "skin/SkinRenderDefinition.h"
#include <juce_gui_basics/juce_gui_basics.h>

class ConsoleKnob final : public juce::Component
{
public:
    enum class NameMode { automatic, literal };
    enum class Scale { linear, bipolar, logarithmic };
    ConsoleKnob (const juce::String& name, double low, double high, double home, Scale,
                 const juce::String& unit, int decimalPlaces, bool withReadout = true,
                 NameMode = NameMode::automatic);
    ~ConsoleKnob() override;
    void setValue (double, bool replaceDraft = false);
    [[nodiscard]] static std::optional<double> parseValue (juce::String, const juce::String& unit,
                                                           const juce::Slider& control);
    static void configureInput (juce::Slider&, juce::String unit);
    [[nodiscard]] double getValue() const { return dial.getValue(); }
    void setAccent (juce::Colour);
    void makeReadoutReadOnly (const juce::String& hint)
    {
        readout.setReadOnly (true);
        readout.setWantsKeyboardFocus (false);
        readout.setMouseCursor (juce::MouseCursor::NormalCursor);
        readout.setDescription (hint);
        readout.setTooltip (hint);
    }
    void setHelp (const juce::String& text)
    {
        setDescription (text);
        dial.setTooltip (text + I18n::tr ("studio.doubleClickToResetLabel"));
        readout.setTooltip (text);
    }
    void useInlineReadout();
    void applySkin (const juce::Component& owner, SkinRenderTarget target,
                    juce::StringRef knobSlot, juce::StringRef fieldSlot, juce::StringRef labelSlot,
                    bool fillSlot = false);
    void resized() override;
    std::function<void (double)> onChange;
    juce::Slider& slider() noexcept { return dial; }

private:
    struct Dial final : juce::Slider
    {
        void paint (juce::Graphics&) override;
    } dial;
    bool inspector = false;
    bool explicitDialFrame = false;
    juce::TextEditor readout;
    juce::Label caption;
    juce::String suffix, renderedText;
    int decimals;
    bool readoutVisible;
    [[nodiscard]] juce::String displayText() const;
    void updateReadout();
    void commit();
};
