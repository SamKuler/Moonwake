#pragma once

#include "playlist/TrackItem.h"
#include "sources/MusicSourceRuntime.h"

struct CatalogEntityRef
{
    juce::String id, name;
    bool operator== (const CatalogEntityRef&) const = default;
};

struct CatalogTrack
{
    TrackItem track;
    juce::var publicMusicInfo;
    std::vector<CatalogEntityRef> artistRefs;
    std::optional<CatalogEntityRef> albumRef;
    size_t publicInfoBytes = 0;
};

struct CatalogAlbumSummary
{
    juce::String id, name, description, artworkUrl;
    juce::StringArray artists;
    int year = 0;
    std::optional<juce::int64> trackCount;
};

struct CatalogPage
{
    enum class SearchScope { catalogue, suggestions, artist, album };
    juce::String sourceId, digest, provider, action, input, cursor, nextCursor;
    juce::String playlistId, entityId, name, description, artworkUrl;
    juce::StringArray artists;
    std::vector<CatalogEntityRef> artistRefs;
    int year = 0;
    std::optional<juce::int64> total;
    std::vector<CatalogTrack> items;
    // Optional immutable track order supplied with a public playlist's first page.
    std::shared_ptr<const juce::StringArray> orderedTrackIds;
    juce::String accountBinding;
    int firstTrackIndex = 0;
    SearchScope searchScope = SearchScope::catalogue;
    int searchGroup = 1;
    std::vector<CatalogAlbumSummary> artistResults, albumResults;
    bool artistResultsProvided = false, albumResultsProvided = false;

    // A visit survives immutable page extensions, including those completed off screen.
    struct Visit {};
    std::shared_ptr<const Visit> visit;

    bool isArtist() const { return action == "artist" || action == "artistTracks"; }

    bool sameOrigin (const CatalogPage& other) const
    {
        return sourceId == other.sourceId && digest == other.digest && provider == other.provider
            && accountBinding == other.accountBinding;
    }

    bool sameDestination (const CatalogPage& other) const
    {
        return sameOrigin (other) && action == other.action && input == other.input && cursor == other.cursor
            && entityId == other.entityId && searchGroup == other.searchGroup;
    }
};

struct CatalogArtistAlbumsPage
{
    juce::String sourceId, digest, provider, artistId, name, description, artworkUrl, cursor, nextCursor;
    std::optional<juce::int64> total;
    std::vector<CatalogAlbumSummary> items;
};

struct CatalogCollection
{
    juce::String id, name, kind, description, artworkUrl, category;
    juce::String previewCacheKey {};
};

struct CatalogCollectionPage
{
    juce::String sourceId, digest, provider, cursor, nextCursor;
    std::optional<juce::int64> total;
    std::vector<CatalogCollection> items;
    bool personal = false;
    juce::String accountBinding;
    juce::String accountName, accountWarning;
};

class OnlineMusicCatalog
{
public:
    using Notice = std::function<void (const ImportedMusicSource&, const juce::String&, const juce::String&)>;
    explicit OnlineMusicCatalog (MusicSourceRuntime r = {}, Notice n = {});
    void invalidate (const juce::String& sourceId, const juce::String& provider = {}) const;
    static juce::Result parsePage (const juce::String& provider, const juce::String& action,
                                   const juce::var&, int limit, CatalogPage&);
    static juce::Result parseArtistAlbums (const juce::String& provider, const juce::var& value,
                                           int limit, CatalogArtistAlbumsPage& output);
    static juce::Result parseCollections (const juce::String& provider, const juce::var&, int limit, CatalogCollectionPage&);
    juce::Result collections (const ImportedMusicSource&, const juce::String& provider, const juce::String& cursor,
                              const std::atomic_bool&, CatalogCollectionPage&) const;
    juce::Result artistAlbums (const ImportedMusicSource&, const juce::String& provider, const juce::String& artistId,
                               const juce::String& cursor, const std::atomic_bool&, CatalogArtistAlbumsPage&) const;
    static bool validItemId (const juce::String&);
    static bool supportsCatalogue (const ImportedMusicSource&, const juce::String& provider);
    static bool supports (const ImportedMusicSource&, const juce::String& provider, const juce::String& action);
    static const ImportedMusicSource* selected (const MusicSourceConfiguration&, const juce::String& provider, bool playback);
    static std::vector<const ImportedMusicSource*> playbackSources (const MusicSourceConfiguration&, const juce::String& provider);
    static juce::String playbackQuality (const MusicSourceConfiguration&, const juce::String& provider,
                                         const ImportedMusicSource&);
    static bool canPlay (const MusicSourceConfiguration&, const juce::String& provider);
    static const ImportedMusicSource* contentSource (const MusicSourceConfiguration&, const juce::String& provider,
                                                     const juce::String& action);
    juce::Result page (const ImportedMusicSource&, const juce::String& provider, const juce::String& action,
                       const juce::String& input, const juce::String& cursor, const std::atomic_bool&, CatalogPage&,
                       int searchGroup = 1, MusicSourceRuntime::SearchDeadline = {}) const;
    enum class DetailPurpose { catalogue, playback };
    juce::Result details (const ImportedMusicSource&, const juce::String& provider, const juce::StringArray& ids,
                          const std::atomic_bool&, std::vector<CatalogTrack>&, DetailPurpose = DetailPurpose::catalogue) const;
    juce::Result playlistTracks (const ImportedMusicSource&, const juce::String& provider, const juce::StringArray&,
                                 int offset, const std::atomic_bool&, CatalogPage&) const;
    juce::Result resolve (const MusicSourceConfiguration&, const TrackSource&, juce::var info,
                          const std::atomic_bool&, ResolvedMusicResource&, const ImportedMusicSource* source = nullptr) const;
    juce::Result content (const MusicSourceConfiguration&, const TrackSource&, const juce::String& action,
                          juce::var info, const std::atomic_bool&, juce::var& value) const;
private:
    juce::Result prepareInfo (const MusicSourceConfiguration&, const ImportedMusicSource&, const TrackSource&,
                              juce::var&, const std::atomic_bool&, DetailPurpose) const;
    MusicSourceRuntime runtime;
    Notice notice;
    struct Requests;
    std::shared_ptr<Requests> requests;
};
