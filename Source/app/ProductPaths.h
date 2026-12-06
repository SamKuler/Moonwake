#pragma once

#include <juce_core/juce_core.h>

namespace ProductPaths
{
[[nodiscard]] inline juce::File defaultApplicationDataRoot (const juce::String& productLeaf)
{
#if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory)
        .getChildFile ("Library")
        .getChildFile ("Application Support")
        .getChildFile (productLeaf);
#else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile (productLeaf);
#endif
}

[[nodiscard]] juce::File applicationDataRoot();
[[nodiscard]] juce::File installedSkinsRoot();
[[nodiscard]] juce::File artworkCacheRoot();
[[nodiscard]] juce::File musicSourcesRoot();
}
