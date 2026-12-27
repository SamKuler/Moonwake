#pragma once

#include "PluginScanProcess.h"

namespace PluginScanAccess
{
constexpr auto scopedScan = "--scan-bookmarked";
constexpr auto scopedDiscovery = "--discover-bookmarked";
constexpr int accessDenied = 9;

PluginScanProcessResult run (const juce::StringArray&, int timeoutMilliseconds,
                             const PluginScanProcess::CancellationPredicate&);
bool openCandidate (const juce::String& path);
juce::String createBookmark (const juce::String& path);
bool openCandidate (const juce::String& path, const juce::String& bookmark);
juce::File userVst3Directory();
}
