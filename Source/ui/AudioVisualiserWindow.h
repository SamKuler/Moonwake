#pragma once

#include "AudioVisualiserComponent.h"
#include "AppTooltipWindow.h"
#include "SkinInputScope.h"
#include "skin/SkinManager.h"
#include "skin/SkinLayoutEngine.h"

class AudioVisualiserWindow final : public juce::DocumentWindow
{
public:
    AudioVisualiserWindow (VisualiserWindowState, AudioVisualiserFeed&, SkinRenderer&);
    ~AudioVisualiserWindow() override;
    void closeButtonPressed() override;
    bool keyPressed (const juce::KeyPress&) override;
    void refreshVisibility();
    void applySkin (std::shared_ptr<SkinSession>, SkinLayoutState);
    void paint (juce::Graphics&) override;
    void resized() override;
    void moved() override;
    void minimisationStateChanged (bool) override { refreshVisibility(); }
    void show (const VisualiserWindowPlacement& = {});
    void togglePin();
    void setPlot (VisualiserPlot);
    void setOptions (const VisualiserOptions& options) { display.setOptions (options); }
    void setFrozen (bool frozen) { display.setFrozen (frozen); }
    void copyPresentationFrom (const AudioVisualiserDisplay& source) { display.copyPresentationFrom (source); }
    bool isFrozen() const { return display.isFrozen(); }
    const VisualiserWindowState& state() const { return saved; }
    std::function<void (const VisualiserWindowState&)> onStateChanged;
    std::function<void()> onClosed;

private:
    juce::BorderSize<int> getContentComponentBorder() const override;
    int contentInset = 12;
    VisualiserWindowState saved;
    AudioVisualiserDisplay display;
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
    SkinInputScope inputScope { *this, false };
};

class AudioVisualiserWindows final : private juce::AsyncUpdater
{
public:
    AudioVisualiserWindows (AudioVisualiserFeed& f, SkinRenderer& r) : feed (f), renderer (r) {}
    ~AudioVisualiserWindows() override;
    void requestOpen (VisualiserPlot, std::optional<VisualiserOptions> = std::nullopt);
    void setOpenAction (std::function<void (VisualiserPlot, std::optional<VisualiserOptions>)>);
    void setRecords (std::vector<VisualiserWindowState>);
    const std::vector<VisualiserWindowState>& records() const { return saved; }
    AudioVisualiserWindow& open (const VisualiserWindowState&, std::shared_ptr<SkinSession>, SkinLayoutState);
    bool openDetached (const VisualiserPanelState&, const AudioVisualiserDisplay&, juce::Point<int>,
                       std::shared_ptr<SkinSession>, SkinLayoutState);
    bool isOpen (const juce::String& id) const;
    void forget (const juce::String& id);
    void applySkin (std::shared_ptr<SkinSession>, SkinLayoutState);
    void refreshVisibility();
    void closeAll();
    std::function<void (const std::vector<VisualiserWindowState>&)> onRecordsChanged;
private:
    void updateRecord (const VisualiserWindowState&);
    void handleAsyncUpdate() override;
    AudioVisualiserFeed& feed;
    SkinRenderer& renderer;
    std::function<void (VisualiserPlot, std::optional<VisualiserOptions>)> openAfterRestore;
    std::vector<std::pair<VisualiserPlot, std::optional<VisualiserOptions>>> pending;
    std::vector<VisualiserWindowState> saved;
    std::map<juce::String, std::unique_ptr<AudioVisualiserWindow>> windows;
    juce::StringArray closing;
};
