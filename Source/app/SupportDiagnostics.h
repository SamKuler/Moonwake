#pragma once

#include "app/WorkspaceMode.h"
#include "audio/MonitorMode.h"

struct PlayerViewState;

namespace SupportDiagnostics
{
// Only typed settings and flags cross from the player to the export worker.
struct Snapshot
{
    WorkspaceMode workspace;
    OutputLayout mixLayout, deviceLayout;
    MonitorMode monitor;
    double sampleRate;
    int bufferSize, availableOutputChannels;
    bool playing, loading, liveInput, systemPlayback, effectsBypassed;
    bool audioInitialisationError, remotePlaybackError, activeError;
};

[[nodiscard]] Snapshot capture (const PlayerViewState&, bool audioInitialisationError, bool activeError);

// Run on a worker after the user has chosen a destination.
[[nodiscard]] juce::Result exportFile (const Snapshot&, const juce::File& destination);
[[nodiscard]] juce::Result exportFile (const Snapshot&, const juce::File& destination,
                                       const juce::File& reportDirectory);
}
