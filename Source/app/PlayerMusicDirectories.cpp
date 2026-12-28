#include "i18n/TranslationManager.h"
#include "i18n/LibraryDiagnostics.h"
#include "PlayerController.h"

#include "playlist/TrackFileIdentity.h"

#include <algorithm>
#include <unordered_map>

void PlayerController::setMusicDirectoryStatus (std::function<juce::String()> format)
{
    musicDirectoryStatus = std::move (format);
    lastStatusMessage = musicDirectoryStatus();
}

juce::String PlayerController::addMusicDirectory (const juce::File& folder)
{
    if (! folder.isDirectory())
    {
        setMusicDirectoryStatus ([] { return I18n::tr ("status.chooseAnAvailableMusicFolder"); });
        return {};
    }
    const auto identity = trackFileIdentity (folder);
    for (const auto& directory : musicDirectories)
        if (directory.folder == folder || trackFileIdentity (directory.folder) == identity)
        {
            setMusicDirectoryStatus ([] { return I18n::tr ("status.thisMusicFolderIsAlreadyManaged"); });
            return directory.id;
        }
    MusicDirectory directory;
    directory.folder = folder;
    musicDirectories.push_back (directory);
    ++stateRevision;
    setMusicDirectoryStatus ([] { return I18n::tr ("status.musicFolderAdded"); });
    return directory.id;
}

bool PlayerController::removeMusicDirectory (const juce::String& id)
{
    const auto removed = std::erase_if (musicDirectories, [&] (const auto& directory) { return directory.id == id; });
    if (removed == 0) return false;
    ++stateRevision;
    setMusicDirectoryStatus ([] { return I18n::tr ("status.folderMonitoringStoppedSongsAndPlaylistsAreKept"); });
    return true;
}

bool PlayerController::setMusicDirectoryAutomatic (const juce::String& id, bool enabled)
{
    for (auto& directory : musicDirectories)
        if (directory.id == id)
        {
            if (directory.automatic != enabled)
            {
                directory.automatic = enabled;
                ++stateRevision;
            }
            setMusicDirectoryStatus ([enabled]
            {
                return enabled ? I18n::tr ("status.automaticScanningEnabled") : I18n::tr ("status.automaticScanningPaused");
            });
            return true;
        }
    return false;
}

bool PlayerController::setMusicDirectoryExclusions (const juce::String& id, juce::StringArray rules)
{
    rules.trim();
    rules.removeEmptyStrings();
    rules.removeDuplicates (true);
    for (auto& directory : musicDirectories)
        if (directory.id == id)
        {
            if (directory.exclusions != rules)
            {
                directory.exclusions = std::move (rules);
                ++stateRevision;
            }
            setMusicDirectoryStatus ([] { return I18n::tr ("status.folderExclusionsSaved"); });
            return true;
        }
    return false;
}

bool PlayerController::applyMusicDirectoryScan (MusicDirectoryScanResult result)
{
    if (result.cancelled)
    {
        MusicDirectoryScanService::discardPreparedArtwork (result, artworkStore.root());
        setMusicDirectoryStatus ([] { return I18n::tr ("status.musicFolderScanCancelled"); });
        return false;
    }
    synchronizePlayback();
    auto nextTracks = library.getTracks();
    std::unordered_map<std::string, size_t> indices;
    for (size_t index = 0; index < nextTracks.size(); ++index)
        indices.emplace (nextTracks[index].id.toStdString(), index);
    juce::StringArray artworkCandidates = result.preparedArtworkKeys;
    bool changed = false;
    int updatedCount = 0, addedCount = 0, missingCount = 0;
    for (const auto& metadata : result.updates)
        if (const auto found = indices.find (metadata.track.id.toStdString()); found != indices.end())
        {
            auto& track = nextTracks[found->second];
            if (! metadata.ok && ! track.available && track.file == metadata.track.file) continue;
            artworkCandidates.add (track.artworkCacheKey);
            auto replacement = metadata.track;
            replacement.addedAtMs = track.addedAtMs;
            retainLibraryMetadata (replacement, track);
            replacement.libraryId.clear();
            track = std::move (replacement);
            if (metadata.ok) ++updatedCount;
            changed = true;
        }
    for (const auto& id : result.missingTrackIds)
        if (const auto found = indices.find (id.toStdString()); found != indices.end())
            if (auto& track = nextTracks[found->second]; track.available)
            {
                track.available = false;
                ++missingCount;
                changed = true;
            }

    // Commit all existing paths together, including swaps, before resolving new files by path.
    if (changed && ! library.restore (std::move (nextTracks), library.getPlaylists(), library.getFavouriteTrackIds(), library.getPlayHistory()))
    {
        discardUnreferencedArtwork (artworkCandidates);
        setMusicDirectoryStatus ([] { return I18n::tr ("status.theScannedMusicCouldNotBeAppliedTo"); });
        return false;
    }
    juce::StringArray warnings = result.artworkWarnings;
    for (auto& metadata : result.updates)
        if (! indices.contains (metadata.track.id.toStdString()))
        {
            const auto previousSize = library.getTracks().size();
            const auto stored = storePreparedLibraryTrack (metadata, warnings, artworkCandidates);
            if (stored.isEmpty()) continue;
            if (library.getTracks().size() != previousSize) ++addedCount;
            else if (metadata.ok) ++updatedCount;
            changed = true;
        }
    juce::String playbackWarning;
    if (changed)
    {
        refreshQueueMetadata();
        ++stateRevision;
        if (! refreshUpcomingPlayback()) playbackWarning = lastStatusMessage;
    }
    discardUnreferencedArtwork (artworkCandidates);
    const bool incomplete = std::any_of (result.roots.begin(), result.roots.end(), [] (const auto& root)
        { return root.status != MusicDirectoryScanRootReport::Status::complete; });
    warnings.addArray (result.errors);
    if (playbackWarning.isNotEmpty()) warnings.add (playbackWarning);
    // Retain only the report, never the tracks or artwork prepared by the scanner.
    setMusicDirectoryStatus ([incomplete, addedCount, updatedCount, missingCount, unchanged = result.unchangedFiles,
                              excluded = result.excludedEntries, failed = result.failedFiles,
                              examples = result.excludedExamples.joinIntoString (", "), diagnostics = std::move (warnings)]
    {
        auto message = incomplete ? I18n::tr ("status.scanIncomplete") : I18n::tr ("status.scanComplete");
        message += I18n::format ("status.scanSummary",
            {{ "added", juce::String (addedCount) }, { "updated", juce::String (updatedCount) },
             { "missing", juce::String (missingCount) }, { "unchanged", juce::String (unchanged) },
             { "excluded", juce::String (excluded) }, { "failed", juce::String (failed) }});
        if (examples.isNotEmpty())
            message += I18n::format ("status.excluded", {{"examples", examples}});
        for (const auto& warning : diagnostics) message += " " + I18n::libraryDiagnostic (warning);
        return message;
    });
    return playbackWarning.isEmpty();
}
