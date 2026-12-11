#pragma once

#include "WebDavClient.h"
#include "RemoteAudioCache.h"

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
    juce::String description, homepage, rollbackDigest;
    std::map<juce::String, MusicSourceProvider> providers;
    juce::String updateLog, updateUrl;
    bool allowInsecureHttp = false;
};

struct MusicSourcePreference
{
    static constexpr auto lrclib = "builtin:lrclib";
    juce::String catalog, playback, quality;
    juce::String lyrics {};
};

struct MusicSourceConfiguration
{
    std::vector<WebDavConnection> webDavConnections;
    std::vector<ImportedMusicSource> importedSources;
    std::map<juce::String, MusicSourcePreference> preferences;
    juce::int64 audioCacheBudget = RemoteAudioCache::defaultBudget;
    bool cacheCurrentTrack = true;
    int preloadTracks = 2;
};

class MusicSourceStore
{
public:
    MusicSourceStore();
    explicit MusicSourceStore (juce::File);

    [[nodiscard]] juce::File searchHistoryFile() const { return file.getSiblingFile ("Search History.json"); }
    [[nodiscard]] juce::File offlineAudioDirectory() const { return file.getSiblingFile ("Offline Audio"); }
    [[nodiscard]] juce::File scriptsDirectory() const { return file.getSiblingFile ("Imported Scripts"); }
    [[nodiscard]] juce::Result load (MusicSourceConfiguration&) const;
    [[nodiscard]] juce::Result save (const MusicSourceConfiguration&) const;

private:
    juce::File file;
};
