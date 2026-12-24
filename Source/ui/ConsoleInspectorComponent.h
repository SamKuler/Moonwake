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
    void setOpensOnLeft (bool);
    void showEqualizer();
    void showPreamp();
    void showInserts();
    void revealInsert (int slotId);
    void editInsert (int slotId);
    [[nodiscard]] bool isEditingInsert (const ConsoleChannelId&, int slotId) const;
    void resized() override;
    void lookAndFeelChanged() override;
    void paint (juce::Graphics&) override;
    std::function<void (const ConsoleChannelId&, int slotId)> onOpenInsert;
    std::function<void (const ConsoleChannelId&, int slotId)> onReplaceInsert;
    std::function<std::unique_ptr<juce::Component> (const ConsoleChannelId&, int slotId)> onCreateInsertEditor;
    std::function<void (const ConsoleChannelId&)> onAddInsert;
    std::function<void()> onOpenEffects, onExpansionChanged, onInsertSelectionChanged;
    std::function<void (const juce::String&)> onError;
private:
    struct Controls;
    std::unique_ptr<Controls> controls;
};
