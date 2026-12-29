#pragma once

#include "WebDavClient.h"
#include "RemoteAudioCache.h"

#include <map>

enum class MusicSourceProtocol { moonwake1, lxDesktop };

struct WebsitePlaylists
{
    struct Item
    {
        juce::String id, name;
        juce::StringArray tracks {};
        juce::String category {};
        // A preview from the visible website. Keep website image addresses out of the saved profile.
        juce::String previewArtworkUrl {};
        bool operator== (const Item&) const = default;
    };
    using Items = std::vector<Item>;
    juce::String page, idPrefix, listClass;
    juce::StringArray routes;
    juce::String libraryPage, idFormat, loginClass, profileID, dailyPage, likedPage, savedPage;
    juce::StringArray trackRoutes;
    Items saved;
    juce::String loginButtonClass, scanButtonClass, loginPanelClass, libraryLinkClass, paginationClass;
    bool operator== (const WebsitePlaylists&) const = default;
};

struct MusicSourceAccount
{
    juce::String serviceUrl, clientId, scope;
    bool adapted = false;
    WebsitePlaylists website {};
    juce::StringArray capabilities {};
    bool usesWebsite() const { return website.page.isNotEmpty(); }
    [[nodiscard]] bool isValid() const;
    bool operator== (const MusicSourceAccount&) const = default;
};

struct MusicSourceProvider
{
    juce::String name;
    juce::StringArray actions, qualities;
    MusicSourceAccount account {};
    [[nodiscard]] bool hasValidAccount (MusicSourceProtocol) const;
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
    // Only a user-supplied script link can be polled. updateUrl is the publisher's web page.
    juce::String scriptUrl;
    juce::int64 lastUpdateCheckMs = 0;
    bool automaticUpdates = false, updateAvailable = false;
    [[nodiscard]] static bool canRememberScriptUrl (const juce::String&);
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
    juce::int64 artworkCacheBudget = 0; // Zero keeps online covers without a size limit.
};

class MusicSourceStore
{
public:
    // An empty digest denotes a missing file. A failed read is never a writable baseline.
    struct Revision
    {
        bool loaded = false;
        juce::String digest;
        bool operator== (const Revision&) const = default;
    };

    MusicSourceStore();
    explicit MusicSourceStore (juce::File);

    [[nodiscard]] juce::File searchHistoryFile() const { return file.getSiblingFile ("Search History.json"); }
    [[nodiscard]] juce::File offlineAudioDirectory() const { return file.getSiblingFile ("Offline Audio"); }
    [[nodiscard]] juce::File scriptsDirectory() const { return file.getSiblingFile ("Imported Scripts"); }
    [[nodiscard]] juce::Result load (MusicSourceConfiguration&, Revision* = nullptr) const;
    [[nodiscard]] juce::Result save (const MusicSourceConfiguration&, Revision* = nullptr) const;

private:
    juce::File file;
};
