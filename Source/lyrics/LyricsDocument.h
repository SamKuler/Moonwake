#pragma once

#include <juce_core/juce_core.h>
#include <optional>
#include <vector>

struct LyricWord
{
    juce::Range<int> characters;
    double startSeconds = 0.0, endSeconds = 0.0;
};

struct LyricLine
{
    double timeSeconds = 0.0;
    juce::String text;
    juce::String romanization {}, translation {};
    bool originalBreak = false;
    std::vector<LyricWord> words {};

    [[nodiscard]] bool hasOriginalCue() const noexcept
    {
        return text.isNotEmpty() || originalBreak || (romanization.isEmpty() && translation.isEmpty());
    }
};

struct OriginalLyricCue
{
    const LyricLine* line = nullptr;
    std::optional<double> progress;
};

struct LyricsDocument
{
    std::vector<LyricLine> lines;
    juce::String plainText;
    juce::String sourceLabel;
    bool instrumental = false;
    juce::String plainRomanization {}, plainTranslation {}, untimedOriginal {};

    [[nodiscard]] bool isSynced() const noexcept { return ! lines.empty(); }
    [[nodiscard]] int activeLineAt (double positionSeconds) const noexcept;
    [[nodiscard]] OriginalLyricCue originalCueAt (double positionSeconds, double playbackEndSeconds) const noexcept;
};

juce::Result parseLyrics (const juce::String& text, LyricsDocument& document);

struct LyricsBundle
{
    juce::String lyric, tlyric, rlyric, lxlyric;
};

juce::Result parseLyricsBundle (const LyricsBundle&, LyricsDocument&);
