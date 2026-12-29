#include "PlayerController.h"
#include "i18n/TranslationManager.h"
#include "library/CueSheet.h"
#include "library/RecordingVersions.h"
#include "sources/SourceHttp.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace
{
juce::String playlistId (const juce::String& collection)
{
    return collection.startsWith ("playlist:") ? collection.substring (9) : juce::String {};
}

void refreshOccurrence (TrackItem& occurrence, const TrackItem& canonical)
{
    const auto id = occurrence.id, origin = occurrence.sourcePlaylistId;
    occurrence = canonical;
    occurrence.id = id;
    occurrence.libraryId = canonical.id;
    occurrence.sourcePlaylistId = origin;
}

template <typename Entry>
bool containsEveryEntry (const std::vector<Entry>& entries,
                         const std::vector<juce::String>& requested)
{
    std::unordered_set<std::string> entryIds;
    entryIds.reserve (entries.size());
    for (const auto& entry : entries) entryIds.insert (entry.id.toStdString());
    return std::all_of (requested.begin(), requested.end(),
                       [&] (const auto& id) { return entryIds.contains (id.toStdString()); });
}

bool sameOrder (const std::vector<TrackItem>& a, const std::vector<TrackItem>& b)
{
    return a.size() == b.size() && std::equal (a.begin(), a.end(), b.begin(),
        [] (const auto& x, const auto& y) { return x.id == y.id; });
}
}

void PlayerController::setLibraryBrowseState (juce::String collectionId, juce::String query)
{
    if (collectionId.isEmpty()) collectionId = "all";
    if (libraryCollectionId == collectionId && librarySearchQuery == query) return;
    libraryCollectionId = std::move (collectionId);
    librarySearchQuery = std::move (query);
    ++stateRevision;
}

juce::String PlayerController::storePreparedLibraryTrack (
    TrackMetadataResult& prepared, juce::StringArray& warnings, juce::StringArray& artworkCandidates)
{
    auto& track = prepared.track;
    artworkCandidates.add (track.artworkCacheKey);
    if (const auto* existing = library.findTrackByFile (track.file, track.cueRange))
    {
        artworkCandidates.add (existing->artworkCacheKey);
        // Failed reads retain recorded metadata while updating file availability.
        if (! prepared.ok)
        {
            const auto id = existing->id;
            if (existing->available)
            {
                auto unavailable = *existing;
                unavailable.available = false;
                library.replaceTrack (id, std::move (unavailable));
            }
            return id;
        }
        TrackMetadataReader::retainDeclaredPresentation (track, *existing);
        if (sameLoudnessSource (track, *existing) && existing->loudness.measured)
            track.loudness = existing->loudness;
        track.id = existing->id;
    }
    if (prepared.artworkData.getSize() > 0)
    {
        juce::String error;
        const auto key = artworkStore.store (juce::Uuid().toString(), prepared.artworkData, error);
        if (key.isNotEmpty()) track.artworkCacheKey = key;
        else if (error.isNotEmpty()) warnings.add (track.file.getFileName() + " (" + I18n::diagnostic (error) + ")");
    }
    if (! prepared.ok) track.available = false;
    return library.upsertTrack (std::move (track));
}

void PlayerController::discardUnreferencedArtwork (const juce::StringArray& candidates)
{
    std::unordered_set<std::string> retained;
    for (const auto& track : library.getTracks()) retained.insert (track.artworkCacheKey.toStdString());
    for (const auto& track : playlist.getTracks()) retained.insert (track.artworkCacheKey.toStdString());
    for (const auto& saved : library.getPlaylists()) retained.insert (saved.artworkCacheKey.toStdString());
    for (const auto& key : candidates)
        if (key.isNotEmpty() && ! retained.contains (key.toStdString()))
        {
            if (! artworkReferencesKnown || savedArtworkReferences.contains (key.toStdString()))
                deferredArtworkRemoval.addIfNotAlreadyThere (key);
            else static_cast<void> (artworkStore.remove (key));
        }
}

juce::StringArray PlayerController::retainArtworkForStateSave (const PlayerAppState& state)
{
    juce::StringArray references;
    std::unordered_set<std::string> unique;
    const auto retain = [&] (const juce::String& key)
    {
        if (key.isNotEmpty() && unique.insert (key.toStdString()).second) references.add (key);
    };
    for (const auto& track : state.library.getTracks()) retain (track.artworkCacheKey);
    for (const auto& track : state.playlist.getTracks()) retain (track.artworkCacheKey);
    for (const auto& saved : state.library.getPlaylists()) retain (saved.artworkCacheKey);
    savedArtworkReferences.insert (unique.begin(), unique.end());
    return references;
}

void PlayerController::acknowledgeSavedArtwork (juce::StringArray references)
{
    // A successful save rotates the old primary into the recovery snapshot.
    artworkReferencesKnown = true;
    savedArtworkReferences = std::move (durableArtworkReferences);
    durableArtworkReferences.clear();
    for (const auto& key : references)
    {
        durableArtworkReferences.insert (key.toStdString());
        savedArtworkReferences.insert (key.toStdString());
    }
    auto retired = std::exchange (deferredArtworkRemoval, {});
    discardUnreferencedArtwork (retired);
}

void PlayerController::inspectArtworkCache (ArtworkStore::Action action,
                                           std::function<void (ArtworkStore::Usage)> callback)
{
    ArtworkStore::References refs;
    const auto& config = sourceActions->view().configuration;
    refs.budget = config.artworkCacheBudget;
    if (action == ArtworkStore::Action::trim && refs.budget == 0)
    {
        if (! callback) return;
        action = ArtworkStore::Action::measure;
    }
    if (! artworkReferencesKnown)
    {
        ArtworkStore::Usage usage;
        usage.error = I18n::tr ("library.saveBeforeCleaningCovers");
        if (callback) callback (std::move (usage));
        return;
    }
    refs.retained = savedArtworkReferences;
    const bool keepPlaying = action == ArtworkStore::Action::trim || action == ArtworkStore::Action::cleanUnused;
    std::unordered_map<std::string, juce::File> localSources;
    const auto playing = getLoadedTrackId();
    const auto* selected = playlist.getSelectedTrack();
    const auto retain = [&] (const TrackItem& track, bool active)
    {
        if (keepPlaying && active && track.source.kind == TrackSource::Kind::catalog)
        {
            const auto identity = sourceActions->contentKey (track, "artwork");
            refs.pinned.insert (("source-" + identity).toStdString());
            refs.pinned.insert (("source-preview-" + identity).toStdString());
        }
        if (track.artworkCacheKey.isEmpty()) return;
        const auto key = track.artworkCacheKey.toStdString();
        refs.retained.insert (key);
        if (! track.artworkCacheKey.startsWith ("source-"))
        {
            if (! keepPlaying && ! track.source.isRemote() && track.available && track.file != juce::File())
            {
                refs.refetchable.insert (key);
                if (action == ArtworkStore::Action::clearCache) localSources.try_emplace (key, track.file);
            }
            return;
        }
        if (track.source.kind == TrackSource::Kind::catalog
            && (track.artworkUrl.isNotEmpty()
                ? SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (track.artworkUrl))
                : MusicSourceRuntime::available && OnlineMusicCatalog::contentSource (config, track.source.provider, "artwork") != nullptr))
            refs.refetchable.insert (key);
        else refs.pinned.insert (key);
        if (keepPlaying && active) refs.pinned.insert (key);
    };
    for (const auto& track : library.getTracks()) retain (track, false);
    for (const auto& track : playlist.getTracks()) retain (track, &track == selected || track.id == playing);
    for (const auto& edit : collectionUndo)
        for (const auto& track : edit.queue) retain (track, false);
    for (const auto& saved : library.getPlaylists())
        if (saved.artworkCacheKey.isNotEmpty())
        {
            refs.retained.insert (saved.artworkCacheKey.toStdString());
            refs.pinned.insert (saved.artworkCacheKey.toStdString());
        }
    for (const auto& source : config.importedSources)
        for (const auto& [provider, details] : source.providers)
        {
            const auto& web = details.account.website;
            if (web.profileID.isEmpty()) continue;
            for (const auto& item : web.saved)
            {
                const auto key = ArtworkStore::playlistCoverKey (web.profileID, item.id).toStdString();
                refs.retained.insert (key);
                refs.refetchable.insert (key);
            }
        }
    artworkJobs.addJob ([this, alive = lifetimeFlag, store = artworkStore, action, snapshot = std::move (refs),
                         local = std::move (localSources), done = std::move (callback)] () mutable
    {
        if (! alive->load()) return;
        // A missing device or removed sidecar can leave the cache as the only copy.
        if (! local.empty())
        {
            TrackMetadataReader reader;
            for (const auto& [key, file] : local)
            {
                if (! alive->load()) return;
                if (snapshot.pinned.contains (key) || ! store.resolve (juce::String (key)).existsAsFile()) continue;
                const auto metadata = reader.read (file, true);
                juce::String error;
                if (! metadata.ok || ArtworkStore::decodeImage (metadata.artworkData, std::numeric_limits<int>::max(), error).isNull())
                    snapshot.refetchable.erase (key);
            }
        }
        auto result = store.inspect (action, snapshot);
        if (done || result.error.isNotEmpty())
            juce::MessageManager::callAsync ([this, alive, usage = std::move (result), done]
            {
                if (! alive->load()) return;
                if (usage.error.isNotEmpty()) lastStatusMessage = usage.error;
                if (done) done (usage);
            });
    });
}

bool PlayerController::recoverQueueSources (const std::function<bool (const TrackItem&)>& affected)
{
    // Undo owns the state of removed occurrences until they rejoin the queue.
    for (auto& edit : collectionUndo)
        if (! edit.removedStates.empty())
            for (const auto& track : edit.queue)
                if (auto state = edit.removedStates.find (track.id);
                    state != edit.removedStates.end() && state->second != PlaylistModel::PlaybackState::unavailable
                    && affected (track))
                    state->second = PlaylistModel::PlaybackState::ready;

    bool changed = false;
    for (const auto& track : playlist.getTracks())
        if (track.available && ! playlist.canAdvanceTo (track) && affected (track))
        {
            clearQueueFailure (track.id);
            changed = true;
        }
    return changed;
}

void PlayerController::refreshQueueMetadata (const std::unordered_set<juce::String>& verified)
{
    radioExhausted = false;
    const auto refresh = [&] (TrackItem& occurrence)
    {
        if (const auto* canonical = library.getTrack (occurrence.libraryId))
            refreshOccurrence (occurrence, *canonical);
    };
    auto tracks = playlist.getTracks();
    for (auto& occurrence : tracks) refresh (occurrence);
    if (radioCandidate) refresh (*radioCandidate);
    playlist.replaceTracks (std::move (tracks));
    if (! verified.empty())
        recoverQueueSources ([&] (const TrackItem& track) { return verified.contains (track.libraryId); });
    ++playbackQueueRevision;
    refreshNormalizationGains();
}

void PlayerController::setLibraryTrackAvailable (const juce::String& occurrenceId, bool available)
{
    auto* candidate = radioCandidate && radioCandidate->id == occurrenceId ? &*radioCandidate : nullptr;
    const auto* occurrence = candidate ? candidate : playlist.getTrack (playlist.indexOfId (occurrenceId));
    if (occurrence == nullptr || (! available && occurrence->source.isRemote())) return;
    if (candidate) candidate->available = available;
    const auto canonicalId = occurrence->libraryId;
    if (const auto* canonical = library.getTrack (canonicalId))
    {
        if (canonical->available == available && occurrence->available == available) return;
        auto updated = *canonical;
        updated.available = available;
        library.replaceTrack (canonicalId, std::move (updated));
        playlist.setSourceAvailable (canonicalId, available);
    }
    else playlist.setTrackAvailable (occurrenceId, available);
}

juce::String PlayerController::addPreparedTracks (std::vector<TrackMetadataResult> prepared)
{
    juce::StringArray skipped, warnings, artworkCandidates;
    std::vector<TrackItem> inserted;
    std::unordered_set<std::string> insertedIds;
    for (auto& metadata : prepared)
    {
        const auto file = metadata.track.file;
        artworkCandidates.add (metadata.track.artworkCacheKey);
        if (! metadata.ok || ! metadata.track.available)
        {
            skipped.add (file.getFileName() + " (" + (metadata.error.isNotEmpty() ? I18n::diagnostic (metadata.error) : I18n::tr ("library.unreadable")) + ")");
            continue;
        }
        const auto* existing = library.findTrackByFile (file, metadata.track.cueRange);
        if (playlist.containsFile (file, metadata.track.cueRange)
            || (existing != nullptr && insertedIds.contains (existing->id.toStdString())))
        {
            skipped.add (file.getFileName() + I18n::tr ("library.alreadyInQueueSuffix"));
            continue;
        }
        const auto id = storePreparedLibraryTrack (metadata, warnings, artworkCandidates);
        insertedIds.insert (id.toStdString());
        auto occurrence = *library.getTrack (id);
        occurrence.id = juce::Uuid().toString();
        occurrence.libraryId = id;
        inserted.push_back (std::move (occurrence));
    }
    const auto count = static_cast<int> (inserted.size());
    if (count > 0)
    {
        synchronizePlayback();
        refreshQueueMetadata();
        for (auto& occurrence : inserted)
            refreshOccurrence (occurrence, *library.getTrack (occurrence.libraryId));
        playlist.insertTracks (playlist.size(), std::move (inserted));
        invalidateCollectionUndo ("queue");
        ++stateRevision;
        refreshUpcomingPlayback();
    }
    discardUnreferencedArtwork (artworkCandidates);
    lastStatusMessage = I18n::format (count == 1 ? "library.addedTrack" : "library.addedTracks", {{ "count", juce::String (count) }});
    if (! skipped.isEmpty()) lastStatusMessage += I18n::tr ("library.skippedPrefix") + skipped.joinIntoString (", ");
    if (! warnings.isEmpty()) lastStatusMessage += I18n::tr ("library.artworkWarningsPrefix") + warnings.joinIntoString (", ");
    return lastStatusMessage;
}

juce::String PlayerController::importPreparedTracks (std::vector<TrackMetadataResult> prepared,
                                                    const juce::String& target,
                                                    juce::String* warningMessage,
                                                    std::vector<juce::String>* queuedOccurrenceIds)
{
    if (queuedOccurrenceIds) queuedOccurrenceIds->clear();
    synchronizePlayback();
    std::vector<juce::String> ids;
    juce::StringArray skipped, warnings, artworkCandidates;
    for (auto& metadata : prepared)
    {
        artworkCandidates.add (metadata.track.artworkCacheKey);
        if (! metadata.ok || ! metadata.track.available)
        {
            skipped.add (metadata.track.file.getFileName() + " ("
                         + (metadata.error.isNotEmpty() ? I18n::diagnostic (metadata.error) : I18n::tr ("library.unreadable")) + ")");
            continue;
        }
        ids.push_back (storePreparedLibraryTrack (metadata, warnings, artworkCandidates));
    }
    juce::String destinationWarning;
    if (! ids.empty())
    {
        refreshQueueMetadata ({ ids.begin(), ids.end() });
        ++stateRevision;
        if (target == "queue")
        {
            if (! enqueueLibraryTracks (ids, false, {}, queuedOccurrenceIds)) destinationWarning = " " + lastStatusMessage;
        }
        else if (target == "favourites") setTrackFavourites (ids, true);
        else if (target.startsWith ("playlist:"))
        {
            const auto* destination = library.getPlaylist (playlistId (target));
            if ((destination == nullptr || ! destination->smartRules)
                && ! addTracksToSavedPlaylist (playlistId (target), ids))
                destinationWarning = I18n::tr ("library.importDestinationGone");
        }
        else if (target != "all")
            destinationWarning = I18n::tr ("library.importDestinationUnsupported");
        if (target != "queue" && ! refreshUpcomingPlayback()) destinationWarning += " " + lastStatusMessage;
    }
    discardUnreferencedArtwork (artworkCandidates);
    if (! skipped.isEmpty()) destinationWarning += I18n::tr ("library.skippedPrefix") + skipped.joinIntoString (", ");
    if (! warnings.isEmpty()) destinationWarning += I18n::tr ("library.artworkWarningsPrefix") + warnings.joinIntoString (", ");
    if (warningMessage != nullptr) *warningMessage = destinationWarning.trim();
    lastStatusMessage = I18n::format (ids.size() == 1 ? "library.importedTrackOne" : "library.importedTracks",
                                      {{ "count", juce::String (ids.size()) }}) + destinationWarning;
    return lastStatusMessage;
}

bool PlayerController::playDroppedTracks (std::vector<TrackMetadataResult> tracks, juce::String* warningMessage)
{
    std::vector<juce::String> dropped;
    const auto imported = importPreparedTracks (std::move (tracks), "queue", warningMessage, &dropped);
    juce::String playbackWarnings;
    for (const auto& id : dropped)
    {
        if (loadTrackById (id, true))
        {
            lastStatusMessage = imported + playbackWarnings;
            return true;
        }
        playbackWarnings += " " + lastStatusMessage;
        if (warningMessage != nullptr && ! pendingQueueSkips.contains (id))
            *warningMessage = (*warningMessage + " " + lastStatusMessage).trim();
    }
    return false;
}

juce::String PlayerController::importPreparedPlaylist (juce::String name,
                                                       std::vector<TrackMetadataResult> prepared,
                                                       juce::String* warningMessage)
{
    std::vector<PreparedPlaylist> playlists;
    playlists.push_back ({ std::move (name), std::move (prepared) });
    return importPreparedPlaylists (std::move (playlists), warningMessage);
}

juce::String PlayerController::importPreparedPlaylists (std::vector<PreparedPlaylist> playlists,
                                                        juce::String* warningMessage)
{
    if (warningMessage != nullptr) warningMessage->clear();
    if (playlists.empty()) return {};
    juce::StringArray artworkCandidates;
    if (std::any_of (playlists.begin(), playlists.end(), [] (const auto& item) { return item.name.trim().isEmpty(); }))
    {
        for (const auto& item : playlists)
            for (const auto& metadata : item.tracks) artworkCandidates.add (metadata.track.artworkCacheKey);
        discardUnreferencedArtwork (artworkCandidates);
        lastStatusMessage = I18n::tr ("library.enterAPlaylistNameMessage");
        return {};
    }

    synchronizePlayback();
    juce::StringArray warnings;
    juce::String firstId;
    size_t entryCount = 0;
    std::unordered_set<juce::String> verified;
    for (auto& item : playlists)
    {
        std::vector<juce::String> ids;
        ids.reserve (item.tracks.size());
        for (auto& metadata : item.tracks)
        {
            ids.push_back (storePreparedLibraryTrack (metadata, warnings, artworkCandidates));
            if (metadata.ok) verified.insert (ids.back());
        }
        auto id = library.createPlaylist (std::move (item.name), ids);
        if (firstId.isEmpty()) firstId = std::move (id);
        entryCount += ids.size();
    }
    refreshQueueMetadata (verified);
    ++stateRevision;
    discardUnreferencedArtwork (artworkCandidates);
    auto playbackWarning = refreshUpcomingPlayback() ? juce::String {} : " " + lastStatusMessage;
    if (! warnings.isEmpty()) playbackWarning += I18n::tr ("library.artworkWarningsPrefix") + warnings.joinIntoString (", ");
    if (warningMessage != nullptr) *warningMessage = playbackWarning.trim();
    lastStatusMessage = (playlists.size() == 1
        ? I18n::format (entryCount == 1 ? "library.importedPlaylistOneEntry" : "library.importedPlaylist",
                        {{ "count", juce::String (entryCount) }})
        : I18n::format (entryCount == 1 ? "library.importedPlaylistsOneEntry" : "library.importedPlaylists",
            { { "playlists", juce::String (playlists.size()) }, { "count", juce::String (entryCount) } })) + playbackWarning;
    return firstId;
}

juce::String PlayerController::createSavedPlaylist (juce::String name)
{
    const auto id = library.createPlaylist (std::move (name));
    if (id.isNotEmpty()) ++stateRevision;
    lastStatusMessage = id.isNotEmpty() ? I18n::tr ("library.playlistCreatedMessage") : I18n::tr ("library.enterAPlaylistNameMessage");
    return id;
}

juce::String PlayerController::createSmartPlaylist (juce::String name, const SmartPlaylistRules& rules)
{
    const auto validation = validateSmartPlaylistRules (rules);
    if (validation.failed()) { lastStatusMessage = validation.getErrorMessage(); return {}; }
    const auto id = library.createSmartPlaylist (std::move (name), rules);
    if (id.isNotEmpty()) ++stateRevision;
    lastStatusMessage = id.isNotEmpty() ? I18n::tr ("library.smartPlaylistCreatedMessage") : I18n::tr ("library.enterAPlaylistNameMessage");
    return id;
}

bool PlayerController::updateSmartPlaylist (const juce::String& id, juce::String name,
                                            const SmartPlaylistRules& rules)
{
    name = name.trim();
    const auto validation = validateSmartPlaylistRules (rules);
    const auto* saved = library.getPlaylist (id);
    if (saved == nullptr || ! saved->smartRules)
    { lastStatusMessage = I18n::tr ("library.theSmartPlaylistNoLongerExistsMessage"); return false; }
    if (name.isEmpty()) { lastStatusMessage = I18n::tr ("library.enterAPlaylistNameMessage"); return false; }
    if (validation.failed()) { lastStatusMessage = validation.getErrorMessage(); return false; }
    if (saved->name != name || *saved->smartRules != rules)
    {
        if (saved->name != name) library.renamePlaylist (id, std::move (name));
        library.setSmartPlaylistRules (id, rules);
        invalidateCollectionUndo ("playlist:" + id);
        ++stateRevision;
    }
    lastStatusMessage = I18n::tr ("library.smartPlaylistUpdatedMessage");
    return true;
}

juce::String PlayerController::materializeSmartPlaylist (const juce::String& id)
{
    const auto* saved = library.getPlaylist (id);
    const auto created = saved != nullptr ? library.materializeSmartPlaylist (id, saved->name + I18n::tr ("library.copySuffix")) : juce::String {};
    if (created.isNotEmpty()) ++stateRevision;
    lastStatusMessage = created.isNotEmpty() ? I18n::tr ("library.savedARegularPlaylistMessage") : I18n::tr ("library.chooseASmartPlaylistToCopyMessage");
    return created;
}

void PlayerController::choosePlaylistArtwork (const juce::String& id, juce::File imageFile,
                                               std::function<void(bool, const juce::String&)> callback)
{
    if (library.getPlaylist (id) == nullptr)
    {
        if (callback) callback (false, I18n::tr ("library.playlistNoLongerExistsMessage"));
        return;
    }
    const auto request = ++nextArtworkRequest;
    artworkRequests[id] = request;
    artworkJobs.addJob ([this, alive = lifetimeFlag, store = artworkStore, id, request,
                                image = std::move (imageFile), completion = std::move (callback)]
    {
        juce::String error, key;
        juce::MemoryBlock bytes;
        constexpr auto maxBytes = 20 * 1024 * 1024;
        if (auto stream = image.createInputStream())
        {
            stream->readIntoMemoryBlock (bytes, maxBytes + 1);
            key = store.store (juce::Uuid().toString(), bytes, error);
        }
        else error = I18n::tr ("library.couldNotReadTheCoverImageMessage");
        juce::MessageManager::callAsync ([this, alive, store, id, request, key, error, completion]
        {
            if (! alive->load()) { if (key.isNotEmpty()) static_cast<void> (store.remove (key)); return; }
            const auto found = artworkRequests.find (id);
            if (found == artworkRequests.end() || found->second != request)
            {
                if (key.isNotEmpty()) discardUnreferencedArtwork ({ key });
                return;
            }
            artworkRequests.erase (found);
            const auto* saved = library.getPlaylist (id);
            const auto previous = saved != nullptr ? saved->artworkCacheKey : juce::String {};
            const auto changed = key.isNotEmpty() && library.setPlaylistArtwork (id, key);
            discardUnreferencedArtwork ({ previous, key });
            if (changed) ++stateRevision;
            lastStatusMessage = changed ? I18n::tr ("library.playlistCoverUpdatedMessage") : saved == nullptr ? I18n::tr ("library.playlistNoLongerExistsMessage")
                : error.isNotEmpty() ? I18n::diagnostic (error) : I18n::tr ("library.chooseANonemptyPNGOrJPEGImageMessage");
            if (completion) completion (changed, lastStatusMessage);
        });
    });
}

void PlayerController::repairArtworkCache (const juce::File& file,
                                           std::function<void(bool, const juce::String&)> completion)
{
    const auto key = file.getFileNameWithoutExtension();
    if (key.isEmpty() || artworkStore.resolve (key) != file) return;
    const auto requestId = "repair:" + key;
    if (artworkRequests.contains (requestId)) return;

    std::vector<TrackItem> affected;
    for (const auto& track : library.getTracks())
        if (track.artworkCacheKey == key
            && ! (track.source.kind == TrackSource::Kind::catalog && key.startsWith ("source-")))
            affected.push_back (track);
    bool playlistsChanged = false;
    for (const auto& saved : library.getPlaylists())
        if (saved.artworkCacheKey == key)
            playlistsChanged |= library.setPlaylistArtwork (saved.id, {});
    if (playlistsChanged) ++stateRevision;
    if (affected.empty())
    {
        discardUnreferencedArtwork ({ key });
        if (completion) completion (playlistsChanged, {});
        return;
    }

    const auto request = ++nextArtworkRequest;
    artworkRequests[requestId] = request;
    artworkJobs.addJob ([this, alive = lifetimeFlag, store = artworkStore, key, requestId, request,
                        tracks = std::move (affected), playlistsChanged, callback = std::move (completion)]
    {
        struct Repair { TrackItem source; juce::String key, error; bool absent = false; };
        std::vector<Repair> repairs;
        TrackMetadataReader reader;
        for (const auto& track : tracks)
        {
            Repair repair { track, {}, {}, false };
            const auto metadata = reader.read (track.file, true);
            if (! metadata.ok) repair.error = metadata.error;
            else if (metadata.track.fileIdentity != track.fileIdentity
                     || metadata.track.fileSizeBytes != track.fileSizeBytes
                     || metadata.track.fileModifiedAtMs != track.fileModifiedAtMs)
                repair.error = I18n::tr ("library.artworkRepairFileChanged");
            else
            {
                repair.absent = metadata.track.artworkAbsent;
                if (! metadata.artworkData.isEmpty())
                    repair.key = store.store (juce::Uuid().toString(), metadata.artworkData, repair.error);
            }
            repairs.push_back (std::move (repair));
        }
        juce::MessageManager::callAsync ([this, alive, store, key, requestId, request, playlistsChanged,
                                         results = std::move (repairs), callback]
        {
            if (! alive->load())
            {
                for (const auto& repair : results)
                    if (repair.key.isNotEmpty()) static_cast<void> (store.remove (repair.key));
                return;
            }
            const auto found = artworkRequests.find (requestId);
            const auto currentRequest = found != artworkRequests.end() && found->second == request;
            if (currentRequest) artworkRequests.erase (found);
            bool changed = playlistsChanged;
            juce::String firstError;
            juce::StringArray candidates { key };
            for (const auto& repair : results)
            {
                if (repair.key.isNotEmpty()) candidates.add (repair.key);
                const auto* current = library.getTrack (repair.source.id);
                if (! currentRequest || current == nullptr || current->artworkCacheKey != key
                    || current->file != repair.source.file || current->fileIdentity != repair.source.fileIdentity
                    || current->fileSizeBytes != repair.source.fileSizeBytes
                    || current->fileModifiedAtMs != repair.source.fileModifiedAtMs) continue;
                auto updated = *current;
                updated.artworkCacheKey = repair.key;
                updated.artworkAbsent = repair.absent;
                changed |= library.replaceTrack (current->id, std::move (updated));
                if (firstError.isEmpty() && repair.error.isNotEmpty()) firstError = I18n::diagnostic (repair.error);
            }
            if (changed) { refreshQueueMetadata(); ++stateRevision; }
            discardUnreferencedArtwork (candidates);
            if (firstError.isNotEmpty()) lastStatusMessage = I18n::tr ("library.restoreArtworkError") + firstError;
            if (callback) callback (changed, firstError.isEmpty() ? juce::String{} : lastStatusMessage);
        });
    });
}

bool PlayerController::resetPlaylistArtwork (const juce::String& id)
{
    artworkRequests.erase (id);
    const auto* saved = library.getPlaylist (id);
    if (saved == nullptr) return false;
    const auto previous = saved->artworkCacheKey;
    const auto changed = library.setPlaylistArtwork (id, {});
    discardUnreferencedArtwork ({ previous });
    if (changed) ++stateRevision;
    lastStatusMessage = I18n::tr ("library.playlistCoverResetMessage");
    return changed;
}

bool PlayerController::renameSavedPlaylist (const juce::String& id, juce::String name)
{
    if (! library.renamePlaylist (id, std::move (name)))
    {
        lastStatusMessage = I18n::tr ("library.playlistRenameRequirements");
        return false;
    }
    ++stateRevision;
    lastStatusMessage = I18n::tr ("library.playlistRenamedMessage");
    return true;
}

juce::String PlayerController::duplicateSavedPlaylist (const juce::String& id)
{
    const auto* source = library.getPlaylist (id);
    if (source == nullptr) { lastStatusMessage = I18n::tr ("library.playlistNoLongerExistsMessage"); return {}; }
    const auto copy = library.duplicatePlaylist (id, source->displayName() + I18n::tr ("library.copySuffix"));
    ++stateRevision;
    lastStatusMessage = I18n::tr ("library.playlistDuplicatedMessage");
    return copy;
}

bool PlayerController::deleteSavedPlaylist (const juce::String& id)
{
    const auto* saved = library.getPlaylist (id);
    const auto previousArtwork = saved != nullptr ? saved->artworkCacheKey : juce::String {};
    if (! library.removePlaylist (id)) { lastStatusMessage = I18n::tr ("library.playlistNoLongerExistsMessage"); return false; }
    listeningProfiles.erase ("playlist:" + id);
    artworkRequests.erase (id);
    discardUnreferencedArtwork ({ previousArtwork });
    invalidateCollectionUndo ("playlist:" + id);
    if (libraryCollectionId == "playlist:" + id) libraryCollectionId = "all";
    ++stateRevision;
    lastStatusMessage = I18n::tr ("library.playlistDeletedMessage");
    return true;
}

bool PlayerController::moveSavedPlaylist (const juce::String& id, int toIndex)
{
    if (! library.movePlaylist (id, toIndex)) return false;
    ++stateRevision;
    lastStatusMessage = I18n::tr ("library.playlistsReorderedMessage");
    return true;
}

bool PlayerController::addTracksToSavedPlaylist (const juce::String& id,
                                                const std::vector<juce::String>& ids)
{
    if (const auto* saved = library.getPlaylist (id); saved != nullptr && saved->smartRules)
    {
        lastStatusMessage = I18n::tr ("library.smartPlaylistUsesRules");
        return false;
    }
    if (ids.empty() || library.addToPlaylist (id, ids).empty())
    {
        lastStatusMessage = I18n::tr ("library.playlistDestinationRequired");
        return false;
    }
    invalidateCollectionUndo ("playlist:" + id);
    refreshNormalizationGains();
    ++stateRevision;
    lastStatusMessage = I18n::tr ("library.tracksAddedToPlaylistMessage");
    return true;
}

bool PlayerController::setTrackFavourites (const std::vector<juce::String>& ids, bool favourite)
{
    if (ids.empty() || std::any_of (ids.begin(), ids.end(), [&] (const auto& id) { return library.getTrack (id) == nullptr; }))
    {
        lastStatusMessage = I18n::tr ("library.chooseTracksFromTheLibraryMessage");
        return false;
    }
    bool changed = false;
    for (const auto& id : ids) changed = library.setFavourite (id, favourite) || changed;
    if (changed)
    {
        invalidateCollectionUndo ("favourites");
        radioExhausted = false;
        refreshNormalizationGains();
        ++stateRevision;
    }
    lastStatusMessage = favourite ? I18n::tr ("library.tracksAddedToFavouritesMessage") : I18n::tr ("library.tracksRemovedFromFavouritesMessage");
    return true;
}

bool PlayerController::makeQueueOccurrences (const std::vector<juce::String>& ids,
                                             std::vector<TrackItem>& occurrences,
                                             const juce::String& sourceCollection)
{
    if (ids.empty()) { lastStatusMessage = I18n::tr ("library.chooseTracksFromTheLibraryMessage"); return false; }
    const auto origin = playlistId (sourceCollection);
    for (const auto& id : ids)
    {
        const auto* track = library.getTrack (id);
        if (track == nullptr) { lastStatusMessage = I18n::tr ("library.aSelectedTrackNoLongerExistsMessage"); return false; }
        auto occurrence = *track;
        occurrence.id = juce::Uuid().toString();
        occurrence.libraryId = id;
        occurrence.sourcePlaylistId = origin;
        occurrences.push_back (std::move (occurrence));
    }
    return true;
}

bool PlayerController::playQueueVersion (juce::String occurrenceId, juce::String libraryId)
{
    synchronizePlayback();
    const auto index = playlist.indexOfId (occurrenceId);
    const auto* entry = playlist.getTrack (index);
    if (! entry)
    {
        lastStatusMessage = I18n::tr ("library.entryRemoved");
        return false;
    }
    const auto versions = library.recordingVersions (entry->libraryId);
    const auto match = std::ranges::find (versions, libraryId, &TrackItem::id);
    if (match == versions.end() || ! RecordingVersions::canPlay (**match, &musicSources().view().configuration,
                                                                 isSystemPlaybackEnabled()))
    {
        lastStatusMessage = I18n::tr ("library.versionGone");
        return false;
    }
    auto tail = selectionTail (occurrenceId);
    if (libraryId == entry->libraryId) return startPlaybackAt (occurrenceId, true, std::move (tail));

    auto replacement = *entry;
    refreshOccurrence (replacement, **match);
    if (! playlist.replaceSource (index, std::move (replacement))) return false;
    const auto nextId = playlist.getTrack (index)->id;
    invalidateCollectionUndo ("queue");
    ++stateRevision;
    if (tail) std::ranges::replace (tail->trackIds, occurrenceId, nextId);
    return startPlaybackAt (nextId, true, std::move (tail));
}

bool PlayerController::playLibraryTracks (const std::vector<juce::String>& ids, int startIndex,
                                          const juce::String& sourceCollection)
{
    std::vector<TrackItem> occurrences;
    if (! makeQueueOccurrences (ids, occurrences, sourceCollection)) return false;
    if (startIndex < 0 || startIndex >= static_cast<int> (occurrences.size()))
    {
        lastStatusMessage = I18n::tr ("library.chooseATrackToPlayMessage");
        return false;
    }
    const auto& first = occurrences[static_cast<size_t> (startIndex)];
    if (isSystemPlaybackEnabled() && first.cueRange)
    {
        lastStatusMessage = I18n::tr ("library.disableSystemCue");
        return false;
    }
    const auto id = first.id;
    synchronizePlayback();
    radioExclusions.clear();
    playlist.replaceTracks (std::move (occurrences));
    // The initial cursor determines shuffle order, but history begins only when a reader is ready.
    playlist.previewTrack (startIndex);
    invalidateCollectionUndo ("queue");
    ++stateRevision;
    return startPlaybackAt (id, true);
}

bool PlayerController::enqueueLibraryTracks (const std::vector<juce::String>& ids, bool playNext,
                                             const juce::String& sourceCollection,
                                             std::vector<juce::String>* queuedOccurrenceIds)
{
    return insertLibraryTracks (ids, -1, playNext, sourceCollection, queuedOccurrenceIds);
}

bool PlayerController::insertLibraryTracks (const std::vector<juce::String>& ids, int beforeIndex, bool playNext,
                                           const juce::String& sourceCollection, std::vector<juce::String>* queuedOccurrenceIds)
{
    std::vector<TrackItem> occurrences;
    if (! makeQueueOccurrences (ids, occurrences, sourceCollection))
    {
        if (queuedOccurrenceIds) queuedOccurrenceIds->clear();
        return false;
    }
    synchronizePlayback();
    const auto index = beforeIndex >= 0 ? beforeIndex
                     : playNext && playlist.getSelectedIndex() >= 0 ? playlist.getSelectedIndex() + 1 : playlist.size();
    const auto prioritise = playNext && ! playlist.isEmpty();
    const auto count = static_cast<int> (occurrences.size());
    if (! playlist.insertTracks (index, std::move (occurrences)))
    {
        if (queuedOccurrenceIds) queuedOccurrenceIds->clear();
        lastStatusMessage = I18n::tr ("library.enqueueFailed");
        return false;
    }
    if (prioritise || queuedOccurrenceIds)
    {
        std::vector<juce::String> inserted;
        for (int i = 0; i < count; ++i) inserted.push_back (playlist.getTrack (index + i)->id);
        if (prioritise) playlist.prioritiseNextTracks (inserted);
        if (queuedOccurrenceIds) *queuedOccurrenceIds = std::move (inserted);
    }
    invalidateCollectionUndo ("queue");
    ++stateRevision;
    const auto prepared = refreshUpcomingPlayback();
    if (prepared) lastStatusMessage = playNext ? I18n::tr ("library.tracksAddedToPlayNextMessage") : I18n::tr ("library.tracksAppendedToQueueMessage");
    return prepared;
}

juce::String PlayerController::saveQueueAsPlaylist (juce::String name)
{
    if (playlist.isEmpty()) { lastStatusMessage = I18n::tr ("library.theQueueIsEmptyMessage"); return {}; }
    if (name.trim().isEmpty()) { lastStatusMessage = I18n::tr ("library.enterAPlaylistNameMessage"); return {}; }
    const auto id = library.createPlaylist (std::move (name));
    std::vector<juce::String> ids;
    for (const auto& track : playlist.getTracks()) ids.push_back (track.libraryId);
    library.addToPlaylist (id, ids);
    refreshNormalizationGains();
    ++stateRevision;
    lastStatusMessage = I18n::tr ("library.queueSavedAsAPlaylistMessage");
    return id;
}

PlayerController::CollectionEdit PlayerController::captureCollectionEdit (const juce::String& collection) const
{
    CollectionEdit edit;
    edit.collectionId = collection;
    if (collection == "queue")
    {
        edit.queue = playlist.getTracks();
        edit.pendingNextTracks = playlist.capturePendingNextTracks();
    }
    else if (collection == "favourites") edit.favourites = library.getFavouriteTrackIds();
    else if (const auto* saved = library.getPlaylist (playlistId (collection))) edit.entries = saved->entries;
    return edit;
}

void PlayerController::recordCollectionEdit (CollectionEdit edit)
{
    constexpr size_t maximumUndoEdits = 32;
    if (collectionUndo.size() == maximumUndoEdits) collectionUndo.erase (collectionUndo.begin());
    collectionUndo.push_back (std::move (edit));
}

void PlayerController::invalidateCollectionUndo (const juce::String& collection)
{
    std::erase_if (collectionUndo, [&] (const auto& edit) { return edit.collectionId == collection; });
}

bool PlayerController::finishQueueEdit()
{
    const auto loaded = playbackCoordinator.getLoadedTrackId();
    if (playlist.isEmpty() || (loaded.isNotEmpty() && playlist.indexOfId (loaded) < 0))
    {
        cancelRemotePlayback();
        audioEngine.unload();
        playbackCoordinator.loadFailed();
        playbackCheckpoint.reset ({}, 0.0);
        playbackPlan = {};
        playbackTracks.clear();
        failedPlaybackItems.clear();
        playbackGeneration = playbackSequence = 0;
        upcomingPlaybackDirty = false;
    }
    return refreshUpcomingPlayback();
}

bool PlayerController::removeUpcomingQueueEntries (const std::vector<juce::String>& ids)
{
    const AudioEngine::ScopedPlaybackEdit edit (audioEngine);
    synchronizePlayback();
    auto removable = ids;
    std::erase (removable, playbackCoordinator.getLoadedTrackId());
    if (removable.empty()) { lastStatusMessage = I18n::tr ("library.retainCurrentTrack"); return false; }
    return removeCollectionEntries ("queue", removable);
}

bool PlayerController::canMoveUpcomingQueueEntry (const juce::String& id, int direction) const
{
    if ((direction != -1 && direction != 1) || playlist.isShuffleEnabled()
        || playlist.getRepeatMode() != RepeatMode::off) return false;
    const auto visible = getPlaybackQueue();
    const auto found = std::find_if (visible.begin(), visible.end(), [&] (const auto& item) { return item.track.id == id; });
    if (found == visible.end() || found->current) return false;
    const auto target = static_cast<int> (found - visible.begin()) + direction;
    return juce::isPositiveAndBelow (target, visible.size()) && ! visible[static_cast<size_t> (target)].current;
}

bool PlayerController::moveUpcomingQueueEntry (const juce::String& id, int direction)
{
    const AudioEngine::ScopedPlaybackEdit edit (audioEngine);
    synchronizePlayback();
    if ((direction != -1 && direction != 1) || playlist.isShuffleEnabled()
        || playlist.getRepeatMode() != RepeatMode::off) return false;
    const auto visible = getPlaybackQueue();
    const auto found = std::find_if (visible.begin(), visible.end(), [&] (const auto& item) { return item.track.id == id; });
    if (found == visible.end() || found->current) return false;
    const auto target = static_cast<int> (found - visible.begin()) + direction;
    if (! juce::isPositiveAndBelow (target, visible.size()) || visible[static_cast<size_t> (target)].current) return false;
    const auto source = playlist.indexOfId (id);
    const auto destination = playlist.indexOfId (visible[static_cast<size_t> (target)].track.id);
    return moveTrack (source, destination);
}

bool PlayerController::removeCollectionEntries (const juce::String& collection,
                                                const std::vector<juce::String>& ids)
{
    if (ids.empty()) { lastStatusMessage = I18n::tr ("library.chooseEntriesToRemoveMessage"); return false; }
    if (collection == "queue") synchronizePlayback();
    auto undo = captureCollectionEdit (collection);
    bool changed = false;
    bool pausedForRemoval = false;
    if (collection == "queue")
    {
        const auto remove = [&]
        {
            for (const auto& id : ids)
                undo.removedStates.emplace (id, playlist.playbackState (id));
            return playlist.removeTracks (ids);
        };
        const auto loaded = playbackCoordinator.getLoadedTrackId();
        if (loaded.isNotEmpty() && std::find (ids.begin(), ids.end(), loaded) != ids.end())
        {
            pausedForRemoval = audioEngine.isPlaying();
            audioEngine.pause();
            const AudioEngine::ScopedPlaybackEdit edit (audioEngine);
            synchronizePlayback (audioEngine.getPlaybackProgress(), true, nullptr);
            changed = remove();
        }
        else changed = remove();
    }
    else if (collection == "favourites")
    {
        if (std::any_of (ids.begin(), ids.end(), [&] (const auto& id) { return ! library.isFavourite (id); })) return false;
        for (const auto& id : ids) changed = library.setFavourite (id, false) || changed;
    }
    else if (const auto* saved = library.getPlaylist (playlistId (collection)))
    {
        if (! containsEveryEntry (saved->entries, ids)) return false;
        changed = library.removeEntries (saved->id, ids);
    }
    if (! changed) { lastStatusMessage = I18n::tr ("library.cannotRemoveEntries"); return false; }
    if (collection == "queue" && radioEnabled)
    {
        if (playlist.isEmpty()) radioExclusions.clear();
        else
        {
            const std::set<juce::String> removed (ids.begin(), ids.end());
            for (const auto& track : undo.queue)
                if (removed.contains (track.id)) radioExclusions.insert (track.libraryId.toStdString());
        }
    }
    recordCollectionEdit (std::move (undo));
    ++stateRevision;
    if (collection == "queue" && ! finishQueueEdit()) return false;
    // The fade can cross a track boundary. Only a surviving occurrence retains play intent.
    if (pausedForRemoval && playbackCoordinator.getIntent() == TransportIntent::playing)
        audioEngine.play();
    lastStatusMessage = I18n::tr ("library.entriesRemovedMessage");
    return true;
}

bool PlayerController::moveCollectionEntries (const juce::String& collection,
                                              const std::vector<juce::String>& ids, int beforeIndex)
{
    if (ids.empty()) { lastStatusMessage = I18n::tr ("library.chooseEntriesToMoveMessage"); return false; }
    const auto* saved = library.getPlaylist (playlistId (collection));
    const auto valid = collection == "queue"
        ? beforeIndex >= 0 && beforeIndex <= playlist.size() && containsEveryEntry (playlist.getTracks(), ids)
        : saved != nullptr && beforeIndex >= 0 && beforeIndex <= static_cast<int> (saved->entries.size())
            && containsEveryEntry (saved->entries, ids);
    if (! valid) { lastStatusMessage = I18n::tr ("library.moveDestinationRequired"); return false; }
    if (collection == "queue") synchronizePlayback();
    auto undo = captureCollectionEdit (collection);
    bool changed = false;
    if (collection == "queue")
        changed = playlist.moveTracks (ids, beforeIndex) && ! sameOrder (undo.queue, playlist.getTracks());
    else changed = library.moveEntries (saved->id, ids, beforeIndex);
    if (! changed) { lastStatusMessage = I18n::tr ("library.collectionOrderUnchangedMessage"); return true; }
    recordCollectionEdit (std::move (undo));
    ++stateRevision;
    if (collection == "queue" && ! finishQueueEdit()) return false;
    lastStatusMessage = I18n::tr ("library.entriesReorderedMessage");
    return true;
}

bool PlayerController::sortCollectionEntries (const juce::String& collection,
                                              const juce::String& key, bool descending)
{
    if (key != "title" && key != "artist" && key != "album" && key != "duration")
    {
        lastStatusMessage = I18n::tr ("library.sortKeyRequired");
        return false;
    }
    const auto* saved = library.getPlaylist (playlistId (collection));
    if (saved != nullptr && saved->smartRules)
    {
        lastStatusMessage = I18n::tr ("library.smartEntriesFollowRules");
        return false;
    }
    if (collection != "queue" && saved == nullptr)
    {
        lastStatusMessage = I18n::tr ("library.sortDestinationRequired");
        return false;
    }
    const auto less = [&] (const TrackItem& a, const TrackItem& b)
    {
        const auto comparison = key == "duration" ? (a.durationSeconds < b.durationSeconds ? -1 : a.durationSeconds > b.durationSeconds ? 1 : 0)
            : (key == "artist" ? a.artist : key == "album" ? a.album : a.title)
                .compareIgnoreCase (key == "artist" ? b.artist : key == "album" ? b.album : b.title);
        return descending ? comparison > 0 : comparison < 0;
    };
    if (collection == "queue") synchronizePlayback();
    auto undo = captureCollectionEdit (collection);
    bool changed = false;
    if (collection == "queue")
    {
        auto sorted = playlist.getTracks();
        std::stable_sort (sorted.begin(), sorted.end(), less);
        changed = ! sameOrder (sorted, playlist.getTracks()) && playlist.replaceTracks (std::move (sorted));
    }
    else
    {
        auto sorted = saved->entries;
        std::stable_sort (sorted.begin(), sorted.end(), [&] (const auto& a, const auto& b)
            { return less (*library.getTrack (a.trackId), *library.getTrack (b.trackId)); });
        changed = library.replacePlaylistEntries (saved->id, std::move (sorted));
    }
    if (! changed) { lastStatusMessage = I18n::tr ("library.collectionOrderUnchangedMessage"); return true; }
    recordCollectionEdit (std::move (undo));
    ++stateRevision;
    if (collection == "queue" && ! finishQueueEdit()) return false;
    lastStatusMessage = I18n::tr ("library.entriesSortedMessage");
    return true;
}

bool PlayerController::canUndoCollectionEdit (const juce::String& collection) const
{
    return std::any_of (collectionUndo.begin(), collectionUndo.end(),
                        [&] (const auto& edit) { return edit.collectionId == collection; });
}

bool PlayerController::undoCollectionEdit (const juce::String& collection)
{
    const auto found = std::find_if (collectionUndo.rbegin(), collectionUndo.rend(),
                                   [&] (const auto& edit) { return edit.collectionId == collection; });
    if (found == collectionUndo.rend()) { lastStatusMessage = I18n::tr ("library.noCollectionEditToUndoMessage"); return false; }
    auto edit = *found;
    collectionUndo.erase (std::next (found).base());
    if (collection == "queue")
    {
        synchronizePlayback();
        // Undo restores membership and order. Playback may have advanced since this snapshot.
        for (auto& track : edit.queue)
            if (const auto* canonical = library.getTrack (track.libraryId))
            {
                if (canonical->available && (! track.available || canonical->file != track.file
                                             || canonical->fileStamp() != track.fileStamp()))
                    edit.removedStates.erase (track.id);
                refreshOccurrence (track, *canonical);
            }
        playlist.replaceTracks (std::move (edit.queue), edit.removedStates);
        playlist.restorePendingNextTracks (edit.pendingNextTracks);
    }
    else if (collection == "favourites")
    {
        const auto current = library.getFavouriteTrackIds();
        for (const auto& id : current) library.setFavourite (id, false);
        for (const auto& id : edit.favourites) library.setFavourite (id, true);
        radioExhausted = false;
    }
    else if (! library.replacePlaylistEntries (playlistId (collection), std::move (edit.entries))) return false;
    ++stateRevision;
    if (collection == "queue" && ! finishQueueEdit()) return false;
    lastStatusMessage = I18n::tr ("library.collectionEditUndoneMessage");
    return true;
}

bool PlayerController::relocateLibraryTrack (const juce::String& id, TrackMetadataResult replacement)
{
    juce::StringArray artworkCandidates { replacement.track.artworkCacheKey };
    const auto* existing = library.getTrack (id);
    if (existing && existing->cueRange && replacement.ok) CueSheet::restore (replacement, *existing);
    if (existing != nullptr) artworkCandidates.add (existing->artworkCacheKey);
    if (existing == nullptr || ! replacement.ok || ! replacement.track.available)
    {
        lastStatusMessage = replacement.error.isNotEmpty() ? I18n::diagnostic (replacement.error) : I18n::tr ("library.relocateReadableFile");
        discardUnreferencedArtwork (artworkCandidates);
        return false;
    }
    if (const auto* collision = library.findTrackByFile (replacement.track.file, replacement.track.cueRange);
        collision != nullptr && collision->id != id)
    {
        lastStatusMessage = I18n::tr ("library.fileAlreadyInLibrary");
        discardUnreferencedArtwork (artworkCandidates);
        return false;
    }
    replacement.track.id = id;
    if (replacement.track.artworkCacheKey.isEmpty() && artworkStore.isValid (existing->artworkCacheKey))
        replacement.track.artworkCacheKey = existing->artworkCacheKey;
    juce::StringArray warnings;
    if (replacement.artworkData.getSize() > 0)
    {
        juce::String error;
        const auto key = artworkStore.store (juce::Uuid().toString(), replacement.artworkData, error);
        if (key.isNotEmpty()) replacement.track.artworkCacheKey = key;
        else if (error.isNotEmpty()) warnings.add (I18n::diagnostic (error));
    }
    synchronizePlayback();
    library.replaceTrack (id, std::move (replacement.track));
    refreshQueueMetadata ({ id });
    discardUnreferencedArtwork (artworkCandidates);
    ++stateRevision;
    if (! refreshUpcomingPlayback()) return false;
    lastStatusMessage = I18n::tr ("library.trackLocationUpdatedMessage");
    if (! warnings.isEmpty()) lastStatusMessage += I18n::tr ("library.artworkWarningsPrefix") + warnings.joinIntoString (", ");
    return true;
}

bool PlayerController::editLibraryMetadata (const std::vector<juce::String>& ids, LibraryMetadataEdit changes)
{
    const auto result = library.editMetadata (ids, std::move (changes));
    if (result.failed())
    {
        lastStatusMessage = result.getErrorMessage();
        return false;
    }
    refreshQueueMetadata();
    ++stateRevision;
    lastStatusMessage = I18n::tr ("library.libraryDetailsSavedMessage");
    return true;
}

bool PlayerController::applyLibraryRelocations (const LibraryRelocationScan& scan)
{
    if (scan.cancelled || scan.error.isNotEmpty())
    {
        lastStatusMessage = scan.cancelled ? I18n::tr ("library.searchCancelledMessage") : scan.error;
        return false;
    }
    if (scan.missing == 0)
    {
        lastStatusMessage = I18n::tr ("library.allLocalSongsAreAvailableMessage");
        return true;
    }
    int updated = 0;
    if (! scan.matches.empty()) synchronizePlayback();
    for (const auto& match : scan.matches)
        if (library.applyRelocation (match)) ++updated;

    juce::String playbackWarning;
    if (updated > 0)
    {
        refreshQueueMetadata();
        ++stateRevision;
        if (! refreshUpcomingPlayback()) playbackWarning = lastStatusMessage;
    }
    lastStatusMessage = I18n::format ("library.locatedMissingSongs",
        { { "updated", juce::String (updated) }, { "missing", juce::String (scan.missing) } });
    const auto conflicts = static_cast<int> (scan.matches.size()) - updated;
    if (scan.ambiguous > 0) lastStatusMessage += I18n::format ("library.ambiguousSongs", {{ "count", juce::String (scan.ambiguous) }});
    if (scan.failed > 0) lastStatusMessage += I18n::format ("library.unverifiedSongs", {{ "count", juce::String (scan.failed) }});
    if (conflicts > 0) lastStatusMessage += I18n::format ("library.changedSongs", {{ "count", juce::String (conflicts) }});
    if (playbackWarning.isNotEmpty()) lastStatusMessage += " " + playbackWarning;
    return updated == scan.missing && playbackWarning.isEmpty();
}
