#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "JuceSkinAdapter.h"

#include <array>
#include <map>
#include <optional>
#include <vector>

class SkinTableListBox : public juce::TableListBox
{
public:
    SkinTableListBox();
    std::function<juce::String (int)> accessibleRowName;
    void setPresentation (const juce::String&);
    void resetPresentation();
    void setMetadataHeading (const juce::String& combined);
    void updateContent();
    void resized() override;
    void paint (juce::Graphics&) override;
    [[nodiscard]] static JuceSkinAdapter::ListBoxRowGeometry listGeometry (const SkinResolvedRowLayout&);
    [[nodiscard]] JuceSkinAdapter::ListBoxRowGeometry rowGeometry (int rowHeight) const;
    [[nodiscard]] std::optional<SkinResolvedRowLayout> resolvedRowLayout() const;

protected:
    void setOnlineTrackColumns (bool albumTracks);

private:
    juce::String getNameForRow (int row) override;

    struct ColumnLayout
    {
        int id, width;
        bool visible;
    };
    using HeaderLayout = std::vector<ColumnLayout>;
    using EditableWidths = std::array<int, 4>;
    struct OriginalState
    {
        HeaderLayout columns;
        juce::String metadataHeading;
        EditableWidths widths;
        int indexWidth = 0;
        int rowHeight = 0;
        int headerHeight = 0;
        bool stretchToFit = false;
    };

    std::optional<OriginalState> originalState;
    juce::String combinedHeading;
    juce::String presentation;
    enum class Columns { combined, split, numbered, albumTracks };
    struct TableState
    {
        HeaderLayout header;
        std::optional<EditableWidths> userWidths;
    };
    std::map<Columns, TableState> tableStates;
    std::optional<Columns> activeColumns, onlineColumns;
    EditableWidths appliedWidths {};
    [[nodiscard]] EditableWidths editableWidths() const;
    [[nodiscard]] HeaderLayout headerLayout() const;
    void restoreHeaderLayout (const HeaderLayout&);

    void rememberTableColumns (std::optional<Columns> next = {});
    void layoutPresentationColumns();
};
