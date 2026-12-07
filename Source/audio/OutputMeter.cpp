#include "audio/OutputMeter.h"

#include "audio/Ebur128Support.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

struct OutputMeter::Impl final : juce::Thread
{
    static_assert (std::atomic<size_t>::is_always_lock_free);
    static_assert (std::atomic<uint64_t>::is_always_lock_free);
    static_assert (std::atomic_bool::is_always_lock_free);
    static constexpr size_t packetFrames = 512;
    static constexpr size_t queueCapacity = 256;
    struct Packet
    {
        std::array<float, packetFrames * maximumOutputChannels> samples {};
        size_t frames = 0;
        uint64_t epoch = 0;
    };

    Impl() : juce::Thread ("Output loudness measurement"), packets (queueCapacity) {}
    ~Impl() override { stopThread (-1); }

    void publish (const OutputMeterReadings& value, uint64_t publishedEpoch)
    {
        const std::lock_guard lock (readingsMutex);
        readings = value;
        readingsEpoch = publishedEpoch;
    }

    struct Detector
    {
        juce::dsp::IIR::Filter<double> needle;
        double sum = 0.0, correction = 0.0;

        void reset()
        {
            needle.reset();
            sum = correction = 0.0;
        }

        void addEnergy (double delta)
        {
            // Neumaier compensation keeps the quiet samples when a loud one leaves the window.
            const auto total = sum + delta;
            correction += std::abs (sum) >= std::abs (delta) ? (sum - total) + delta : (delta - total) + sum;
            sum = total;
        }

        void updateRms (double sample, double& oldestSquare)
        {
            addEnergy (-oldestSquare);
            oldestSquare = sample * sample;
            addEnergy (oldestSquare);
        }

        float updateVu (const float* samples, size_t frames)
        {
            double value = 0.0;
            for (size_t i = 0; i < frames; ++i)
                value = needle.processSample (std::abs (samples[i]));
            return static_cast<float> (std::max (0.0, value) * juce::MathConstants<double>::halfPi);
        }

        float rms (size_t frames) const
        {
            return static_cast<float> (std::sqrt (std::max (0.0, sum + correction) / static_cast<double> (frames)));
        }
    };

    void run() override
    {
        const juce::ScopedNoDenormals noDenormals;
        ebur128_state* state = nullptr;
        uint64_t activeEpoch = 0;
        OutputMeterReadings current;
        const auto rate = static_cast<unsigned long> (std::llround (sampleRate));
        const auto count = static_cast<size_t> (channels);
        const auto rmsFrames = static_cast<size_t> (std::round (sampleRate * 0.3));
        std::vector<double> rmsHistory (rmsFrames * count);
        size_t rmsIndex = 0;
        std::array<Detector, maximumOutputChannels> detectors;
        // Interpolation before rectification reduces phase-dependent error at high frequencies.
        juce::AudioBuffer<float> planar (channels, static_cast<int> (packetFrames));
        using Interpolator = juce::dsp::Oversampling<float>;
        Interpolator vuInput (count, rate < 96000 ? 2 : rate < 192000 ? 1 : 0, Interpolator::filterHalfBandFIREquiripple);
        vuInput.initProcessing (packetFrames);
        const auto vuRate = sampleRate * static_cast<double> (vuInput.getOversamplingFactor());
        // Second-order VU movement: 99% travel in 300 ms with 1.25% overshoot.
        const auto movement = juce::dsp::IIR::Coefficients<double>::makeLowPass (vuRate, 2.150487675, 0.615220315);
        for (size_t c = 0; c < count; ++c) detectors[c].needle.coefficients = movement;

        // Match libebur128's integer 100 ms blocks, including rates not divisible by ten.
        const uint64_t blockFrames = (rate + 5) / 10;
        uint64_t measuredFrames = 0, nextQuery = 0;
        // libebur128 exposes the maximum of each call, without a sample position.
        // Anchor those maxima to a 1 ms grid independent of the device callback size.
        const auto peakFrames = std::max<size_t> (1, (rate + 500) / 1000);
        const auto peakRelease = static_cast<float> (std::pow (10.0, -static_cast<double> (peakFrames) / sampleRate));

        while (! threadShouldExit())
        {
            const auto requestedEpoch = epoch.load (std::memory_order_acquire);
            if (activeEpoch != requestedEpoch)
            {
                // Reclaim stale queued audio before the comparatively expensive
                // filter initialization, leaving room for the new measurement.
                auto stale = readIndex.load (std::memory_order_relaxed);
                while (stale != writeIndex.load (std::memory_order_acquire)
                       && packets[stale % queueCapacity].epoch < requestedEpoch)
                    readIndex.store (++stale, std::memory_order_release);
                {
                    const std::lock_guard libraryLock (MoonwakeEbu::ebur128WorkerMutex());
                    if (state != nullptr) ebur128_destroy (&state);
                    state = ebur128_init (static_cast<unsigned> (channels), rate, EBUR128_MODE_S | EBUR128_MODE_I
                                          | EBUR128_MODE_TRUE_PEAK | EBUR128_MODE_HISTOGRAM);
                    if (state != nullptr)
                        for (size_t c = 0; c < count; ++c)
                            ebur128_set_channel (state, static_cast<unsigned> (c), channelMap[c]);
                }
                activeEpoch = requestedEpoch;
                current = {};
                current.channels = channels;
                current.available = state != nullptr;
                measuredFrames = rmsIndex = 0;
                nextQuery = (blockFrames + 1) / 2;
                vuInput.reset();
                for (size_t c = 0; c < count; ++c) detectors[c].reset();
                std::fill (rmsHistory.begin(), rmsHistory.end(), 0.0);
                publish (current, activeEpoch);
            }

            const auto read = readIndex.load (std::memory_order_relaxed);
            if (read == writeIndex.load (std::memory_order_acquire))
            {
                wait (2);
                continue;
            }
            auto& packet = packets[read % queueCapacity];
            // A reset may arrive between reading the epoch and the queue head.
            // Leave newer audio in place until its state has been initialized.
            if (packet.epoch > activeEpoch) continue;
            if (packet.epoch == activeEpoch && state != nullptr)
            {
                auto* const* vuChannels = planar.getArrayOfWritePointers();
                for (size_t frame = 0; frame < packet.frames; ++frame)
                {
                    for (size_t c = 0; c < count; ++c)
                    {
                        auto& value = packet.samples[frame * count + c];
                        if (! std::isfinite (value)) value = 0.0f;
                        vuChannels[c][frame] = value;
                        detectors[c].updateRms (value, rmsHistory[rmsIndex * count + c]);
                    }
                    if (++rmsIndex == rmsFrames) rmsIndex = 0;
                }
                const auto input = juce::dsp::AudioBlock<const float> (planar).getSubBlock (0, packet.frames);
                const auto oversampled = vuInput.processSamplesUp (input);
                for (size_t c = 0; c < count; ++c)
                {
                    current.rms[c] = detectors[c].rms (rmsFrames);
                    current.vu[c] = detectors[c].updateVu (oversampled.getChannelPointer (c), oversampled.getNumSamples());
                }

                {
                    const std::lock_guard libraryLock (MoonwakeEbu::ebur128WorkerMutex());
                    for (size_t offset = 0; offset < packet.frames;)
                    {
                        const auto phase = static_cast<size_t> (measuredFrames % peakFrames);
                        const auto untilQuery = static_cast<size_t> (nextQuery - measuredFrames);
                        const auto frames = std::min ({ packet.frames - offset, peakFrames - phase, untilQuery });
                        current.available = ebur128_add_frames_float (state, packet.samples.data() + offset * count, frames) == EBUR128_SUCCESS;
                        if (! current.available)
                        {
                            current = {};
                            current.channels = channels;
                            break;
                        }
                        for (size_t c = 0; c < count; ++c)
                        {
                            double sample = 0.0, peak = 0.0;
                            ebur128_prev_sample_peak (state, static_cast<unsigned> (c), &sample);
                            ebur128_prev_true_peak (state, static_cast<unsigned> (c), &peak);
                            if (phase == 0)
                            {
                                current.samplePeak[c] *= peakRelease;
                                current.truePeak[c] *= peakRelease;
                            }
                            current.samplePeak[c] = std::max (current.samplePeak[c], static_cast<float> (sample));
                            current.truePeak[c] = std::max (current.truePeak[c], static_cast<float> (peak));
                            current.maxTruePeak[c] = std::max (current.maxTruePeak[c], static_cast<float> (peak));
                        }
                        offset += frames;
                        measuredFrames += frames;
                        if (measuredFrames == nextQuery)
                        {
                            if (measuredFrames >= 4 * blockFrames)
                            {
                                ebur128_loudness_momentary (state, &current.momentaryLufs);
                                if (measuredFrames % blockFrames == 0)
                                    ebur128_loudness_global (state, &current.integratedLufs);
                            }
                            if (measuredFrames >= 30 * blockFrames)
                                ebur128_loudness_shortterm (state, &current.shortTermLufs);
                            nextQuery += measuredFrames % blockFrames == 0 ? (blockFrames + 1) / 2 : blockFrames / 2;
                        }
                    }
                }
                current.measuredSeconds = static_cast<double> (measuredFrames) / sampleRate;
                publish (current, activeEpoch);
            }
            readIndex.store (read + 1, std::memory_order_release);
        }
        const std::lock_guard libraryLock (MoonwakeEbu::ebur128WorkerMutex());
        if (state != nullptr) ebur128_destroy (&state);
    }

    std::vector<Packet> packets;
    std::atomic<size_t> readIndex { 0 }, writeIndex { 0 };
    std::atomic<uint64_t> epoch { 1 }, droppedFrames { 0 };
    std::atomic_bool interrupted { false };
    int channels = 0;
    double sampleRate = 0.0;
    std::array<int, maximumOutputChannels> channelMap {};
    mutable std::mutex readingsMutex;
    OutputMeterReadings readings;
    uint64_t readingsEpoch = 0;
};

OutputMeter::OutputMeter() : impl (std::make_unique<Impl>()) {}
OutputMeter::~OutputMeter() = default;

void OutputMeter::prepare (double sampleRate, const juce::AudioChannelSet& layout)
{
    release();
    if (! std::isfinite (sampleRate) || sampleRate < 16.0
        || sampleRate > 2822400.0 || layout.isDisabled()
        || layout.size() > maximumOutputChannels)
        return;
    for (int channel = 0; channel < layout.size(); ++channel)
    {
        const auto mapped = MoonwakeEbu::ebuChannel (layout.getTypeOfChannel (channel));
        if (mapped < 0) return;
        impl->channelMap[static_cast<size_t> (channel)] = mapped;
    }
    impl->sampleRate = sampleRate;
    impl->channels = layout.size();
    impl->readIndex.store (0);
    impl->writeIndex.store (0);
    impl->startThread();
}

void OutputMeter::release()
{
    impl->stopThread (-1);
    impl->channels = 0;
    reset();
}

void OutputMeter::reset() noexcept
{
    impl->droppedFrames.store (0, std::memory_order_relaxed);
    impl->interrupted.store (false, std::memory_order_relaxed);
    impl->epoch.fetch_add (1, std::memory_order_release);
}

uint64_t OutputMeter::beginBlock() const noexcept
{
    return impl->epoch.load (std::memory_order_acquire);
}

void OutputMeter::push (const juce::AudioBuffer<float>& source, int startSample, int numSamples,
                        uint64_t blockEpoch) noexcept
{
    if (impl->channels <= 0 || numSamples <= 0) return;
    if (blockEpoch != impl->epoch.load (std::memory_order_acquire)) return;
    for (int offset = 0; offset < numSamples;)
    {
        const auto write = impl->writeIndex.load (std::memory_order_relaxed);
        if (write - impl->readIndex.load (std::memory_order_acquire) >= Impl::queueCapacity)
        {
            impl->droppedFrames.fetch_add (static_cast<uint64_t> (numSamples - offset), std::memory_order_relaxed);
            impl->interrupted.store (true, std::memory_order_relaxed);
            impl->epoch.fetch_add (1, std::memory_order_release);
            return;
        }
        auto& packet = impl->packets[write % Impl::queueCapacity];
        packet.frames = std::min (Impl::packetFrames, static_cast<size_t> (numSamples - offset));
        packet.epoch = blockEpoch;
        for (int channel = 0; channel < impl->channels; ++channel)
        {
            const auto* input = channel < source.getNumChannels()
                                    ? source.getReadPointer (channel, startSample + offset) : nullptr;
            for (size_t frame = 0; frame < packet.frames; ++frame)
                packet.samples[frame * static_cast<size_t> (impl->channels) + static_cast<size_t> (channel)]
                    = input != nullptr ? input[frame] : 0.0f;
        }
        impl->writeIndex.store (write + 1, std::memory_order_release);
        offset += static_cast<int> (packet.frames);
    }
}

OutputMeterReadings OutputMeter::getReadings() const
{
    const std::lock_guard lock (impl->readingsMutex);
    auto result = impl->readingsEpoch == impl->epoch.load (std::memory_order_acquire)
                      ? impl->readings : OutputMeterReadings {};
    result.droppedFrames = impl->droppedFrames.load (std::memory_order_relaxed);
    result.measurementInterrupted = impl->interrupted.load (std::memory_order_relaxed);
    return result;
}
