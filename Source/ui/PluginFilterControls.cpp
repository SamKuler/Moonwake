#include "PluginFilterControls.h"
#include "i18n/TranslationManager.h"

#include <array>

namespace
{
juce::String selectedFilter (const juce::ComboBox& box, const juce::StringArray& keys)
{
    const auto index = box.getSelectedId() - 2;
    return juce::isPositiveAndBelow (index, keys.size()) ? keys[index] : juce::String();
}

juce::String typeLabel (const juce::String& value)
{
    if (value == "Effect") return I18n::tr ("studio.pluginTypeEffect");
    if (value == "Instrument") return I18n::tr ("studio.pluginTypeInstrument");
    if (value == "Uncategorised") return I18n::tr ("studio.pluginTypeUncategorised");
    return value;
}

int updateKeys (const juce::ComboBox& box, juce::StringArray& keys, juce::StringArray values)
{
    const auto previous = selectedFilter (box, keys);
    const auto hadSelection = box.getSelectedId() > 1;
    values.removeDuplicates (true);
    values.sort (true);
    keys = std::move (values);
    const auto index = hadSelection ? keys.indexOf (previous, true) : -1;
    return index >= 0 ? index + 2 : 1;
}
}

PluginFilterControls::PluginFilterControls()
{
    I18n::bind (search, [this]
    {
        search.setTitle (I18n::tr ("studio.searchPlugIns"));
        search.setTextToShowWhenEmpty (I18n::tr ("studio.searchPlugIns"), juce::Colours::transparentBlack);
        type.setTitle (I18n::tr ("studio.filterPlugInsByType"));
        type.setTooltip (I18n::tr ("studio.typesReportedByThePlugIn"));
        manufacturer.setTitle (I18n::tr ("studio.filterPlugInsByManufacturer"));
        format.setTitle (I18n::tr ("studio.filterPlugInsByFormat"));
        refreshLabels (type.getSelectedId(), manufacturer.getSelectedId(), format.getSelectedId());
    });
    search.onTextChange = [this] { if (onChange) onChange(); };
    for (auto* box : { &type, &manufacturer, &format })
        box->onChange = [this] { if (onChange) onChange(); };
}

void PluginFilterControls::refreshLabels (int typeId, int manufacturerId, int formatId)
{
    const auto update = [] (juce::ComboBox& box, int selected, const juce::StringArray& keys,
                            const juce::String& all, auto label)
    {
        box.clear (juce::dontSendNotification);
        box.addItem (all, 1);
        for (int i = 0; i < keys.size(); ++i) box.addItem (label (keys[i]), i + 2);
        box.setSelectedId (juce::jmax (1, selected), juce::dontSendNotification);
    };
    update (type, typeId, typeKeys, I18n::tr ("studio.allTypes"), typeLabel);
    update (manufacturer, manufacturerId, manufacturerKeys, I18n::tr ("studio.allManufacturers"),
            [] (const auto& name) { return name.isEmpty() ? I18n::tr ("studio.pluginUnknownManufacturer") : name; });
    update (format, formatId, formatKeys, I18n::tr ("studio.allFormats"),
            [] (const auto& name) { return name == "AudioUnit" ? juce::String ("AU") : name; });
}

void PluginFilterControls::setPlugins (const juce::Array<juce::PluginDescription>& plugins)
{
    juce::StringArray types, manufacturers, formats;
    for (const auto& plugin : plugins)
    {
        types.addArray (PluginFilter::types (plugin));
        manufacturers.add (plugin.manufacturerName.trim());
        formats.add (plugin.pluginFormatName);
    }
    formats.removeEmptyStrings();
    refreshLabels (updateKeys (type, typeKeys, std::move (types)),
                   updateKeys (manufacturer, manufacturerKeys, std::move (manufacturers)),
                   updateKeys (format, formatKeys, std::move (formats)));
}

PluginFilter PluginFilterControls::filter() const
{
    const auto maker = selectedFilter (manufacturer, manufacturerKeys);
    return { search.getText(), selectedFilter (type, typeKeys), maker, selectedFilter (format, formatKeys),
             manufacturer.getSelectedId() > 1 && maker.isEmpty() };
}

void PluginFilterControls::addTo (juce::Component& parent)
{
    for (auto* component : std::array<juce::Component*, 4> { &search, &type, &manufacturer, &format })
        parent.addAndMakeVisible (component);
}

void PluginFilterControls::bind (SkinComponentBindings& bindings, const juce::String& prefix,
                                SkinValidationReport& report)
{
    static_cast<void> (bindings.bind (prefix + ".filter", search, report));
    static_cast<void> (bindings.bind (prefix + ".typeFilter", type, report));
    static_cast<void> (bindings.bind (prefix + ".manufacturerFilter", manufacturer, report));
    static_cast<void> (bindings.bind (prefix + ".formatFilter", format, report));
}

void PluginFilterControls::clearHiddenFilters()
{
    bool changed = false;
    if (! search.isVisible() && search.getText().isNotEmpty())
    {
        search.setText ({}, false);
        changed = true;
    }
    for (auto* box : { &type, &manufacturer, &format })
        if (! box->isVisible() && box->getSelectedId() != 1)
        {
            box->setSelectedId (1, juce::dontSendNotification);
            changed = true;
        }
    if (changed && onChange) onChange();
}
