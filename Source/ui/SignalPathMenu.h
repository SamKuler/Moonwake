#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace SignalPath
{
struct Report;

class Link final : public juce::Label
{
public:
    Link();
    std::function<void (juce::Component&)> onOpen;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void paint (juce::Graphics&) override;
    juce::String getTooltip() override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
};

enum Action { audioSettings = 1, studio };
[[nodiscard]] juce::PopupMenu menu (juce::Component& anchor, Report, juce::PopupMenu resets = {});
}
