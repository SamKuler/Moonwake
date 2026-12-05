#pragma once

#include <juce_core/juce_core.h>

namespace moonwake
{
[[nodiscard]] inline juce::String compactTrackMetadataWhitespace (juce::String value)
{
    value = value.trim().replaceCharacters ("\r\n\t", "   ");
    while (value.contains ("  "))
        value = value.replace ("  ", " ");
    return value;
}
} // namespace moonwake
