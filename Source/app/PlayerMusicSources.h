#pragma once

#include "library/OnlineMusicCatalog.h"
#include "library/ArtworkStore.h"
#include "library/SearchHistory.h"
#include "lyrics/LyricsService.h"
#include <atomic>

class PlayerController;

struct WebDavDraft
{
    juce::String id, name, baseUrl, rootPath, username;
    // Absent keeps the stored credential for the same account and server.
    std::optional<juce::String> password;
};

struct OfflineRecording
{
    juce::String key, title, connection;
    juce::int64 bytes = 0;
};

struct MusicSourceView
{
    MusicSourceConfiguration configuration;
    std::optional<ImportedMusicSource> inspected;
    std::shared_ptr<const CatalogPage> page;
    std::shared_ptr<const CatalogCollectionPage> collections;
    std::shared_ptr<const CatalogArtistAlbumsPage> artistAlbums;
    juce::String error, message, directory, browsedConnectionId;
    std::vector<WebDavEntry> entries;
    bool busy = false, canGoBack = false, canNavigateBack = false;
    bool showingArtistAlbums = false;
    int processed = 0;
    std::optional<RemoteAudioCache::Usage> cacheUsage;
    std::vector<OfflineRecording> offlineRecordings;
    juce::String offlineStatus;
    double offlineProgress = -1;
    bool offlineBusy = false;
    uint64_t revision = 0;
    juce::String searchingQuery;
    bool canNavigateForward = false;
    int pageNumber = 1;
    int searchGroup = 1;
};

enum class CatalogTrackAction { library, play, playNext, enqueue, favourite };

class PlayerMusicSources
{
public:
    class BrowseRequest
    {
        friend class PlayerMusicSources;
        std::weak_ptr<const std::atomic_bool> token;
    };

    PlayerMusicSources (PlayerController&, MusicSourceStore, MusicSourceRuntime = {},
                        std::shared_ptr<SourceCredentials> = {});
    ~PlayerMusicSources();
    const MusicSourceView& view() const noexcept;
    SearchHistory& searchHistory();
    void cancel();
    juce::Result setAudioCacheBudget (juce::int64 bytes);
    void inspectAudioCache (bool clearUnused = false, bool restartPreloads = false);
    using OfflineCompletion = std::function<void (const juce::String&, bool failed)>;
    bool canSaveOffline (const TrackItem&) const;
    juce::String savedOfflineKey (const TrackItem&) const;
    void saveOffline (const std::vector<TrackItem>&, OfflineCompletion = {});
    void removeOffline (const juce::String& key, OfflineCompletion = {});
    void cancelOffline();
    bool canPlayOffline (const juce::String& key) const;
    void playOffline (const juce::String& key);
    juce::Result setAudioCachePolicy (bool cacheCurrentTrack, int preloadTracks);
    juce::String audioPreloadStatus() const;
    void inspect (juce::File script);
    void discardInspected();
    juce::Result acceptInspected (juce::String replaceId = {});
    juce::Result setEnabled (const juce::String& id, bool enabled);
    juce::Result setAllowInsecureHttp (const juce::String& id, bool allow);
    void rollback (const juce::String& id);
    juce::Result removeSource (const juce::String& id);
    juce::Result selectCatalogue (const juce::String& provider, const juce::String& sourceId);
    juce::Result selectSources (const juce::String& provider, const MusicSourcePreference&);
    juce::Result saveConnection (const WebDavDraft&);
    juce::Result removeConnection (const juce::String& id);
    BrowseRequest browse (WebDavDraft, juce::String directory = {});
    bool isBrowsePending (const BrowseRequest&) const;
    void cancelBrowse (const BrowseRequest&);
    void importFile (const juce::String& connectionId, const WebDavEntry&, juce::String targetCollection = "all");
    void importDirectory (juce::String connectionId, juce::String directory, juce::String targetCollection = "all");
    void collections (juce::String sourceId, juce::String provider, bool loadMore = false);
    void search (juce::String sourceId, juce::String provider, juce::String query, int group = 1);
    void playlist (juce::String sourceId, juce::String provider, juce::String input);
    void artist (juce::String sourceId, juce::String provider, juce::String artistId);
    void artistAlbums (juce::String sourceId, juce::String provider, juce::String artistId, bool loadMore = false);
    void setShowingArtistAlbums (bool);
    void retainCatalogueView (const juce::String& sourceId, const juce::String& provider);
    void album (juce::String sourceId, juce::String provider, juce::String albumId);
    void navigateBack();
    void navigateForward();
    [[nodiscard]] juce::String navigationTitle (bool forward) const;
    void setSearchGroup (int group);
    void nextPage();
    void previousPage();
    void details (juce::String sourceId, juce::String provider, juce::StringArray ids);
    juce::Result useTracks (const std::vector<int>& pageRows, CatalogTrackAction, juce::String targetPlaylist = {}, int startIndex = 0);
    void importPlaylist (juce::String updateSavedPlaylistId = {});
    using PlaylistCompletion = std::function<void (const juce::String&, bool failed)>;
    void refreshPlaylist (juce::String savedPlaylistId, PlaylistCompletion = {});
    juce::String locationDescription (const TrackItem&) const;
    juce::String contentKey (const TrackItem&, const juce::String& action) const;
    void loadArtwork (TrackItem, std::function<void (juce::Result, juce::String cacheKey)>);
    [[nodiscard]] double lyricsDuration (const TrackItem&) const;
    void loadLyrics (LyricsService&, TrackItem, LyricsService::LoadCallback, bool refresh = false);
    juce::String externalLyricsKey() const;
    void loadExternalLyrics (LyricsService&, TrackItem, LyricsService::LoadCallback, bool refresh = false);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
