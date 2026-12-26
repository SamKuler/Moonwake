#pragma once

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

inline void configureSlope (juce::Slider& dial)
{
    dial.setRange (0, static_cast<double> (outputEqSlopes.size() - 1), 1);
    dial.setDoubleClickReturnValue (true, slopeIndex (OutputEqBand {}.slopeDbPerOctave));
    dial.textFromValueFunction = [] (double index) { return juce::String (slopeAt (index)) + " dB/oct"; };
    dial.valueFromTextFunction = [] (const juce::String& text)
    {
        auto number = text.trim();
        if (number.endsWithIgnoreCase ("dB/oct")) number = number.dropLastCharacters (6).trimEnd();
        for (const auto slope : outputEqSlopes)
            if (number == juce::String (slope)) return static_cast<double> (slopeIndex (slope));
        return -1.0;
    };
}

struct Filter
{
    OutputEqType type;
    const char* name;
    const char* label;
};

inline constexpr std::array filters {
    Filter { OutputEqType::lowShelf, "Low shelf", "LS" },
    Filter { OutputEqType::peak, "Bell", "Bell" },
    Filter { OutputEqType::highShelf, "High shelf", "HS" },
    Filter { OutputEqType::highPass, "High-pass", "HP" },
    Filter { OutputEqType::lowPass, "Low-pass", "LP" }
};

inline juce::String typeName (OutputEqType type) { return filters[static_cast<size_t> (type)].name; }
inline juce::String abbreviation (OutputEqType type) { return filters[static_cast<size_t> (type)].label; }

inline void showTypeMenu (juce::TextButton& anchor, OutputEqType current, std::function<void (OutputEqType)> onChoice)
{
    juce::PopupMenu menu;
    for (const auto& filter : filters)
        menu.addItem (filter.name, true, filter.type == current,
                      [onChoice, type = filter.type] { onChoice (type); });
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&anchor));
}

inline void setPower (juce::TextButton& button, bool active)
{
    button.getProperties().set (SkinComponentBindings::iconNameProperty, "power");
    button.setButtonText (active ? "On" : "Off");
    button.setToggleState (!active, juce::dontSendNotification);
}
}
