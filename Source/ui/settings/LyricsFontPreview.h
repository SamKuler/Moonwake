#pragma once

#include "lyrics/LyricsDocument.h"
#include <memory>

[[nodiscard]] juce::StringArray preferredFontPreviewLanguages();
[[nodiscard]] std::shared_ptr<const LyricsDocument> makeLyricsFontPreview (const juce::StringArray& languages);
[[nodiscard]] std::shared_ptr<const LyricsDocument> makeDesktopLyricsFontPreview (const juce::StringArray& languages);
