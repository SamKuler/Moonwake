#pragma once

#include "AudioVisualiserComponent.h"
#include "AudioVisualiserToolbar.h"
#include "SkinScrollViewport.h"

class AudioVisualiserDashboard final : public juce::Component,
                                       private juce::ComponentListener,
                                       private juce::AsyncUpdater
{
public:
    AudioVisualiserDashboard (AudioVisualiserFeed&, JuceSkinAdapter&, AudioVisualiserToolbar* navigation = nullptr);
    ~AudioVisualiserDashboard() override;
    void setPanels (const std::vector<VisualiserPanelState>&);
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
    void lookAndFeelChanged() override { resized(); repaint(); }
    void visibilityChanged() override { triggerAsyncUpdate(); }
    void parentHierarchyChanged() override { triggerAsyncUpdate(); }
    bool keyPressed (const juce::KeyPress&) override;
    std::function<void (const std::vector<VisualiserPanelState>&)> onPanelsChanged;
    std::function<void (const VisualiserPanelState&)> onOpenWindow;

private:
    struct Tile;
    Tile* tileWithId (const juce::String&) const;
    void expandPanel (const juce::String&);
    void notify();
    void toggleFreezeAll();
    void clearAll();
    bool allFrozen() const;
    void componentMovedOrResized (juce::Component&, bool, bool) override;
    void handleAsyncUpdate() override { resized(); refreshVisibility(); }
    AudioVisualiserFeed& feed;
    JuceSkinAdapter& adapter;
    std::unique_ptr<AudioVisualiserToolbar> localTools;
    AudioVisualiserToolbar* navigationTools;
    SkinScrollViewport viewport { "Analysis panels" };
    juce::Component content;
    juce::TextButton emptyAdd { "Add panel" };
    std::vector<VisualiserPanelState> state;
    std::vector<std::unique_ptr<Tile>> tiles;
    juce::String expandedId;
    juce::Point<int> gridPosition;
    bool restoring = false, layingOut = false;
    UiContentTransition transition { *this, adapter, SkinRenderTarget::visualizer };
};
