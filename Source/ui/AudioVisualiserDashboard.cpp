#include "AudioVisualiserDashboard.h"
#include <numeric>

namespace
{
constexpr auto target = SkinRenderTarget::visualizer;
}

struct AudioVisualiserDashboard::Tile
{
    Tile (const VisualiserPanelState& initial, AudioVisualiserFeed& source, JuceSkinAdapter& skin)
        : id (initial.id), display (source), view (display, skin, initial.plot)
    {
        display.setOptions (initial.options);
        view.setComponentID (id);
    }
    juce::String id;
    AudioVisualiserDisplay display;
    AudioVisualiserComponent view;
};

AudioVisualiserDashboard::AudioVisualiserDashboard (AudioVisualiserFeed& source, JuceSkinAdapter& skin,
                                                    AudioVisualiserToolbar* navigation)
    : feed (source), adapter (skin), navigationTools (navigation)
{
    setName ("Output visualizer");
    setFocusContainerType (FocusContainerType::focusContainer);
    content.setFocusContainerType (FocusContainerType::focusContainer);
    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    content.addComponentListener (this);
    addChildComponent (emptyAdd);
    emptyAdd.setTitle ("Add analysis panel");
    emptyAdd.setTooltip ("Choose a chart to add to this page");
    emptyAdd.onClick = [this] { if (auto* tools = toolbar()) tools->showAddPanelMenu (&emptyAdd); };
    localTools = std::make_unique<AudioVisualiserToolbar> (feed, adapter, this, true);
    addAndMakeVisible (*localTools);
    localTools->setExplicitFocusOrder (1);
    viewport.setExplicitFocusOrder (2);
    emptyAdd.setExplicitFocusOrder (2);
    for (auto* tools : { localTools.get(), navigationTools })
        if (tools) tools->setPanelActions ([this] (auto plot) { addPanel (plot); },
            [this] { toggleFreezeAll(); }, [this] { clearAll(); }, [this] { return allFrozen(); });
}

AudioVisualiserDashboard::~AudioVisualiserDashboard()
{
    cancelPendingUpdate();
    content.removeComponentListener (this);
    for (auto* tools : { localTools.get(), navigationTools })
        if (tools) tools->setPanelActions ({}, {}, {}, {});
    tiles.clear();
    viewport.setViewedComponent (nullptr, false);
}

void AudioVisualiserDashboard::setEditingEnabled (bool enabled)
{
    setEnabled (enabled);
    for (auto* tools : { localTools.get(), navigationTools })
        if (tools) tools->setEnabled (enabled);
}

AudioVisualiserToolbar* AudioVisualiserDashboard::toolbar()
{
    return navigationTools && getProperties()[JuceSkinAdapter::presentationProperty].toString() == "plotsOnly"
        ? navigationTools : localTools.get();
}

void AudioVisualiserDashboard::setWindowAction (const juce::String& title, const juce::String& tooltip,
                                                const juce::String& icon, std::function<void()> action)
{
    for (auto* tools : { localTools.get(), navigationTools })
        if (tools) tools->setWindowAction (title, tooltip, icon, action);
}

AudioVisualiserDashboard::Tile* AudioVisualiserDashboard::tileWithId (const juce::String& id) const
{
    for (const auto& tile : tiles) if (tile->id == id) return tile.get();
    return nullptr;
}

void AudioVisualiserDashboard::setPanels (const std::vector<VisualiserPanelState>& next)
{
    const juce::ScopedValueSetter<bool> guard (restoring, true);
    auto previous = std::move (tiles);
    state = next;
    std::erase_if (previous, [&] (const auto& tile)
    {
        return std::none_of (state.begin(), state.end(), [&] (const auto& panel) { return panel.id == tile->id; });
    });
    for (const auto& panel : state)
    {
        const auto found = std::find_if (previous.begin(), previous.end(), [&] (const auto& tile) { return tile && tile->id == panel.id; });
        auto tile = found != previous.end() ? std::move (*found) : std::make_unique<Tile> (panel, feed, adapter);
        tile->view.setPlot (panel.plot);
        tile->display.setOptions (panel.options);
        const auto id = panel.id;
        tile->display.onOptionsChanged = [this, id] (const VisualiserOptions& options)
        {
            for (auto& entry : state) if (entry.id == id) { entry.options = options; break; }
            notify();
        };
        tile->view.onPlotChanged = [this, id] (VisualiserPlot plot)
        {
            for (auto& entry : state) if (entry.id == id) { entry.plot = plot; break; }
            resized();
            notify();
        };
        tile->view.onExpand = [this, id] { expandPanel (id); };
        tile->view.onDuplicate = [this, id] { duplicatePanel (id); };
        tile->view.onRemove = [this, id] { removePanel (id); };
        tile->view.onOpenWindow = [this, id]
        {
            for (const auto& entry : state)
                if (entry.id == id && onOpenWindow) { onOpenWindow (entry); break; }
        };
        tile->view.onReadoutLayoutChanged = [this] { triggerAsyncUpdate(); };
        content.addAndMakeVisible (tile->view);
        tile->view.setExplicitFocusOrder (static_cast<int> (tiles.size()) + 1);
        tiles.push_back (std::move (tile));
    }
    previous.clear();
    if (! tileWithId (expandedId)) expandedId.clear();
    resized();
}

void AudioVisualiserDashboard::notify()
{
    if (restoring) return;
    if (onPanelsChanged) onPanelsChanged (state);
    for (auto* tools : { localTools.get(), navigationTools }) if (tools) tools->refresh();
}

void AudioVisualiserDashboard::addPanel (VisualiserPlot plot)
{
    if (! isEnabled()) return;
    auto next = state;
    next.push_back (makeVisualiserPanel (plot));
    transition.replace (viewport.getBounds(), [this, &next]
    {
        expandedId.clear();
        setPanels (next);
        if (! tiles.empty()) viewport.setViewPosition (0, tiles.back()->view.getY());
    });
    notify();
}

void AudioVisualiserDashboard::duplicatePanel (const juce::String& id)
{
    if (! isEnabled()) return;
    const auto found = std::find_if (state.begin(), state.end(), [&] (const auto& panel) { return panel.id == id; });
    if (found == state.end()) return;
    auto next = state;
    const auto index = static_cast<size_t> (found - state.begin());
    next.insert (next.begin() + static_cast<std::ptrdiff_t> (index + 1), makeVisualiserPanel (found->plot, found->options));
    transition.replace (viewport.getBounds(), [this, &next, index]
    {
        expandedId.clear();
        setPanels (next);
        viewport.setViewPosition (0, tiles[index + 1]->view.getY());
    });
    notify();
}

void AudioVisualiserDashboard::removePanel (const juce::String& id)
{
    if (! isEnabled()) return;
    auto next = state;
    if (! std::erase_if (next, [&] (const auto& panel) { return panel.id == id; })) return;
    transition.replace (viewport.getBounds(), [this, &next] { setPanels (next); });
    notify();
}

void AudioVisualiserDashboard::expandPanel (const juce::String& id)
{
    if (! isEnabled()) return;
    if (! tileWithId (id)) return;
    if (expandedId == id) { restoreGrid(); return; }
    gridPosition = viewport.getViewPosition();
    transition.replace (viewport.getBounds(), [this, id]
    {
        expandedId = id;
        viewport.setViewPosition (0, 0);
        resized();
    });
}

bool AudioVisualiserDashboard::restoreGrid()
{
    if (! isEnabled() || expandedId.isEmpty()) return false;
    transition.replace (viewport.getBounds(), [this]
    {
        expandedId.clear();
        resized();
        viewport.setViewPosition (gridPosition);
    });
    return true;
}

bool AudioVisualiserDashboard::keyPressed (const juce::KeyPress& key)
{
    return key == juce::KeyPress::escapeKey && restoreGrid();
}

bool AudioVisualiserDashboard::allFrozen() const
{
    return ! tiles.empty() && std::all_of (tiles.begin(), tiles.end(), [] (const auto& tile) { return tile->display.isFrozen(); });
}

void AudioVisualiserDashboard::toggleFreezeAll()
{
    feed.poll();
    const bool freeze = ! allFrozen();
    for (const auto& tile : tiles) tile->display.setFrozen (freeze);
    for (auto* tools : { localTools.get(), navigationTools }) if (tools) tools->refresh();
}

void AudioVisualiserDashboard::clearAll()
{
    feed.poll();
    for (const auto& tile : tiles) tile->display.clear();
}

void AudioVisualiserDashboard::refreshVisibility()
{
    for (const auto& tile : tiles) tile->view.refreshVisibility();
}

void AudioVisualiserDashboard::componentMovedOrResized (juce::Component&, bool moved, bool)
{
    if (moved && ! layingOut) refreshVisibility();
}

void AudioVisualiserDashboard::resized()
{
    if (layingOut) return;
    const juce::ScopedValueSetter<bool> guard (layingOut, true);
    const auto style = adapter.controlStyleFor (*this, target);
    const int gap = juce::roundToInt (style ? style->itemGap.value_or (8) : 8);
    auto area = getLocalBounds();
    auto* tools = toolbar();
    localTools->setVisible (tools == localTools.get());
    if (localTools->isVisible())
    {
        localTools->setBounds (area.removeFromTop (32));
        localTools->resized();
        area.removeFromTop (gap);
    }
    if (tools) tools->refresh();
    viewport.setBounds (area);
    emptyAdd.setVisible (tiles.empty());
    adapter.applySlotStyle (emptyAdd, *this, target, "plot.focus");
    emptyAdd.setBounds (area.withSizeKeepingCentre (std::min (180, area.getWidth()), 32));
    // Reserve the scrollbar gutter before measuring columns so scrolling keeps chart widths stable.
    const int width = std::max (0, area.getWidth() - viewport.getScrollBarThickness());
    std::vector<Tile*> shown;
    std::vector<juce::Point<int>> minimums;
    for (const auto& tile : tiles)
    {
        tile->view.getProperties().set (JuceSkinAdapter::styleProperty, getProperties()[JuceSkinAdapter::styleProperty]);
        const bool show = expandedId.isEmpty() || tile->id == expandedId;
        tile->view.setVisible (show);
        tile->view.setExpanded (! expandedId.isEmpty());
        tile->view.resized();
        if (show) { shown.push_back (tile.get()); minimums.push_back (tile->view.minimumPlotSize()); }
    }
    if (shown.empty())
    {
        content.setSize (width, area.getHeight());
        refreshVisibility();
        return;
    }
    int columns = 1;
    std::vector<int> columnWidths (1);
    double bestScore = std::numeric_limits<double>::infinity();
    const auto narrowest = std::min_element (minimums.begin(), minimums.end(), [] (auto a, auto b) { return a.x < b.x; })->x;
    const int candidates = std::min (static_cast<int> (shown.size()), std::max (1, (width + gap) / (narrowest + gap)));
    for (int candidate = 1; candidate <= candidates; ++candidate)
    {
        std::vector<int> widths (static_cast<size_t> (candidate));
        for (size_t i = 0; i < shown.size(); ++i) widths[i % widths.size()] = std::max (widths[i % widths.size()], minimums[i].x);
        const int needed = std::accumulate (widths.begin(), widths.end(), gap * (candidate - 1));
        if (candidate > 1 && needed > width) continue;
        const int candidateRows = (static_cast<int> (shown.size()) + candidate - 1) / candidate;
        std::vector<int> heights (static_cast<size_t> (candidateRows));
        for (size_t i = 0; i < shown.size(); ++i)
            heights[i / static_cast<size_t> (candidate)] = std::max (heights[i / static_cast<size_t> (candidate)], minimums[i].y);
        const int requiredHeight = std::accumulate (heights.begin(), heights.end(), gap * (candidateRows - 1));
        const double cellWidth = static_cast<double> (std::max (width, needed) - gap * (candidate - 1)) / candidate;
        const double cellHeight = static_cast<double> (std::max (area.getHeight(), requiredHeight) - gap * (candidateRows - 1)) / candidateRows;
        // Wide plots preserve useful time/frequency resolution; scrolling starts at the measured minima.
        const double overflow = static_cast<double> (std::max (0, requiredHeight - area.getHeight())) / std::max (1, area.getHeight());
        const double score = std::abs (std::log (cellWidth / (1.6 * cellHeight))) + 2.0 * overflow;
        if (score >= bestScore) continue;
        bestScore = score;
        columns = candidate;
        columnWidths = std::move (widths);
    }
    const int rows = (static_cast<int> (shown.size()) + columns - 1) / columns;
    std::vector<int> rowHeights (static_cast<size_t> (rows));
    for (size_t i = 0; i < shown.size(); ++i) rowHeights[i / static_cast<size_t> (columns)] = std::max (rowHeights[i / static_cast<size_t> (columns)], minimums[i].y);
    const int minimumHeight = std::accumulate (rowHeights.begin(), rowHeights.end(), gap * (rows - 1));
    const int height = std::max (minimumHeight, area.getHeight());
    const int minimumWidth = std::accumulate (columnWidths.begin(), columnWidths.end(), gap * (columns - 1));
    const int canvasWidth = std::max (width, minimumWidth);
    viewport.setScrollBarsShown (true, canvasWidth > width);
    content.setSize (canvasWidth, height);
    int y = 0;
    for (int row = 0; row < rows; ++row)
    {
        const int first = row * columns;
        const int count = std::min (columns, static_cast<int> (shown.size()) - first);
        const int rowHeight = rowHeights[static_cast<size_t> (row)] + (height - minimumHeight) / rows;
        auto widths = columnWidths;
        if (count < columns)
        {
            widths.clear();
            for (int i = 0; i < count; ++i) widths.push_back (minimums[static_cast<size_t> (first + i)].x);
        }
        const int requiredWidth = std::accumulate (widths.begin(), widths.end(), gap * (count - 1));
        juce::Grid grid;
        grid.columnGap = juce::Grid::Px (gap);
        grid.templateRows.add (juce::Grid::TrackInfo (juce::Grid::Fr (1)));
        for (int i = 0; i < count; ++i)
        {
            const auto extra = (canvasWidth - requiredWidth) / count + (i < (canvasWidth - requiredWidth) % count ? 1 : 0);
            grid.templateColumns.add (juce::Grid::TrackInfo (juce::Grid::Px (widths[static_cast<size_t> (i)] + extra)));
            grid.items.add (juce::GridItem (shown[static_cast<size_t> (first + i)]->view));
        }
        grid.performLayout ({ 0, y, canvasWidth, rowHeight });
        y += rowHeight + gap;
    }
    refreshVisibility();
}
