#include "AudioVisualiserDashboard.h"
#include "i18n/TranslationManager.h"
#include "PointerTooltipClient.h"
#include "SourcePanelActions.h"
#include "VisualiserSkin.h"
#include <numeric>
#include <cmath>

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

struct AudioVisualiserDashboard::Divider final : juce::StretchableLayoutResizerBar,
                                                 PointerTooltipClient
{
    Divider (AudioVisualiserDashboard& dashboard, bool vertical)
        : StretchableLayoutResizerBar (&manager, 1, vertical), owner (dashboard), isVertical (vertical)
    {
        I18n::bind (*this, [this]
        {
            setTitle (isVertical ? I18n::tr ("studio.resizePanelColumns") : I18n::tr ("studio.resizePanelRows"));
            setTooltip (I18n::tr ("studio.dragToResizePanelsArrowKeysAdjust"));
        });
        setWantsKeyboardFocus (true);
    }
    juce::Rectangle<int> tooltipArea() const override { return getLocalArea (&owner, owner.getLocalBounds()); }
    bool hitTest (int x, int y) override
    {
        // The extended resize target shares the panel edges with title drags and actions.
        const auto point = getPosition().translated (x, y);
        for (const auto& tile : owner.tiles)
            if (tile->view.isVisible() && tile->view.plotHeader().contains (point - tile->view.getPosition()))
                return false;
        return true;
    }
    void hasBeenMoved() override
    {
        if (! isEnabled()) return;
        const int available = manager.getItemCurrentAbsoluteSize (0) + manager.getItemCurrentAbsoluteSize (2);
        if (available > 0)
        {
            owner.resizeSplit (path, static_cast<double> (manager.getItemCurrentAbsoluteSize (0)) / available);
            if (auto* handler = getAccessibilityHandler()) handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
        }
    }
    void mouseDown (const juce::MouseEvent& event) override
    {
        if (isEnabled()) StretchableLayoutResizerBar::mouseDown (event);
    }
    void mouseDrag (const juce::MouseEvent& event) override
    {
        if (isEnabled()) StretchableLayoutResizerBar::mouseDrag (event);
    }
    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (isEnabled()) owner.resizeSplit (path, 0.5);
    }
    bool keyPressed (const juce::KeyPress& key) override
    {
        if (! isEnabled()) return false;
        const int backward = isVertical ? juce::KeyPress::leftKey : juce::KeyPress::upKey;
        const int forward = isVertical ? juce::KeyPress::rightKey : juce::KeyPress::downKey;
        if (key.getKeyCode() != backward && key.getKeyCode() != forward) return false;
        manager.setItemPosition (1, manager.getItemCurrentPosition (1) + (key.getKeyCode() == forward ? 8 : -8));
        hasBeenMoved();
        return true;
    }
    void focusGained (juce::Component::FocusChangeType) override { repaint(); }
    void focusLost (juce::Component::FocusChangeType) override { repaint(); }
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void paint (juce::Graphics& graphics) override
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().withSizeKeepingCentre (
            isVertical ? owner.dividerWidth : getWidth(), isVertical ? getHeight() : owner.dividerWidth).toFloat();
        context.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (*this);
        context.state.hover = isMouseOver();
        context.state.dragging = isMouseButtonDown() || owner.draggedId.isNotEmpty();
        context.state.enabled = isEnabled();
        if (! context.state.enabled || (! context.state.focused && ! context.state.hover && ! context.state.dragging)) return;
        if (owner.adapter.hasSlotStyle (owner, target, "panel.insertion"))
            owner.adapter.drawCustomSlot (graphics, owner, target, "panel.insertion", SkinRenderTarget::surface, context);
        else
        {
            const auto text = owner.adapter.slotTextStyleFor (owner, target, "plot.title", context);
            graphics.setColour (text ? text->colour : getLookAndFeel().findColour (juce::TextButton::textColourOffId));
            graphics.fillRect (context.bounds);
        }
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        struct Value final : juce::AccessibilityRangedNumericValueInterface
        {
            explicit Value (Divider& item) : divider (item) {}
            bool isReadOnly() const override { return ! divider.isEnabled(); }
            double getCurrentValue() const override { return divider.manager.getItemCurrentAbsoluteSize (0); }
            AccessibleValueRange getRange() const override
            {
                double firstMin = 0, secondMin = 0, maximum = 0, preferred = 0;
                divider.manager.getItemLayout (0, firstMin, maximum, preferred);
                divider.manager.getItemLayout (2, secondMin, maximum, preferred);
                const double available = divider.manager.getItemCurrentAbsoluteSize (0) + divider.manager.getItemCurrentAbsoluteSize (2);
                return available - secondMin > firstMin ? AccessibleValueRange { { firstMin, available - secondMin }, 8.0 }
                                                        : AccessibleValueRange {};
            }
            void setValue (double value) override
            {
                if (isReadOnly() || ! std::isfinite (value)) return;
                const auto total = divider.manager.getItemCurrentAbsoluteSize (0) + divider.manager.getItemCurrentAbsoluteSize (2);
                divider.manager.setItemPosition (1, juce::roundToInt (std::clamp (value, 0.0, static_cast<double> (total))));
                divider.hasBeenMoved();
            }
            Divider& divider;
        };
        return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::slider,
            juce::AccessibilityActions {}, juce::AccessibilityHandler::Interfaces { std::make_unique<Value> (*this) });
    }
    juce::StretchableLayoutManager manager;
    AudioVisualiserDashboard& owner;
    const bool isVertical;
    std::vector<int> path;
};

AudioVisualiserDashboard::AudioVisualiserDashboard (AudioVisualiserFeed& source, JuceSkinAdapter& skin,
                                                    AudioVisualiserToolbar* navigation)
    : feed (source), adapter (skin), navigationTools (navigation)
{
    setRepaintsOnMouseActivity (true);
    setFocusContainerType (FocusContainerType::focusContainer);
    content.setFocusContainerType (FocusContainerType::focusContainer);
    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    content.addComponentListener (this);
    addChildComponent (emptyAdd);
    I18n::bind (*this, [this]
    {
        emptyAdd.setButtonText (I18n::tr ("studio.addPanel"));
        viewport.setName (I18n::tr ("studio.analysisPanels"));
        setName (I18n::tr ("studio.audioVisualizer"));
        emptyAdd.setTitle (I18n::tr ("studio.addAnalysisPanel"));
        emptyAdd.setTooltip (I18n::tr ("studio.chooseAChartToAddToThis"));
    });
    emptyAdd.onClick = [this] { if (auto* tools = toolbar()) tools->showAddPanelMenu (&emptyAdd); };
    localTools = std::make_unique<AudioVisualiserToolbar> (feed, adapter, this, true);
    addAndMakeVisible (*localTools);
    localTools->setExplicitFocusOrder (1);
    viewport.setExplicitFocusOrder (2);
    emptyAdd.setExplicitFocusOrder (2);
    for (auto* tools : { localTools.get(), navigationTools })
        if (tools)
        {
            tools->onPageTap = [this] (VisualiserTap tap) { setPageTap (tap); };
            tools->setPanelActions ([this] (auto plot) { addPanel (plot); },
                [this] { toggleFreezeAll(); }, [this] { clearAll(); }, [this] { return allFrozen(); });
        }
}

AudioVisualiserDashboard::~AudioVisualiserDashboard()
{
    stopTimer();
    cancelPendingUpdate();
    content.removeComponentListener (this);
    if (navigationTools) navigationTools->detachDashboard();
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
        if (tools)
        {
            tools->setWindowAction (title, tooltip, icon, action);
            tools->setWindowCreationAction (onOpenWindow ? std::function<void (VisualiserPlot)> ([this] (auto plot)
                { if (onOpenWindow) onOpenWindow (makeVisualiserPanel (plot)); }) : nullptr);
        }
}

AudioVisualiserDashboard::Tile* AudioVisualiserDashboard::tileWithId (const juce::String& id) const
{
    for (const auto& tile : tiles) if (tile->id == id) return tile.get();
    return nullptr;
}

void AudioVisualiserDashboard::setPanels (const std::vector<VisualiserPanelState>& next,
                                           std::optional<VisualiserLayoutNode> nextLayout)
{
    const juce::ScopedValueSetter<bool> guard (restoring, true);
    auto previous = std::move (tiles);
    state = next;
    juce::StringArray ids;
    for (const auto& panel : state) ids.add (panel.id);
    splitLayout = reconcileVisualiserLayout (std::move (nextLayout), ids);
    dividers.clear();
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
        tile->view.onPanelDrag = [this, id] (const juce::MouseEvent& event) { beginPanelDrag (id, event); };
        tile->view.onPanelDragEnd = [this] (const juce::MouseEvent& event) { endPanelPointerDrag (event); };
        content.addAndMakeVisible (tile->view);
        tile->view.setExplicitFocusOrder (static_cast<int> (tiles.size()) + 1);
        tiles.push_back (std::move (tile));
    }
    previous.clear();
    for (auto* tools : { localTools.get(), navigationTools }) if (tools) tools->setPageTap (pageTap());
    if (! tileWithId (expandedId)) expandedId.clear();
    resized();
    triggerAsyncUpdate();
}

void AudioVisualiserDashboard::notify()
{
    if (restoring) return;
    if (onPanelsChanged) onPanelsChanged (state);
    for (auto* tools : { localTools.get(), navigationTools }) if (tools) tools->setPageTap (pageTap());
}

void AudioVisualiserDashboard::beginPanelDrag (const juce::String& id, const juce::MouseEvent& event)
{
    if (! isEnabled() || isDragAndDropActive()) return;
    auto* tile = tileWithId (id);
    if (! tile) return;
    transition.finish();
    draggedId = id;
    dragHost = getTopLevelComponent();
    dragInput = event.source;
    releasedOutside.reset();
    const auto image = tile->view.createPanelDragImage (juce::Desktop::getInstance().getDisplays().displays);
    startDragging (id, &tile->view, image, true, nullptr, &event.source);
    startTimerHz (30);
    repaint();
}

bool AudioVisualiserDashboard::isInterestedInDragSource (const SourceDetails& details)
{
    const auto* tile = tileWithId (details.description.toString());
    return isEnabled() && tile && details.sourceComponent == &tile->view && draggedId == tile->id;
}

void AudioVisualiserDashboard::updateDropPosition (juce::Point<int> screenPoint)
{
    dropTarget.reset();
    insertionBounds = {};
    const auto local = getLocalPoint (nullptr, screenPoint);
    if (! viewport.getBounds().contains (local) || ! expandedId.isEmpty()) { repaint(); return; }
    const auto inViewport = viewport.getLocalPoint (this, local);
    viewport.autoScroll (inViewport.x, inViewport.y, 24, 16);
    const auto point = content.getLocalPoint (nullptr, screenPoint);
    const auto canvas = content.getLocalBounds();
    const auto choose = [&] (const juce::String& id, juce::Rectangle<int> bounds, VisualiserDockEdge edge)
    {
        dropTarget = DropTarget { id, edge };
        switch (edge)
        {
            case VisualiserDockEdge::left: bounds = bounds.removeFromLeft (bounds.getWidth() / 2); break;
            case VisualiserDockEdge::right: bounds = bounds.removeFromRight (bounds.getWidth() / 2); break;
            case VisualiserDockEdge::top: bounds = bounds.removeFromTop (bounds.getHeight() / 2); break;
            case VisualiserDockEdge::bottom: bounds = bounds.removeFromBottom (bounds.getHeight() / 2); break;
        }
        insertionBounds = getLocalArea (&content, bounds).getIntersection (viewport.getBounds());
    };
    // The canvas edge docks alongside the whole workspace; inner edges split one panel.
    constexpr int outerEdge = 8;
    if (point.x < outerEdge) choose ({}, canvas, VisualiserDockEdge::left);
    else if (point.x >= canvas.getRight() - outerEdge) choose ({}, canvas, VisualiserDockEdge::right);
    else if (point.y < outerEdge) choose ({}, canvas, VisualiserDockEdge::top);
    else if (point.y >= canvas.getBottom() - outerEdge) choose ({}, canvas, VisualiserDockEdge::bottom);
    else
        for (const auto& tile : tiles)
        {
            const auto bounds = tile->view.getBounds();
            if (tile->id == draggedId || ! bounds.contains (point)) continue;
            const double x = static_cast<double> (point.x - bounds.getX()) / bounds.getWidth();
            const double y = static_cast<double> (point.y - bounds.getY()) / bounds.getHeight();
            const auto edge = std::min (x, 1.0 - x) < std::min (y, 1.0 - y)
                ? (x < 0.5 ? VisualiserDockEdge::left : VisualiserDockEdge::right)
                : (y < 0.5 ? VisualiserDockEdge::top : VisualiserDockEdge::bottom);
            choose (tile->id, bounds, edge);
            break;
        }
    repaint();
}

void AudioVisualiserDashboard::itemDragMove (const SourceDetails& details)
{
    updateDropPosition (localPointToGlobal (details.localPosition));
}

void AudioVisualiserDashboard::itemDragExit (const SourceDetails&)
{
    dropTarget.reset();
    insertionBounds = {};
    repaint();
}

void AudioVisualiserDashboard::itemDropped (const SourceDetails& details)
{
    if (! isInterestedInDragSource (details)) return;
    updateDropPosition (localPointToGlobal (details.localPosition));
    releasedOutside.reset();
    if (dropTarget) dockPanel (draggedId);
}

void AudioVisualiserDashboard::dockPanel (const juce::String& id)
{
    auto nextLayout = splitLayout ? splitLayout : std::optional<VisualiserLayoutNode> (captureGrid());
    if (! dockVisualiserLayoutPanel (nextLayout, id, dropTarget->panelId, dropTarget->edge)) return;
    std::vector<VisualiserPanelState> next;
    for (const auto& panelId : visualiserLayoutPanels (*nextLayout))
        for (const auto& panel : state) if (panel.id == panelId) { next.push_back (panel); break; }
    setPanels (next, std::move (nextLayout));
    notify();
}

void AudioVisualiserDashboard::endPanelPointerDrag (const juce::MouseEvent& event)
{
    if (draggedId.isEmpty() || ! isDragAndDropActive() || ! dragHost) return;
    if (! dragHost->getScreenBounds().contains (event.getScreenPosition()))
        releasedOutside = event.getScreenPosition();
}

void AudioVisualiserDashboard::dragOperationEnded (const SourceDetails&)
{
    stopTimer();
    const auto id = std::exchange (draggedId, {});
    const auto position = std::exchange (releasedOutside, std::nullopt);
    dragHost = nullptr;
    dragInput.reset();
    dropTarget.reset();
    insertionBounds = {};
    repaint();
    if (position && id.isNotEmpty())
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<AudioVisualiserDashboard> (this), id, position]
        {
            if (safe && safe->isEnabled()) safe->detachPanel (id, *position);
        });
}

void AudioVisualiserDashboard::detachPanel (const juce::String& id, juce::Point<int> position)
{
    const auto found = std::find_if (state.begin(), state.end(), [&] (const auto& item) { return item.id == id; });
    auto* tile = tileWithId (id);
    if (found == state.end() || ! tile || ! onDetachPanel) return;
    const auto panel = *found;
    if (onDetachPanel (panel, tile->display, position)) removePanel (id);
}

void AudioVisualiserDashboard::timerCallback()
{
    if (dragInput && isDragAndDropActive()) updateDropPosition (dragInput->getScreenPosition().roundToInt());
}

void AudioVisualiserDashboard::paint (juce::Graphics& graphics)
{
    SkinRenderContext context;
    context.state.dragging = draggedId.isNotEmpty();
    adapter.drawCustomComponent (graphics, *this, target, context);
}

void AudioVisualiserDashboard::paintOverChildren (juce::Graphics& graphics)
{
    if (insertionBounds.isEmpty()) return;
    SkinRenderContext context;
    context.bounds = context.contentBounds = insertionBounds.toFloat();
    context.state.dragging = true;
    graphics.beginTransparencyLayer (insertionOpacity);
    if (adapter.hasSlotStyle (*this, target, "panel.insertion"))
        adapter.drawCustomSlot (graphics, *this, target, "panel.insertion", SkinRenderTarget::surface, context);
    else
    {
        const auto text = adapter.slotTextStyleFor (*this, target, "plot.title", context);
        graphics.setColour (text ? text->colour : getLookAndFeel().findColour (juce::TextButton::textColourOffId));
        graphics.fillRect (insertionBounds);
    }
    graphics.endTransparencyLayer();
}

void AudioVisualiserDashboard::addPanel (VisualiserPlot plot)
{
    if (! isEnabled()) return;
    auto next = state;
    next.push_back (makeVisualiserPanel (plot));
    next.back().options.tap = pageTap().value_or (VisualiserTap::output);
    transition.replace (viewport.getBounds(), [this, &next]
    {
        expandedId.clear();
        setPanels (next, splitLayout);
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
    auto nextLayout = splitLayout;
    if (nextLayout)
    {
        juce::StringArray ids;
        for (const auto& panel : next) ids.add (panel.id);
        nextLayout = reconcileVisualiserLayout (std::move (nextLayout), ids);
        dockVisualiserLayoutPanel (nextLayout, next[index + 1].id, id, VisualiserDockEdge::right);
    }
    transition.replace (viewport.getBounds(), [this, &next, &nextLayout, index]
    {
        expandedId.clear();
        setPanels (next, nextLayout);
        viewport.setViewPosition (0, tiles[index + 1]->view.getY());
    });
    notify();
}

void AudioVisualiserDashboard::removePanel (const juce::String& id)
{
    if (! isEnabled()) return;
    auto next = state;
    if (! std::erase_if (next, [&] (const auto& panel) { return panel.id == id; })) return;
    transition.replace (viewport.getBounds(), [this, &next] { setPanels (next, splitLayout); });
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

std::optional<VisualiserTap> AudioVisualiserDashboard::pageTap() const
{
    if (tiles.empty()) return VisualiserTap::output;
    const auto first = tiles.front()->display.tap();
    for (const auto& tile : tiles)
        if (tile->display.tap() != first) return std::nullopt;
    return first;
}

void AudioVisualiserDashboard::setPageTap (VisualiserTap next)
{
    if (tiles.empty() || pageTap() == next || ! isEnabled()) return;
    {
        const juce::ScopedValueSetter<bool> guard (restoring, true);
        for (auto& tile : tiles) tile->display.selectTap (next);
    }
    notify();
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
    auto* peer = getPeer();
    const bool recording = peer && peer->isShowing() && ! peer->isMinimised();
    for (const auto& tile : tiles)
        tile->display.setBackgroundRecording (recording);
    refreshPlotVisibility();
}

void AudioVisualiserDashboard::refreshPlotVisibility()
{
    for (const auto& tile : tiles) tile->view.refreshVisibility();
}

void AudioVisualiserDashboard::componentMovedOrResized (juce::Component&, bool moved, bool)
{
    if (moved && ! layingOut) refreshPlotVisibility();
}

void AudioVisualiserDashboard::resized()
{
    if (layingOut) return;
    const juce::ScopedValueSetter<bool> guard (layingOut, true);
    const auto style = adapter.controlStyleFor (*this, target);
    const VisualiserSkin skin (adapter, *this);
    dividerWidth = skin.pixels ("dividerWidth", 2, 1, 8);
    dividerHitWidth = skin.pixels ("dividerHitWidth", 8, 8, 24);
    insertionOpacity = skin.metric ("insertionOpacity", 0.25f);
    const int gap = juce::roundToInt (style ? style->itemGap.value_or (8) : 8);
    auto area = getLocalBounds();
    auto* tools = toolbar();
    localTools->setVisible (tools == localTools.get());
    if (localTools->isVisible())
    {
        localTools->setBounds (area.removeFromTop (skin.pixels ("toolbarHeight", 32, 32, 72)));
        localTools->resized();
        area.removeFromTop (gap);
    }
    if (tools) tools->refresh();
    viewport.setBounds (area);
    emptyAdd.setVisible (tiles.empty());
    if (emptyAdd.isVisible())
    {
        adapter.applySlotStyle (emptyAdd, *this, target, "panel.emptyAction", "plot.focus");
        const int height = skin.pixels ("emptyActionHeight", 32, 32, 72);
        const int preferred = std::max (skin.pixels ("emptyActionWidth", 180, 32, 480),
                                        sourceActionWidth (adapter, emptyAdd, height));
        emptyAdd.setBounds (area.withSizeKeepingCentre (std::min (preferred, area.getWidth()), height));
    }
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
    const auto hideUnusedDividers = [&] (size_t first)
    {
        for (; first < dividers.size(); ++first) dividers[first]->setVisible (false);
    };
    if (shown.empty())
    {
        hideUnusedDividers (0);
        content.setSize (width, area.getHeight());
        refreshPlotVisibility();
        return;
    }
    if (splitLayout && expandedId.isEmpty())
    {
        const auto minimum = minimumLayoutSize (*splitLayout, gap);
        const int canvasWidth = std::max (width, minimum.x);
        const bool horizontalScroll = canvasWidth > width;
        const int height = std::max (minimum.y, area.getHeight() - (horizontalScroll ? viewport.getScrollBarThickness() : 0));
        viewport.setScrollBarsShown (true, horizontalScroll);
        content.setSize (canvasWidth, height);
        size_t dividerIndex = 0;
        layoutSplit (*splitLayout, content.getLocalBounds(), gap, {}, dividerIndex);
        hideUnusedDividers (dividerIndex);
        refreshPlotVisibility();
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
    if (expandedId.isEmpty())
    {
        size_t dividerIndex = 0;
        layoutSplit (captureGrid(), content.getLocalBounds(), gap, {}, dividerIndex);
        hideUnusedDividers (dividerIndex);
    }
    else hideUnusedDividers (0);
    refreshPlotVisibility();
}

VisualiserLayoutNode AudioVisualiserDashboard::captureGrid() const
{
    struct Region { VisualiserLayoutNode node; juce::Rectangle<int> bounds; };
    const auto join = [] (std::vector<Region> regions, VisualiserSplitAxis axis)
    {
        auto result = std::move (regions.back());
        for (int i = static_cast<int> (regions.size()) - 2; i >= 0; --i)
        {
            auto& first = regions[static_cast<size_t> (i)];
            const bool horizontal = axis == VisualiserSplitAxis::horizontal;
            const int firstSize = horizontal ? first.bounds.getWidth() : first.bounds.getHeight();
            const int secondSize = horizontal ? result.bounds.getWidth() : result.bounds.getHeight();
            const auto ratio = static_cast<double> (firstSize) / std::max (1, firstSize + secondSize);
            result = { VisualiserLayoutNode::split (axis, std::move (first.node), std::move (result.node), ratio),
                       first.bounds.getUnion (result.bounds) };
        }
        return result;
    };
    std::vector<Region> rows, row;
    for (const auto& tile : tiles)
    {
        if (! row.empty() && row.back().bounds.getY() != tile->view.getY())
        {
            rows.push_back (join (std::move (row), VisualiserSplitAxis::horizontal));
            row.clear();
        }
        row.push_back ({ VisualiserLayoutNode { tile->id }, tile->view.getBounds() });
    }
    if (! row.empty()) rows.push_back (join (std::move (row), VisualiserSplitAxis::horizontal));
    return rows.empty() ? VisualiserLayoutNode {} : join (std::move (rows), VisualiserSplitAxis::vertical).node;
}

juce::Point<int> AudioVisualiserDashboard::minimumLayoutSize (const VisualiserLayoutNode& node, int gap) const
{
    if (node.isLeaf()) return tileWithId (node.panelId)->view.minimumPlotSize();
    const auto first = minimumLayoutSize (node.children[0], gap);
    const auto second = minimumLayoutSize (node.children[1], gap);
    return node.axis == VisualiserSplitAxis::horizontal
        ? juce::Point<int> { first.x + gap + second.x, std::max (first.y, second.y) }
        : juce::Point<int> { std::max (first.x, second.x), first.y + gap + second.y };
}

void AudioVisualiserDashboard::layoutSplit (const VisualiserLayoutNode& node, juce::Rectangle<int> bounds,
                                             int gap, std::vector<int> path, size_t& dividerIndex)
{
    if (node.isLeaf())
    {
        tileWithId (node.panelId)->view.setBounds (bounds);
        return;
    }
    const bool horizontal = node.axis == VisualiserSplitAxis::horizontal;
    if (dividerIndex == dividers.size()) dividers.push_back (std::make_unique<Divider> (*this, horizontal));
    auto& item = dividers[dividerIndex++];
    if (item->isVertical != horizontal) item = std::make_unique<Divider> (*this, horizontal);
    auto& divider = *item;
    divider.path = path;
    juce::String componentId ("visualizer.split");
    for (const auto step : path) componentId += "." + juce::String (step);
    divider.setComponentID (componentId);
    content.addAndMakeVisible (divider);
    divider.setExplicitFocusOrder (static_cast<int> (tiles.size() + dividerIndex));
    const auto firstMinimum = minimumLayoutSize (node.children[0], gap);
    const auto secondMinimum = minimumLayoutSize (node.children[1], gap);
    const int available = (horizontal ? bounds.getWidth() : bounds.getHeight()) - gap;
    const int firstMin = horizontal ? firstMinimum.x : firstMinimum.y;
    const int secondMin = horizontal ? secondMinimum.x : secondMinimum.y;
    const int preferred = std::clamp (juce::roundToInt (node.ratio * available), firstMin, available - secondMin);
    // JUCE reserves at least one pixel per item. Centre the full handle over the
    // requested gap so even touching panels keep their exact sizes and ratio.
    const int hitWidth = std::max (dividerHitWidth, gap);
    const auto resizeArea = bounds.withSizeKeepingCentre (
        horizontal ? available + hitWidth : bounds.getWidth(),
        horizontal ? bounds.getHeight() : available + hitWidth);
    divider.manager.setItemLayout (0, firstMin, -1, preferred);
    divider.manager.setItemLayout (1, hitWidth, hitWidth, hitWidth);
    divider.manager.setItemLayout (2, secondMin, -1, available - preferred);
    juce::Component* components[] { nullptr, &divider, nullptr };
    divider.manager.layOutComponents (components, 3, resizeArea.getX(), resizeArea.getY(),
                                     resizeArea.getWidth(), resizeArea.getHeight(), ! horizontal, true);
    auto firstBounds = horizontal ? bounds.removeFromLeft (divider.manager.getItemCurrentAbsoluteSize (0))
                                  : bounds.removeFromTop (divider.manager.getItemCurrentAbsoluteSize (0));
    if (horizontal) bounds.removeFromLeft (gap);
    else bounds.removeFromTop (gap);
    path.push_back (0);
    layoutSplit (node.children[0], firstBounds, gap, path, dividerIndex);
    path.back() = 1;
    layoutSplit (node.children[1], bounds, gap, std::move (path), dividerIndex);
    divider.toFront (false);
}

void AudioVisualiserDashboard::resizeSplit (const std::vector<int>& path, double ratio)
{
    if (! isEnabled()) return;
    if (! splitLayout) splitLayout = captureGrid();
    auto* node = &*splitLayout;
    for (const auto step : path) node = &node->children[static_cast<size_t> (step)];
    node->ratio = ratio;
    resized();
    notify();
}
