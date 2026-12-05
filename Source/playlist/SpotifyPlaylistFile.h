#pragma once

#include <juce_core/juce_core.h>

#include <cstddef>
#include <functional>
#include <string_view>

// The caller validates UTF-8 and file size. Each playlist starts a new row
// sequence at 1. Unusable items have empty metadata.
[[nodiscard]] juce::String readSpotifyPlaylistRows (
    std::string_view utf8,
    const std::function<void (const juce::String& name)>& beginPlaylist,
    const std::function<void (size_t row, const juce::String& title,
                              const juce::String& artist, const juce::String& album)>& emit);
