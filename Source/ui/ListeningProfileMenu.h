#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class PlayerController;
class PresetControls;

namespace ListeningProfileMenu
{
[[nodiscard]] juce::String label (const PlayerController&);
std::function<void (int)> append (juce::PopupMenu&, juce::Component& anchor, PlayerController&,
                                  PresetControls& listening, PresetControls& effects);
void show (juce::Component& anchor, PlayerController&, PresetControls& listening, PresetControls& effects);
}
