#pragma once

#include "plugins/PluginScanProcess.h"
#include <juce_audio_processors/juce_audio_processors.h>

inline juce::Array<juce::PluginDescription> scanWithHelper (const juce::String& format,
                                                           const juce::String& candidate,
                                                           juce::String& error)
{
    const juce::TemporaryFile output (".xml");
    const auto result = PluginScanProcess::run (
        { MOONWAKE_PLUGIN_SCANNER_PATH, "--scan", format, candidate, output.getFile().getFullPathName() },
        30000, [] { return false; });
    if (result.outcome != PluginScanProcessOutcome::completed)
    {
        error = result.diagnostic;
        return {};
    }

    const auto xml = juce::XmlDocument::parse (output.getFile());
    if (xml == nullptr)
    {
        error = "The isolated scanner did not produce a valid plug-in list.";
        return {};
    }
    juce::KnownPluginList known;
    known.recreateFromXml (*xml);
    return known.getTypes();
}
