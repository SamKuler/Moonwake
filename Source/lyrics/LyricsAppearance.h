#pragma once

#include <juce_core/juce_core.h>
#include <cmath>
#include <optional>

struct LyricsAppearance
{
    juce::String fontFamily;
    float textScale = 1.0f;
    float lineSpacingScale = 1.0f;

    std::optional<float> textSizePoints = std::nullopt;
    std::optional<float> lineGapPoints = std::nullopt;
    enum class Blur { off, subtle, standard, deep };
    Blur blur = Blur::standard;

    [[nodiscard]] LyricsAppearance normalised() const
    {
        const auto points = [] (std::optional<float> value, float low, float high) -> std::optional<float>
        {
            return value && std::isfinite (*value) ? std::optional<float> (juce::jlimit (low, high, *value)) : std::nullopt;
        };
        return { fontFamily.trim(),
                 std::isfinite (textScale) ? juce::jlimit (0.8f, 1.6f, textScale) : 1.0f,
                 std::isfinite (lineSpacingScale) ? juce::jlimit (0.5f, 2.0f, lineSpacingScale) : 1.0f,
                 points (textSizePoints, 8.0f, 96.0f), points (lineGapPoints, 0.0f, 80.0f), blur };
    }

    bool operator== (const LyricsAppearance& other) const
    {
        return fontFamily == other.fontFamily && juce::exactlyEqual (textScale, other.textScale)
            && juce::exactlyEqual (lineSpacingScale, other.lineSpacingScale)
            && textSizePoints == other.textSizePoints && lineGapPoints == other.lineGapPoints && blur == other.blur;
    }
};
