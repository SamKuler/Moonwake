#pragma once

#include <juce_core/juce_core.h>
#include <span>
#include <vector>

namespace HelpTopics
{
enum class Id
{
    gettingStarted = 0, permissions = 1, musicSources = 2, spatialAudio = 3, noSound = 4, plugins = 5,
    workspace = 6, backup = 7, shortcuts = 8, support = 9, privacy = 10, licences = 11, extensions = 12,
    playing = 13, audioSetup = 14, mixerFlow = 15, metering = 16, vuCalibration = 17,
    sendsAndBuses = 18, masterMonitoring = 19
};

struct Topic
{
    Id id;
    juce::String title, group, body, keywords;
    std::vector<juce::File> documents {};
};

[[nodiscard]] std::span<const Topic> guides();
[[nodiscard]] const Topic& privacyPolicy();
// Matches borrow the catalogue and keep reading order within each rank.
[[nodiscard]] std::vector<const Topic*> search (const juce::String& query, std::span<const Topic> catalogue = guides());
[[nodiscard]] juce::File licenceDirectory();
[[nodiscard]] std::vector<Topic> licenceCatalogue (const juce::File& directory);
[[nodiscard]] juce::String licenceText (const Topic&);
}
