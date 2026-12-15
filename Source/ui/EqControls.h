#pragma once

#include "audio/OutputCalibration.h"
#include "skin/SkinComponentBindings.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace EqControls
{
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
    menu.setLookAndFeel (&anchor.getLookAndFeel());
    for (const auto& filter : filters)
        menu.addItem (filter.name, true, filter.type == current,
                      [onChoice, type = filter.type] { onChoice (type); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&anchor));
}

inline void setPower (juce::TextButton& button, bool active)
{
    button.getProperties().set (SkinComponentBindings::iconNameProperty, "power");
    button.setButtonText (active ? "On" : "Off");
    button.setToggleState (!active, juce::dontSendNotification);
}
}
