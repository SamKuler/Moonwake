#include "StateRestoreService.h"
#include "app/LibraryFileAccess.h"

#include "library/LibraryRestore.h"
#include "state/ListeningPresetStore.h"

#include <exception>
#include <unordered_set>
#include <utility>

StateRestoreService::StateRestoreService (juce::File artworkCacheRoot, LibraryFileAccess* access)
    : juce::Thread ("Moonwake session restore"), preparer (
          [this, access, cacheRoot = std::move (artworkCacheRoot)] (
              const juce::File& stateFile, const juce::File& pluginListFile,
              const std::atomic_bool* cancelled)
          {
              return prepare (stateFile, pluginListFile,
                              cacheRoot, cancelled, &progress, access);
          })
{
}

StateRestoreService::StateRestoreService (Preparer preparerToUse)
    : juce::Thread ("Moonwake session restore"),
      preparer (std::move (preparerToUse))
{
}

StateRestoreService::~StateRestoreService()
{
    lifecycle->alive.store (false);
    cancel();
    static_cast<void> (waitForPendingRestore());
}

bool StateRestoreService::start (juce::File stateFile,
                                 juce::File pluginListFile,
                                 CompletionCallback completion)
{
    if (stateFile == juce::File() || ! completion || ! preparer
        || lifecycle->pending.load())
        return false;
    if (isThreadRunning() && ! waitForThreadToExit (1000))
        return false;

    bool expected = false;
    if (! lifecycle->pending.compare_exchange_strong (expected, true))
        return false;

    pendingStateFile = std::move (stateFile);
    progress.completed.store (0);
    progress.total.store (0);
    pendingPluginListFile = std::move (pluginListFile);
    pendingCompletion = std::move (completion);
    lifecycle->cancelled.store (false);
    if (! startThread())
    {
        pendingCompletion = {};
        lifecycle->pending.store (false);
        return false;
    }
    return true;
}

void StateRestoreService::cancel()
{
    lifecycle->cancelled.store (true);
}

bool StateRestoreService::isRunning() const noexcept
{
    return lifecycle->pending.load();
}

std::pair<size_t, size_t> StateRestoreService::getProgress() const noexcept
{
    const auto total = progress.total.load();
    return { juce::jmin (progress.completed.load(), total), total };
}

bool StateRestoreService::waitForPendingRestore (int timeoutMilliseconds)
{
    return ! isThreadRunning() || waitForThreadToExit (timeoutMilliseconds);
}

StateRestoreResult StateRestoreService::prepare (
    const juce::File& stateFile, const juce::File& pluginListFile,
    const juce::File& artworkCacheRoot, const std::atomic_bool* cancelled,
    LibraryRestoreProgress* progress, LibraryFileAccess* access)
{
    StateRestoreResult result;
    const auto isCancelled = [cancelled]
    {
        return cancelled != nullptr && cancelled->load();
    };
    if (isCancelled())
    {
        result.cancelled = true;
        return result;
    }

   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
    if (access)
        if (auto restored = access->restore (cancelled); restored.failed())
            result.warnings.add (restored.getErrorMessage());
   #else
    juce::ignoreUnused (access);
   #endif
    result.presetFile = stateFile.getSiblingFile ("presets.xml");
    result.pluginRecoveryDirectory = stateFile.getSiblingFile ("Plugin Recovery");
    if (result.presetFile.existsAsFile() || ListeningPresetStore::backupFileFor (result.presetFile).existsAsFile())
    {
        ListeningPresetLibrary library;
        juce::String message;
        if (ListeningPresetStore::readFromFile (result.presetFile, library, message))
            result.presets = std::move (library);
        if (message.isNotEmpty()) result.warnings.add (message);
    }
    else
        result.presets.emplace();

    if (pluginListFile.existsAsFile())
    {
        result.pluginCache = juce::XmlDocument::parse (pluginListFile);
        if (result.pluginCache == nullptr
            || ! result.pluginCache->hasTagName ("KNOWNPLUGINS"))
        {
            result.pluginCache.reset();
            result.warnings.add ("Plug-in cache could not be restored: "
                                 + pluginListFile.getFullPathName());
        }
    }

    if (! isCancelled() && (stateFile.exists() || AppStateStore::backupFileFor (stateFile).exists()))
    {
        PlayerAppState state;
        juce::String message;
        if (! AppStateStore::readWithRecovery (stateFile, state, message))
            result.errorMessage = std::move (message);
        else
        {
            if (message.isNotEmpty()) result.warnings.add (message);
           #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
            if (access)
            {
                for (auto& directory : state.musicDirectories)
                    directory.folder = access->resolvedPath (directory.folder);
                for (auto& path : state.customVst3Directories)
                    path = access->resolvedPath (juce::File (path)).getFullPathName();
                if (state.developerSkinDirectory.isNotEmpty())
                    state.developerSkinDirectory = access->resolvedPath (juce::File (state.developerSkinDirectory)).getFullPathName();
            }
           #endif
            const auto collect = [] (const PlayerAppState& snapshot, juce::StringArray& keys)
            {
                std::unordered_set<std::string> references;
                const auto retain = [&] (const juce::String& key)
                {
                    if (key.isNotEmpty() && references.insert (key.toStdString()).second) keys.add (key);
                };
                for (const auto& track : snapshot.library.getTracks()) retain (track.artworkCacheKey);
                for (const auto& track : snapshot.playlist.getTracks()) retain (track.artworkCacheKey);
                for (const auto& playlist : snapshot.library.getPlaylists()) retain (playlist.artworkCacheKey);
            };
            collect (state, result.savedArtworkReferences);
            const auto backup = AppStateStore::backupFileFor (stateFile);
            if (message.isEmpty() && backup.exists() && ! isCancelled())
            {
                PlayerAppState previous;
                result.backupArtworkKnown = ! backup.isSymbolicLink()
                    && AppStateStore::readFromFile (backup, previous, message);
                if (result.backupArtworkKnown) collect (previous, result.backupArtworkReferences);
            }
            result.preparedArtwork = std::make_unique<PreparedRestoreArtwork> (artworkCacheRoot);
            if (prepareLibraryRestore (state.library, state.playlist, artworkCacheRoot,
                                       cancelled, result.warnings, state.musicDirectories,
                                       result.preparedArtwork.get(), progress, access))
                result.state = std::move (state);
        }
    }
    if (isCancelled())
    {
        result.cancelled = true;
        result.state.reset();
        result.presets.reset();
        result.pluginCache.reset();
    }
    return result;
}

void StateRestoreService::run()
{
    auto result = std::make_shared<StateRestoreResult>();
    try
    {
        *result = preparer (pendingStateFile, pendingPluginListFile,
                            &lifecycle->cancelled);
    }
    catch (const std::exception& error)
    {
        result->errorMessage = "Could not restore the saved session: "
                             + juce::String (error.what());
    }
    catch (...)
    {
        result->errorMessage = "Could not restore the saved session: unknown error.";
    }

    const auto delivery = lifecycle;
    auto callback = std::move (pendingCompletion);
    if (! juce::MessageManager::callAsync (
            [delivery, completion = std::move (callback), result] () mutable
            {
                if (! delivery->alive.load())
                    return;
                if (delivery->cancelled.load())
                {
                    result->cancelled = true;
                    result->state.reset();
                    result->presets.reset();
                    result->pluginCache.reset();
                }
                completion (std::move (*result));
                delivery->pending.store (false);
            }))
        delivery->pending.store (false);
}
