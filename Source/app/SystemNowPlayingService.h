#pragma once

#include <juce_graphics/juce_graphics.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

enum class SystemMediaCommand { previous, togglePlayback, next, toggleShuffle, cycleRepeat };

// A projection of the system's current media session.
struct SystemNowPlayingSnapshot
{
    juce::String source, title, artist, album, identity, error;
    juce::Image artwork;
    uint64_t selectionGeneration = 0;
    bool availabilityResolved = false;
    bool playing = false, canSkip = false;
    bool canSeek = false, canShuffle = false, canRepeat = false;
    int shuffleMode = 0, repeatMode = 0;
    double durationSeconds = 0.0, positionSeconds = 0.0;
    double playbackRate = 0.0, sampledAtSeconds = 0.0;

    [[nodiscard]] bool hasMedia() const noexcept { return source.isNotEmpty() && title.isNotEmpty(); }
    [[nodiscard]] double positionAt (double monotonicSeconds) const noexcept;
};

// Applies full snapshots and sparse adapter updates on the media worker.
class SystemNowPlayingProjection final
{
public:
    std::shared_ptr<SystemNowPlayingSnapshot> apply (const juce::String& line);

private:
    juce::NamedValueSet data;
    std::shared_ptr<const SystemNowPlayingSnapshot> latest;
};

// Process I/O, JSON parsing and image decoding remain on the worker thread.
// Selection changes only signal the worker and replace the immutable UI snapshot.
class SystemNowPlayingService final
{
public:
    SystemNowPlayingService();
    ~SystemNowPlayingService();
    void setEnabled (bool);
    // Returns immediately; false means the command could not be queued.
    [[nodiscard]] bool sendCommand (SystemMediaCommand);
    [[nodiscard]] bool seekTo (double seconds, const juce::String& expectedIdentity);
    [[nodiscard]] std::shared_ptr<const SystemNowPlayingSnapshot> snapshot() const noexcept;

private:
    enum class Operation { playback, skip, seek, shuffle, repeat };
    struct PendingCommand
    {
        Operation operation = Operation::playback;
        juce::String argument;
        uint64_t selectionGeneration = 0;
        juce::String source, identity;
    };
    bool queueCommand (PendingCommand);
    void run();
    std::mutex commandsMutex;
    std::array<PendingCommand, 16> commands;
    size_t commandRead = 0, commandCount = 0;
    std::atomic<bool> exiting { false };
    // Odd generations enable the reader; even generations suspend it.
    std::atomic<uint64_t> generation { 0 };
    std::shared_ptr<const SystemNowPlayingSnapshot> current;
    juce::WaitableEvent wake;
    std::thread worker;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SystemNowPlayingService)
};
