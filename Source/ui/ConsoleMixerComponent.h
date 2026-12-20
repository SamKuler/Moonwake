#pragma once

#include "app/PlayerController.h"
#include "OutputStageComponent.h"
#include "SkinScrollViewport.h"
#include "skin/SkinTokenStore.h"

class ConsoleStripComponent;
class SpeakerRoomComponent;
namespace SignalPath { struct Overview; }

class ConsoleMixerComponent final : public juce::Component
{
  public:
    explicit ConsoleMixerComponent (PlayerController&);
    ~ConsoleMixerComponent () override;
    void refresh (OutputLayout, double sampleRate);
    void refreshMeters ();
    void refreshSourceEffects();
    void setSourceArtwork (const juce::String& title, const juce::Image&);
    enum class VideoAction { associate, show, hide, fullScreen, earlier, later, reset, remove };
    struct SourceVideo
    {
        juce::String key, name;
        double offsetSeconds = 0;
        bool embedded = false, visible = false, fullScreen = false;
        bool operator== (const SourceVideo& other) const noexcept
        {
            return key == other.key && name == other.name && juce::exactlyEqual (offsetSeconds, other.offsetSeconds)
                && embedded == other.embedded && visible == other.visible && fullScreen == other.fullScreen;
        }
    };
    std::function<SourceVideo()> sourceVideo;
    std::function<void (const juce::String&, VideoAction)> onVideoAction;
    void updateSignalPath (const SignalPath::Overview&);
    const SignalPath::Overview* visibleSignalPath() const noexcept;
    std::function<void()> onDevice, onOpenCalibration;
    std::function<void (MonitorMode)> onChooseMonitor;
    std::function<void (juce::Component&)> onSignalPath;
    std::function<void (SourceEffects)> onSourceEffectsChange;
    PlayerController& player() noexcept { return controller; }
    bool showingSource() const noexcept;
    bool showingMixer() const noexcept;
    void setViewBar (juce::Component&);
    bool hasViewBar() const noexcept { return viewBar != nullptr; }
    [[nodiscard]] ObjectAudio::Scene objectScene() const { return controller.getObjectScene(); }
    [[nodiscard]] double playbackSeconds() const { return controller.spatialPositionSeconds(); }
    [[nodiscard]] bool isLiveInputSelected() const { return controller.isLiveInputSelected(); }
    void resized () override;
    void paint (juce::Graphics&) override;
    void showAddMenu (juce::Component&);
    void showRacksMenu (juce::Component&);
    juce::PopupMenu audioTrackMenu();
    juce::PopupMenu channelResetMenu (const ConsoleChannelId&);
    void setDetailedRacks (bool);
    OutputStageComponent& masterMeter ()
    {
        return masterVu;
    }
    void attachRoom (SpeakerRoomComponent&);
    std::function<void()> onViewChanged;
    std::function<void (const ConsoleChannelId&, bool expandEq)> onSelect;
    std::function<void (const ConsoleChannelId&, int slotId)> onOpenInsert;
    std::function<void (const ConsoleChannelId&, int replaceSlot)> onAddInsert;
    std::function<void (const juce::String&)> onError;
    std::function<void ()> onChanged;

  private:
    friend class ConsoleStripComponent;
    class Route;
    class InputBank;
    class SourcePanel;
    enum class Bank { source, input, output };
    Bank bankView = Bank::output;
    void changed (juce::Result);
    void showBank (Bank);
    void updateView();
    void refreshInputs();
    void revealSelection();
    void refreshMasterView();
    ConsoleChannelId lastSelection;
    juce::Colour ink (const char* token, juce::Colour fallback) const;
    PlayerController& controller;
    OutputLayout layout = OutputLayout::stereo;
    bool detailedRacks = false;
    double rate = 48000;
    juce::TextButton sourceView { "Source" }, inputView { "Input" }, spatialView { "Spatial" }, outputView { "Mixer" };
    juce::Component* viewBar = nullptr;
    juce::Label outputCaption;
    SkinScrollViewport viewport { "Console channels" };
    juce::Component bank;
    std::unique_ptr<Route> route;
    std::unique_ptr<InputBank> inputs;
    std::unique_ptr<SourcePanel> sourcePanel;
    std::vector<std::unique_ptr<ConsoleStripComponent>> strips;
    std::unique_ptr<ConsoleStripComponent> master;
    OutputStageComponent masterVu;
    juce::TextButton speakerMap { "Map" }, speakerGroups { "Bars" };
    SpeakerRoomComponent* room = nullptr;
    bool grouped = false;
    friend class SpeakerRoomComponent;
};
