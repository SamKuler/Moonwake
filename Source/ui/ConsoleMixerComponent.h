#pragma once

#include "i18n/TranslationManager.h"
#include "app/PlayerController.h"
#include "OutputStageComponent.h"
#include "RackIconButton.h"
#include "SkinScrollViewport.h"
#include "skin/SkinTokenStore.h"

class ConsoleStripComponent;
class SpeakerRoomComponent;
namespace SignalPath { struct Overview; }

class ConsoleMixerComponent final : public juce::Component, private juce::ScrollBar::Listener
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
    void setViewBar (juce::Component&, std::initializer_list<juce::Component*> toolbar);
    void setContentTop (int);
    [[nodiscard]] ObjectAudio::Scene objectScene() const { return controller.getObjectScene(); }
    [[nodiscard]] double playbackSeconds() const { return controller.spatialPositionSeconds(); }
    [[nodiscard]] bool isLiveInputSelected() const { return controller.isLiveInputSelected(); }
    void resized () override;
    void paint (juce::Graphics&) override;
    void showAddMenu (juce::Component&);
    void showRacksMenu (juce::Component&);
    juce::PopupMenu audioTrackMenu();
    juce::PopupMenu channelResetMenu (const ConsoleChannelId&);
    void setMasterSpeakerView (OutputStageComponent::SpeakerView);
    void revealInsert (const ConsoleChannelId&, int slotId);
    void setMasterMeterMode (OutputStageComponent::MeterMode, bool showVu);
    void appendVuSettings (juce::PopupMenu&);
    void visibilityChanged() override;
    OutputStageComponent& masterMeter ()
    {
        return masterVu;
    }
    void attachRoom (SpeakerRoomComponent&);
    std::function<void()> onViewChanged;
    enum class Section { none, preamp, inserts, equalizer };
    std::function<void (const ConsoleChannelId&, Section)> onSelect;
    std::function<void (const ConsoleChannelId&, int slotId)> onOpenInsert;
    std::function<void (const ConsoleChannelId&, int slotId)> onFloatInsert;
    std::function<bool (const ConsoleChannelId&, int slotId)> isEditingInsert;
    std::function<void (const ConsoleChannelId&, int replaceSlot, juce::Component& anchor)> onChooseInsert;
    std::function<void (const juce::String&)> onError;
    std::function<void ()> onChanged;

  private:
    friend class ConsoleStripComponent;
    friend class ConsoleMixerTests;
    class Route;
    class InputBank;
    class SourcePanel;
    class ChannelJump;
    class StageButton : public juce::TextButton
    {
      public:
        using juce::TextButton::TextButton;
        void paintButton (juce::Graphics&, bool over, bool down) override;
        ConsoleMixerComponent* header = nullptr;
        juce::String shortened, stage;
    };
    enum class Bank { source, input, output };
    Bank bankView = Bank::output;
    void changed (juce::Result);
    void showBank (Bank);
    void openRoom (juce::Button&);
    void updateView();
    void refreshInputs();
    void revealSelection();
    void refreshMasterView();
    void scrollBarMoved (juce::ScrollBar*, double) override;
    void pageChannels (int direction);
    void updatePage();
    void setInsertTiles (bool);
    void layoutGutter();
    void layoutNavigation (juce::Rectangle<int>);
    juce::Rectangle<int> rowLabels, pageArea;
    int contentTop = 0;
    juce::String outputDestination;
    juce::TextButton previousPage, nextPage;
    juce::Label channelRange;
    RackIconButton insertNames { juce::String() }, insertIcons { juce::String() };
    std::vector<std::unique_ptr<ChannelJump>> jumps;
    bool insertTiles = false, narrowStrips = false;
    int stripWidth = 0, masterWidth = 0;
    int pageSize = 1;
    ConsoleChannelId lastSelection;
    juce::Colour ink (const char* token, juce::Colour fallback) const;
    PlayerController& controller;
    OutputLayout layout = OutputLayout::stereo;
    bool preampAdjusted = false, verticalMasterMeters = false, loudness = false, vu = false;
    double rate = 48000;
    juce::TextButton sourceView, inputView, spatialView, outputView;
    juce::Component* viewBar = nullptr;
    juce::Label outputCaption;
    SkinScrollViewport viewport { I18n::tr ("studio.consoleChannels") };
    juce::Component bank;
    std::unique_ptr<Route> route;
    std::unique_ptr<InputBank> inputs;
    std::unique_ptr<SourcePanel> sourcePanel;
    std::vector<std::unique_ptr<ConsoleStripComponent>> strips;
    std::unique_ptr<ConsoleStripComponent> master;
    OutputStageComponent masterVu;
    juce::TextButton speakerMap, speakerGroups;
    SpeakerRoomComponent* room = nullptr;
    bool grouped = false, showSpeakerMeters = false;
    friend class SpeakerRoomComponent;
};
