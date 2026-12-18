#include "LibraryImportService.h"
#include "app/LibraryFileAccess.h"

#include "CueSheet.h"
#include "LibraryReadBatch.h"

#include "platform/FilesystemPath.h"

#include "playlist/PlaylistFile.h"
#include "playlist/TrackFileIdentity.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace
{
void discardImportedTracks (LibraryImportResult& result, const ArtworkStore& artworkStore)
{
    for (const auto& key : result.preparedArtwork)
        static_cast<void> (artworkStore.remove (key));
    result.preparedArtwork.clear();
    result.tracks.clear();
    result.assignedReviewRows = 0;
    result.reviewRows.clear();
    result.reviewLibrary.clear();
}

} // namespace

void LibraryImportResult::choosePlaylistTrack (size_t row, std::optional<size_t> libraryIndex, bool includeRepeats)
{
    const auto assign = [&] (PlaylistFileReviewRow& item)
    {
        if (item.choice) --assignedReviewRows;
        item.choice = libraryIndex;
        if (item.choice) ++assignedReviewRows;
    };
    auto& current = reviewRows[row];
    if (! includeRepeats) return assign (current);
    for (auto& item : reviewRows)
        if (item.title == current.title && item.artist == current.artist && item.album == current.album)
            assign (item);
}

void LibraryImportResult::applyPlaylistChoices()
{
    std::vector<TrackMetadataResult> resolved;
    resolved.reserve (tracks.size() + assignedReviewRows);
    size_t next = 0;
    for (const auto& row : reviewRows)
    {
        if (! row.choice) continue;
        while (next < row.beforeEntry) resolved.push_back (std::move (tracks[next++]));
        resolved.push_back ({ true, reviewLibrary[*row.choice], {}, {} });
        if (! playlistGroups.empty()) ++playlistGroups[row.groupIndex].count;
    }
    while (next < tracks.size()) resolved.push_back (std::move (tracks[next++]));
    tracks = std::move (resolved);
    size_t offset = 0;
    for (auto& group : playlistGroups)
    {
        group.firstEntry = offset;
        offset += group.count;
    }
    assignedReviewRows = 0;
    reviewRows.clear();
    reviewLibrary.clear();
}

LibraryImportService::LibraryImportService (juce::File artworkCacheRoot, LibraryFileAccess* access)
    : juce::Thread ("Moonwake Library Import"),
      artworkStore (std::move (artworkCacheRoot))
   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
      , fileAccess (access)
   #endif
{
   #if ! JUCE_MAC || ! MOONWAKE_DISTRIBUTION_APPSTORE
    juce::ignoreUnused (access);
   #endif
}

LibraryImportService::~LibraryImportService()
{
    cancel();
    static_cast<void> (waitForThreadToExit (-1));
}

bool LibraryImportService::start (juce::Array<juce::File> inputs,
                                  ProgressCallback progress,
                                  CompletionCallback completion,
                                  InputPurpose purpose,
                                  std::vector<TrackItem> playlistLibrary)
{
    return startImport (std::move (inputs), {}, purpose, std::move (progress), std::move (completion),
                        std::move (playlistLibrary));
}

bool LibraryImportService::startPlaylist (juce::File playlistFile,
                                          ProgressCallback progress,
                                          CompletionCallback completion,
                                          std::vector<TrackItem> playlistLibrary)
{
    return startImport ({}, std::move (playlistFile), InputPurpose::library, std::move (progress),
                        std::move (completion), std::move (playlistLibrary));
}

bool LibraryImportService::startImport (juce::Array<juce::File> inputs,
                                       juce::File playlistFile,
                                       InputPurpose purpose,
                                       ProgressCallback progress,
                                       CompletionCallback completion,
                                       std::vector<TrackItem> playlistLibrary)
{
    if ((inputs.isEmpty() && playlistFile == juce::File()) || ! completion)
        return false;

    if (completionPending->load())
        return false;

    if (isThreadRunning() && ! waitForThreadToExit (1000))
        return false;

    bool expected = false;
    if (! completionPending->compare_exchange_strong (expected, true))
        return false;

    pendingInputs = std::move (inputs);
    pendingPlaylistFile = std::move (playlistFile);
    pendingPlaylistLibrary = std::move (playlistLibrary);
    inputPurpose = purpose;
    progressCallback = std::move (progress);
    completionCallback = std::move (completion);
    cancellationRequested->store (false);
    if (! startThread())
    {
        pendingInputs.clear();
        pendingPlaylistFile = juce::File {};
        pendingPlaylistLibrary.clear();
        progressCallback = {};
        completionCallback = {};
        completionPending->store (false);
        return false;
    }
    return true;
}

void LibraryImportService::cancel()
{
    cancellationRequested->store (true);
    signalThreadShouldExit();
}

void LibraryImportService::discardPlaylistReview (LibraryImportResult& result) const
{
    result.cancelled = true;
    discardImportedTracks (result, artworkStore);
}

bool LibraryImportService::isRunning() const noexcept
{
    return completionPending->load();
}

juce::Array<juce::File> LibraryImportService::collectAudioFiles (
    const juce::Array<juce::File>& inputs,
    const std::atomic_bool* cancelled,
    juce::StringArray* skippedPaths,
    LibraryDiscoveryLimits limits,
    InputPurpose purpose,
    std::span<const TrackItem> playlistLibrary,
    std::map<int, size_t>* libraryRows)
{
    std::set<juce::String> seen;
    juce::Array<juce::File> files;
    int visitedEntries = 0;
    bool entryLimitReported = false;
    bool fileLimitReported = false;
    bool safetyLimitReached = false;
    const auto isCancelled = [cancelled]
    {
        return cancelled != nullptr && cancelled->load();
    };
    const auto append = [&] (const juce::File& file)
    {
        if (files.size() >= juce::jmax (1, limits.maximumFiles))
        {
            if (! fileLimitReported && skippedPaths != nullptr)
                skippedPaths->add ("Import stopped at the file-count safety limit.");
            fileLimitReported = true;
            safetyLimitReached = true;
            return;
        }

        files.add (file);
    };
    const auto addFile = [&] (const juce::File& file)
    {
        if (isSupportedAudioFile (file) && seen.insert (trackFileIdentity (file)).second)
            append (file);
    };
    const auto naturalOrder = [] (const auto& left, const auto& right)
    {
        return left.getFullPathName().compareNatural (right.getFullPathName(), true) < 0;
    };

    for (const auto& input : inputs)
    {
        if (isCancelled() || safetyLimitReached)
            break;
        if (nativeFilesystem::isRegularFile (input))
        {
            if (purpose == InputPurpose::playback && PlaylistFile::supports (input))
            {
                const auto playlist = PlaylistFile::read (input, playlistLibrary);
                if (skippedPaths != nullptr)
                {
                    if (! playlist.ok()) skippedPaths->add (playlist.error);
                    skippedPaths->addArray (playlist.warnings);
                }
                for (const auto& entry : playlist.entries)
                {
                    if (isCancelled() || safetyLimitReached) break;
                    if (entry.libraryIndex && libraryRows == nullptr && entry.file == juce::File()) continue;
                    const auto index = files.size();
                    append (entry.file);
                    if (entry.libraryIndex && libraryRows != nullptr && ! safetyLimitReached)
                        libraryRows->emplace (index, *entry.libraryIndex);
                }
            }
            else addFile (input);
            continue;
        }
        if (! input.isDirectory())
        {
            if (skippedPaths != nullptr)
                skippedPaths->addIfNotAlreadyThere (
                    input.getFullPathName() + " (not found)");
            continue;
        }

        const auto folderStart = files.size();
        std::error_code error;
        const auto options = std::filesystem::directory_options::skip_permission_denied;
        std::filesystem::recursive_directory_iterator iterator (
            nativeFilesystem::toNativePath (input),
            options, error);
        const std::filesystem::recursive_directory_iterator end;
        if (error)
        {
            if (skippedPaths != nullptr)
                skippedPaths->addIfNotAlreadyThere (
                    input.getFullPathName() + " ("
                        + juce::String (error.message()) + ")");
            error.clear();
        }
        for (; iterator != end && ! isCancelled() && ! safetyLimitReached;
             iterator.increment (error))
        {
            if (error)
            {
                if (skippedPaths != nullptr)
                    skippedPaths->addIfNotAlreadyThere (
                        juce::String (error.message()));
                error.clear();
                continue;
            }
            if (++visitedEntries > juce::jmax (1, limits.maximumEntries))
            {
                if (! entryLimitReported && skippedPaths != nullptr)
                    skippedPaths->add (
                        "Import stopped at the directory-entry safety limit.");
                entryLimitReported = true;
                safetyLimitReached = true;
                break;
            }
            if (iterator.depth() > juce::jmax (0, limits.maximumDepth))
            {
                iterator.disable_recursion_pending();
                continue;
            }
            std::error_code entryError;
            if (iterator->is_symlink (entryError))
            {
                if (iterator->is_directory (entryError))
                    iterator.disable_recursion_pending();
                continue;
            }
            if (iterator->is_regular_file (entryError))
                addFile (nativeFilesystem::fromNativePath (iterator->path()));
        }
        if (purpose == InputPurpose::playback && files.size() - folderStart > 1)
            std::sort (files.begin() + folderStart, files.end(), naturalOrder);
    }

    if (purpose == InputPurpose::library && files.size() > 1)
        std::sort (files.begin(), files.end(), naturalOrder);
    return files;
}

bool LibraryImportService::isSupportedAudioFile (const juce::File& file)
{
    return (file.hasFileExtension ("cue") || isSupportedAudioExtension (file.getFileExtension()))
        && nativeFilesystem::isRegularFile (file);
}

namespace
{
const juce::StringArray& audioExtensions()
{
    static const juce::StringArray extensions {
        ".wav", ".aiff", ".aif", ".mp3", ".flac", ".m4a", ".dsf", ".dff",
        ".aac", ".alac", ".caf", ".ogg"
#if MOONWAKE_OBJECT_AUDIO
        , ".ac3", ".ec3", ".eac3", ".mov", ".mp4", ".mka", ".mkv"
#endif
    };
    return extensions;
}
}

bool LibraryImportService::isSupportedAudioExtension (const juce::String& extension)
{
    return audioExtensions().contains (extension.toLowerCase());
}

juce::String LibraryImportService::audioFileWildcard()
{
    juce::StringArray patterns;
    for (auto& ext : audioExtensions()) patterns.add ("*" + ext);
    patterns.add ("*.cue");
    return patterns.joinIntoString (";");
}

void LibraryImportService::run()
{
    LibraryImportResult result;
    result.playlistImport = pendingPlaylistFile != juce::File();
    postProgress ({ LibraryImportProgress::Stage::discovering, 0, 0, {} });
    juce::Array<juce::File> files;
    std::map<int, size_t> libraryRows;
    CueSheet::Rows cueRows;
    const auto cancelled = [&] { return threadShouldExit() || cancellationRequested->load(); };
    PlaylistFileReadResult playlist;
    std::erase_if (pendingPlaylistLibrary, [] (const auto& track) { return ! track.inLibrary; });
    if (result.playlistImport)
    {
        result.playlistName = pendingPlaylistFile.getFileNameWithoutExtension();
        if (! cancellationRequested->load())
        {
            playlist = PlaylistFile::read (pendingPlaylistFile, pendingPlaylistLibrary, PlaylistFile::Unmatched::review);
            result.error = playlist.error;
            result.playlistWarnings = playlist.warnings;
            result.playlistGroups = std::move (playlist.groups);
            result.reviewRows = std::move (playlist.reviewRows);
            for (const auto& entry : playlist.entries)
            {
                if (entry.libraryIndex) libraryRows.emplace (files.size(), *entry.libraryIndex);
                files.add (entry.file);
            }
        }
    }
    else
    {
        files = collectAudioFiles (
            pendingInputs, cancellationRequested.get(), &result.skippedPaths, {}, inputPurpose, pendingPlaylistLibrary, &libraryRows);
        cueRows = CueSheet::expand (files, libraryRows, result.skippedPaths, cancelled);
    }
    result.tracks.reserve (static_cast<size_t> (files.size()));

    if (threadShouldExit() || cancellationRequested->load())
        result.cancelled = true;

    std::vector<juce::File> uniqueFiles;
    std::vector<size_t> sourceIndices (static_cast<size_t> (files.size()));
    std::map<juce::String, size_t> sourceByIdentity;
    const bool mayRepeat = result.playlistImport || inputPurpose == InputPurpose::playback || ! cueRows.empty();
    for (int index = 0; index < files.size(); ++index)
    {
        if (threadShouldExit() || cancellationRequested->load()) break;
        if (libraryRows.contains (index)) continue;
        const auto& file = files.getReference (index);
        auto& sourceIndex = sourceIndices[static_cast<size_t> (index)];
        const auto identity = mayRepeat ? trackFileIdentity (file) : juce::String {};
        const auto found = sourceByIdentity.find (identity);
        if (mayRepeat && found != sourceByIdentity.end())
            sourceIndex = found->second;
        else
        {
            sourceIndex = uniqueFiles.size();
            if (mayRepeat) sourceByIdentity.emplace (identity, uniqueFiles.size());
            uniqueFiles.push_back (file);
        }
    }
    std::vector<std::optional<TrackMetadataResult>> prepared (uniqueFiles.size());
    std::vector<juce::String> artworkErrors (uniqueFiles.size());
    readLibraryBatch (uniqueFiles.size(), cancelled,
        [&] (size_t index, TrackMetadataReader& reader, ArtworkStore::EncodingCache& encoding)
        {
            auto metadata = reader.read (uniqueFiles[index], true, cancelled);
            if (cancelled()) return;
            if (metadata.ok && ! metadata.artworkData.isEmpty() && artworkStore.root() != juce::File())
            {
                metadata.track.artworkCacheKey = artworkStore.store (
                    metadata.track.id, metadata.artworkData, artworkErrors[index], &encoding);
                metadata.artworkData = {};
            }
            prepared[index] = std::move (metadata);
        },
        [&] (size_t completed, size_t index)
        {
            postProgress ({ LibraryImportProgress::Stage::reading, static_cast<int> (completed),
                static_cast<int> (uniqueFiles.size()), uniqueFiles[index].getFileName() });
        });
    auto& preparedArtworkKeys = result.preparedArtwork;
    for (size_t index = 0; index < prepared.size(); ++index)
    {
        if (prepared[index])
        {
            if (prepared[index]->track.artworkCacheKey.isNotEmpty())
                preparedArtworkKeys.add (prepared[index]->track.artworkCacheKey);
            if (! prepared[index]->ok)
                result.skippedPaths.add (uniqueFiles[index].getFullPathName() + " (" + prepared[index]->error + ")");
        }
        if (artworkErrors[index].isNotEmpty())
            result.artworkWarnings.add (uniqueFiles[index].getFullPathName() + " (" + artworkErrors[index] + ")");
    }
    for (int index = 0; index < files.size() && ! cancelled(); ++index)
    {
        if (const auto matched = libraryRows.find (index); matched != libraryRows.end())
        {
            result.tracks.push_back ({ true, pendingPlaylistLibrary[matched->second], {}, {} });
            continue;
        }
        const auto& source = prepared[sourceIndices[static_cast<size_t> (index)]];
        if (! source) continue;
        auto metadata = *source;
        if (metadata.ok && trackFileStamp (files[index]) != TrackFileStamp {
                metadata.track.fileIdentity, metadata.track.fileSizeBytes, metadata.track.fileModifiedAtMs })
        {
            metadata = {};
            metadata.error = "Audio file changed after its metadata was read. Import it again to refresh this entry.";
            metadata.track.available = false;
            result.skippedPaths.addIfNotAlreadyThere (files[index].getFullPathName() + " (" + metadata.error + ")");
        }
        metadata.track.file = files[index];
        if (const auto cue = cueRows.find (index); metadata.ok && cue != cueRows.end())
        {
            if (const auto range = cue->second.apply (metadata.track); range.failed())
            {
                result.skippedPaths.add (files[index].getFullPathName() + " (" + range.getErrorMessage() + ")");
                continue;
            }
        }
        if (result.playlistImport && ! metadata.ok)
        {
            const auto& entry = playlist.entries[static_cast<size_t> (index)];
            metadata.track.available = false;
            metadata.track.title = entry.title.isNotEmpty() ? entry.title : entry.file.getFileNameWithoutExtension();
            metadata.track.durationSeconds = entry.durationSeconds;
        }
        if (metadata.ok || result.playlistImport) result.tracks.push_back (std::move (metadata));
    }

    if (! result.reviewRows.empty()) result.reviewLibrary = std::move (pendingPlaylistLibrary);
    pendingPlaylistLibrary.clear();
    std::set<juce::String> retainedArtwork;
    for (const auto& metadata : result.tracks)
        if (metadata.track.artworkCacheKey.isNotEmpty()) retainedArtwork.insert (metadata.track.artworkCacheKey);
    for (int index = preparedArtworkKeys.size(); --index >= 0;)
        if (! retainedArtwork.contains (preparedArtworkKeys[index]))
        {
            static_cast<void> (artworkStore.remove (preparedArtworkKeys[index]));
            preparedArtworkKeys.remove (index);
        }
    if (threadShouldExit() || cancellationRequested->load())
        result.cancelled = true;

    if (result.cancelled)
        discardImportedTracks (result, artworkStore);

   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
    if (fileAccess && ! result.cancelled && ! result.tracks.empty() && ! pendingInputs.isEmpty())
    {
        juce::Array<juce::File> roots;
        for (const auto& file : pendingInputs)
            if (file.isDirectory() || isSupportedAudioFile (file)) roots.add (file);
        if (auto saved = fileAccess->remember (roots); saved.failed())
            result.playlistWarnings.add (saved.getErrorMessage());
    }
   #endif
    auto completion = std::move (completionCallback);
    const auto lifecycle = completionPending;
    const auto cancellation = cancellationRequested;
    progressCallback = {};
    pendingInputs.clear();
    pendingPlaylistFile = juce::File {};
    juce::MessageManager::callAsync (
        [lifecycle, cancellation, completion, cache = artworkStore,
         completed = std::move (result)] () mutable
        {
            if (cancellation->load())
            {
                completed.cancelled = true;
                discardImportedTracks (completed, cache);
            }
            if (completion) completion (std::move (completed));
            lifecycle->store (false);
        });
}

void LibraryImportService::postProgress (LibraryImportProgress progress) const
{
    const auto callback = progressCallback;
    if (! callback)
        return;
    juce::MessageManager::callAsync (
        [callback, snapshot = std::move (progress)]
        {
            callback (snapshot);
        });
}
