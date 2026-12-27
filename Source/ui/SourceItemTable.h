#pragma once

#include "ui/MusicThumbnail.h"
#include "ui/SkinTableListBox.h"

// Column IDs match the public table slots for title, location, duration and album.
class SourceItemTable final : public SkinTableListBox, private juce::TableListBoxModel
{
public:
    struct Row
    {
        juce::String title, location, detail, album, tooltip;
        juce::StringArray credits {};
    };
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
    ~SourceItemTable() override
    {
        // Detaching the model synchronously refreshes the list and can change
        // its selection and scroll position. The owner's other members may
        // already be gone, so disconnect before JUCE asks for the row count.
        rowCount = {};
        selectionChanged = {};
        scrolled = {};
        removeMouseListener (this);
        setModel (nullptr);
    }
    void showPageRowNumbers()
    {
        if (numberedRows) return;
        numberedRows = true;
        addMouseListener (this, true);
        getHeader().addColumn ("#", 5, 40, 32, 80, juce::TableHeaderComponent::visible, 0);
        setOnlineTrackColumns (albumTracks);
    }
    std::function<int()> rowCount;
    void setAlbumTracks (bool album)
    {
        if (albumTracks == album) return;
        albumTracks = album;
        if (numberedRows) setOnlineTrackColumns (albumTracks);
    }
    int rowOffset = 0;
    std::function<Row(int)> row;
    std::function<void(juce::Graphics&, int, juce::Rectangle<float>)> paintArtwork;
    std::function<void()> selectionChanged;
    std::function<void()> scrolled;
    std::function<void(int)> activate;
    std::function<bool(int row, int column)> isLink;
    std::function<void(int row, int column, const juce::String& credit, juce::Point<int>)> followLink;
    std::function<void(int row, juce::Point<int> screenPosition)> contextMenu;
private:
    juce::Rectangle<float> takeArtwork (juce::Rectangle<float>& title) const
    {
        if (albumTracks || ! paintArtwork) return {};
        return takeMusicThumbnail (title, adapter, *this, SkinRenderTarget::table);
    }
    struct CellText
    {
        juce::String text;
        JuceSkinAdapter::TextStyle style;
        juce::Rectangle<float> bounds;
        juce::String credit;
    };
    std::optional<CellText> cellText (int index, int column, const Row& item, std::optional<juce::Point<float>> point = {}) const
    {
        const auto cells = rowGeometry (getRowHeight());
        auto cell = column == 1 ? cells.title : column == 2 ? cells.artist : cells.album;
        if (cell.isEmpty()) return {};
        if (column == 1) takeArtwork (cell);
        const auto& text = column == 1 ? item.title : column == 2 ? item.location : item.album;
        const auto* slot = column == 1 ? "title" : column == 2 ? "artist" : "album";
        if (text.isEmpty()) return {};
        const auto style = adapter.tableCellTextStyleFor (*this, rowOffset + index, isRowSelected (index),
            { item.title, item.location, item.detail, item.location, item.album }, cell, slot, text);
        if (! style || style->bounds.isEmpty() || style->colour.isTransparent()) return {};
        const auto frame = style->bounds;
        juce::GlyphArrangement glyphs;
        glyphs.addFittedText (style->font, text, frame.getX(), frame.getY(), frame.getWidth(), frame.getHeight(),
                              style->alignment, style->maxLines, 1.0f);
        const auto clipped = [&] (int start, int length)
        {
            return glyphs.getBoundingBox (start, length, false).getIntersection (frame).getIntersection (cell);
        };
        const auto bounds = clipped (0, -1);
        if (point && ! bounds.contains (*point)) return {};
        if (column != 2 || ! point || item.credits.size() < 2)
            return CellText { text, *style, bounds, {} };

        // Resolve only unambiguous visible runs. An ellipsis or a reordered run opens the credit list.
        int start = 0;
        for (const auto& credit : item.credits)
        {
            const auto end = start + credit.length();
            if (end > glyphs.getNumGlyphs()) break;
            auto chars = credit.getCharPointer();
            for (int i = start; i < end; ++i)
                if (glyphs.getGlyph (i).getCharacter() != chars.getAndAdvance())
                    return CellText { text, *style, bounds, {} };
            const auto run = clipped (start, end - start);
            if (run.contains (*point)) return CellText { text, *style, run, credit };
            start = end + 2; // ", " between structured credits
            if (start <= glyphs.getNumGlyphs() && clipped (end, 2).contains (*point)) return {};
        }
        return CellText { text, *style, bounds, {} };
    }
    std::optional<CellText> linkAt (int index, int column, juce::Point<float> position)
    {
        if (! isLink || ! isLink (index, column) || ! followLink) return {};
        return cellText (index, column, row (index), position);
    }
    void clearHover()
    {
        if (hoverRow < 0) return;
        if (auto* component = getComponentForRowNumber (hoverRow))
            component->setMouseCursor (juce::MouseCursor::NormalCursor);
        repaintRow (hoverRow);
        hoverRow = -1;
    }
    void mouseExit (const juce::MouseEvent&) override { clearHover(); }
    void mouseEnter (const juce::MouseEvent& event) override { mouseMove (event); }
    void mouseMove (const juce::MouseEvent& event) override
    {
        if (! isLink) return;
        const auto pos = event.getEventRelativeTo (this).getPosition();
        const auto index = getRowContainingPosition (pos.x, pos.y);
        if (index < 0 || event.eventComponent != getComponentForRowNumber (index)) return;
        const auto column = getHeader().getColumnIdAtX (event.x);
        const auto label = linkAt (index, column, event.position);
        if (event.mods.isAnyModifierKeyDown() || ! label)
        {
            clearHover();
            return;
        }
        hoverPoint = event.position;
        if (hoverRow == index && hoverColumn == column && hoverBounds == label->bounds) return;
        hoverBounds = label->bounds;
        clearHover();
        hoverRow = index;
        hoverColumn = column;
        event.eventComponent->setMouseCursor (juce::MouseCursor::PointingHandCursor);
        repaintRow (index);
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
        const auto cover = takeArtwork (cells.title);
        adapter.drawListBoxRow (g, *this, rowOffset + index, width, height, selected, item.title,
            item.location, item.detail, cells, false, false, true, item.location, item.album);
        if (! cover.isEmpty()) paintArtwork (g, index, cover);
        if (index == hoverRow && isLink (index, hoverColumn))
            if (const auto label = cellText (index, hoverColumn, item, hoverPoint))
            {
                const auto text = label->bounds;
                const auto thickness = juce::jlimit (0.f, 4.f, adapter.metricTokenFor (
                    *this, SkinRenderTarget::table, "metrics.online.linkThickness", 1.f));
                g.setColour (adapter.colourTokenFor (*this, SkinRenderTarget::table,
                                                     "colors.online.linkUnderline", label->style.colour));
                const auto bottom = static_cast<float> (juce::roundToInt (text.getBottom()));
                g.fillRect (text.getX(), bottom - thickness, text.getWidth(), thickness);
            }
    }
    void paintCell (juce::Graphics&, int, int, int, int, bool) override {}
    juce::String getCellTooltip (int index, int column) override
    {
        if (! row || ! juce::isPositiveAndBelow (index, getNumRows())) return {};
        const auto item = row (index);
        if (numberedRows && (column == 1 || column == 2 || column == 4))
            if (const auto label = cellText (index, column, item))
                if (juce::GlyphArrangement::getStringWidth (label->style.font, label->text) > label->style.bounds.getWidth())
                    return label->text.trim();
        return item.tooltip;
    }
    void selectedRowsChanged (int) override { if (selectionChanged) selectionChanged(); }
    void listWasScrolled() override { clearHover(); if (scrolled) scrolled(); }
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
                 && event.getNumberOfClicks() == 1)
        {
            if (const auto label = linkAt (rowNumber, column, event.position))
                followLink (rowNumber, column, label->credit, event.getScreenPosition());
        }
    }
    void cellDoubleClicked (int index, int column, const juce::MouseEvent& event) override
    {
        if (activate && ! event.mods.isPopupMenu() && ! event.mods.isAnyModifierKeyDown()
            && ! linkAt (index, column, event.position))
            activate (index);
    }
    JuceSkinAdapter& adapter;
    int hoverRow = -1, hoverColumn = 0;
    juce::Point<float> hoverPoint;
    juce::Rectangle<float> hoverBounds;
    bool numberedRows = false, albumTracks = false;
};
