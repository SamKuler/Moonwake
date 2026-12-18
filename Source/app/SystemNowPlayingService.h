#pragma once

#include <juce_graphics/juce_graphics.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

enum class SystemMediaCommand { previous, togglePlayback, next, toggleShuffle, cycleRepeat, seek };

enum class SystemPlayerStatus
{
    skipped, unavailable, notRunning, permissionRequired, denied, timedOut,
    noSession, noMedia, changed, failed, paused, playing
};

struct SystemPlayerDiagnostics
{
    SystemPlayerStatus session = SystemPlayerStatus::skipped;
    SystemPlayerStatus publicPlayer = SystemPlayerStatus::skipped;
    bool pathBased = false;
    bool sessionSelected = false;
    bool stateReported = false;
    bool hasSessionItem = false;
    bool hasSessionInfo = false;
};

// A projection of the system's current media session.
struct SystemNowPlayingSnapshot
{
    juce::String source, title, artist, album, identity, error;
    SystemPlayerDiagnostics diagnostics;
    juce::Image artwork;
    uint64_t selectionGeneration = 0;
    bool availabilityResolved = false;
    bool playing = false, hasPosition = false, canPlayPause = true, canSkip = false;
    bool canSeek = false, canShuffle = false, canRepeat = false;
    int shuffleMode = 0, repeatMode = 0;
    double durationSeconds = 0.0, positionSeconds = 0.0;
    double playbackRate = 0.0, sampledAtSeconds = 0.0;

    [[nodiscard]] bool hasMedia() const noexcept { return source.isNotEmpty() && title.isNotEmpty(); }
    [[nodiscard]] bool supports (SystemMediaCommand) const noexcept;
    [[nodiscard]] double positionAt (double monotonicSeconds) const noexcept;
};

struct SystemPlayerUpdate
{
    juce::NamedValueSet fields;
    bool diff = false;
    juce::String error;
    SystemPlayerDiagnostics diagnostics {};
};

class SystemPlayerAdapter
{
public:
    virtual ~SystemPlayerAdapter() = default;
    virtual void setChangeHandler (std::function<void()>) {}
    virtual void reset() = 0;
    virtual SystemPlayerUpdate read (const juce::String& preferredPlayer) = 0;
    virtual bool send (const SystemNowPlayingSnapshot&, SystemMediaCommand, double seekSeconds) = 0;
};

struct SystemPlayerTarget { juce::String id, name; };
namespace SystemPlayers
{
    [[nodiscard]] const char* statusName (SystemPlayerStatus) noexcept;
    [[nodiscard]] bool prefer (SystemPlayerStatus candidate, SystemPlayerStatus current) noexcept;
    std::unique_ptr<SystemPlayerAdapter> create();
    std::vector<SystemPlayerTarget> targets();
    void requestAccess (juce::String player, std::function<void (juce::Result)>);
}

// Applies full snapshots and sparse adapter updates on the media worker.
class SystemNowPlayingProjection final
{
public:
    std::shared_ptr<SystemNowPlayingSnapshot> apply (const SystemPlayerUpdate&);

private:
    juce::NamedValueSet data;
    std::shared_ptr<const SystemNowPlayingSnapshot> latest;
};

// Platform calls, command dispatch and artwork decoding run on the media worker.
// Selection changes only signal the worker and replace the immutable UI snapshot.
class SystemNowPlayingService final
{
public:
    explicit SystemNowPlayingService (std::unique_ptr<SystemPlayerAdapter> = SystemPlayers::create());
    void selectPlayer (const juce::String&);
    juce::String selectedPlayer() const;
    ~SystemNowPlayingService();
    void setEnabled (bool);
    // Returns immediately; false means the command could not be queued.
    [[nodiscard]] bool sendCommand (SystemMediaCommand);
    [[nodiscard]] bool seekTo (double seconds, const juce::String& expectedIdentity);
    [[nodiscard]] std::shared_ptr<const SystemNowPlayingSnapshot> snapshot() const noexcept;

private:
    struct PendingCommand
    {
        SystemMediaCommand operation = SystemMediaCommand::togglePlayback;
        double position = 0.0;
        uint64_t selectionGeneration = 0;
        juce::String source, identity;
    };
    bool queueCommand (PendingCommand);
    void run();
    std::unique_ptr<SystemPlayerAdapter> adapter;
    mutable std::mutex commandsMutex;
    juce::String preferred;
    std::array<PendingCommand, 16> commands;
    size_t commandRead = 0, commandCount = 0;
    std::atomic<bool> exiting { false };
    // Odd generations enable the reader; even generations suspend it.
    std::atomic<uint64_t> generation { 0 };
    std::shared_ptr<const SystemNowPlayingSnapshot> current;
    std::shared_ptr<juce::WaitableEvent> wake = std::make_shared<juce::WaitableEvent>();
    std::thread worker;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SystemNowPlayingService)
};
