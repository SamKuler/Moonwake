#pragma once

#include "JuceSkinAdapter.h"
#include "LyricsComponent.h"
#include "state/DesktopLyricsPreferences.h"

class DesktopLyricsWindow final : public juce::ResizableWindow
{
public:
    explicit DesktopLyricsWindow (JuceSkinAdapter&);
    ~DesktopLyricsWindow() override;
    void restore (DesktopLyricsPreferences);
    void applyPreferences (DesktopLyricsPreferences value) { restore (std::move (value)); changed(); }
    const DesktopLyricsPreferences& preferences() const { return prefs; }
    void setOpen (bool);
    void setLocked (bool);
    void setClickThrough (bool);
    void showOptions (juce::Component* anchor = nullptr);
    void project (std::shared_ptr<const LyricsDocument>, const juce::String& trackID,
                  double lyricTime, double endTime, juce::String title, juce::String detail);
    void refreshSkin();
    [[nodiscard]] std::optional<LyricsComponent::AppearanceMetrics> appearanceDefaults();
    juce::BorderSize<int> getContentComponentBorder() const override;
    void paint (juce::Graphics&) override;
    std::function<void()> onPreferencesChanged, onOpenSettings;

private:
    void userTriedToCloseWindow() override { setOpen (false); }
    void moved() override;
    void resized() override;
    void parentSizeChanged() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    int getDesktopWindowStyleFlags() const override;
    void fitToScreen();
    void recordPlacement();
    void applyAppearance();
    void applySkinSlots();
    void applyInteraction();
    void changed();

    JuceSkinAdapter& skin;
    DesktopLyricsPreferences prefs;
    LyricsComponent lyrics;
    int margin = 0;
    juce::ComponentDragger dragger;
    std::shared_ptr<const LyricsDocument> projectedDocument;
    juce::String projectedTrack;
    bool restoring = false;
};
