#pragma once

#include "state/AtomicTextFile.h"
#include <juce_cryptography/juce_cryptography.h>

// The host restores inserts serially on the message thread. A killed process
// leaves the active identifier on disk. All instances of that plug-in share
// the marker, including instances on channels activated by a layout change.
class PluginRestoreGuard
{
public:
    void reset (juce::File folder, bool safeMode)
    {
        finish (false);
        directory = std::move (folder);
        skipAll = safeMode;
    }

    bool safeMode() const { return skipAll; }

    bool interrupted (const juce::String& identifier) const
    {
        return directory != juce::File {} && marker (identifier).existsAsFile();
    }

    bool begin (const juce::String& identifier)
    {
        jassert (pending == juce::File {});
        if (directory == juce::File {}) return true;
        const auto path = marker (identifier);
        retrying = path.existsAsFile();
        if (! retrying && (directory.createDirectory().failed() || ! Moonwake::writeTextAtomically (path, identifier)))
            return false;
        pending = path;
        return true;
    }

    // An ordinary load failure is reported by the host. An interrupted plug-in
    // stays on hold until an explicit retry has restored its saved state.
    bool finish (bool installed)
    {
        const auto path = std::exchange (pending, {});
        return path == juce::File {} || (retrying && ! installed) || path.deleteFile();
    }

private:
    juce::File marker (const juce::String& identifier) const
    {
        const juce::SHA256 key (identifier.toRawUTF8(), identifier.getNumBytesAsUTF8());
        return directory.getChildFile (key.toHexString() + ".pending");
    }

    juce::File directory, pending;
    bool skipAll = false, retrying = false;
};
