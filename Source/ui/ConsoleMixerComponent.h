#pragma once

#include "app/PlayerController.h"
#include "OutputStageComponent.h"
#include "SkinScrollViewport.h"
#include "skin/SkinTokenStore.h"

class ConsoleStripComponent;
class SpeakerRoomComponent;

class ConsoleMixerComponent final : public juce::Component
{
  public:
    explicit ConsoleMixerComponent (PlayerController&);
    ~ConsoleMixerComponent () override;
    void refresh (OutputLayout, double sampleRate);
    void refreshMeters ();
    void refreshSourceEffects();
    std::function<void (SourceEffects)> onSourceEffectsChange;
    bool showingSource() const noexcept;
    [[nodiscard]] ObjectAudio::Scene objectScene() const { return controller.getObjectScene(); }
    void resized () override;
    void paint (juce::Graphics&) override;
    void showAddMenu (juce::Component&);
    void showRacksMenu (juce::Component&);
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
    juce::TextButton sourceView { "Source" }, inputView { "Input" }, spatialView { "Spatial" }, outputView { "Output" };
    juce::Label outputCaption;
    SkinScrollViewport viewport { "Console channels" };
    juce::Component bank;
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
