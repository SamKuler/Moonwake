#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
void applyNativeWindowAppearance (juce::ResizableWindow&, bool dark);
bool applyIntegratedWindowTitle (juce::ResizableWindow&, bool integrated);
int nativeWindowControlsRight (juce::ResizableWindow&);
void dragNativeWindow (juce::ResizableWindow&);

// Only the hit component can opt in. Toolbar buttons keep their own gestures.
namespace WindowDrag
{
inline const juce::Identifier areaProperty { "moonwakeWindowDragArea" };

inline void enableFor (juce::Component& area)
{
    area.getProperties().set (areaProperty, true);
}

inline bool canStart (const juce::Component& target, juce::ModifierKeys mods)
{
    return mods.isLeftButtonDown() && ! mods.isPopupMenu()
        && target.getProperties().contains (areaProperty)
        && target.findParentComponentOfClass<juce::Viewport>() == nullptr;
}
}
