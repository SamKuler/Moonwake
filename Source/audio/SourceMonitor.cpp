#include "audio/SourceMonitor.h"

void SourceMonitor::prepare (double sampleRate)
{
    analyser.prepareInput (sampleRate);
    releasePerSample = sampleRate > 0 ? std::log (0.1) / sampleRate : 0.0;
    clear();
}

void SourceMonitor::clear() noexcept
{
    if (! current.available) return;
    current = {};
    channels = 0;
    newTrack = received = sounding = false;
    analyser.changeInput (current.layout, 0, false);
    publish();
}

void SourceMonitor::silence() noexcept
{
    if (! sounding) return;
    current.peaks.fill (0.0f);
    sounding = false;
    publish();
}

void SourceMonitor::beginBlock() noexcept
{
    epoch = analyser.beginBlock();
    received = false;
}

void SourceMonitor::pushInput (const juce::AudioBuffer<float>& buffer, int start, int count,
                               OutputLayout source) noexcept
{
    accept (buffer, start, count, source, 0);
}

void SourceMonitor::pushDiscreteInput (const juce::AudioBuffer<float>& buffer, int start, int count,
                                       int width) noexcept
{
    accept (buffer, start, count, OutputLayout::stereo, std::min (width, maximumOutputChannels));
}

void SourceMonitor::accept (const juce::AudioBuffer<float>& buffer, int start, int count,
                            OutputLayout source, int discrete) noexcept
{
    if (! current.available || newTrack || current.layout != source || current.discreteChannels != discrete)
    {
        channels = discrete;
        if (discrete == 0)
            for (const auto& item : layouts)
                if (item.layout == source) { channels = item.channels.size(); break; }
        jassert (channels > 0 && channels <= buffer.getNumChannels());
        current = { true, source, discrete, {} };
        newTrack = false;
        analyser.changeInput (source, channels, discrete > 0);
    }
    received = true;
    const auto decay = static_cast<float> (std::exp (releasePerSample * count));
    for (int channel = 0; channel < channels; ++channel)
    {
        auto& peak = current.peaks[static_cast<size_t> (channel)];
        peak = std::max (peak * decay, buffer.getMagnitude (channel, start, count));
    }
    analyser.push (buffer, start, count, epoch);
}

void SourceMonitor::endBlock() noexcept
{
    if (! received) return silence();
    sounding = true;
    publish();
}

void SourceMonitor::publish() noexcept
{
    // A UI read must pair the channel identities with peaks from the same block.
    version.fetch_add (1, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);
    available.store (current.available, std::memory_order_relaxed);
    layout.store (current.layout, std::memory_order_relaxed);
    discreteChannels.store (current.discreteChannels, std::memory_order_relaxed);
    for (size_t i = 0; i < peaks.size(); ++i)
        peaks[i].store (current.peaks[i], std::memory_order_relaxed);
    version.fetch_add (1, std::memory_order_release);
}

SourceMonitorReadings SourceMonitor::readings() const noexcept
{
    SourceMonitorReadings result;
    for (;;)
    {
        const auto before = version.load (std::memory_order_acquire);
        if ((before & 1u) != 0) continue;
        result.available = available.load (std::memory_order_relaxed);
        result.layout = layout.load (std::memory_order_relaxed);
        result.discreteChannels = discreteChannels.load (std::memory_order_relaxed);
        for (size_t i = 0; i < peaks.size(); ++i)
            result.peaks[i] = peaks[i].load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (before == version.load (std::memory_order_acquire)) return result;
    }
}
