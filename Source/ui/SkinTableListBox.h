#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "JuceSkinAdapter.h"

#include <optional>

class SkinTableListBox : public juce::TableListBox
{
public:
    SkinTableListBox();
    std::function<juce::String (int)> accessibleRowName;
    void setPresentation (const juce::String&);
    void resetPresentation();
    void resized() override;
    void paint (juce::Graphics&) override;
    [[nodiscard]] JuceSkinAdapter::ListBoxRowGeometry rowGeometry (int rowHeight) const;
    [[nodiscard]] std::optional<SkinResolvedRowLayout> resolvedRowLayout() const;

private:
    juce::String getNameForRow (int row) override;

    struct OriginalState
    {
        juce::String columns;
        int rowHeight = 0;
        int headerHeight = 0;
        bool stretchToFit = false;
    };

    std::optional<OriginalState> originalState;
    juce::String presentation;
    juce::String tableColumns;
    juce::String lastAppliedTableColumns;
    bool customTableColumns = false;
    bool splitMetadataColumns = false;
    bool numberedColumns = false;

    void rememberTableColumns();
    void layoutPresentationColumns();
};
