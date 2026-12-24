#pragma once

#include "audio/ConsoleState.h"
#include <juce_gui_basics/juce_gui_basics.h>

class ConsoleInspectorComponent;
class PlayerController;

std::unique_ptr<juce::Component> makeConsoleInsertParameters (PlayerController&, ConsoleInspectorComponent&,
                                                              const ConsoleChannelId&, int slotId);
