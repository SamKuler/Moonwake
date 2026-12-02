#pragma once

#include "ui/SkinTableListBox.h"

// Column IDs match the public table slots for title, location, duration and album.
class SourceItemTable final : public SkinTableListBox, private juce::TableListBoxModel
{
public:
    struct Row { juce::String title, location, detail, album, tooltip; };
    SourceItemTable (JuceSkinAdapter& skin, juce::String first, juce::String second, juce::String third)
        : adapter (skin)
    {
        setModel (this);
        getHeader().addColumn (first, 1, 230, 100, -1);
        getHeader().addColumn (second, 2, 190, 80, -1);
        getHeader().addColumn (third, 3, 78, 60, 110);
        getHeader().setStretchToFitActive (true);
        setMultipleSelectionEnabled (false);
    }
    ~SourceItemTable() override { removeMouseListener (this); setModel (nullptr); }
    void showPageRowNumbers()
    {
        if (numberedRows) return;
        resetPresentation();
        numberedRows = true;
        addMouseListener (this, true);
        getHeader().addColumn ("#", 5, 40, 40, 40, juce::TableHeaderComponent::visible, 0);
        getHeader().moveColumn (4, 3);
        getHeader().setStretchToFitActive (true);
        resized();
    }
    void resized() override
    {
        if (! numberedRows) { SkinTableListBox::resized(); return; }
        juce::TableListBox::resized();
        if (const auto layout = resolvedRowLayout())
        {
            const auto rowHeight = juce::roundToInt (layout->rowHeight + layout->rowGap);
            const auto headerHeight = juce::roundToInt (layout->headerHeight);
            if (getRowHeight() != rowHeight) setRowHeight (rowHeight);
            if (getHeaderHeight() != headerHeight) setHeaderHeight (headerHeight);
        }
        getHeader().resizeAllColumnsToFit (getVisibleContentWidth());
    }
    std::function<int()> rowCount;
    std::function<Row(int)> row;
    std::function<void()> selectionChanged;
    std::function<void(int)> activate;
    std::function<bool(int row, int column)> isLink;
    std::function<void(int row, int column, juce::Point<int>)> followLink;
    std::function<void(int row, juce::Point<int> screenPosition)> contextMenu;
private:
    void mouseMove (const juce::MouseEvent& event) override
    {
        if (! isLink) return;
        const auto pos = event.getEventRelativeTo (this).getPosition();
        const auto index = getRowContainingPosition (pos.x, pos.y);
        if (index < 0 || event.eventComponent != getComponentForRowNumber (index)) return;
        const int column = getHeader().getColumnIdAtX (event.getEventRelativeTo (&getHeader()).x);
        event.eventComponent->setMouseCursor (isLink (index, column) ? juce::MouseCursor::PointingHandCursor
                                                                    : juce::MouseCursor::NormalCursor);
    }
    int getNumRows() override { return rowCount ? rowCount() : 0; }
    juce::String getNameForRow (int index) override
    {
        if (! row || ! juce::isPositiveAndBelow (index, getNumRows())) return {};
        const auto item = row (index);
        juce::StringArray fields { item.title, item.location, item.album, item.detail };
        fields.removeEmptyStrings();
        return fields.joinIntoString (", ");
    }
    void paintRowBackground (juce::Graphics& g, int index, int width, int height, bool selected) override
    {
        if (! row || ! juce::isPositiveAndBelow (index, getNumRows())) return;
        const auto item = row (index);
        auto cells = rowGeometry (height);
        const auto column = [&] (int id)
        {
            const auto position = getHeader().getIndexOfColumnId (id, true);
            return position < 0 ? juce::Rectangle<float> {} : getHeader().getColumnPosition (position).withY (0).withHeight (height).toFloat();
        };
        if (numberedRows) cells = { column (1), {}, column (3), column (2), column (4), column (5) };
        adapter.drawListBoxRow (g, *this, index, width, height, selected, item.title,
            item.location, item.detail, cells, false, false, true, item.location, item.album);
    }
    void paintCell (juce::Graphics&, int, int, int, int, bool) override {}
    juce::String getCellTooltip (int index, int) override
    {
        return row && juce::isPositiveAndBelow (index, getNumRows()) ? row (index).tooltip : juce::String {};
    }
    void selectedRowsChanged (int) override { if (selectionChanged) selectionChanged(); }
    void returnKeyPressed (int index) override { if (activate) activate (index); }
    void cellClicked (int rowNumber, int column, const juce::MouseEvent& event) override
    {
        if (! juce::isPositiveAndBelow (rowNumber, getNumRows())) return;
        if (event.mods.isPopupMenu() && contextMenu)
        {
            if (! isRowSelected (rowNumber)) selectRow (rowNumber, false, true);
            contextMenu (rowNumber, event.getScreenPosition());
        }
        else if (event.mods.isLeftButtonDown() && ! event.mods.isAnyModifierKeyDown()
                 && event.getNumberOfClicks() == 1 && isLink && isLink (rowNumber, column) && followLink)
            followLink (rowNumber, column, event.getScreenPosition());
    }
    void cellDoubleClicked (int index, int column, const juce::MouseEvent& event) override
    { if (! event.mods.isPopupMenu() && (! isLink || ! isLink (index, column)) && activate) activate (index); }
    JuceSkinAdapter& adapter;
    bool numberedRows = false;
};
