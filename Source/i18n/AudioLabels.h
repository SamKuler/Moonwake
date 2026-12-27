#pragma once

#include "TranslationManager.h"
#include "audio/MonitorMode.h"

// Presentation only. State, diagnostics and audio routing keep their stable IDs.
inline juce::String localisedOutputLayoutName (OutputLayout layout)
{
    if (layout == OutputLayout::mono)     return I18n::tr ("studio.singleSpeaker");
    if (layout == OutputLayout::dualMono) return I18n::tr ("studio.dualMono");
    if (layout == OutputLayout::stereo)   return I18n::tr ("studio.stereo");
    if (layout == OutputLayout::quad)     return I18n::tr ("studio.quad");
    return outputLayoutDisplayName (layout);
}

inline juce::String monitoringChoiceName (MonitorMode mode)
{
    switch (mode)
    {
        case MonitorMode::speakers: return I18n::tr ("studio.directOutput");
        case MonitorMode::before: return I18n::tr ("studio.hrtfMix");
        case MonitorMode::binaural: return I18n::tr ("studio.mixHrtf");
        case MonitorMode::apple: return I18n::tr ("studio.mixApple");
    }
    return {};
}
