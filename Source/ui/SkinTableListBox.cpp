#include "i18n/TranslationManager.h"
#include "SkinTableListBox.h"

#include "JuceSkinAdapter.h"

SkinTableListBox::SkinTableListBox()
{
    getHeader().setStretchToFitActive (true);
}

juce::String SkinTableListBox::getNameForRow (int row)
{
    return accessibleRowName ? accessibleRowName (row) : I18n::tr ("player.row") + juce::String (row + 1);
}

void SkinTableListBox::setPresentation (const juce::String& nextPresentation)
{
    if (nextPresentation != "table" && nextPresentation != "list")
    {
        resetPresentation();
        return;
    }
    if (presentation == nextPresentation)
    {
        resized();
        return;
    }

    auto& header = getHeader();
    if (! originalState)
        originalState = OriginalState { headerLayout(), header.getColumnName (2), editableWidths(),
                                        header.getColumnWidth (5), getRowHeight(), getHeaderHeight(),
                                        header.isStretchToFitActive() };
    rememberTableColumns();

    presentation = nextPresentation;
    header.setStretchToFitActive (false);
    activeColumns.reset();
    if (presentation == "list")
    {
        for (int index = 0; index < header.getNumColumns (false); ++index)
        {
            const auto id = header.getColumnIdOfIndex (index, false);
            header.setColumnVisible (id, id == 1 || id == 3);
        }
        header.moveColumn (1, 0);
        header.moveColumn (3, 1);
    }
    resized();
}

void SkinTableListBox::setMetadataHeading (const juce::String& combined)
{
    // A skin can restore the original columns long after a live language change.
    combinedHeading = combined;
    const bool split = activeColumns ? *activeColumns != Columns::combined : getHeader().isColumnVisible (4);
    getHeader().setColumnName (2, split ? I18n::tr ("player.artist") : combinedHeading);
}

void SkinTableListBox::resetPresentation()
{
    if (! originalState) return;
    rememberTableColumns();
    presentation.clear();
    activeColumns.reset();
    auto& header = getHeader();
    header.setStretchToFitActive (false);
    setRowHeight (originalState->rowHeight);
    setHeaderHeight (originalState->headerHeight);
    restoreHeaderLayout (originalState->columns);
    if (combinedHeading.isEmpty()) header.setColumnName (2, originalState->metadataHeading);
    else setMetadataHeading (combinedHeading);
    header.setStretchToFitActive (originalState->stretchToFit);
    setMinimumContentWidth (header.getTotalWidth());
    originalState.reset();
}

void SkinTableListBox::updateContent()
{
    juce::TableListBox::updateContent();
    if (! presentation.isEmpty()) resized();
}

void SkinTableListBox::resized()
{
    juce::TableListBox::resized();
    if (presentation.isEmpty()) return;
    if (const auto layout = resolvedRowLayout())
    {
        const auto rowHeight = juce::roundToInt (layout->rowHeight + layout->rowGap);
        const auto headerHeight = juce::roundToInt (layout->headerHeight);
        if (getRowHeight() != rowHeight) setRowHeight (rowHeight);
        if (getHeaderHeight() != headerHeight) setHeaderHeight (headerHeight);
    }
    layoutPresentationColumns();
}

std::optional<SkinResolvedRowLayout> SkinTableListBox::resolvedRowLayout() const
{
    if (getLocalBounds().isEmpty() || getVisibleContentWidth() <= 0) return std::nullopt;
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (adapter == nullptr) return std::nullopt;
    SkinRenderContext context;
    context.bounds = { 0, 0, static_cast<float> (getVisibleContentWidth()), static_cast<float> (getHeight()) };
    context.contentBounds = context.bounds;
    if (auto* model = getTableListBoxModel()) context.tableRowCount = model->getNumRows();
    context.tableColumnCount = getHeader().getNumColumns (true);
    context.extraLookup = [mode = presentation.isEmpty() ? juce::String ("table") : presentation]
        (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "table.presentation") return SkinExpressionValue (mode);
        return std::nullopt;
    };
    return adapter->rowLayoutFor (*this, SkinRenderTarget::table, std::move (context));
}

void SkinTableListBox::setOnlineTrackColumns (bool albumTracks)
{
    onlineColumns = albumTracks ? Columns::albumTracks : Columns::numbered;
    setPresentation ("table");
}

SkinTableListBox::EditableWidths SkinTableListBox::editableWidths() const
{
    const auto& header = getHeader();
    return { header.getColumnWidth (1), header.getColumnWidth (2), header.getColumnWidth (3),
             header.getColumnWidth (4) };
}

SkinTableListBox::HeaderLayout SkinTableListBox::headerLayout() const
{
    const auto& header = getHeader();
    HeaderLayout layout;
    for (int index = 0; index < header.getNumColumns (false); ++index)
    {
        const auto id = header.getColumnIdOfIndex (index, false);
        layout.push_back ({ id, header.getColumnWidth (id), header.isColumnVisible (id) });
    }
    return layout;
}

void SkinTableListBox::restoreHeaderLayout (const HeaderLayout& layout)
{
    // JUCE's serialized header also restores sorting, which can reorder a saved playlist.
    // moveColumn uses visible indices, so restore the full order before hiding columns.
    auto& header = getHeader();
    for (const auto& column : layout)
        header.setColumnVisible (column.id, true);
    int index = 0;
    for (const auto& column : layout)
    {
        header.moveColumn (column.id, index++);
        header.setColumnWidth (column.id, column.width);
    }
    for (const auto& column : layout)
        header.setColumnVisible (column.id, column.visible);
}

void SkinTableListBox::rememberTableColumns (std::optional<Columns> next)
{
    if (! activeColumns) return;
    auto& state = tableStates[*activeColumns];
    if (activeColumns != next) state.header = headerLayout();
    const auto widths = editableWidths();
    if (widths != appliedWidths) state.userWidths = widths;
}

void SkinTableListBox::layoutPresentationColumns()
{
    if (presentation.isEmpty() || getLocalBounds().isEmpty()) return;
    auto& header = getHeader();
    const auto width = getVisibleContentWidth();
    if (width <= 0) return;
    auto layout = resolvedRowLayout();
    if (presentation == "list")
    {
        if (layout)
            for (const auto& [id, slot] : { std::pair { 1, "cell.title" },
                                           std::pair { 3, "cell.duration" } })
                if (const auto found = layout->slots.find (slot); found != layout->slots.end())
                    header.setColumnWidth (id, juce::roundToInt (found->second.getWidth()));
        setMinimumContentWidth (header.getTotalWidth());
        return;
    }

    const bool separate = header.getIndexOfColumnId (4, false) >= 0 && layout
        && layout->slots.contains ("cell.artist") && layout->slots.contains ("cell.album");
    const auto columns = onlineColumns.value_or (! separate ? Columns::combined
        : header.getIndexOfColumnId (5, false) >= 0 && layout->slots.contains ("cell.index")
            ? Columns::numbered : Columns::split);
    const bool split = columns != Columns::combined;
    const bool numbered = columns == Columns::numbered || columns == Columns::albumTracks;
    const bool hasAlbum = split && columns != Columns::albumTracks;
    rememberTableColumns (columns);
    auto& state = tableStates[columns];
    if (activeColumns != columns)
    {
        activeColumns = columns;
        if (! state.header.empty())
            restoreHeaderLayout (state.header);
        else
        {
            header.setColumnVisible (1, true);
            header.setColumnVisible (2, true);
            header.setColumnVisible (3, true);
            header.setColumnVisible (4, hasAlbum);
            header.setColumnVisible (5, numbered);
            if (numbered) header.moveColumn (5, 0);
            header.moveColumn (1, numbered ? 1 : 0);
            header.moveColumn (2, numbered ? 2 : 1);
            if (hasAlbum) header.moveColumn (4, numbered ? 3 : 2);
        }
        const auto& heading = combinedHeading.isEmpty() ? originalState->metadataHeading : combinedHeading;
        header.setColumnName (2, split ? I18n::tr ("player.artist") : heading);
        layout = resolvedRowLayout();
    }

    // Preserve ratios at the point of the last user edit across repeated resizes and column changes.
    const auto slotWidth = [&] (const char* slot, int fallback)
    {
        if (layout)
            if (const auto found = layout->slots.find (slot); found != layout->slots.end())
                return juce::roundToInt (found->second.getWidth());
        return fallback;
    };
    auto [title, metadata, duration, album] = state.userWidths.value_or (originalState->widths);
    if (! state.userWidths)
    {
        title = slotWidth ("cell.title", title);
        metadata = slotWidth (split ? "cell.artist" : "cell.location", metadata);
        duration = slotWidth ("cell.duration", duration);
        album = slotWidth ("cell.album", album);
        if (split && ! numbered) title += slotWidth ("cell.index", 0);
    }
    header.setColumnWidth (3, duration);
    if (numbered) header.setColumnWidth (5, slotWidth ("cell.index", originalState->indexWidth));
    int remaining = width;
    for (const int id : { 3, 5 })
        if (header.isColumnVisible (id)) remaining -= header.getColumnWidth (id);
    const std::array flexible { std::pair { 1, title }, std::pair { 2, metadata }, std::pair { 4, album } };
    int total = 0;
    for (const auto& [id, weight] : flexible)
        if (header.isColumnVisible (id)) total += weight;
    for (const auto& [id, weight] : flexible)
    {
        if (! header.isColumnVisible (id)) continue;
        const auto desired = total > 0 ? juce::roundToInt (static_cast<double> (remaining) * weight / total) : 0;
        header.setColumnWidth (id, desired);
        remaining -= header.getColumnWidth (id);
        total -= weight;
    }
    // JUCE applies each native column minimum. Give any excess back from the other flexible columns.
    for (const auto& [id, weight] : flexible)
        if (header.isColumnVisible (id) && header.getTotalWidth() > width)
            header.setColumnWidth (id, header.getColumnWidth (id) - (header.getTotalWidth() - width));

    appliedWidths = editableWidths();
    setMinimumContentWidth (header.getTotalWidth());
}

void SkinTableListBox::paint (juce::Graphics& graphics)
{
    juce::TableListBox::paint (graphics);
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
        adapter->drawListBoxBackground (
            graphics, *this, getNumRows(), getHeader().getNumColumns (true));
}

JuceSkinAdapter::ListBoxRowGeometry SkinTableListBox::listGeometry (const SkinResolvedRowLayout& layout)
{
    const auto slot = [&] (const char* name)
    {
        const auto found = layout.slots.find (name);
        return found != layout.slots.end() ? found->second : juce::Rectangle<float>{};
    };
    return { slot ("cell.title"), slot ("cell.location"), slot ("cell.duration") };
}

JuceSkinAdapter::ListBoxRowGeometry SkinTableListBox::rowGeometry (int rowHeight) const
{
    const auto layout = presentation.isEmpty() ? std::nullopt : resolvedRowLayout();
    if (presentation == "list" && layout) return listGeometry (*layout);
    const auto cell = [&] (int columnId, const char* slot)
    {
        const auto& header = getHeader();
        const auto index = header.getIndexOfColumnId (columnId, true);
        if (index < 0) return juce::Rectangle<float> {};
        auto frame = header.getColumnPosition (index).withY (0).withHeight (rowHeight).toFloat();
        if (layout)
        {
            frame.setHeight (juce::jmin (frame.getHeight(), layout->rowHeight));
            if (const auto found = layout->slots.find (slot); found != layout->slots.end())
                frame = frame.getIntersection (found->second.withX (frame.getX()).withWidth (frame.getWidth()));
        }
        return frame;
    };
    if (activeColumns && *activeColumns != Columns::combined)
        return { cell (1, "cell.title"), {}, cell (3, "cell.duration"),
                 cell (2, "cell.artist"), cell (4, "cell.album"), cell (5, "cell.index") };
    return { cell (1, "cell.title"), cell (2, "cell.location"), cell (3, "cell.duration") };
}
