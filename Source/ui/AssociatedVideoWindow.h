#pragma once
#include "app/VideoAssociations.h"
#include <juce_gui_basics/juce_gui_basics.h>

class SkinTokenStore;

class AssociatedVideoWindow final : public juce::DocumentWindow
{
public:
    AssociatedVideoWindow();
    ~AssociatedVideoWindow() override;
    void applySkin (const SkinTokenStore*, bool dark);
    juce::BorderSize<int> getContentComponentBorder() const override;
    void update (const juce::String& trackKey, const std::optional<VideoAssociation>&,
                 double originalSeconds, bool playing, double songDurationSeconds,
                 double playbackRate = 1.0, int selectedAudioStream = -1);
    void show (bool takeFocus = true);
    void hide();
    void toggleFullScreen();
    std::function<void (juce::String)> onError;
private:
    struct Surface;
    std::unique_ptr<Surface> surface;
    juce::String key;
    std::optional<VideoAssociation> linked;
    int contentInset = 0;
    int audioStream = -1;
    double position = 0, duration = 0, rate = 1;
    bool running = false;
    void refreshTitle();
    void refresh();
    void closeButtonPressed() override { hide(); }
    void minimisationStateChanged (bool) override { refresh(); }
    bool keyPressed (const juce::KeyPress&) override;
};
