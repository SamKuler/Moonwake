#pragma once
#include "app/VisualiserOptions.h"
#include <juce_data_structures/juce_data_structures.h>

juce::ValueTree storeVisualiserPreferences (const VisualiserOptions&);
VisualiserOptions readVisualiserPreferences (const juce::ValueTree&);
