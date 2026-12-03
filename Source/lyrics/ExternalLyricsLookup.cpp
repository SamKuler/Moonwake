#include "ExternalLyricsLookup.h"
#include "LyricsRecordingMatch.h"

#include <juce_cryptography/juce_cryptography.h>
#include <set>

namespace
{
struct Source
{
    juce::String provider;
    const ImportedMusicSource* catalogue;
    const ImportedMusicSource* lyrics;
};

std::vector<Source> selectedSources (const MusicSourceConfiguration& configuration)
{
    std::set<juce::String> providers;
    for (const auto& source : configuration.importedSources)
        if (source.enabled)
            for (const auto& [provider, descriptor] : source.providers)
            {
                juce::ignoreUnused (descriptor);
                providers.insert (provider);
            }
    std::vector<Source> result;
    for (const auto& provider : providers)
    {
        const auto* catalogue = OnlineMusicCatalog::selected (configuration, provider, false);
        const auto* lyrics = OnlineMusicCatalog::contentSource (configuration, provider, "lyrics");
        if (catalogue && lyrics && OnlineMusicCatalog::supports (*catalogue, provider, "search"))
            result.push_back ({ provider, catalogue, lyrics });
    }
    return result;
}
}

juce::String externalLyricsCacheIdentity (const MusicSourceConfiguration& configuration)
{
    juce::String identity = "external-lyrics:1";
    for (const auto& source : selectedSources (configuration))
        identity += "|" + source.provider + "|" + source.catalogue->id + "|" + source.catalogue->digest
            + "|http=" + (source.catalogue->allowInsecureHttp ? "1" : "0")
            + "|" + source.lyrics->id + "|" + source.lyrics->digest
            + "|http=" + (source.lyrics->allowInsecureHttp ? "1" : "0");
    return juce::SHA256 (identity.toRawUTF8(), identity.getNumBytesAsUTF8()).toHexString();
}

juce::Result findExternalSourceLyrics (const MusicSourceConfiguration& configuration,
                                      const OnlineMusicCatalog& catalogue, const TrackItem& track,
                                      const std::atomic_bool& cancelled, LyricsBundle& output)
{
    output = {};
    if (track.title.trim().isEmpty() || track.artist.trim().isEmpty()) return juce::Result::ok();
    const auto credits = LyricsRecordingMatch::artistCredits (track.artist);
    const auto query = LyricsRecordingMatch::coreTitle (track.title) + " " + (credits.isEmpty() ? track.artist : credits[0]);
    juce::String error;
    for (const auto& source : selectedSources (configuration))
    {
        if (cancelled) return juce::Result::ok();
        CatalogPage page;
        const auto searched = catalogue.page (*source.catalogue, source.provider, "search", query, {}, cancelled, page);
        if (searched.failed()) { error = searched.getErrorMessage(); continue; }
        const CatalogTrack* selected = nullptr;
        int bestRank = -1;
        bool ambiguous = false;
        for (const auto& candidate : page.items)
        {
            const auto& item = candidate.track;
            if (! LyricsRecordingMatch::matches (item.title, item.artist, item.album, item.durationSeconds,
                                                  track.title, track.artist, track.album, track.durationSeconds)) continue;
            const auto rank = track.album.isNotEmpty()
                && LyricsRecordingMatch::normalised (item.album) == LyricsRecordingMatch::normalised (track.album) ? 1 : 0;
            if (rank > bestRank) { selected = &candidate; bestRank = rank; ambiguous = false; }
            else if (rank == bestRank && selected && selected->track.source.identity() != item.source.identity()) ambiguous = true;
        }
        if (! selected || ambiguous || cancelled) continue;
        juce::var value;
        const auto loaded = catalogue.content (configuration, selected->track.source, "lyrics",
                                               selected->publicMusicInfo, cancelled, value);
        if (loaded.failed()) { error = loaded.getErrorMessage(); continue; }
        LyricsBundle bundle { value["lyric"].toString(), value["tlyric"].toString(),
                              value["rlyric"].toString(), value["lxlyric"].toString() };
        if (bundle.lyric.isEmpty() && bundle.tlyric.isEmpty() && bundle.rlyric.isEmpty() && bundle.lxlyric.isEmpty()) continue;
        LyricsDocument parsed;
        if (const auto status = parseLyricsBundle (bundle, parsed); status.failed())
        {
            error = status.getErrorMessage();
            continue;
        }
        output = std::move (bundle);
        return juce::Result::ok();
    }
    return error.isEmpty() ? juce::Result::ok() : juce::Result::fail (error);
}
