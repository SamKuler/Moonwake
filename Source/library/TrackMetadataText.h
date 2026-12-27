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

[[nodiscard]] inline juce::String trackMetadataComparisonText (const juce::String& text)
{
    auto value = compactTrackMetadataWhitespace (text);
   #if JUCE_MAC
    value = value.convertToPrecomposedUnicode();
   #endif
    return value.toLowerCase();
}
} // namespace moonwake
