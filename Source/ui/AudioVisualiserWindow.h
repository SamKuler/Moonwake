#pragma once

#include "AudioVisualiserComponent.h"
#include "AppTooltipWindow.h"
#include "skin/SkinManager.h"
#include "skin/SkinLayoutEngine.h"

class AudioVisualiserWindow final : public juce::DocumentWindow
{
public:
    AudioVisualiserWindow (VisualiserPlot, AudioVisualiserDisplay&, SkinRenderer&);
    ~AudioVisualiserWindow() override;
    void closeButtonPressed() override;
    bool keyPressed (const juce::KeyPress&) override;
    void refreshVisibility();
    void applySkin (std::shared_ptr<SkinSession>, SkinLayoutState);
    void resized() override;
    void moved() override;
    void minimisationStateChanged (bool) override { refreshVisibility(); }
    void show (const VisualiserWindowPlacement& = {});
    void togglePin();
    std::function<void (const VisualiserWindowPlacement&)> onPlacementChanged;

private:
    juce::BorderSize<int> getContentComponentBorder() const override;
    static constexpr int contentInset = 12;
    const VisualiserPlot plot;
    std::shared_ptr<SkinSession> session;
    std::map<juce::String, juce::String> ancillary;
    SkinLayoutState layoutState;
    float resolvedScale = 1.f;
    bool restoring = true;
    void resolveSkin();
    void updateResizeLimits();
    void savePlacement();
    JuceSkinAdapter adapter;
    AudioVisualiserComponent panel;
    AppTooltipWindow tooltip { *this };
};

class AudioVisualiserWindows
{
public:
    AudioVisualiserWindows (AudioVisualiserDisplay& d, SkinRenderer& r) : display (d), renderer (r) {}
    void requestOpen (VisualiserPlot);
    void setOpenAction (std::function<void (VisualiserPlot)>);
    AudioVisualiserWindow& open (VisualiserPlot, const VisualiserWindowPlacement&, std::shared_ptr<SkinSession>, SkinLayoutState);
    bool isOpen (VisualiserPlot) const;
    void applySkin (std::shared_ptr<SkinSession>, SkinLayoutState);
    void refreshVisibility();
    void closeAll();
    std::function<void (VisualiserPlot, const VisualiserWindowPlacement&)> onPlacementChanged;
private:
    AudioVisualiserDisplay& display;
    SkinRenderer& renderer;
    std::function<void (VisualiserPlot)> openAfterRestore;
    std::array<bool, visualiserPlots.size()> pending {};
    std::array<std::unique_ptr<AudioVisualiserWindow>, visualiserPlots.size()> windows;
};
