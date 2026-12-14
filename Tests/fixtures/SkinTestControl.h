#pragma once

#include "skin/SkinComponentBindings.h"

inline std::unique_ptr<juce::Component> makeSkinTestControl (SkinComponentKind kind, double& progress)
{
    switch (kind)
    {
        case SkinComponentKind::label: return std::make_unique<juce::Label>();
        case SkinComponentKind::textButton: return std::make_unique<juce::TextButton>();
        case SkinComponentKind::toggleButton: return std::make_unique<juce::ToggleButton>();
        case SkinComponentKind::comboBox: return std::make_unique<juce::ComboBox>();
        case SkinComponentKind::textEditor: return std::make_unique<juce::TextEditor>();
        case SkinComponentKind::linearSlider:
        case SkinComponentKind::slider: return std::make_unique<juce::Slider>();
        case SkinComponentKind::progressBar: return std::make_unique<juce::ProgressBar> (progress);
        case SkinComponentKind::table: return std::make_unique<juce::TableListBox>();
        case SkinComponentKind::onlineCatalog:
        case SkinComponentKind::musicSources:
        case SkinComponentKind::visualizer:
        case SkinComponentKind::lyrics:
        case SkinComponentKind::artwork:
        case SkinComponentKind::effectChain:
        case SkinComponentKind::outputStage:
        case SkinComponentKind::surface:
        case SkinComponentKind::channelMixer:
        case SkinComponentKind::outputCalibration:
        case SkinComponentKind::channelMap:
        case SkinComponentKind::pluginList:
        case SkinComponentKind::skinList:
        case SkinComponentKind::directoryList:
        case SkinComponentKind::smartPlaylistEditor:
        case SkinComponentKind::smartPlaylistRuleList:
        case SkinComponentKind::playlistGrid: return std::make_unique<juce::Component>();
    }
    return {};
}

inline void hideTestNotification (const SkinComponentBindings& bindings)
{
    bindings.find ("app.status")->setVisible (false);
    bindings.find ("app.statusActions")->setVisible (false);
}
