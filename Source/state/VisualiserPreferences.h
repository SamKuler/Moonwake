#pragma once
#include "app/VisualiserWindows.h"
#include <juce_data_structures/juce_data_structures.h>

juce::ValueTree storeVisualiserPreferences (const VisualiserOptions&);
VisualiserOptions readVisualiserPreferences (const juce::ValueTree&);

juce::ValueTree storeVisualiserWorkspace (const VisualiserWorkspaceState&);
VisualiserWorkspaceState readVisualiserWorkspace (const juce::ValueTree& appState);
