#include "audio/AudioVisualiser.h"
#include "audio/VisualiserFrequencyScale.h"

#include <juce_dsp/juce_dsp.h>
#include <condition_variable>
#include <mutex>
#include <map>
#include <thread>

float AudioVisualiserSnapshot::maximumSampleMagnitude() noexcept
{
    return std::sqrt (std::numeric_limits<float>::max()) / (4 * fftSize);
}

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
    uint64_t samples = 0, previousMeasurement = 0, nextFrame = 0, frameNumber = 0;
    std::array<Snapshot::StereoSample, Snapshot::rawCapacity> raw {};
    std::array<Snapshot::StereoSample, Snapshot::trailCapacity> trail {};
    uint64_t trailWritten = 0;
    int trailStride = 1;

    void clear (double rate)
    {
        cursor = warmup = 0;
        samples = previousMeasurement = frameNumber = nextFrame = trailWritten = 0;
        trailStride = std::max (1, static_cast<int> (std::ceil (2.0 * rate / Snapshot::trailCapacity)));
        lo.fill (std::numeric_limits<float>::infinity());
        hi.fill (-std::numeric_limits<float>::infinity());
    }

    template<class Ring> static void readRing (const Ring& source, uint64_t written, std::vector<Snapshot::StereoSample>& result)
    {
        const auto count = static_cast<size_t> (std::min<uint64_t> (written, source.size()));
        result.resize (count);
        const auto start = static_cast<size_t> ((written - count) % source.size());
        const auto first = std::min (count, source.size() - start);
        std::copy_n (source.begin() + static_cast<std::ptrdiff_t> (start), first, result.begin());
        std::copy_n (source.begin(), count - first, result.begin() + static_cast<std::ptrdiff_t> (first));
    }

    bool append (float left, float right, double rate)
    {
        // Third-party effects may emit non-finite samples. Leave the audio output intact;
        // bound only the analysis copy so the unscaled FFT and squared magnitudes stay finite.
        const auto safeSample = [] (float sample)
        {
            static const auto limit = AudioVisualiserSnapshot::maximumSampleMagnitude();
            return std::isfinite (sample) ? std::clamp (sample, -limit, limit) : 0.0f;
        };
        const std::array values { safeSample (left), safeSample (right) };
        raw[samples % raw.size()] = values;
        if (samples % static_cast<unsigned> (trailStride) == 0) trail[trailWritten++ % trail.size()] = values;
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
        row.sampleCount = static_cast<uint32_t> (samples - previousMeasurement);
        previousMeasurement = samples;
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
        for (size_t i = 0; i < row.spectrum.size(); ++i)
        {
            const auto power = out.spectrumPower[i];
            if (power >= VisualiserHistoryRow::floorPower)
            {
                const auto db = juce::Decibels::gainToDecibels (std::sqrt (power), VisualiserHistoryRow::floorDb);
                row.spectrum[i] = static_cast<uint8_t> (1 + std::lround (std::clamp (1.f - db / VisualiserHistoryRow::floorDb, 0.f, 1.f) * 254));
            }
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

// Fixed capture storage is shared by every display. Peak subscriptions add a
// filter bank and two arrays of at most 1024 powers; frozen displays retain their source frame.
constexpr size_t captureBytes = historyCapacity * 3 * sizeof (VisualiserHistoryRow)
    + packetCount * sizeof (Packet) + sizeof (FrameAnalysis)
    + 2 * (Snapshot::rawCapacity + Snapshot::trailCapacity) * sizeof (Snapshot::StereoSample);
static_assert (captureBytes < 16 * 1024 * 1024);
}

struct AudioVisualiser::Impl
{
    // The audio callback reads one atomic ticket. A zero ticket skips the tap.
    std::atomic<uint64_t> ticket { 0 };
    uint64_t generation = 0;
    bool active = false, stopping = false;
    juce::AbstractFifo fifo { packetCount };
    std::array<Packet, packetCount> packets;
    std::atomic<uint64_t> producerPosition { 0 };
    uint64_t expectedPosition = 0, firstPosition = 0, latestFrameEnd = 0, captureNextSample = 0;
    bool received = false;
    FrameAnalysis dsp;
    Snapshot current;
    struct PeakHold
    {
        VisualiserFilterBank bank;
        VisualiserScale scale = VisualiserScale::logarithmic;
        double maximumHz = 20000;
        int count = 0;
        uint64_t revision = 1, firstFrameEnd = 0;
        std::array<float, Snapshot::curveBands> powers {}, afterCapture {};
    };
    std::map<PeakToken, PeakHold> peakHolds;
    PeakToken nextPeakToken = 1;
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
    void configurePeak (PeakHold& peak, VisualiserScale scale, double maximumHz, int bands)
    {
        peak.scale = scale;
        peak.maximumHz = maximumHz;
        peak.count = std::clamp (bands, 0, Snapshot::curveBands);
        peak.bank.prepare (current.sampleRate, maximumHz, scale, peak.count);
        peak.powers.fill (0);
        peak.afterCapture.fill (0);
        if (latestFrameEnd >= peak.firstFrameEnd)
        {
            peak.bank.project (current.spectrumPower, std::span (peak.powers).first (static_cast<size_t> (peak.count)));
            if (latestFrameEnd >= captureNextSample + Snapshot::fftSize) peak.afterCapture = peak.powers;
        }
    }
    void resetMeasurements()
    {
        for (auto& [token, peak] : peakHolds)
        {
            juce::ignoreUnused (token);
            peak.powers.fill (0);
            peak.afterCapture.fill (0);
        }
        latestFrameEnd = 0;
        current.spectrumPower.fill (0);
        current.xy = {};
        current.correlation = 0;
        valid = written = 0;
        dsp.clear (current.sampleRate);
    }
    void renew()
    {
        current.epoch = ++generation;
        current.droppedFrames = 0;
        received = false;
        resetMeasurements();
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
            resetMeasurements();
        }
        received = true;
        expectedPosition = p.position + static_cast<unsigned> (p.count);
        for (int i = 0; i < p.count; ++i)
        {
            const auto idx = static_cast<size_t> (i);
            if (! dsp.append (p.channels[0][idx], p.channels[1][idx], current.sampleRate)) continue;
            rows[static_cast<size_t> (written)] = dsp.measure (current,
                static_cast<double> (p.position - firstPosition + idx + 1) / current.sampleRate);
            latestFrameEnd = p.position + idx + 1;
            for (auto& [token, peak] : peakHolds)
            {
                juce::ignoreUnused (token);
                if (peak.count == 0 || latestFrameEnd < peak.firstFrameEnd) continue;
                std::array<float, Snapshot::curveBands> projected;
                const auto bands = std::span (projected).first (static_cast<size_t> (peak.count));
                peak.bank.project (current.spectrumPower, bands);
                for (size_t k = 0; k < bands.size(); ++k)
                {
                    peak.powers[k] = std::max (peak.powers[k], bands[k]);
                    if (latestFrameEnd >= captureNextSample + Snapshot::fftSize)
                        peak.afterCapture[k] = std::max (peak.afterCapture[k], bands[k]);
                }
            }
            written = (written + 1) % historyCapacity;
            valid = std::min (valid + 1, current.historySeconds * Snapshot::framesPerSecond);
        }
    }
    Snapshot snapshot (uint64_t nextInputSample) const
    {
        auto result = current;
        result.streamStartSample = firstPosition;
        result.nextInputSample = nextInputSample;
        for (const auto& [token, peak] : peakHolds)
            result.peakHolds.push_back ({ token, peak.revision,
                { peak.powers.begin(), peak.powers.begin() + peak.count } });
        FrameAnalysis::readRing (dsp.raw, dsp.samples, result.raw);
        FrameAnalysis::readRing (dsp.trail, dsp.trailWritten, result.trail);
        result.trailStride = dsp.trailStride;
        if (received && dsp.samples > 0)
        {
            result.rawEndSeconds = static_cast<double> (expectedPosition - firstPosition - 1) / result.sampleRate;
            const auto tail = (dsp.samples - 1) % static_cast<unsigned> (result.trailStride);
            result.trailEndSeconds = result.rawEndSeconds - static_cast<double> (tail) / result.sampleRate;
        }
        result.history.reserve (static_cast<size_t> (valid));
        const auto start = (written - valid + historyCapacity) % historyCapacity;
        for (int i = 0; i < valid; ++i)
            result.history.push_back (rows[static_cast<size_t> ((start + i) % historyCapacity)]);
        return result;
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
    for (auto& [token, peak] : impl->peakHolds)
    {
        juce::ignoreUnused (token);
        peak.bank.prepare (s.sampleRate, peak.maximumHz, peak.scale, peak.count);
    }
    s.pair = { std::clamp (s.pair.left, 0, std::max (0, layout.size() - 1)),
               std::clamp (s.pair.right, 0, std::max (0, layout.size() - 1)) };
    if (layout.size() > 1 && s.pair.left == s.pair.right) s.pair = { 0, 1 };
    impl->renew();
}
void AudioVisualiser::release() { prepare (0, {}); }
void AudioVisualiser::reset() { std::lock_guard lock (impl->mutex); impl->renew(); }

AudioVisualiser::PeakToken AudioVisualiser::addPeakHold (VisualiserScale scale, double maximumHz, int bands, uint64_t firstSample)
{
    std::lock_guard lock (impl->mutex);
    const auto token = impl->nextPeakToken++;
    auto& peak = impl->peakHolds[token];
    peak.firstFrameEnd = firstSample + Snapshot::fftSize;
    impl->configurePeak (peak, scale, maximumHz, bands);
    return token;
}

uint64_t AudioVisualiser::updatePeakHold (PeakToken token, VisualiserScale scale, double maximumHz, int bands)
{
    std::lock_guard lock (impl->mutex);
    auto& peak = impl->peakHolds.at (token);
    impl->configurePeak (peak, scale, maximumHz, bands);
    return ++peak.revision;
}

uint64_t AudioVisualiser::clearPeakHold (PeakToken token)
{
    std::lock_guard lock (impl->mutex);
    auto& peak = impl->peakHolds.at (token);
    peak.powers = peak.afterCapture;
    peak.firstFrameEnd = impl->captureNextSample + Snapshot::fftSize;
    return ++peak.revision;
}

void AudioVisualiser::removePeakHold (PeakToken token)
{
    std::lock_guard lock (impl->mutex);
    impl->peakHolds.erase (token);
}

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
    const auto first = impl->producerPosition.fetch_add (static_cast<unsigned> (count));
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
    return impl->snapshot (impl->producerPosition.load());
}

AudioVisualiserSnapshot AudioVisualiser::capture()
{
    std::lock_guard lock (impl->mutex);
    impl->captureNextSample = impl->producerPosition.load();
    for (auto& [token, peak] : impl->peakHolds)
    {
        juce::ignoreUnused (token);
        peak.afterCapture.fill (0);
    }
    return impl->snapshot (impl->captureNextSample);
}
