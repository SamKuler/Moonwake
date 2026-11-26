#pragma once

#include "WebDavClient.h"

#include <map>

struct ImportedMusicSource
{
    juce::String id;
    juce::String name;
    juce::String author;
    juce::String version;
    juce::File scriptFile;
    juce::String digest;
    bool enabled = false;
    std::map<juce::String, juce::StringArray> providerQualities;
};

struct MusicSourceConfiguration
{
    std::vector<WebDavConnection> webDavConnections;
    std::vector<ImportedMusicSource> importedSources;
};

class MusicSourceStore
{
public:
    MusicSourceStore();
    explicit MusicSourceStore (juce::File);

    [[nodiscard]] juce::Result load (MusicSourceConfiguration&) const;
    [[nodiscard]] juce::Result save (const MusicSourceConfiguration&) const;

private:
    juce::File file;
};
