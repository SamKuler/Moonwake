#pragma once

#include "WebDavClient.h"

#include <map>

enum class MusicSourceProtocol { moonwake1, lxDesktop };

struct MusicSourceProvider
{
    juce::String name;
    juce::StringArray actions, qualities;
    bool operator== (const MusicSourceProvider&) const = default;
};

struct ImportedMusicSource
{
    juce::String id;
    juce::String name;
    juce::String author;
    juce::String version;
    juce::File scriptFile;
    juce::String digest;
    bool enabled = false;
    MusicSourceProtocol protocol = MusicSourceProtocol::moonwake1;
    juce::String description, homepage;
    std::map<juce::String, MusicSourceProvider> providers;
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
