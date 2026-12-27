#include "WebsiteTrackPage.h"
#include <juce_cryptography/juce_cryptography.h>

namespace
{
constexpr int pageSize = 50;

juce::String snapshotPrefix (const ImportedMusicSource& source, const juce::String& provider,
                             const juce::String& binding, const WebsitePlaylists::Item& playlist)
{
    juce::MemoryOutputStream fields;
    fields.writeString (source.id);
    fields.writeString (source.digest);
    fields.writeString (provider);
    fields.writeString (binding);
    fields.writeString (playlist.id);
    fields.writeString (playlist.name);
    for (const auto& id : playlist.tracks) fields.writeString (id);
    return juce::SHA256 (fields.getData(), fields.getDataSize()).toHexString() + ":";
}
}

const juce::StringArray* WebsiteTrackPage::orderFor (const ImportedMusicSource& source, const CatalogPage& page)
{
    const auto provider = source.providers.find (page.provider);
    if (provider == source.providers.end()) return nullptr;
    const auto& website = provider->second.account.website;
    if (website.profileID != page.accountBinding) return nullptr;
    for (const auto& item : website.saved)
        if (item.id == page.playlistId && ! item.tracks.isEmpty()
            && page.nextCursor == snapshotPrefix (source, page.provider, page.accountBinding, item) + juce::String (page.items.size()))
            return &item.tracks;
    return nullptr;
}

juce::Result WebsiteTrackPage::load (const OnlineMusicCatalog& catalogue, const ImportedMusicSource& source,
                                     const juce::String& provider, const juce::String& playlistId,
                                     const juce::String& cursor, const juce::String& binding,
                                     const std::atomic_bool& cancelled, CatalogPage& result)
{
    const auto descriptor = source.providers.find (provider);
    if (descriptor == source.providers.end() || ! descriptor->second.account.usesWebsite())
        return juce::Result::fail ("Choose a website playlist source.");
    const auto& website = descriptor->second.account.website;
    if (website.profileID != binding)
        return juce::Result::fail ("Reopen My playlists with the original account.");
    const auto item = std::find_if (website.saved.begin(), website.saved.end(),
                                    [&] (const auto& entry) { return entry.id == playlistId; });
    if (item == website.saved.end())
        return juce::Result::fail ("Reopen My playlists and select this playlist on the website.");

    CatalogPage page;
    const auto& tracks = item->tracks;
    if (tracks.isEmpty())
    {
        if (playlistId == "web.liked" || playlistId == "web.daily")
            return juce::Result::fail ("Open this playlist on the website and save its tracks first.");
        auto status = catalogue.page (source, provider, "playlist", playlistId, cursor, cancelled, page);
        if (status.failed()) return status;
        if (page.playlistId != playlistId)
            return juce::Result::fail ("The service returned a different playlist.");
    }
    else
    {
        const auto prefix = snapshotPrefix (source, provider, binding, *item);
        const int offset = cursor.isEmpty() ? 0 : cursor.substring (prefix.length()).getIntValue();
        if (cursor.isNotEmpty() && (offset <= 0 || offset >= tracks.size() || offset % pageSize != 0
                                   || cursor != prefix + juce::String (offset)))
            return juce::Result::fail ("The saved playlist changed. Reopen it from My playlists.");

        auto status = catalogue.playlistTracks (source, provider, tracks, offset, cancelled, page);
        if (status.failed()) return status;
        page.sourceId = source.id;
        page.digest = source.digest;
        page.provider = provider;
        page.action = "playlist";
        page.input = page.entityId = page.playlistId = playlistId;
        page.name = item->name;
        page.cursor = cursor;
        if (page.nextCursor.isNotEmpty()) page.nextCursor = prefix + page.nextCursor;
    }
    page.accountBinding = binding;
    result = std::move (page);
    return juce::Result::ok();
}
