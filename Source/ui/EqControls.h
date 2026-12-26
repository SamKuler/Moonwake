#pragma once

#include "i18n/TranslationManager.h"
#include "audio/OutputCalibration.h"
#include "ui/SkinMenu.h"
#include "skin/SkinComponentBindings.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace EqControls
{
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
inline juce::String abbreviation (OutputEqType type) { return filters[static_cast<size_t> (type)].label; }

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
