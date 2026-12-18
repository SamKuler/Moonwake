#include "audio/ObjectAudioReader.h"
#include "MusicDirectoryScanService.h"
#include "CueSheet.h"

#include "LibraryReadBatch.h"

#include "platform/FilesystemPath.h"

#include "playlist/TrackFileIdentity.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <utility>

namespace
{
bool matchesStamp (const TrackItem& track, const TrackFileStamp& stamp)
{
    return (track.inspectedPresentation || ! ObjectAudio::requiresProbe (track.file))
        && track.fileIdentity.isNotEmpty() && track.fileIdentity == stamp.identity
        && track.fileSizeBytes == stamp.size && track.fileModifiedAtMs == stamp.modifiedAtMs;
}

void preserveLibraryFields (TrackItem& update, const TrackItem& known)
{
    update.id = known.id;
    update.libraryId = known.libraryId;
    update.addedAtMs = known.addedAtMs;
    update.reservedEffectChainState = known.reservedEffectChainState;
}

void discardCancelledResult (MusicDirectoryScanResult& result)
{
    result.cancelled = true;
    result.updates.clear();
    result.missingTrackIds.clear();
    result.preparedArtworkKeys.clear();
    for (auto& root : result.roots)
        if (root.status == MusicDirectoryScanRootReport::Status::complete)
            root.status = MusicDirectoryScanRootReport::Status::cancelled;
}
} // namespace

struct MusicDirectoryScanService::Operation
{
    explicit Operation (ArtworkStore store) : artworkStore (std::move (store)) {}

    void discardArtwork()
    {
        const std::lock_guard lock (artworkMutex);
        for (const auto& key : preparedArtworkKeys)
            static_cast<void> (artworkStore.remove (key));
        preparedArtworkKeys.clear();
    }

    std::atomic_bool cancelled { false };
    std::atomic_bool busy { false };
    ArtworkStore artworkStore;
    std::mutex artworkMutex;
    juce::StringArray preparedArtworkKeys;
};

MusicDirectoryScanService::MusicDirectoryScanService (juce::File root,
                                                      LibraryDiscoveryLimits limits)
    : juce::Thread ("Moonwake Music Directory Scan"), artworkStore (std::move (root)),
      discoveryLimits (limits), operation (std::make_shared<Operation> (artworkStore))
{
}

MusicDirectoryScanService::~MusicDirectoryScanService()
{
    cancel();
    static_cast<void> (waitForThreadToExit (-1));
    operation->discardArtwork();
}

bool MusicDirectoryScanService::start (std::vector<MusicDirectory> directories,
                                       std::vector<TrackItem> known,
                                       ProgressCallback progress,
                                       CompletionCallback completion, bool automaticOnly)
{
    if (directories.empty() || ! completion || isRunning()) return false;
    if (isThreadRunning() && ! waitForThreadToExit (1000)) return false;

    operation = std::make_shared<Operation> (artworkStore);
    operation->busy.store (true);
    pendingDirectories = std::move (directories);
    onlyAutomatic = automaticOnly;
    pendingKnownTracks = std::move (known);
    progressCallback = std::move (progress);
    completionCallback = std::move (completion);
    if (startThread()) return true;

    pendingDirectories.clear();
    pendingKnownTracks.clear();
    progressCallback = {};
    completionCallback = {};
    operation->busy.store (false);
    return false;
}

void MusicDirectoryScanService::cancel()
{
    operation->cancelled.store (true);
    signalThreadShouldExit();
}

bool MusicDirectoryScanService::isRunning() const noexcept
{
    return operation->busy.load();
}

void MusicDirectoryScanService::discardPreparedArtwork (MusicDirectoryScanResult& result,
                                                         const juce::File& root)
{
    const ArtworkStore store (root);
    for (const auto& key : result.preparedArtworkKeys)
        static_cast<void> (store.remove (key));
    result.preparedArtworkKeys.clear();
}

void MusicDirectoryScanService::run()
{
    MusicDirectoryScanResult result;
    const auto lifecycle = operation;
    const auto cancelled = [&] { return lifecycle->cancelled.load() || threadShouldExit(); };
    auto activeDirectories = pendingDirectories;
    if (onlyAutomatic) std::erase_if (activeDirectories, [] (const auto& directory) { return ! directory.automatic; });
    std::set<juce::String> excludedIdentities;
    std::map<juce::String, const TrackItem*> knownByPath;
    std::map<juce::String, std::vector<const TrackItem*>> knownByIdentity;
    for (const auto& track : pendingKnownTracks)
    {
        if (track.source.isRemote()) continue;
        if (excludedFromMusicDirectories (track.file, activeDirectories)
            || (onlyAutomatic && excludedFromMusicDirectories (track.file, pendingDirectories)))
        {
            if (track.fileIdentity.isNotEmpty()) excludedIdentities.insert (track.fileIdentity);
            continue;
        }
        knownByPath.emplace (track.file.getFullPathName(), &track);
        if (track.fileIdentity.isNotEmpty()) knownByIdentity[track.fileIdentity].push_back (&track);
    }

    postProgress ({ MusicDirectoryScanProgress::Stage::discovering, 0, 0, {} });
    std::map<juce::String, juce::File> filesByIdentity;
    for (const auto& directory : activeDirectories)
    {
        MusicDirectoryScanRootReport report;
        report.directoryId = directory.id;
        report.folder = directory.folder;
        report.status = MusicDirectoryScanRootReport::Status::complete;
        const auto addError = [&] (const juce::String& message)
        {
            report.status = MusicDirectoryScanRootReport::Status::incomplete;
            report.errors.addIfNotAlreadyThere (message);
        };
        const auto rootPath = directory.folder.getFullPathName();
        const auto nativeRoot = nativeFilesystem::toNativePath (directory.folder);
        std::error_code error;
        const auto rootStatus = std::filesystem::status (nativeRoot, error);
        if (cancelled())
            report.status = MusicDirectoryScanRootReport::Status::cancelled;
        else if (error || ! std::filesystem::is_directory (rootStatus))
        {
            report.status = (! std::filesystem::exists (rootStatus)
                              && (! error || error == std::errc::no_such_file_or_directory))
                ? MusicDirectoryScanRootReport::Status::offline
                : MusicDirectoryScanRootReport::Status::incomplete;
            report.errors.add (rootPath + " (" + (error ? juce::String (error.message())
                                                       : juce::String ("directory is unavailable")) + ")");
        }
        else
        {
            const auto rootIdentity = trackFileIdentity (directory.folder);
            std::filesystem::recursive_directory_iterator iterator (nativeRoot, error);
            const std::filesystem::recursive_directory_iterator end;
            if (error) addError (rootPath + " (" + juce::String (error.message()) + ")");
            std::set<juce::String> rootFiles;
            int visitedEntries = 0;
            while (! error && iterator != end && ! cancelled())
            {
                if (++visitedEntries > juce::jmax (1, discoveryLimits.maximumEntries))
                {
                    addError (rootPath + " (directory-entry safety limit reached)");
                    break;
                }

                const auto entryPath = nativeFilesystem::fromNativePath (iterator->path()).getFullPathName();
                std::error_code entryError;
                const auto entryStatus = iterator->symlink_status (entryError);
                if (entryError)
                    addError (entryPath + " (" + juce::String (entryError.message()) + ")");
                else if (directory.excludes (juce::File (entryPath)))
                {
                    iterator.disable_recursion_pending();
                    ++result.excludedEntries;
                    if (result.excludedExamples.size() < 3)
                        result.excludedExamples.add (entryPath);
                }
                else if (std::filesystem::is_symlink (entryStatus)
                         && iterator->is_directory (entryError))
                {
                    iterator.disable_recursion_pending();
                    addError (entryPath + " (symbolic-link directory was not traversed)");
                }
                else if (std::filesystem::is_directory (entryStatus)
                         && iterator.depth() >= juce::jmax (0, discoveryLimits.maximumDepth))
                {
                    iterator.disable_recursion_pending();
                    addError (entryPath + " (directory-depth safety limit reached)");
                }
                else if (iterator->is_regular_file (entryError))
                {
                    const juce::File file (entryPath);
                    if (LibraryImportService::isSupportedAudioExtension (file.getFileExtension()))
                    {
                        const auto identity = trackFileIdentity (file);
                        rootFiles.insert (identity);
                        const auto existing = filesByIdentity.find (identity);
                        if (existing == filesByIdentity.end())
                        {
                            if (static_cast<int> (filesByIdentity.size())
                                >= juce::jmax (1, discoveryLimits.maximumFiles))
                            {
                                addError (rootPath + " (file-count safety limit reached)");
                                break;
                            }
                            filesByIdentity.emplace (identity, file);
                        }
                        else if (knownByPath.contains (entryPath)
                                 && ! knownByPath.contains (existing->second.getFullPathName()))
                            existing->second = file;
                    }
                }
                if (entryError)
                    addError (entryPath + " (" + juce::String (entryError.message()) + ")");
                iterator.increment (error);
                if (error) addError (rootPath + " (" + juce::String (error.message()) + ")");
            }
            report.discoveredFiles = static_cast<int> (rootFiles.size());
            if (cancelled()) report.status = MusicDirectoryScanRootReport::Status::cancelled;
            else if (! directory.folder.isDirectory()
                     || trackFileIdentity (directory.folder) != rootIdentity)
                addError (rootPath + " (directory changed during discovery)");
        }
        for (const auto& message : report.errors) result.errors.addIfNotAlreadyThere (message);
        result.roots.push_back (std::move (report));
    }

    std::vector<juce::File> files;
    files.reserve (filesByIdentity.size());
    for (const auto& [identity, file] : filesByIdentity)
    {
        juce::ignoreUnused (identity);
        files.push_back (file);
    }
    std::sort (files.begin(), files.end(), [] (const auto& left, const auto& right)
    {
        return left.getFullPathName().compareNatural (right.getFullPathName(), true) < 0;
    });
    result.discoveredFiles = static_cast<int> (files.size());
    const auto completeDiscovery = std::all_of (result.roots.begin(), result.roots.end(), [] (const auto& root)
    {
        return root.status == MusicDirectoryScanRootReport::Status::complete;
    });
    struct ReadRequest
    {
        size_t fileIndex;
        TrackFileStamp stamp;
        const TrackItem* known;
        std::vector<const TrackItem*> records;
    };
    std::vector<ReadRequest> requests;
    std::vector<std::vector<TrackMetadataResult>> updates (files.size());
    std::vector<juce::String> errors (files.size()), artworkWarnings (files.size());
    std::set<juce::String> seenTrackIds;
    for (size_t index = 0; index < files.size() && ! cancelled(); ++index)
    {
        const auto& file = files[index];
        const auto before = trackFileStamp (file);
        const auto identityMatch = knownByIdentity.find (before.identity);
        const auto pathMatch = knownByPath.find (file.getFullPathName());
        const auto pathMatchHasMoved = pathMatch != knownByPath.end()
            && pathMatch->second->fileIdentity != before.identity
            && filesByIdentity.contains (pathMatch->second->fileIdentity);
        const auto exactIdentityPath = pathMatch != knownByPath.end()
            && pathMatch->second->fileIdentity == before.identity;
        const TrackItem* known = identityMatch != knownByIdentity.end()
            ? (exactIdentityPath ? pathMatch->second : identityMatch->second.front())
            : pathMatch != knownByPath.end() && ! pathMatchHasMoved ? pathMatch->second : nullptr;
        if (known == nullptr && excludedIdentities.contains (before.identity))
        {
            // An unknown alias would otherwise upsert the excluded canonical recording.
            ++result.excludedEntries;
            if (result.excludedExamples.size() < 3) result.excludedExamples.add (file.getFullPathName());
            continue;
        }
        if (known != nullptr) seenTrackIds.insert (known->id);

        if (! completeDiscovery && ! pathMatchHasMoved && pathMatch != knownByPath.end()
            && pathMatch->second->fileIdentity.isNotEmpty()
            && ! pathMatch->second->fileIdentity.startsWith ("path:")
            && pathMatch->second->fileIdentity != before.identity)
        {
            seenTrackIds.insert (pathMatch->second->id);
            errors[index] = file.getFullPathName()
                + " (file identity changed; refresh deferred until directory discovery is complete)";
            continue;
        }

        std::vector<const TrackItem*> records;
        if (known != nullptr)
        {
            records.push_back (known);
            if (const auto aliases = knownByIdentity.find (known->fileIdentity); aliases != knownByIdentity.end())
                for (const auto* alias : aliases->second)
                    if (alias != known && (alias->file == known->file
                        || (alias->file.existsAsFile() && trackFileIdentity (alias->file) == before.identity)))
                    {
                        records.push_back (alias);
                        seenTrackIds.insert (alias->id);
                    }
        }
        if (! records.empty() && std::all_of (records.begin(), records.end(), [&] (const auto* record)
            { return record->available && matchesStamp (*record, before)
                && (record->artist.isEmpty() || ! record->artists.isEmpty()); }))
        {
            if (known->file != file)
            {
                for (const auto* record : records)
                    if (record->file == known->file)
                    {
                        TrackMetadataResult moved;
                        moved.ok = true;
                        moved.track = *record;
                        moved.track.file = file;
                        updates[index].push_back (std::move (moved));
                    }
            }
            else ++result.unchangedFiles;
            continue;
        }

        requests.push_back ({ index, before, known, std::move (records) });
    }

    std::atomic_int metadataReads { 0 };
    std::vector<juce::String> artworkKeys (requests.size());
    readLibraryBatch (requests.size(), cancelled,
        [&] (size_t requestIndex, TrackMetadataReader& reader, ArtworkStore::EncodingCache& encoding)
        {
            const auto& request = requests[requestIndex];
            const auto index = request.fileIndex;
            const auto& file = files[index];
            const auto& before = request.stamp;
            const auto* known = request.known;
            ++metadataReads;
            auto metadata = reader.read (file, true, cancelled, known && known->cueRange ? nullptr : known);
            if (cancelled()) return;
            if (before.identity.isEmpty() || before != trackFileStamp (file))
            {
                metadata.ok = false;
                metadata.error = "Audio file changed while its metadata was being read.";
            }
            if (! metadata.ok)
            {
                errors[index] = file.getFullPathName() + " (" + metadata.error + ")";
                for (const auto* record : request.records)
                {
                    TrackMetadataResult failed;
                    failed.track = *record;
                    if (record->file == known->file) failed.track.file = file;
                    failed.track.available = false;
                    failed.error = metadata.error;
                    updates[index].push_back (std::move (failed));
                }
                return;
            }

            metadata.track.fileIdentity = before.identity;
            metadata.track.fileSizeBytes = before.size;
            metadata.track.fileModifiedAtMs = before.modifiedAtMs;
            if (! metadata.artworkData.isEmpty() && artworkStore.root() != juce::File())
            {
                juce::String artworkError;
                metadata.track.artworkCacheKey = artworkStore.store (
                    "scan-" + juce::Uuid().toString(), metadata.artworkData, artworkError, &encoding);
                metadata.artworkData = {};
                if (metadata.track.artworkCacheKey.isNotEmpty())
                {
                    artworkKeys[requestIndex] = metadata.track.artworkCacheKey;
                    const std::lock_guard lock (lifecycle->artworkMutex);
                    lifecycle->preparedArtworkKeys.add (metadata.track.artworkCacheKey);
                }
                else if (artworkError.isNotEmpty())
                    artworkWarnings[index] = file.getFullPathName() + " (" + artworkError + ")";
            }
            const auto refresh = [&] (TrackMetadataResult& update, const TrackItem& record)
            {
                if (record.cueRange)
                {
                    CueSheet::restore (update, record);
                    if (! update.ok) errors[index] = update.error;
                }
                preserveLibraryFields (update.track, record);
            };
            for (const auto* record : request.records)
                if (record != known)
                {
                    auto alias = metadata;
                    const auto path = record->file == known->file ? file : record->file;
                    if (trackFileStamp (path) != before)
                    {
                        alias.ok = false;
                        alias.track = *record;
                        alias.track.available = false;
                        alias.artworkData = {};
                        alias.error = "Linked audio file changed while its metadata was being read.";
                        if (errors[index].isNotEmpty()) errors[index] += "; ";
                        errors[index] += record->file.getFullPathName() + " (" + alias.error + ")";
                    }
                    else
                    {
                        refresh (alias, *record);
                        alias.track.file = path;
                    }
                    updates[index].push_back (std::move (alias));
                }
            if (known) refresh (metadata, *known);
            updates[index].push_back (std::move (metadata));
        },
        [&] (size_t completed, size_t index)
        {
            postProgress ({ MusicDirectoryScanProgress::Stage::reading,
                static_cast<int> (files.size() - requests.size() + completed), result.discoveredFiles,
                files[requests[index].fileIndex].getFileName() });
        });
    result.metadataReads = metadataReads.load();
    for (const auto& key : artworkKeys)
        if (key.isNotEmpty()) result.preparedArtworkKeys.add (key);
    for (size_t index = 0; index < files.size(); ++index)
    {
        if (errors[index].isNotEmpty())
        {
            ++result.failedFiles;
            result.errors.add (errors[index]);
        }
        if (artworkWarnings[index].isNotEmpty()) result.artworkWarnings.add (artworkWarnings[index]);
        for (auto& update : updates[index]) result.updates.push_back (std::move (update));
    }

    if (! cancelled())
        for (const auto& known : pendingKnownTracks)
        {
            if (known.source.isRemote() || seenTrackIds.contains (known.id)) continue;
            for (size_t index = 0; index < result.roots.size(); ++index)
                if (result.roots[index].status == MusicDirectoryScanRootReport::Status::complete
                    && known.file.isAChildOf (activeDirectories[index].folder)
                    && ! activeDirectories[index].excludes (known.file))
                {
                    result.missingTrackIds.addIfNotAlreadyThere (known.id);
                    break;
                }
        }

    if (cancelled())
    {
        lifecycle->discardArtwork();
        discardCancelledResult (result);
    }
    auto handler = std::move (completionCallback);
    progressCallback = {};
    pendingDirectories.clear();
    pendingKnownTracks.clear();
    if (! juce::MessageManager::callAsync (
        [lifecycle, completion = std::move (handler), completed = std::move (result)] () mutable
        {
            if (lifecycle->cancelled.load())
            {
                lifecycle->discardArtwork();
                discardCancelledResult (completed);
            }
            else
            {
                const std::lock_guard lock (lifecycle->artworkMutex);
                lifecycle->preparedArtworkKeys.clear();
            }
            if (completion) completion (std::move (completed));
            lifecycle->busy.store (false);
        }))
    {
        lifecycle->discardArtwork();
        lifecycle->busy.store (false);
    }
}

void MusicDirectoryScanService::postProgress (MusicDirectoryScanProgress progress) const
{
    const auto callback = progressCallback;
    if (! callback) return;
    const auto lifecycle = operation;
    juce::MessageManager::callAsync ([lifecycle, callback, snapshot = std::move (progress)]
    {
        if (! lifecycle->cancelled.load()) callback (snapshot);
    });
}
