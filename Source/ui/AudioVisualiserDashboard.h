#pragma once

#include "i18n/TranslationManager.h"
#include "AudioVisualiserComponent.h"
#include "AudioVisualiserToolbar.h"
#include "SkinScrollViewport.h"

class AudioVisualiserDashboard final : public juce::Component,
                                       public juce::DragAndDropContainer,
                                       public juce::DragAndDropTarget,
                                       private juce::ComponentListener,
                                       private juce::AsyncUpdater,
                                       private juce::Timer
{
public:
    AudioVisualiserDashboard (AudioVisualiserFeed&, JuceSkinAdapter&, AudioVisualiserToolbar* navigation = nullptr);
    ~AudioVisualiserDashboard() override;
    void setPanels (const std::vector<VisualiserPanelState>&, std::optional<VisualiserLayoutNode> = {});
    [[nodiscard]] const std::optional<VisualiserLayoutNode>& layout() const { return splitLayout; }
    void setEditingEnabled (bool);
    [[nodiscard]] const std::vector<VisualiserPanelState>& panels() const { return state; }
    void addPanel (VisualiserPlot);
    void removePanel (const juce::String&);
    void duplicatePanel (const juce::String&);
    bool restoreGrid();
    void refreshVisibility();
    AudioVisualiserToolbar* toolbar();
    void setWindowAction (const juce::String&, const juce::String& tooltip, const juce::String& icon, std::function<void()>);
    void resized() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void lookAndFeelChanged() override { resized(); repaint(); }
    void visibilityChanged() override { triggerAsyncUpdate(); }
    void parentHierarchyChanged() override { triggerAsyncUpdate(); }
    bool keyPressed (const juce::KeyPress&) override;
    std::function<void (const std::vector<VisualiserPanelState>&)> onPanelsChanged;
    std::function<void (const VisualiserPanelState&)> onOpenWindow;
    std::function<bool (const VisualiserPanelState&, const AudioVisualiserDisplay&, juce::Point<int>)> onDetachPanel;
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

private:
    struct Tile;
    struct Divider;
    Tile* tileWithId (const juce::String&) const;
    void expandPanel (const juce::String&);
    void notify();
    void refreshPlotVisibility();
    std::optional<VisualiserTap> pageTap() const;
    void setPageTap (VisualiserTap);
    void toggleFreezeAll();
    void clearAll();
    bool allFrozen() const;
    void componentMovedOrResized (juce::Component&, bool, bool) override;
    void handleAsyncUpdate() override { resized(); refreshVisibility(); }
    void beginPanelDrag (const juce::String&, const juce::MouseEvent&);
    void endPanelPointerDrag (const juce::MouseEvent&);
    void dragOperationEnded (const SourceDetails&) override;
    void timerCallback() override;
    void updateDropPosition (juce::Point<int>);
    void dockPanel (const juce::String&);
    VisualiserLayoutNode captureGrid() const;
    juce::Point<int> minimumLayoutSize (const VisualiserLayoutNode&, int gap) const;
    void layoutSplit (const VisualiserLayoutNode&, juce::Rectangle<int>, int gap,
                      std::vector<int> path, size_t& dividerIndex);
    void resizeSplit (const std::vector<int>& path, double ratio);
    void detachPanel (const juce::String&, juce::Point<int>);
    AudioVisualiserFeed& feed;
    JuceSkinAdapter& adapter;
    std::unique_ptr<AudioVisualiserToolbar> localTools;
    AudioVisualiserToolbar* navigationTools;
    SkinScrollViewport viewport { I18n::tr ("studio.analysisPanels") };
    juce::Component content;
    juce::TextButton emptyAdd;
    std::vector<VisualiserPanelState> state;
    std::vector<std::unique_ptr<Tile>> tiles;
    std::optional<VisualiserLayoutNode> splitLayout;
    std::vector<std::unique_ptr<Divider>> dividers;
    int dividerWidth = 2, dividerHitWidth = 8;
    float insertionOpacity = 0.25f;
    juce::String expandedId;
    juce::Point<int> gridPosition;
    bool restoring = false, layingOut = false;
    juce::String draggedId;
    juce::Component::SafePointer<juce::Component> dragHost;
    std::optional<juce::MouseInputSource> dragInput;
    std::optional<juce::Point<int>> releasedOutside;
    struct DropTarget
    {
        juce::String panelId;
        VisualiserDockEdge edge;
    };
    std::optional<DropTarget> dropTarget;
    juce::Rectangle<int> insertionBounds;
    UiContentTransition transition { *this, adapter, SkinRenderTarget::visualizer };
};
