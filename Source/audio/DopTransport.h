#pragma once

#include <juce_core/juce_core.h>
#include <span>

#if JUCE_MAC
#include <CoreAudio/CoreAudio.h>
#endif

namespace Dsd
{
enum class Packing { packed24, high24 };

#if JUCE_MAC
inline std::optional<Packing> dopPacking (const AudioStreamBasicDescription& format, int rate)
{
    if (format.mFormatID != kAudioFormatLinearPCM || format.mBitsPerChannel != 24
        || format.mChannelsPerFrame != 2 || format.mFramesPerPacket != 1
        || format.mBytesPerPacket != format.mBytesPerFrame || std::abs (format.mSampleRate - rate) > 0.01
        || ! std::isfinite (format.mSampleRate)) return {};
    const auto flags = format.mFormatFlags & ~static_cast<UInt32> (kAudioFormatFlagIsNonMixable);
    if (format.mBytesPerFrame == 6 && flags == (kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked))
        return Packing::packed24;
    if (format.mBytesPerFrame == 8 && flags == (kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsAlignedHigh))
        return Packing::high24;
    return {};
}
#endif

// The file worker produces complete stereo frames. HAL only drains prepared integer words.
class DopTransport final
{
public:
    enum class State { running, finished, changed, systemRouteChanged, exclusiveLost, underrun, readFailed, stopped };

    DopTransport (Packing packing, juce::int64 first, juce::int64 end)
        : bytesPerFrame (packing == Packing::packed24 ? 6 : 8), position (first),
          length (end), next (first), words (capacity * 2) {}

    template <typename Read>
    bool fill (Read&& read)
    {
        const int count = static_cast<int> (std::min<juce::int64> ({ 8192, length - next, fifo.getFreeSpace() }));
        if (count == 0) return false;
        int first, firstSize, second, secondSize;
        fifo.prepareToWrite (count, first, firstSize, second, secondSize);
        const auto produce = [&] (juce::int64 offset, int start, int size)
        {
            return size == 0 || read (offset,
                std::span<uint32_t> (words.data() + start * 2, static_cast<size_t> (size * 2)));
        };
        if (! produce (next, first, firstSize) || ! produce (next + firstSize, second, secondSize))
        {
            fail (State::readFailed);
            return false;
        }
        next += count;
        fifo.finishedWrite (count);
        return true;
    }

    void fail (State reason) noexcept
    {
        auto running = State::running;
        state.compare_exchange_strong (running, reason);
    }

    void render (void* data, size_t bytes) noexcept
    {
        if (data == nullptr) return fail (State::changed);
        std::memset (data, 0, bytes);
        if (bytes == 0 || bytes % bytesPerFrame != 0) return fail (State::changed);
        if (state.load() != State::running) return;
        const auto current = position.load();
        const auto frames = std::min (bytes / bytesPerFrame, static_cast<size_t> (length - current));
        if (static_cast<size_t> (fifo.getNumReady()) < frames) return fail (State::underrun);
        int first, firstSize, second, secondSize;
        fifo.prepareToRead (static_cast<int> (frames), first, firstSize, second, secondSize);
        auto* destination = static_cast<uint8_t*> (data);
        const auto copy = [&] (int start, int count)
        {
            const auto* source = words.data() + start * 2;
            for (int n = 0; n < count * 2; ++n)
            {
                const auto word = source[n];
                if (bytesPerFrame == 8) *destination++ = 0;
                *destination++ = static_cast<uint8_t> (word);
                *destination++ = static_cast<uint8_t> (word >> 8);
                *destination++ = static_cast<uint8_t> (word >> 16);
            }
        };
        copy (first, firstSize);
        copy (second, secondSize);
        fifo.finishedRead (static_cast<int> (frames));
        if (state.load() != State::running)
        {
            std::memset (data, 0, bytes);
            return;
        }
        const auto after = current + static_cast<juce::int64> (frames);
        position.store (after);
        if (after == length) fail (State::finished);
    }

    const size_t bytesPerFrame;
    std::atomic<State> state { State::running };
    std::atomic<juce::int64> position;

private:
    static constexpr int capacity = 131072;
    const juce::int64 length;
    juce::int64 next;
    std::vector<uint32_t> words;
    juce::AbstractFifo fifo { capacity };
};
}
