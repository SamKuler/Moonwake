#pragma once

#include "library/OnlineMusicCatalog.h"
#include "library/ArtworkStore.h"
#include "library/SearchHistory.h"
#include "lyrics/LyricsService.h"
#include "sources/SourceHttp.h"
#include <atomic>
#include <optional>

class PlayerController;
#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
namespace MusicAccountClient { struct Transport; }
#endif

struct WebDavDraft
{
    juce::String id, name, baseUrl, rootPath, username;
    // Absent keeps the stored credential for the same account and server.
    std::optional<juce::String> password;
};

struct OfflineRecording
{
    enum class State { saved, queued, downloading, cancelling, cancelled, failed };
    juce::String key, title, connection;
    juce::int64 bytes = 0;
    State state = State::saved;
    juce::int64 received = 0;
    juce::String error {};
};

struct MusicAccountPrompt
{
    juce::String sourceId, provider, url, code;
    int expiresIn = 0;
    juce::Image qr;
    bool scanned = false;
};

struct MusicSourceView
{
    MusicSourceConfiguration configuration;
    std::optional<ImportedMusicSource> inspected;
    juce::String checkingUpdateId;
    std::map<juce::String, juce::String> updateErrors;
    std::shared_ptr<const CatalogPage> page;
    std::shared_ptr<const CatalogCollectionPage> collections;
    std::optional<MusicAccountPrompt> accountPrompt;
    juce::String accountSourceId, accountProvider;
    std::shared_ptr<const CatalogArtistAlbumsPage> artistAlbums;
    juce::String error, message, directory, browsedConnectionId;
    juce::String configurationError;
    std::vector<WebDavEntry> entries;
    bool busy = false, canGoBack = false, canNavigateBack = false;
    bool showingArtistAlbums = false;
    int processed = 0;
    std::optional<RemoteAudioCache::Usage> cacheUsage;
    std::vector<OfflineRecording> offlineRecordings, offlineDownloads;
    juce::String offlineStatus;
    double offlineProgress = -1;
    bool offlineBusy = false;
    uint64_t revision = 0;
    juce::String searchingQuery;
    // Appending keeps the visible rows actionable and preserves their generation.
    uint64_t pageGeneration = 0, navigationBranch = 0;
    bool appending = false, appendingCollections = false;
    bool appendLimitReached = false;
    juce::String appendError, collectionAppendError;
    bool canNavigateForward = false;
    int pageNumber = 1;
    int searchGroup = 1;
};

enum class CatalogTrackAction { library, play, playNext, enqueue, favourite };

enum class SearchSurface { page, quick };

struct GlobalSearchResult
{
    TrackItem track;
    juce::String sourceId, provider, sourceName;
    uint64_t generation = 0;

private:
    friend class PlayerMusicSources;
    SearchSurface surface = SearchSurface::page;
    // Keep the original extension metadata for actions, separate from display and availability.
    std::shared_ptr<const CatalogPage> page;
    int row = 0;
    size_t sourceOrder = 0;
};

struct GlobalSearchSource
{
    juce::String sourceId, provider, sourceName, error;
    bool loading = false;
    int count = 0;
};

struct GlobalSearchView
{
    juce::String query;
    std::vector<GlobalSearchResult> results;
    std::vector<GlobalSearchSource> sources;
    uint64_t revision = 0, generation = 0;
};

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
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    PlayerMusicSources (PlayerController&, MusicSourceStore, MusicSourceRuntime,
                        std::shared_ptr<SourceCredentials>, std::shared_ptr<const MusicAccountClient::Transport>);
   #endif
    ~PlayerMusicSources();
    const MusicSourceView& view() const;
    SearchHistory& searchHistory();
    void cancel();
    juce::Result setAudioCacheBudget (juce::int64 bytes);
    void inspectAudioCache (bool clearUnused = false, bool restartPreloads = false);
    juce::Result setArtworkCacheBudget (juce::int64 bytes);
    void inspectArtworkCache (ArtworkStore::Action, std::function<void (ArtworkStore::Usage)>);
    using OfflineCompletion = std::function<void (const juce::String&, bool failed)>;
    // Both the initial progress notice and final summary may outlive a language switch.
    using OfflineMessage = std::function<juce::String()>;
    using DownloadCompletion = std::function<void (OfflineMessage, bool failed)>;
    [[nodiscard]] OfflineMessage feedbackFormatter() const;
    bool canSaveOffline (const TrackItem&) const;
    juce::String savedOfflineKey (const TrackItem&) const;
    OfflineMessage saveOffline (const std::vector<TrackItem>&, DownloadCompletion = {});
    void removeOffline (const juce::String& key, OfflineCompletion = {});
    void cancelOffline (const juce::String& key = {});
    void retryOffline (const juce::String& key);
    void discardOfflineDownload (const juce::String& key);
    bool canPlayOffline (const juce::String& key) const;
    void playOffline (const juce::String& key);
    juce::Result setAudioCachePolicy (std::optional<bool> cacheCurrentTrack, std::optional<int> preloadTracks);
    juce::String audioPreloadStatus() const;
    void inspect (juce::File script);
    using ScriptTransport = std::function<SourceHttpResponse (const SourceHttpRequest&, const std::atomic_bool&)>;
    void inspectUrl (juce::String httpsUrl, ScriptTransport = {});
    void checkForSourceUpdates (ScriptTransport = {});
    void checkSourceUpdate (const juce::String& id, ScriptTransport = {});
    juce::Result setAutomaticUpdates (const juce::String& id, bool);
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
    void refreshCollections (juce::String sourceId, juce::String provider);
    void accountPlaylists (juce::String sourceId, juce::String provider, bool loadMore = false);
    void accountPlaylist (juce::String sourceId, juce::String provider, juce::String playlistId);
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    void connectAccount (juce::String sourceId, juce::String provider);
    juce::Result saveWebsitePlaylists (const juce::String& id, const juce::String& provider,
                                       const juce::String& digest, WebsitePlaylists::Items,
                                       juce::String profileID = {});
    void disconnectAccount (juce::String sourceId, juce::String provider);
   #endif
    [[nodiscard]] bool accountRequestPending() const;
    void search (juce::String sourceId, juce::String provider, juce::String query, int group = 1);
    // Show indexed matches while typing. Submit the query to catalogues after the edit settles.
    void globalSearch (juce::String query, bool includeOnline = true, SearchSurface = SearchSurface::page);
    void cancelGlobalSearch (SearchSurface = SearchSurface::page);
    [[nodiscard]] const GlobalSearchView& globalSearchView (SearchSurface = SearchSurface::page) const noexcept;
    juce::Result useSearchResult (const GlobalSearchResult&, CatalogTrackAction, juce::String targetPlaylist = {},
                                  OfflineMessage* describeError = nullptr);
    void playlist (juce::String sourceId, juce::String provider, juce::String input);
    void artist (juce::String sourceId, juce::String provider, juce::String artistId);
    void artistByName (juce::String artistName, juce::String trackId = {});
    void artistAlbums (juce::String sourceId, juce::String provider, juce::String artistId, bool loadMore = false);
    void setShowingArtistAlbums (bool);
    void retainCatalogueView (const juce::String& sourceId, const juce::String& provider);
    void album (juce::String sourceId, juce::String provider, juce::String albumId);
    void resetCatalogueHistory (bool keepBack);
    void navigateBack();
    void navigateForward();
    [[nodiscard]] juce::String navigationTitle (bool forward) const;
    [[nodiscard]] static juce::String collectionTitle (const MusicSourceConfiguration&, const juce::String& sourceId,
        const juce::String& provider, const juce::String& id, const juce::String& fallback, bool personal);
    void setSearchGroup (int group);
    void appendPage (bool retry = false);
    void nextPage();
    void previousPage();
    void details (juce::String sourceId, juce::String provider, juce::StringArray ids);
    juce::Result useTracks (const std::vector<int>& pageRows, CatalogTrackAction, juce::String targetPlaylist = {}, int startIndex = 0);
    // startRow is relative to the visible page. -1 starts at the beginning or a random track.
    void playCollection (bool shuffled, int startRow = -1);
    using PlaylistCompletion = std::function<void (const juce::String&, bool failed)>;
    void importPlaylist (juce::String updateSavedPlaylistId = {}, PlaylistCompletion = {}, bool keepLocalCopy = false);
    void refreshPlaylist (juce::String savedPlaylistId, PlaylistCompletion = {}, bool keepLocalCopy = false);
    [[nodiscard]] juce::String sourceName (const TrackItem&) const;
    juce::String locationDescription (const TrackItem&) const;
    juce::String contentKey (const TrackItem&, const juce::String& action) const;
    // Use the resolved identity for an in-memory preview while the worker verifies the file.
    struct ArtworkReference { juce::String cacheKey, url; };
    ArtworkReference loadArtwork (TrackItem, std::function<void (juce::Result, juce::String cacheKey)>);
    struct QueuedArtwork { juce::String id; juce::File file; };
    [[nodiscard]] const std::vector<QueuedArtwork>& queuedArtwork() const;
    [[nodiscard]] double lyricsDuration (const TrackItem&) const;
    void loadLyrics (LyricsService&, TrackItem, LyricsService::LoadCallback, bool refresh = false);
    juce::String externalLyricsKey() const;
    void loadExternalLyrics (LyricsService&, TrackItem, LyricsService::LoadCallback, bool refresh = false,
                             const juce::String& playerBundle = {});
private:
    friend class PlayerController;
    void refreshSearchPlaybackMode();
    void preloadArtwork (const std::vector<TrackItem>& upcoming, const juce::String& current);
    void prepareNextArtwork();
    ArtworkReference requestArtwork (TrackItem, std::function<void (juce::Result, juce::String)>, bool background);
    void continuePlaybackQueue();
    [[nodiscard]] bool hasPlaybackContinuation() const;
    void loadCollections (juce::String sourceId, juce::String provider, bool loadMore, bool personal);
    struct Impl;
    std::unique_ptr<Impl> impl;
};
