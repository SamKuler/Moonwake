#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class SettingsTaskButtons
{
public:
    std::function<void()> onPhaseChanged;
    [[nodiscard]] bool isActive() const noexcept { return active; }

    void update (bool running, juce::Button& start, bool canStart, juce::Button& cancel, bool canCancel)
    {
        const bool changed = active != running;
        auto& outgoing = running ? start : cancel;
        auto& incoming = running ? cancel : start;
        const bool transferFocus = changed && outgoing.hasKeyboardFocus (false);
        active = running;
        start.setEnabled (canStart);
        cancel.setEnabled (canCancel);
        if (changed && onPhaseChanged) onPhaseChanged();
        if (transferFocus && incoming.isShowing() && incoming.isEnabled()) incoming.grabKeyboardFocus();
    }

private:
    bool active = false;
};
