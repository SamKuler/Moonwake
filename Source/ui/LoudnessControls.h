#pragma once

#include "ui/settings/SettingsTaskButtons.h"

#include "app/PlayerController.h"
#include "skin/SkinComponentBindings.h"
#include <juce_gui_basics/juce_gui_basics.h>

// Components expose behaviour and accessible text. Skin layouts own presentation.
class LoudnessControls final
{
public:
    SettingsTaskButtons taskButtons;
    explicit LoudnessControls (PlayerController&);
    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void refresh (bool ready = true);
private:
    void applySettings();
    void refreshComparisonText (bool systemPlayback);
    LoudnessComparisonStatus comparison;
    PlayerController& controller;
    juce::Label heading, modeLabel, targetLabel, analysisStatus, comparisonStatus;
    juce::ComboBox mode, target;
    juce::ToggleButton preventClipping;
    juce::TextButton analyse, cancel;
    juce::TextButton original, processed;
    juce::TextButton match, remeasure;
    bool refreshing = false;
};
