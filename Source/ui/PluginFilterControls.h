#pragma once

#include "plugins/PluginFilter.h"
#include "skin/SkinComponentBindings.h"

#include <functional>

class PluginFilterControls
{
public:
    PluginFilterControls();
    void setPlugins (const juce::Array<juce::PluginDescription>&);
    [[nodiscard]] PluginFilter filter() const;
    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, const juce::String& prefix, SkinValidationReport&);
    void clearHiddenFilters();

    class SearchEditor final : public juce::TextEditor
    {
    public:
        void focusQuery()
        {
            if (! isShowing()) return;
            grabKeyboardFocus();
            selectAll();
        }

        bool keyPressed (const juce::KeyPress& key) override
        {
            if (onBrowserKey && onBrowserKey (key)) return true;
            return juce::TextEditor::keyPressed (key);
        }

        std::function<bool (const juce::KeyPress&)> onBrowserKey;
    } search;
    juce::ComboBox type, manufacturer, format;
    std::function<void()> onChange;

private:
    // Item 1 means "all". Other IDs index these language-independent keys.
    juce::StringArray typeKeys, manufacturerKeys, formatKeys;
    void refreshLabels (int typeId, int manufacturerId, int formatId);
};
