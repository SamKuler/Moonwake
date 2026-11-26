#pragma once

#include "ui/SkinTableListBox.h"

// Column IDs match the public table slots for title, location, duration and album.
class SourceItemTable final : public SkinTableListBox, private juce::TableListBoxModel
{
public:
    struct Row { juce::String title, location, detail, album, provider; };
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
    ~SourceItemTable() override { setModel (nullptr); }
    std::function<int()> rowCount;
    std::function<Row(int)> row;
    std::function<void()> selectionChanged, activate;
private:
    int getNumRows() override { return rowCount ? rowCount() : 0; }
    void paintRowBackground (juce::Graphics& g, int index, int width, int height, bool selected) override
    {
        if (! row || ! juce::isPositiveAndBelow (index, getNumRows())) return;
        const auto item = row (index);
        adapter.drawListBoxRow (g, *this, index, width, height, selected, item.title,
            item.location, item.detail, rowGeometry (height), false, false, true, item.location, item.album);
    }
    void paintCell (juce::Graphics&, int, int, int, int, bool) override {}
    juce::String getCellTooltip (int index, int) override
    {
        if (! row || ! juce::isPositiveAndBelow (index, getNumRows())) return {};
        const auto item = row (index);
        juce::StringArray lines { item.title, item.location, item.album, item.provider };
        lines.removeEmptyStrings();
        return lines.joinIntoString ("\n");
    }
    void selectedRowsChanged (int) override { if (selectionChanged) selectionChanged(); }
    void returnKeyPressed (int) override { if (activate) activate(); }
    void cellDoubleClicked (int, int, const juce::MouseEvent&) override { if (activate) activate(); }
    JuceSkinAdapter& adapter;
};
