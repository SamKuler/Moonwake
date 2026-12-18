#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <memory>

// The owning window keeps restored scopes alive until playback and library workers stop.
// Only explicit user selections are registered, never files discovered under a directory.
class LibraryFileAccess final
{
public:
    explicit LibraryFileAccess (juce::File storageFile);
    ~LibraryFileAccess();

    [[nodiscard]] juce::Result restore (const std::atomic_bool* cancelled = nullptr);
    [[nodiscard]] juce::Result remember (const juce::Array<juce::File>& selection);
    [[nodiscard]] juce::File resolvedPath (const juce::File&) const;
    [[nodiscard]] size_t activeScopeCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
