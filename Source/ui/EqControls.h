#pragma once

#include "i18n/TranslationManager.h"
#include "audio/OutputCalibration.h"
#include "ui/SkinMenu.h"
#include "skin/SkinComponentBindings.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace EqControls
{
inline int slopeIndex (int slope)
{
    return static_cast<int> (std::ranges::find (outputEqSlopes, slope) - outputEqSlopes.begin());
}

inline int slopeAt (double index)
{
    return outputEqSlopes[static_cast<size_t> (juce::roundToInt (index))];
}

inline std::optional<double> parseSlope (juce::String number)
{
    number = number.trim();
    if (number.endsWithIgnoreCase ("dB/oct")) number = number.dropLastCharacters (6).trimEnd();
    for (const auto slope : outputEqSlopes)
        if (number == juce::String (slope)) return static_cast<double> (slopeIndex (slope));
    return {};
}

inline void configureSlope (juce::Slider& dial)
{
    dial.setRange (0, static_cast<double> (outputEqSlopes.size() - 1), 1);
    dial.setDoubleClickReturnValue (true, slopeIndex (OutputEqBand {}.slopeDbPerOctave));
    dial.textFromValueFunction = [] (double index) { return juce::String (slopeAt (index)) + " dB/oct"; };
    dial.valueFromTextFunction = [&dial] (const juce::String& text)
    {
        return parseSlope (text).value_or (dial.getValue());
    };
}

struct Filter
{
    OutputEqType type;
    const char* nameId;
    const char* label;
};

inline constexpr std::array filters {
    Filter { OutputEqType::lowShelf, "studio.lowShelf", "LS" },
    Filter { OutputEqType::peak, "studio.bell", "Bell" },
    Filter { OutputEqType::highShelf, "studio.highShelf", "HS" },
    Filter { OutputEqType::highPass, "studio.highPass", "HP" },
    Filter { OutputEqType::lowPass, "studio.lowPass", "LP" }
};

inline juce::String typeName (OutputEqType type) { return I18n::tr (filters[static_cast<size_t> (type)].nameId); }
inline juce::String abbreviation (OutputEqType type)
{
    return type == OutputEqType::peak ? I18n::tr ("studio.bellShort") : juce::String (filters[static_cast<size_t> (type)].label);
}

inline void showTypeMenu (juce::TextButton& anchor, OutputEqType current, std::function<void (OutputEqType)> onChoice)
{
    juce::PopupMenu menu;
    for (const auto& filter : filters)
        menu.addItem (I18n::tr (filter.nameId), true, filter.type == current,
                      [onChoice, type = filter.type] { onChoice (type); });
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&anchor));
}

inline void setPower (juce::TextButton& button, bool active)
{
    button.getProperties().set (SkinComponentBindings::iconNameProperty, "power");
    button.setButtonText (active ? I18n::tr ("studio.on") : I18n::tr ("studio.off"));
    button.setToggleState (!active, juce::dontSendNotification);
}
}
