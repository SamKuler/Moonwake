#pragma once

#include <juce_core/juce_core.h>

namespace moonwake::live
{
#if JUCE_WINDOWS
[[nodiscard]] bool couldBeNumberedWindowsEndpoint (juce::String candidate, const juce::StringArray& originalNames);
// Control thread only. The caller supplies the selected WASAPI output name and
// invalidates permission to render when either endpoint configuration changes.
// An empty result permits the current conservative, separate-device route.
[[nodiscard]] bool isWindowsSystemDefaultOutput (const juce::String& outputName);
[[nodiscard]] juce::String validateWindowsLiveOutput (const juce::String& inputId,
                                                      const juce::String& outputName);
#endif
} // namespace moonwake::live
