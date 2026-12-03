#pragma once

#include <juce_core/juce_core.h>
#include <cmath>

struct LyricsAppearance
{
    juce::String fontFamily;
    float textScale = 1.0f;
    float lineSpacingScale = 1.0f;

    [[nodiscard]] LyricsAppearance normalised() const
    {
        return { fontFamily.trim(),
                 std::isfinite (textScale) ? juce::jlimit (0.8f, 1.6f, textScale) : 1.0f,
                 std::isfinite (lineSpacingScale) ? juce::jlimit (0.5f, 2.0f, lineSpacingScale) : 1.0f };
    }

    bool operator== (const LyricsAppearance& other) const
    {
        return fontFamily == other.fontFamily && juce::exactlyEqual (textScale, other.textScale)
            && juce::exactlyEqual (lineSpacingScale, other.lineSpacingScale);
    }
};
