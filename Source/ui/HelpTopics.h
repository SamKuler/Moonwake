#pragma once

#include <juce_core/juce_core.h>
#include <span>
#include <vector>

namespace HelpTopics
{
enum class Id
{
    gettingStarted = 0, permissions = 1, musicSources = 2, spatialAudio = 3, noSound = 4, plugins = 5,
    workspace = 6, backup = 7, shortcuts = 8, support = 9, privacy = 10, licences = 11, extensions = 12
};

struct Topic
{
    Id id;
    juce::String title, group, body, keywords;
    std::vector<juce::File> documents {};
};

// Results point to the static catalogue. An empty query returns it in reading order.
[[nodiscard]] std::vector<const Topic*> search (const juce::String& query);
[[nodiscard]] std::vector<const Topic*> search (const juce::String& query, std::span<const Topic> catalogue);
[[nodiscard]] juce::File licenceDirectory();
[[nodiscard]] std::vector<Topic> licenceCatalogue (const juce::File& directory);
[[nodiscard]] juce::String licenceText (const Topic&, const juce::File& directory);
}
