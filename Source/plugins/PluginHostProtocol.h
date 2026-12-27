#pragma once

#include "audio/OutputLayout.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <poll.h>
#include <sys/socket.h>

namespace moonwake::pluginhost
{
// One socket carries length-prefixed UTF-8 JSON control messages. Only the
// fixed-size shared mapping below is accessed by the player's audio thread.
constexpr std::uint32_t maxMessageBytes = 64 * 1024 * 1024;
constexpr int maxChannels = maximumOutputChannels;
constexpr int maxFrames = 8192;
constexpr int slotCount = 4;
constexpr int maxParameters = 5; // Four console controls plus native bypass.

// The player sets one deadline for the entire exchange. The host can wait
// indefinitely for its next command and receives EOF when the parent exits.
inline bool transfer (int fd, void* data, size_t size, bool writing,
                      std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max())
{
    using namespace std::chrono;
    auto* bytes = static_cast<char*> (data);
    while (size > 0)
    {
        int timeout = -1;
        if (deadline != steady_clock::time_point::max())
        {
            const auto remaining = duration_cast<milliseconds> (deadline - steady_clock::now());
            if (remaining.count() <= 0) return false;
            timeout = static_cast<int> (remaining.count());
        }
        pollfd event { fd, static_cast<short> (writing ? POLLOUT : POLLIN), 0 };
        const int ready = poll (&event, 1, timeout);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) return false;
        const auto count = writing ? send (fd, bytes, size, MSG_DONTWAIT) : recv (fd, bytes, size, MSG_DONTWAIT);
        if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (count <= 0) return false;
        bytes += count;
        size -= static_cast<size_t> (count);
    }
    return true;
}

enum class Status : int { free, ready, done };

struct alignas (64) Slot
{
    std::atomic<Status> status { Status::free };
    std::uint64_t sequence = 0;
    double seconds = 0.0;
    bool playing = false;
    int channels = 0;
    int frames = 0;
    alignas (64) float samples[maxChannels][maxFrames];
};

struct Parameter
{
    std::atomic<float> value { 0.0f };
    // Negative means no edit is pending. Values are normalised to [0, 1].
    std::atomic<float> pending { -1.0f };
    std::atomic_flag formatting;
    float formattedValue = -1.0f;
    char formattedText[128] {};
};

struct Shared
{
    std::atomic<int> latencySamples { 0 };
    std::atomic<int> currentProgram { 0 };
    std::atomic<std::uint64_t> stateRevision { 0 };
    std::atomic<bool> openEditor { false };
    Parameter parameters[maxParameters];
    Slot slots[slotCount];
};

static_assert (std::atomic<Status>::is_always_lock_free && std::atomic<int>::is_always_lock_free
               && std::atomic<std::uint64_t>::is_always_lock_free && std::atomic<float>::is_always_lock_free);
}
