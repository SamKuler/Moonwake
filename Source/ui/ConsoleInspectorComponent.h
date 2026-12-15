#pragma once

#include "audio/ConsoleState.h"
#include <juce_gui_basics/juce_gui_basics.h>
class PlayerController;

class ConsoleInspectorComponent final : public juce::Component
{
public:
    explicit ConsoleInspectorComponent (PlayerController&);
    ~ConsoleInspectorComponent() override;
    void refresh();
    void showStrip();
    void resized() override;
    void lookAndFeelChanged() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    std::function<void (const ConsoleChannelId&, int slotId)> onOpenInsert;
    std::function<void (const ConsoleChannelId&)> onAddInsert;
    std::function<void()> onOpenEffects, onExpansionChanged;
    std::function<void (const juce::String&)> onError;
private:
    struct Controls;
    std::unique_ptr<Controls> controls;
};
