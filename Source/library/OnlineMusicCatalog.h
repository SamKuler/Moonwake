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
};

struct CatalogPage
{
    juce::String sourceId, digest, provider, action, input, cursor, nextCursor;
    juce::String playlistId, entityId, name, description, artworkUrl;
    juce::StringArray artists;
    std::vector<CatalogEntityRef> artistRefs;
    int year = 0;
    std::optional<juce::int64> total;
    std::vector<CatalogTrack> items;
};

struct CatalogAlbumSummary
{
    juce::String id, name, description, artworkUrl;
    juce::StringArray artists;
    int year = 0;
    std::optional<juce::int64> trackCount;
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
};

struct CatalogCollectionPage
{
    juce::String sourceId, digest, provider, cursor, nextCursor;
    std::optional<juce::int64> total;
    std::vector<CatalogCollection> items;
};

class OnlineMusicCatalog
{
public:
    using Notice = std::function<void (const ImportedMusicSource&, const juce::String&, const juce::String&)>;
    explicit OnlineMusicCatalog (MusicSourceRuntime r = {}, Notice n = {}) : runtime (std::move (r)), notice (std::move (n)) {}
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
    static bool supports (const ImportedMusicSource&, const juce::String& provider, const juce::String& action);
    static const ImportedMusicSource* selected (const MusicSourceConfiguration&, const juce::String& provider, bool playback);
    static const ImportedMusicSource* contentSource (const MusicSourceConfiguration&, const juce::String& provider,
                                                     const juce::String& action);
    juce::Result page (const ImportedMusicSource&, const juce::String& provider, const juce::String& action,
                       const juce::String& input, const juce::String& cursor, const std::atomic_bool&, CatalogPage&) const;
    juce::Result details (const ImportedMusicSource&, const juce::String& provider, const juce::StringArray& ids,
                          const std::atomic_bool&, std::vector<CatalogTrack>&) const;
    juce::Result resolve (const MusicSourceConfiguration&, const TrackSource&, juce::var info,
                          const std::atomic_bool&, ResolvedMusicResource&) const;
    juce::Result content (const MusicSourceConfiguration&, const TrackSource&, const juce::String& action,
                          juce::var info, const std::atomic_bool&, juce::var& value) const;
private:
    juce::Result prepareInfo (const MusicSourceConfiguration&, const ImportedMusicSource&, const TrackSource&,
                              juce::var&, const std::atomic_bool&) const;
    MusicSourceRuntime runtime;
    Notice notice;
};
