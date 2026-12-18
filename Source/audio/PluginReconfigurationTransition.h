#pragma once

#include "plugins/PluginReconfigurationMode.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <cstdint>
#include <memory>

// The control pump serialises requests, completions and history allocation.
// A single audio callback owns the envelope, delay cursors and wet-frame counts.
class PluginReconfigurationTransition final
{
public:
    PluginReconfigurationTransition();
    ~PluginReconfigurationTransition();

    // Device preparation and cancellation require exclusive access after a join.
    juce::Result prepare (double sampleRate, int channels, int graphLatency,
                          uint64_t requiredRevision, uint64_t wetEpoch);
    // Joined replacement: fresh is newly constructed; both graph control publishers
    // stay suspended until commit or rollback. OK means its history is allocated now.
    juce::Result prepareReplacementAfterJoin (PluginReconfigurationTransition& fresh, double sampleRate,
                                              int channels, int graphLatency);
    // Keep the displaced state on the joined control stack until all fallible output
    // preparation has finished. A reverse swap restores the exact former PCM state.
    void swapAfterJoin (PluginReconfigurationTransition& other) noexcept;
    void cancelAfterDetach() noexcept;
    void renderingStoppedAfterJoin() noexcept;
    void renderingStarted() noexcept;

    uint64_t request (PluginReconfigurationMode) noexcept;
    bool isQuiescent (uint64_t serial) const noexcept;
    bool isFinished (uint64_t serial) const noexcept;
    juce::Result complete (uint64_t serial, int latency, uint64_t requiredRevision,
                           uint64_t wetEpoch, bool success, bool clearHistory = false);
    // Publish a committed ordinary graph edit on control. A resource error reports
    // dry-history availability; the graph revision still fences audio admission.
    juce::Result configureGraph (int latency, uint64_t requiredRevision, uint64_t wetEpoch, bool clearHistory);
    // Poll on the control thread to reclaim retired storage and deliver delayed completions.
    juce::Result service();

    // Audio thread, in order. beginBlock grants graph admission for this block.
    bool beginBlock() noexcept;
    uint64_t requiredRevision() const noexcept;
    uint64_t wetEpoch() const noexcept;
    // Suspend comparison during both a restart envelope and W/D reference alignment.
    bool isTransitioning() const noexcept;
    void pushDry (const juce::AudioBuffer<float>& raw, juce::AudioBuffer<float>& alignedDry) noexcept;
    void mix (juce::AudioBuffer<float>& audibleMix, const juce::AudioBuffer<float>& audibleDry) noexcept;
    void endBlock (int frames, bool wetProcessed, uint64_t sequenceRevision,
                   uint64_t wetEpoch, bool programmeAlreadySilent) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
