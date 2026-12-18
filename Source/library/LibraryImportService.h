#pragma once

#include "library/TrackMetadataReader.h"
#include "library/ArtworkStore.h"
#include "playlist/PlaylistFile.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <vector>

class LibraryFileAccess;

struct LibraryImportProgress
{
    enum class Stage { discovering, reading };

    Stage stage = Stage::discovering;
    // Reading progress counts completed unique source files.
    int processed = 0;
    int total = 0;
    juce::String currentFile;
};

struct LibraryImportResult
{
    std::vector<TrackMetadataResult> tracks;
    juce::StringArray skippedPaths;
    juce::StringArray artworkWarnings;
    juce::StringArray playlistWarnings;
    juce::String playlistName;
    std::vector<PlaylistFileGroup> playlistGroups;
    std::vector<PlaylistFileReviewRow> reviewRows;
    std::vector<TrackItem> reviewLibrary;
    juce::StringArray preparedArtwork;
    juce::String error;
    bool playlistImport = false;
    bool cancelled = false;

    size_t assignedReviewRows = 0;
    void choosePlaylistTrack (size_t row, std::optional<size_t> libraryIndex, bool includeRepeats);
    void applyPlaylistChoices();
};

struct LibraryDiscoveryLimits
{
    int maximumFiles = 100000;
    int maximumEntries = 250000;
    int maximumDepth = 64;
};

class LibraryImportService final : private juce::Thread
{
public:
    enum class InputPurpose { library, playback };
    using ProgressCallback = std::function<void (const LibraryImportProgress&)>;
    using CompletionCallback = std::function<void (LibraryImportResult)>;

    explicit LibraryImportService (juce::File artworkCacheRoot = {}, LibraryFileAccess* = nullptr);
    ~LibraryImportService() override;

    bool start (juce::Array<juce::File> inputs,
                ProgressCallback,
                CompletionCallback,
                InputPurpose = InputPurpose::library,
                std::vector<TrackItem> playlistLibrary = {});
    bool startPlaylist (juce::File playlistFile,
                        ProgressCallback,
                        CompletionCallback,
                        std::vector<TrackItem> playlistLibrary = {});
    void cancel();
    void discardPlaylistReview (LibraryImportResult&) const;
    [[nodiscard]] bool isRunning() const noexcept;

    [[nodiscard]] static juce::Array<juce::File> collectAudioFiles (
        const juce::Array<juce::File>& inputs,
        const std::atomic_bool* cancelled = nullptr,
        juce::StringArray* skippedPaths = nullptr,
        LibraryDiscoveryLimits limits = {},
        InputPurpose = InputPurpose::library,
        std::span<const TrackItem> playlistLibrary = {},
        std::map<int, size_t>* libraryRows = nullptr);
    [[nodiscard]] static juce::String audioFileWildcard();
    static bool isSupportedAudioExtension (const juce::String&);
    [[nodiscard]] static bool isSupportedAudioFile (const juce::File&);

private:
    bool startImport (juce::Array<juce::File>, juce::File playlistFile, InputPurpose,
                      ProgressCallback, CompletionCallback, std::vector<TrackItem> playlistLibrary);
    void run() override;
    void postProgress (LibraryImportProgress) const;

    juce::Array<juce::File> pendingInputs;
    juce::File pendingPlaylistFile;
    std::vector<TrackItem> pendingPlaylistLibrary;
    InputPurpose inputPurpose = InputPurpose::library;
    ProgressCallback progressCallback;
    CompletionCallback completionCallback;
    ArtworkStore artworkStore;
   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
    LibraryFileAccess* fileAccess;
   #endif
    std::shared_ptr<std::atomic_bool> cancellationRequested {
        std::make_shared<std::atomic_bool> (false)
    };
    std::shared_ptr<std::atomic_bool> completionPending {
        std::make_shared<std::atomic_bool> (false)
    };
};
