#pragma once
#include "AudioVisualiserFeed.h"
#include "app/VisualiserWindows.h"
#include "JuceSkinAdapter.h"

class AudioVisualiserToolbar final : public juce::Component, private AudioVisualiserFeed::Consumer
{
public:
    AudioVisualiserToolbar (AudioVisualiserFeed&, JuceSkinAdapter&, const juce::Component* styleOwner = nullptr,
                            bool allowTrack = false);
    ~AudioVisualiserToolbar() override;
    void refresh();
    void setPageTap (std::optional<VisualiserTap>);
    std::function<void (VisualiserTap)> onPageTap;
    void setPanelActions (std::function<void (VisualiserPlot)> add, std::function<void()> freezeAll,
                          std::function<void()> clearAll, std::function<bool()> allFrozen);
    void detachDashboard();
    void showAddPanelMenu (juce::Component* anchor = nullptr);
    void setWindowCreationAction (std::function<void (VisualiserPlot)>);
    void visibilityChanged() override { if (isShowing()) refresh(); }
    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override { resized(); }
    void setWindowAction (const juce::String&, const juce::String& tooltip, const juce::String& icon, std::function<void()>);
    void showWindowsMenu (std::function<void (VisualiserPlot)>, std::function<bool (VisualiserPlot)>);

private:
    void feedChanged() override { if (isShowing()) refresh(); }
    AudioVisualiserFeed& shared;
    JuceSkinAdapter& adapter;
    const juce::Component& owner;
    const bool allowTrack;
    juce::ToggleButton freeze { "Freeze" };
    juce::TextButton clear { "Clear" }, window { "Open window" }, addPanel { "Add panel" }, tapButton;
    std::function<void (VisualiserPlot)> add;
    std::function<void (VisualiserPlot)> createWindow;
    std::function<void()> freezeAll, clearAll;
    std::function<bool()> allFrozen;
    std::optional<VisualiserTap> pageTap = VisualiserTap::output;
    juce::Label trackLabel, status;
    juce::String windowIcon = "openWindow", rateText, fullStatus;
};
