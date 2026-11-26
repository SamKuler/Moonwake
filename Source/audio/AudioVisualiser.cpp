#include "audio/AudioVisualiser.h"

#include <juce_dsp/juce_dsp.h>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace
{
using Snapshot = AudioVisualiserSnapshot;
constexpr int n = Snapshot::fftSize;
constexpr int historyCapacity = Snapshot::maxHistorySeconds * Snapshot::framesPerSecond;
constexpr int packetFrames = 512, packetCount = 128;
constexpr uint64_t generationStep = 1024, enabled = 512;
struct Packet
{
    uint64_t epoch = 0, position = 0;
    int count = 0;
    std::array<std::array<float, packetFrames>, 2> channels;
};

struct FrameAnalysis
{
    juce::dsp::FFT fft { 12 };
    juce::dsp::WindowingFunction<float> hann { n, juce::dsp::WindowingFunction<float>::hann, true };
    std::array<std::array<float, n>, 2> ring {};
    std::array<float, n * 2> scratch {};
    std::array<float, 2> lo {}, hi {};
    int cursor = 0, warmup = 0;
    uint64_t samples = 0, nextFrame = 0, frameNumber = 0;
    struct Band { int first = 0, end = 0, centre = 0; float fraction = 0; };
    std::array<Band, VisualiserHistoryRow::bands> bands {};

    void clear (double rate)
    {
        cursor = warmup = 0;
        samples = frameNumber = nextFrame = 0;
        lo.fill (std::numeric_limits<float>::infinity());
        hi.fill (-std::numeric_limits<float>::infinity());
        if (rate <= 40) return;
        const auto binAt = [rate] (double band)
        {
            return std::min (n * 0.5, n * 20.0 / rate * std::pow (rate / 40.0, band / VisualiserHistoryRow::bands));
        };
        for (size_t i = 0; i < bands.size(); ++i)
        {
            const double band = static_cast<double> (i);
            const auto centre = binAt (band + 0.5);
            const int index = static_cast<int> (centre);
            bands[i] = { static_cast<int> (std::ceil (binAt (band))),
                         i + 1 == bands.size() ? n / 2 + 1 : static_cast<int> (std::ceil (binAt (band + 1))),
                         index, static_cast<float> (centre - index) };
        }
    }

    bool append (float left, float right, double rate)
    {
        const std::array values { left, right };
        for (size_t ch = 0; ch < 2; ++ch)
        {
            ring[ch][static_cast<size_t> (cursor)] = values[ch];
            lo[ch] = std::min (lo[ch], values[ch]);
            hi[ch] = std::max (hi[ch], values[ch]);
        }
        cursor = (cursor + 1) % n;
        ++samples;
        warmup = std::min (n, warmup + 1);
        if (warmup < n || samples < nextFrame) return false;
        nextFrame = n + static_cast<uint64_t> (std::llround (static_cast<double> (++frameNumber) * rate / Snapshot::framesPerSecond));
        return true;
    }

    VisualiserHistoryRow measure (Snapshot& out, double seconds)
    {
        VisualiserHistoryRow row;
        row.seconds = seconds;
        row.minimum = lo;
        row.maximum = hi;
        lo.fill (std::numeric_limits<float>::infinity());
        hi.fill (-std::numeric_limits<float>::infinity());
        out.spectrumPower.fill (0);
        for (size_t ch = 0; ch < 2; ++ch)
        {
            const auto split = ring[ch].begin() + cursor;
            std::copy (ring[ch].begin(), split, std::copy (split, ring[ch].end(), scratch.begin()));
            hann.multiplyWithWindowingTable (scratch.data(), n);
            fft.performFrequencyOnlyForwardTransform (scratch.data(), true);
            for (int k = 0; k <= n / 2; ++k)
            {
                const auto index = static_cast<size_t> (k);
                const auto amplitude = scratch[index] * (k == 0 || k == n / 2 ? 1.0f : 2.0f) / n;
                out.spectrumPower[index] += amplitude * amplitude * 0.5f;
            }
        }
        for (size_t i = 0; i < bands.size(); ++i)
        {
            const auto band = bands[i];
            float power;
            if (band.end > band.first)
                power = *std::max_element (out.spectrumPower.begin() + band.first, out.spectrumPower.begin() + band.end);
            else
            {
                const auto k = static_cast<size_t> (band.centre);
                power = std::lerp (out.spectrumPower[k], out.spectrumPower[std::min (k + 1, out.spectrumPower.size() - 1)], band.fraction);
            }
            const auto db = juce::Decibels::gainToDecibels (std::sqrt (power), -120.0f);
            row.spectrum[i] = static_cast<uint8_t> (std::lround (juce::jlimit (0.0f, 1.0f, (db + 120.0f) / 120.0f) * 255));
        }
        double cross = 0, ll = 0, rr = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const auto l = ring[0][i], r = ring[1][i];
            cross += l * r;
            ll += l * l;
            rr += r * r;
        }
        out.correlation = ll * rr > 0.0 ? static_cast<float> (cross / std::sqrt (ll * rr)) : 0.0f;
        for (size_t i = 0; i < out.xy.size(); ++i)
        {
            const auto j = (static_cast<size_t> (cursor) + n - out.xy.size() + i) % n;
            out.xy[i] = { ring[0][j], ring[1][j] };
        }
        return row;
    }
};

// Worker history, UI history plus its incoming copy, four-byte spectrogram image,
// FIFO, DSP scratch, three frame headers and FFT implementation workspace.
constexpr auto retainedBytes = historyCapacity * (3 * sizeof (VisualiserHistoryRow) + 4 * VisualiserHistoryRow::bands)
    + packetCount * sizeof (Packet) + sizeof (FrameAnalysis) + 3 * sizeof (Snapshot) + 1024 * 1024;
static_assert (retainedBytes < 32 * 1024 * 1024);
}

struct AudioVisualiser::Impl
{
    // The audio callback reads one atomic ticket. A zero ticket skips the tap.
    std::atomic<uint64_t> ticket { 0 };
    uint64_t generation = 0;
    bool active = false, stopping = false;
    juce::AbstractFifo fifo { packetCount };
    std::array<Packet, packetCount> packets;
    uint64_t producerPosition = 0, expectedPosition = 0, firstPosition = 0;
    bool received = false;
    FrameAnalysis dsp;
    Snapshot current;
    std::vector<VisualiserHistoryRow> rows = std::vector<VisualiserHistoryRow> (historyCapacity);
    int written = 0, valid = 0;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::thread worker { [this] { run(); } };

    ~Impl()
    {
        { std::lock_guard lock (mutex); stopping = true; }
        wake.notify_one();
        worker.join();
    }
    void renew()
    {
        current.epoch = ++generation;
        current.droppedFrames = 0;
        current.spectrumPower.fill (0);
        current.xy = {};
        current.correlation = 0;
        valid = written = 0;
        received = false;
        dsp.clear (current.sampleRate);
        const auto pair = current.pair;
        ticket.store (! active || current.sampleRate <= 0 ? 0 : generation * generationStep + enabled
                     + static_cast<unsigned> (pair.left * 16 + pair.right));
        wake.notify_one();
    }
    void consume (const Packet& p)
    {
        if (p.epoch != ticket.load() || p.epoch == 0) return;
        if (! received) firstPosition = p.position;
        else if (p.position != expectedPosition)
        {
            current.droppedFrames += p.position - expectedPosition;
            dsp.clear (current.sampleRate);
            valid = written = 0;
        }
        received = true;
        expectedPosition = p.position + static_cast<unsigned> (p.count);
        for (int i = 0; i < p.count; ++i)
        {
            const auto idx = static_cast<size_t> (i);
            if (! dsp.append (p.channels[0][idx], p.channels[1][idx], current.sampleRate)) continue;
            rows[static_cast<size_t> (written)] = dsp.measure (current,
                static_cast<double> (p.position - firstPosition + idx + 1) / current.sampleRate);
            written = (written + 1) % historyCapacity;
            valid = std::min (valid + 1, current.historySeconds * Snapshot::framesPerSecond);
        }
    }
    void run()
    {
        std::unique_lock lock (mutex);
        while (! stopping)
        {
            if (ticket.load() == 0)
            {
                // Discard packets as the sole FIFO consumer, including stale in-flight blocks on return.
                fifo.finishedRead (fifo.getNumReady());
                wake.wait (lock, [this] { return stopping || ticket.load() != 0; });
                continue;
            }
            if (fifo.getNumReady() == 0)
            {
                wake.wait_for (lock, std::chrono::milliseconds (4));
                continue;
            }
            {
                auto read = fifo.read (1);
                consume (packets[static_cast<size_t> (read.startIndex1)]);
            }
            lock.unlock();
            lock.lock();
        }
    }
};

AudioVisualiser::AudioVisualiser() : impl (std::make_unique<Impl>()) {}
AudioVisualiser::~AudioVisualiser() = default;

void AudioVisualiser::prepare (double rate, const juce::AudioChannelSet& layout)
{
    std::lock_guard lock (impl->mutex);
    auto& s = impl->current;
    s.channelLabels.clear();
    for (auto channel : layout.getChannelTypes())
        s.channelLabels.add (juce::AudioChannelSet::getAbbreviatedChannelTypeName (channel));
    s.sampleRate = s.channelLabels.isEmpty() ? 0.0 : rate;
    s.pair = { std::clamp (s.pair.left, 0, std::max (0, layout.size() - 1)),
               std::clamp (s.pair.right, 0, std::max (0, layout.size() - 1)) };
    if (layout.size() > 1 && s.pair.left == s.pair.right) s.pair = { 0, 1 };
    impl->renew();
}
void AudioVisualiser::release() { prepare (0, {}); }
void AudioVisualiser::reset() { std::lock_guard lock (impl->mutex); impl->renew(); }

void AudioVisualiser::setActive (bool active)
{
    std::lock_guard lock (impl->mutex);
    if (active == impl->active) return;
    impl->active = active;
    impl->renew();
}

void AudioVisualiser::configure (VisualiserChannelPair pair, int seconds)
{
    std::lock_guard lock (impl->mutex);
    auto& s = impl->current;
    const auto last = std::max (0, s.channelLabels.size() - 1);
    pair = { std::clamp (pair.left, 0, last), std::clamp (pair.right, 0, last) };
    seconds = std::clamp (seconds, 1, Snapshot::maxHistorySeconds);
    s.historySeconds = seconds;
    impl->valid = std::min (impl->valid, seconds * Snapshot::framesPerSecond);
    if (pair == s.pair) return;
    s.pair = pair;
    impl->renew();
}

uint64_t AudioVisualiser::beginBlock() const noexcept { return impl->ticket.load(); }

void AudioVisualiser::push (const juce::AudioBuffer<float>& buffer, int start, int count, uint64_t epoch) noexcept
{
    if (epoch == 0) return;
    const auto left = static_cast<int> ((epoch >> 4) & 15), right = static_cast<int> (epoch & 15);
    if (std::max (left, right) >= buffer.getNumChannels()) return;
    const auto first = impl->producerPosition;
    impl->producerPosition += static_cast<unsigned> (count);
    for (int offset = 0; offset < count; offset += packetFrames)
    {
        auto write = impl->fifo.write (1);
        if (! write.blockSize1) return;
        auto& p = impl->packets[static_cast<size_t> (write.startIndex1)];
        p.epoch = epoch;
        p.position = first + static_cast<unsigned> (offset);
        p.count = std::min (packetFrames, count - offset);
        std::copy_n (buffer.getReadPointer (left, start + offset), p.count, p.channels[0].begin());
        std::copy_n (buffer.getReadPointer (right, start + offset), p.count, p.channels[1].begin());
    }
}

AudioVisualiserSnapshot AudioVisualiser::snapshot() const
{
    std::lock_guard lock (impl->mutex);
    auto result = impl->current;
    result.history.reserve (static_cast<size_t> (impl->valid));
    const auto start = (impl->written - impl->valid + historyCapacity) % historyCapacity;
    for (int i = 0; i < impl->valid; ++i)
        result.history.push_back (impl->rows[static_cast<size_t> ((start + i) % historyCapacity)]);
    return result;
}
