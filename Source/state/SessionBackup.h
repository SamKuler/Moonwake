#pragma once

#include "app/DesktopIntegration.h"
#include "state/AppStateStore.h"
#include "state/ListeningPresets.h"

#if JUCE_MAC
namespace SessionBackup
{
enum class Scope { session, workspace };

struct Snapshot
{
    PlayerAppState state;
    ListeningPresetLibrary presets;
    DesktopPreferences desktop;
};

struct StartupResult
{
    enum class Status { none, interrupted, workspace, backup, rolledBack, badFolder, changed, cancelled, postponed };
    Status status = Status::none;
    bool failed = false;
    bool canOpenSession = true;
    juce::String previousFolder {}, diagnostic {};

    // installPending runs before desktop preferences have selected a language.
    [[nodiscard]] juce::String message() const;
};

// Export and staging run on a worker using the snapshot captured on the message thread.
juce::Result exportFile (const Snapshot&, const juce::File& destination, const juce::String& password,
                         const juce::File& home, Scope = Scope::session);
juce::Result stageImport (const juce::File& source, const juce::String& password,
                          const juce::File& root, const juce::File& home, Scope = Scope::session);
StartupResult installPending (const juce::File& root);
}
#endif
