#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
void applyNativeWindowAppearance (juce::ResizableWindow&, bool dark);
bool applyIntegratedWindowTitle (juce::ResizableWindow&, bool integrated);
int nativeWindowControlsRight (juce::ResizableWindow&);
void dragNativeWindow (juce::ResizableWindow&);
