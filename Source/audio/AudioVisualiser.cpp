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

float AudioVisualiserSnapshot::correlationOf (std::span<const StereoSample> samples)
{
    double cross = 0, ll = 0, rr = 0;
    for (const auto& [left, right] : samples)
    {
        cross += static_cast<double> (left) * right;
        ll += static_cast<double> (left) * left;
        rr += static_cast<double> (right) * right;
    }
    return ll * rr > 0 ? static_cast<float> (cross / std::sqrt (ll * rr)) : 0.f;
}

namespace
{
using Snapshot = AudioVisualiserSnapshot;
constexpr int n = Snapshot::fftSize;
constexpr int historyCapacity = Snapshot::maxHistorySeconds * Snapshot::framesPerSecond;
constexpr int packetFrames = 512, packetCount = 128;
constexpr uint64_t generationStep = 1024, enabled = 512;
using InputSample = std::array<float, Snapshot::maxChannels>;
using Powers = std::array<float, n / 2 + 1>;
constexpr int bassSize = Snapshot::bassFftSize;

juce::StringArray channelLabelsFor (const juce::AudioChannelSet& layout)
{
    juce::StringArray labels;
    for (auto channel : layout.getChannelTypes())
    {
        if (labels.size() == Snapshot::maxChannels) break;
        labels.add (juce::AudioChannelSet::getAbbreviatedChannelTypeName (channel));
    }
    return labels;
}

bool isDual (VisualiserChannelMode mode)
{
    return mode == VisualiserChannelMode::leftRight || mode == VisualiserChannelMode::midSide;
}

Snapshot::StereoSample projectSample (const InputSample& sample, VisualiserInput input)
{
    if (input.mode == VisualiserChannelMode::left)
    {
        const auto value = sample[static_cast<size_t> (input.pair.left)];
        return { value, value };
    }
    if (input.mode == VisualiserChannelMode::right)
    {
        const auto value = sample[static_cast<size_t> (input.pair.right)];
        return { value, value };
    }
    const float left = sample[static_cast<size_t> (input.pair.left)];
    const float right = sample[static_cast<size_t> (input.pair.right)];
    // A correlated full-scale pair retains full-scale Mid; an opposite pair retains full-scale Side.
    const float mid = (left + right) * 0.5f, side = (left - right) * 0.5f;
    switch (input.mode)
    {
        case VisualiserChannelMode::leftRight: return { left, right };
        case VisualiserChannelMode::midSide: return { mid, side };
        case VisualiserChannelMode::left: return { left, left };
        case VisualiserChannelMode::right: return { right, right };
        case VisualiserChannelMode::mid: return { mid, mid };
        case VisualiserChannelMode::side: return { side, side };
    }
    return {};
}

// {operation, first, second}: direct, half-sum, half-difference.
using Signal = std::array<int, 3>;
std::array<Signal, 2> signalsFor (VisualiserInput input)
{
    const Signal left { 0, input.pair.left, 0 }, right { 0, input.pair.right, 0 };
    const Signal mid { 1, std::min (input.pair.left, input.pair.right), std::max (input.pair.left, input.pair.right) };
    // Reversing a pair changes Side's sign, while its spectral power remains identical.
    const Signal side { 2, mid[1], mid[2] };
    switch (input.mode)
    {
        case VisualiserChannelMode::leftRight: return { left, right };
        case VisualiserChannelMode::midSide: return { mid, side };
        case VisualiserChannelMode::left: return { left, left };
        case VisualiserChannelMode::right: return { right, right };
        case VisualiserChannelMode::mid: return { mid, mid };
        case VisualiserChannelMode::side: return { side, side };
    }
    return {};
}

struct Packet
{
    uint64_t epoch = 0, position = 0;
    uint32_t sourceRevision = 0;
    int count = 0;
    std::array<std::array<float, packetFrames>, Snapshot::maxChannels> channels;
};

struct FrameAnalysis
{
    juce::dsp::FFT fft { 12 };
    juce::dsp::WindowingFunction<float> hann { n, juce::dsp::WindowingFunction<float>::hann, true };
    std::array<std::array<float, n>, Snapshot::maxChannels> ring {};
    std::array<std::array<float, n * 2>, Snapshot::maxChannels> frequency {};
    juce::dsp::FFT bassFft { 14 };
    juce::dsp::WindowingFunction<float> bassHann { bassSize, juce::dsp::WindowingFunction<float>::hann, true };
    using BassSpectrum = std::array<float, Snapshot::bassBins * 2>;
    std::array<BassSpectrum, Snapshot::maxChannels> bassFrequency {};
    std::array<bool, Snapshot::maxChannels> bassReady {};
    std::array<float, bassSize * 2> bassScratch {};
    int cursor = 0, warmup = 0;
    uint64_t samples = 0, nextWindow = 0, windowNumber = 0;
    uint64_t windowsPerRow = 1;
    std::array<InputSample, Snapshot::rawCapacity> raw {};
    struct TrailPoint { uint64_t position; InputSample values; };
    std::array<TrailPoint, Snapshot::trailCapacity> trail {};
    uint64_t trailWritten = 0;
    size_t trailPeriod = 1;
    std::array<uint64_t, 2 * Snapshot::maxChannels> extrema {};

    void clear (double rate)
    {
        cursor = warmup = 0;
        samples = windowNumber = nextWindow = trailWritten = 0;
        // Publish at the display rate while keeping successive Hann windows at least half overlapped.
        const auto hop = rate / Snapshot::framesPerSecond;
        windowsPerRow = std::max<uint64_t> (1, static_cast<uint64_t> (std::ceil (hop / (n / 2))));
    }

    template<class Ring> static void readRing (const Ring& source, uint64_t written, VisualiserInput input,
                                              std::vector<Snapshot::StereoSample>& result, uint64_t limit)
    {
        const auto count = static_cast<size_t> (std::min ({ written, static_cast<uint64_t> (source.size()), limit }));
        result.resize (count);
        for (size_t i = 0; i < count; ++i)
            result[i] = projectSample (source[static_cast<size_t> ((written - count + i) % source.size())], input);
    }

    void appendTrail (const InputSample& values, size_t channels, double rate, uint64_t position)
    {
        // Keep a short run around each channel's minimum and maximum, including the
        // simultaneous values of the other channels. Budget for two seconds of runs.
        if (samples == 0)
        {
            const auto buckets = trail.size() / (6 * channels);
            trailPeriod = 2 * rate <= Snapshot::trailCapacity ? 1 : static_cast<size_t> (std::ceil (2 * rate / static_cast<double> (buckets)));
        }
        if (trailPeriod == 1)
        {
            trail[trailWritten++ % trail.size()] = { position, values };
            return;
        }
        const auto offset = samples % trailPeriod;
        for (size_t ch = 0; ch < channels; ++ch)
        {
            auto& lo = extrema[ch * 2];
            auto& hi = extrema[ch * 2 + 1];
            if (offset == 0 || values[ch] < raw[lo % raw.size()][ch]) lo = samples;
            if (offset == 0 || values[ch] > raw[hi % raw.size()][ch]) hi = samples;
        }
        if (offset + 1 != trailPeriod) return;
        auto indices = std::span (extrema).first (2 * channels);
        std::sort (indices.begin(), indices.end());
        auto next = samples - offset;
        for (auto index : indices)
        {
            if (index > next) next = index - 1;
            while (next <= index + 1 && next <= samples)
            {
                trail[trailWritten++ % trail.size()] = { position - (samples - next), raw[next % raw.size()] };
                ++next;
            }
        }
    }

    bool append (const InputSample& values, int channels, double rate, uint64_t position)
    {
        raw[samples % raw.size()] = values;
        appendTrail (values, static_cast<size_t> (channels), rate, position);
        for (int ch = 0; ch < channels; ++ch)
            ring[static_cast<size_t> (ch)][static_cast<size_t> (cursor)] = values[static_cast<size_t> (ch)];
        cursor = (cursor + 1) % n;
        ++samples;
        warmup = std::min (n, warmup + 1);
        if (warmup < n || samples < nextWindow) return false;
        nextWindow = n + static_cast<uint64_t> (std::llround (static_cast<double> (++windowNumber) * rate
                                      / static_cast<double> (Snapshot::framesPerSecond * windowsPerRow)));
        return true;
    }

    void transform (int channels)
    {
        bassReady.fill (false);
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto& source = ring[static_cast<size_t> (ch)];
            auto& target = frequency[static_cast<size_t> (ch)];
            const auto split = source.begin() + cursor;
            std::copy (source.begin(), split, std::copy (split, source.end(), target.begin()));
            hann.multiplyWithWindowingTable (target.data(), n);
            fft.performRealOnlyForwardTransform (target.data(), true);
        }
    }

    // Transforms are shared by panels and by L/R and M/S projections of the same input.
    const BassSpectrum& bassFor (size_t channel)
    {
        auto& result = bassFrequency[channel];
        if (bassReady[channel]) return result;
        for (size_t i = 0; i < bassSize; ++i)
            bassScratch[i] = raw[(samples - bassSize + i) % raw.size()][channel];
        bassHann.multiplyWithWindowingTable (bassScratch.data(), bassSize);
        bassFft.performRealOnlyForwardTransform (bassScratch.data(), true);
        std::copy_n (bassScratch.begin(), result.size(), result.begin());
        bassReady[channel] = true;
        return result;
    }
};

// Capture memory is independent of panel count. Subscriptions own row descriptors;
// compressed bin blocks are shared across matching signals and frozen snapshots.
constexpr size_t captureBytes = packetCount * sizeof (Packet) + sizeof (FrameAnalysis);
static_assert (captureBytes < 16 * 1024 * 1024);
}

struct AudioVisualiser::Impl
{
    struct SourceFormat
    {
        uint32_t revision = 0;
        uint16_t layout = 0;
        uint8_t channels = 0;
        bool discrete = false;
    };
    static_assert (std::atomic<SourceFormat>::is_always_lock_free);
    std::atomic<SourceFormat> sourceFormat {};
    uint32_t sourceRevision = 0;
    std::atomic<uint64_t> ticket { 0 };
    uint64_t generation = 0, nextEpoch = 0;
    bool active = false, stopping = false;
    juce::AbstractFifo fifo { packetCount };
    std::array<Packet, packetCount> packets;
    std::atomic<uint64_t> producerPosition { 0 };
    uint64_t expectedPosition = 0, firstPosition = 0;
    bool received = false, restartPending = false;
    double sampleRate = 0;
    juce::StringArray channelLabels;
    FrameAnalysis dsp;

    struct Stream
    {
        VisualiserInput requested, input;
        size_t references = 1;
        Snapshot current;
        uint64_t firstSample = 0, latestSpectrumStart = 0, captureNextSample = 0;
        std::array<float, 2> lo {}, hi {};
        std::array<double, 2> sumSquares {};
        uint32_t measuredSamples = 0;
        std::vector<VisualiserHistoryRow> rows = std::vector<VisualiserHistoryRow> (historyCapacity);
        int written = 0, valid = 0;

        void clearWaveform()
        {
            lo.fill (std::numeric_limits<float>::infinity());
            hi.fill (-std::numeric_limits<float>::infinity());
            sumSquares.fill (0);
            measuredSamples = 0;
        }
    };
    std::map<InputToken, Stream> streams;
    InputToken nextInputToken = 1;
    struct PeakHold
    {
        InputToken input = 0;
        VisualiserFilterBank bank;
        VisualiserScale scale = VisualiserScale::logarithmic;
        BandMeasure measure = BandMeasure::scaleDefault;
        double maximumHz = 20000;
        int count = 0;
        bool combineChannels = false;
        uint64_t revision = 1, firstSample = 0;
        std::array<std::array<float, Snapshot::curveBands>, 2> powers {}, afterCapture {};

        void accumulate (VisualiserChannelMode mode, const Powers& a, const Powers& b,
                         const Snapshot::BassPowers& lowA, const Snapshot::BassPowers& lowB, uint64_t bassEnd,
                         uint64_t start, uint64_t boundary)
        {
            const bool detailed = bassEnd >= firstSample + bassSize;
            for (size_t channel = 0; channel < (combineChannels ? 1u : 2u); ++channel)
            {
                std::array<float, Snapshot::curveBands> projected;
                const auto bands = std::span (projected).first (static_cast<size_t> (count));
                const auto project = [&] (bool useBass)
                {
                    const std::span<const float> left = useBass ? std::span<const float> (lowA) : std::span<const float> {};
                    const std::span<const float> right = useBass ? std::span<const float> (lowB) : std::span<const float> {};
                    if (combineChannels) bank.projectCombined (a, b, bands, mode, left, right);
                    else bank.project (channel == 0 ? a : b, bands, channel == 0 ? left : right);
                };
                const auto hold = [&] (auto& target)
                {
                    for (size_t k = 0; k < bands.size(); ++k)
                        target[channel][k] = std::max (target[channel][k], bands[k]);
                };
                project (detailed);
                hold (powers);
                if (start < boundary) continue;
                // A clear can fall inside the long window and outside the short one.
                if (detailed && bassEnd < boundary + bassSize) project (false);
                hold (afterCapture);
            }
        }
    };
    std::map<PeakToken, PeakHold> peakHolds;
    PeakToken nextPeakToken = 1;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::thread worker;

    Impl()
    {
        streams.try_emplace (0);
        configureStream (streams.at (0));
        worker = std::thread ([this] { run(); });
    }
    ~Impl()
    {
        { std::lock_guard lock (mutex); stopping = true; }
        wake.notify_one();
        worker.join();
    }
    bool available (VisualiserInput input) const
    {
        const auto valid = [this] (int channel) { return channel >= 0 && channel < channelLabels.size(); };
        if (input.mode == VisualiserChannelMode::left) return valid (input.pair.left);
        if (input.mode == VisualiserChannelMode::right) return valid (input.pair.right);
        return valid (input.pair.left) && valid (input.pair.right) && input.pair.left != input.pair.right;
    }
    void configureStream (Stream& stream, bool preserveSubscription = false)
    {
        stream.input = stream.requested;
        if (sourceRevision != 0 && channelLabels.size() == 1 && stream.requested == VisualiserInput {})
            stream.input.mode = VisualiserChannelMode::left;
        stream.current.inputAvailable = available (stream.input);
        stream.current.pair = stream.input.pair;
        stream.current.inputMode = stream.input.mode;
        stream.current.sampleRate = sampleRate;
        stream.current.channelLabels = channelLabels;
        stream.current.epoch = ++nextEpoch;
        stream.current.droppedFrames = 0;
        if (! preserveSubscription) stream.firstSample = producerPosition.load();
        stream.latestSpectrumStart = 0;
        stream.current.spectrumPower.fill (0);
        stream.current.spectrumPowerSecondary.fill (0);
        stream.current.bassEndSample = 0;
        stream.current.correlation = 0;
        for (auto& row : stream.rows) row = {};
        stream.valid = stream.written = 0;
        stream.clearWaveform();
    }
    void configurePeak (PeakHold& peak, VisualiserScale scale, double maximumHz, int bands, bool combineChannels, BandMeasure measure)
    {
        peak.scale = scale;
        peak.measure = measure;
        peak.maximumHz = maximumHz;
        peak.count = std::clamp (bands, 0, Snapshot::curveBands);
        peak.combineChannels = combineChannels;
        peak.bank.prepare (sampleRate, maximumHz, scale, peak.count, measure);
        peak.powers = {};
        peak.afterCapture = {};
        const auto& stream = streams.at (peak.input);
        if (stream.latestSpectrumStart >= peak.firstSample)
        {
            const auto& frame = stream.current;
            peak.accumulate (stream.input.mode, frame.spectrumPower, frame.spectrumPowerSecondary,
                             frame.bassPower[0], frame.bassPower[1], frame.bassEndSample,
                             stream.latestSpectrumStart, stream.captureNextSample);
        }
    }
    void resetContinuousSamples()
    {
        for (auto& [token, stream] : streams)
        {
            juce::ignoreUnused (token);
            stream.latestSpectrumStart = 0;
            stream.current.spectrumPower.fill (0);
            stream.current.spectrumPowerSecondary.fill (0);
            stream.current.bassEndSample = 0;
            stream.current.correlation = 0;
            stream.clearWaveform();
        }
        spectra.clear();
        dsp.clear (sampleRate);
    }
    void clearHistory (bool preserveSubscriptions)
    {
        received = false;
        for (auto& [token, stream] : streams)
        {
            juce::ignoreUnused (token);
            configureStream (stream, preserveSubscriptions);
        }
        for (auto& [token, peak] : peakHolds)
        {
            juce::ignoreUnused (token);
            peak.bank.prepare (sampleRate, peak.maximumHz, peak.scale, peak.count, peak.measure);
            peak.powers = {};
            peak.afterCapture = {};
        }
        resetContinuousSamples();
    }
    void syncInput()
    {
        const auto format = sourceFormat.load();
        if (sourceRevision == format.revision) return;
        sourceRevision = format.revision;
        channelLabels = format.channels == 0 ? juce::StringArray {}
            : channelLabelsFor (format.discrete ? juce::AudioChannelSet::discreteChannels (format.channels)
                                                : toAudioChannelSet (static_cast<OutputLayout> (format.layout)));
        // Packets of the new track may already be queued when the worker sees the change.
        clearHistory (true);
    }
    void renew (bool resetHistory = true)
    {
        ++generation;
        if (resetHistory) clearHistory (false);
        restartPending = ! resetHistory;
        ticket.store (! active || sampleRate <= 0 ? 0 : generation * generationStep + enabled
                     + static_cast<unsigned> (channelLabels.size()));
        wake.notify_one();
    }
    struct Spectrum
    {
        Powers power {}, accumulated {};
        Snapshot::BassPowers bass {};
        uint64_t firstEnd = 0, lastEnd = 0;
        int windows = 0;
        std::shared_ptr<VisualiserHistoryRow::Spectrum> compressed;
    };
    std::map<Signal, Spectrum> spectra;

    const Spectrum& measureSignal (Signal signal, uint64_t end, bool publish)
    {
        auto& result = spectra[signal];
        if (result.lastEnd == end) return result;
        result.lastEnd = end;
        if (result.windows++ == 0) result.firstEnd = end;
        if (publish) result.compressed = std::make_shared<VisualiserHistoryRow::Spectrum>();
        const auto left = static_cast<size_t> (signal[1]), right = static_cast<size_t> (signal[2]);
        const auto binPower = [&] (const auto& a, const auto& b, size_t index, int size)
        {
            const auto re = index * 2, im = re + 1;
            float real = a[re], imaginary = a[im];
            if (signal[0] != 0)
            {
                const float sign = signal[0] == 1 ? 1.f : -1.f;
                real = (real + sign * b[re]) * 0.5f;
                imaginary = (imaginary + sign * b[im]) * 0.5f;
            }
            const float factor = (index == 0 || re == static_cast<size_t> (size) ? 1.f : 2.f) / static_cast<float> (size);
            real *= factor;
            imaginary *= factor;
            return real * real + imaginary * imaginary;
        };
        if (dsp.samples >= bassSize && (publish || ! peakHolds.empty()))
        {
            const auto& a = dsp.bassFor (left);
            const auto& b = signal[0] == 0 ? a : dsp.bassFor (right);
            for (size_t k = 0; k < result.bass.size(); ++k) result.bass[k] = binPower (a, b, k, bassSize);
        }
        for (size_t index = 0; index < result.power.size(); ++index)
        {
            const float power = binPower (dsp.frequency[left], dsp.frequency[right], index, n);
            result.power[index] = power;
            result.accumulated[index] += power;
            if (!publish) continue;

            // Average linear powers before history quantisation. Peak hold uses each
            // simultaneous pair of FFTs independently, before this time reduction.
            const auto mean = result.accumulated[index] / static_cast<float> (result.windows);
            result.accumulated[index] = mean;
            if (mean >= VisualiserHistoryRow::floorPower)
            {
                const auto db = juce::Decibels::gainToDecibels (std::sqrt (mean), VisualiserHistoryRow::floorDb);
                (*result.compressed)[index] = static_cast<uint8_t> (1 + std::lround (std::clamp (1.f - db / VisualiserHistoryRow::floorDb, 0.f, 1.f) * 254));
            }
        }
        return result;
    }
    void measure (uint64_t end)
    {
        dsp.transform (channelLabels.size());
        const bool publish = (dsp.windowNumber - 1) % dsp.windowsPerRow == 0;
        for (auto& [token, stream] : streams)
        {
            if (! stream.current.inputAvailable || end < stream.firstSample + n) continue;
            const auto signals = signalsFor (stream.input);
            const auto& a = measureSignal (signals[0], end, publish);
            const auto& b = measureSignal (signals[1], end, publish);
            const bool detailed = dsp.samples >= bassSize && end >= stream.firstSample + bassSize;
            for (auto& [peakToken, peak] : peakHolds)
            {
                juce::ignoreUnused (peakToken);
                if (peak.input != token || peak.count == 0 || end - n < peak.firstSample) continue;
                peak.accumulate (stream.input.mode, a.power, b.power, a.bass, b.bass,
                                 detailed ? end : 0, end - n, stream.captureNextSample);
            }
            if (!publish) continue;
            // A newly subscribed channel can share a signal with an older subscription.
            const auto start = std::min (a.firstEnd, b.firstEnd) - n;
            if (start < stream.firstSample) continue;
            auto& out = stream.current;
            out.bassEndSample = detailed ? end : 0;
            if (detailed) out.bassPower = { a.bass, b.bass };
            out.spectrumPower = a.accumulated;
            out.spectrumPowerSecondary = b.accumulated;
            auto& row = stream.rows[static_cast<size_t> (stream.written)];
            std::array<float, 2> rms;
            for (size_t ch = 0; ch < rms.size(); ++ch)
                rms[ch] = static_cast<float> (std::sqrt (stream.sumSquares[ch] / stream.measuredSamples));
            row = { a.compressed, isDual (stream.input.mode) ? b.compressed : nullptr,
                    stream.lo, stream.hi, rms, stream.measuredSamples, static_cast<uint32_t> (end - start),
                    static_cast<double> (end - firstPosition) / sampleRate };
            stream.clearWaveform();
            stream.latestSpectrumStart = start;
            stream.written = (stream.written + 1) % historyCapacity;
            stream.valid = std::min (stream.valid + 1, out.historySeconds * Snapshot::framesPerSecond);
        }
        if (publish) spectra.clear();
    }
    void consume (const Packet& p)
    {
        if (p.epoch != ticket.load() || p.epoch == 0) return;
        syncInput();
        if (p.sourceRevision != sourceRevision) return;
        if (! received) firstPosition = p.position;
        else if (p.position != expectedPosition)
        {
            for (auto& [token, stream] : streams)
            {
                juce::ignoreUnused (token);
                stream.current.droppedFrames += p.position - expectedPosition;
            }
            restartPending = true;
        }
        if (restartPending) resetContinuousSamples();
        restartPending = false;
        received = true;
        expectedPosition = p.position + static_cast<unsigned> (p.count);
        const auto limit = Snapshot::maximumSampleMagnitude();
        for (int i = 0; i < p.count; ++i)
        {
            const auto position = p.position + static_cast<unsigned> (i);
            InputSample values {};
            for (int ch = 0; ch < channelLabels.size(); ++ch)
            {
                const auto value = p.channels[static_cast<size_t> (ch)][static_cast<size_t> (i)];
                values[static_cast<size_t> (ch)] = std::isfinite (value) ? std::clamp (value, -limit, limit) : 0.f;
            }
            for (auto& [token, stream] : streams)
            {
                juce::ignoreUnused (token);
                if (! stream.current.inputAvailable || position < stream.firstSample) continue;
                const auto projected = projectSample (values, stream.input);
                for (size_t ch = 0; ch < 2; ++ch)
                {
                    stream.lo[ch] = std::min (stream.lo[ch], projected[ch]);
                    stream.hi[ch] = std::max (stream.hi[ch], projected[ch]);
                    stream.sumSquares[ch] += static_cast<double> (projected[ch]) * projected[ch];
                }
                ++stream.measuredSamples;
            }
            if (dsp.append (values, channelLabels.size(), sampleRate, position)) measure (position + 1);
        }
    }
    Snapshot snapshot (InputToken token, uint64_t nextInputSample) const
    {
        const auto& stream = streams.at (token);
        auto result = stream.current;
        result.streamStartSample = firstPosition;
        result.nextInputSample = nextInputSample;
        for (const auto& [peakToken, peak] : peakHolds)
            if (peak.input == token)
                result.peakHolds.push_back ({ peakToken, peak.revision,
                    { peak.powers[0].begin(), peak.powers[0].begin() + peak.count },
                    { peak.powers[1].begin(), peak.powers[1].begin() + (peak.combineChannels ? 0 : peak.count) } });
        if (! result.inputAvailable) return result;
        const auto available = expectedPosition > stream.firstSample ? expectedPosition - stream.firstSample : 0;
        FrameAnalysis::readRing (dsp.raw, dsp.samples, stream.input, result.raw, available);
        const auto countTrail = std::min<uint64_t> (dsp.trailWritten, dsp.trail.size());
        result.trail.reserve (static_cast<size_t> (countTrail));
        for (auto i = dsp.trailWritten - countTrail; i < dsp.trailWritten; ++i)
        {
            const auto& point = dsp.trail[i % dsp.trail.size()];
            if (point.position >= stream.firstSample)
                result.trail.push_back ({ point.position, projectSample (point.values, stream.input) });
        }
        if (received && dsp.samples > 0)
            result.rawEndSeconds = static_cast<double> (expectedPosition - firstPosition - 1) / sampleRate;
        result.correlation = Snapshot::correlationOf (result.observation (result.raw, Snapshot::defaultObservationMs));
        result.history.reserve (static_cast<size_t> (stream.valid));
        const auto start = (stream.written - stream.valid + historyCapacity) % historyCapacity;
        for (int i = 0; i < stream.valid; ++i)
            result.history.push_back (stream.rows[static_cast<size_t> ((start + i) % historyCapacity)]);
        return result;
    }
    void run()
    {
        std::unique_lock lock (mutex);
        while (! stopping)
        {
            if (ticket.load() == 0)
            {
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
    auto labels = channelLabelsFor (layout);
    rate = labels.isEmpty() ? 0.0 : rate;
    const bool rateChanged = ! juce::exactlyEqual (impl->sampleRate, rate);
    const auto previousLabels = impl->channelLabels;
    impl->channelLabels = std::move (labels);
    impl->sampleRate = rate;
    if (rateChanged) impl->renew();
    else
    {
        for (auto& [token, stream] : impl->streams)
        {
            const auto& input = stream.input;
            const auto changedChannel = [&] (int channel)
            {
                return channel < 0 || channel >= previousLabels.size() || channel >= impl->channelLabels.size()
                    || previousLabels[channel] != impl->channelLabels[channel];
            };
            const bool mapped = input.mode == VisualiserChannelMode::left ? changedChannel (input.pair.left)
                : input.mode == VisualiserChannelMode::right ? changedChannel (input.pair.right)
                : changedChannel (input.pair.left) || changedChannel (input.pair.right);
            const bool inputChanged = stream.current.inputAvailable != impl->available (input)
                || (stream.current.inputAvailable && mapped);
            if (inputChanged)
            {
                impl->configureStream (stream);
                for (auto& [peakToken, peak] : impl->peakHolds)
                {
                    juce::ignoreUnused (peakToken);
                    if (peak.input == token) { peak.powers = {}; peak.afterCapture = {}; }
                }
            }
            else stream.current.channelLabels = impl->channelLabels;
        }
        impl->renew (false);
    }
}
void AudioVisualiser::prepareInput (double rate)
{
    std::lock_guard lock (impl->mutex);
    impl->sampleRate = rate;
    impl->channelLabels.clear();
    impl->sourceFormat.store ({});
    impl->sourceRevision = 0;
    impl->renew();
}
void AudioVisualiser::changeInput (OutputLayout layout, int channels, bool discrete) noexcept
{
    const auto revision = impl->sourceFormat.load().revision + 1;
    impl->sourceFormat.store ({ revision, static_cast<uint16_t> (layout), static_cast<uint8_t> (channels), discrete });
}
void AudioVisualiser::release() { prepare (0, {}); }
void AudioVisualiser::reset() { std::lock_guard lock (impl->mutex); impl->renew(); }

AudioVisualiser::InputToken AudioVisualiser::addInput (VisualiserInput input)
{
    std::lock_guard lock (impl->mutex);
    for (auto& [token, stream] : impl->streams)
        if (stream.requested == input) { ++stream.references; return token; }
    const auto token = impl->nextInputToken++;
    auto& stream = impl->streams[token];
    stream.requested = input;
    impl->configureStream (stream);
    return token;
}
void AudioVisualiser::removeInput (InputToken token)
{
    std::lock_guard lock (impl->mutex);
    auto it = impl->streams.find (token);
    if (it != impl->streams.end() && --it->second.references == 0) impl->streams.erase (it);
}

AudioVisualiser::PeakToken AudioVisualiser::addPeakHold (VisualiserScale scale, double maximumHz, int bands,
                                                        uint64_t firstSample, InputToken input, bool combineChannels, BandMeasure measure)
{
    std::lock_guard lock (impl->mutex);
    const auto token = impl->nextPeakToken++;
    auto& peak = impl->peakHolds[token];
    peak.input = input;
    peak.firstSample = firstSample;
    impl->configurePeak (peak, scale, maximumHz, bands, combineChannels, measure);
    return token;
}
uint64_t AudioVisualiser::updatePeakHold (PeakToken token, VisualiserScale scale, double maximumHz, int bands, bool combineChannels, BandMeasure measure)
{
    std::lock_guard lock (impl->mutex);
    auto& peak = impl->peakHolds.at (token);
    impl->configurePeak (peak, scale, maximumHz, bands, combineChannels, measure);
    return ++peak.revision;
}
uint64_t AudioVisualiser::clearPeakHold (PeakToken token)
{
    std::lock_guard lock (impl->mutex);
    auto& peak = impl->peakHolds.at (token);
    peak.powers = peak.afterCapture;
    peak.firstSample = impl->streams.at (peak.input).captureNextSample;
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
    impl->renew (false);
}
void AudioVisualiser::configure (VisualiserChannelPair pair, int seconds)
{
    std::lock_guard lock (impl->mutex);
    auto& stream = impl->streams.at (0);
    stream.current.historySeconds = std::clamp (seconds, 1, Snapshot::maxHistorySeconds);
    stream.valid = std::min (stream.valid, stream.current.historySeconds * Snapshot::framesPerSecond);
    const VisualiserInput next { pair, stream.requested.mode };
    if (next == stream.requested) return;
    stream.requested = next;
    impl->configureStream (stream);
    for (auto& [token, peak] : impl->peakHolds)
    {
        juce::ignoreUnused (token);
        if (peak.input == 0) { peak.powers = {}; peak.afterCapture = {}; }
    }
}
uint64_t AudioVisualiser::beginBlock() const noexcept { return impl->ticket.load(); }
void AudioVisualiser::push (const juce::AudioBuffer<float>& buffer, int start, int count, uint64_t epoch) noexcept
{
    if (epoch == 0) return;
    const auto source = impl->sourceFormat.load();
    const auto channels = source.revision == 0 ? static_cast<int> (epoch & 31) : source.channels;
    if (channels == 0 || channels > buffer.getNumChannels()) return;
    const auto first = impl->producerPosition.fetch_add (static_cast<unsigned> (count));
    for (int offset = 0; offset < count; offset += packetFrames)
    {
        auto write = impl->fifo.write (1);
        if (! write.blockSize1) return;
        auto& p = impl->packets[static_cast<size_t> (write.startIndex1)];
        p.epoch = epoch;
        p.sourceRevision = source.revision;
        p.position = first + static_cast<unsigned> (offset);
        p.count = std::min (packetFrames, count - offset);
        for (int ch = 0; ch < channels; ++ch)
            std::copy_n (buffer.getReadPointer (ch, start + offset), p.count, p.channels[static_cast<size_t> (ch)].begin());
    }
}
AudioVisualiserSnapshot AudioVisualiser::snapshot (InputToken input) const
{
    std::lock_guard lock (impl->mutex);
    impl->syncInput();
    return impl->snapshot (input, impl->producerPosition.load());
}
AudioVisualiserSnapshot AudioVisualiser::capture (InputToken input)
{
    auto frames = captureInputs (std::span (&input, 1));
    return std::move (frames.front());
}
std::vector<AudioVisualiserSnapshot> AudioVisualiser::captureInputs (std::span<const InputToken> inputs)
{
    std::lock_guard lock (impl->mutex);
    impl->syncInput();
    const auto boundary = impl->producerPosition.load();
    std::vector<AudioVisualiserSnapshot> frames;
    frames.reserve (inputs.size());
    for (const auto input : inputs)
    {
        impl->streams.at (input).captureNextSample = boundary;
        for (auto& [token, peak] : impl->peakHolds)
        {
            juce::ignoreUnused (token);
            if (peak.input == input) peak.afterCapture = {};
        }
        frames.push_back (impl->snapshot (input, boundary));
    }
    return frames;
}
