#include "AudioVisualiserDisplay.h"

AudioVisualiserDisplay::AudioVisualiserDisplay (AudioVisualiserFeed& source)
    : feed (source), frame (source.snapshotPtr())
{
    feed.addConsumer (*this);
    updateSpectrum (true);
}

AudioVisualiserDisplay::~AudioVisualiserDisplay()
{
    feed.removeConsumer (*this);
    if (peakToken != 0) feed.removePeakHold (peakToken);
}

void AudioVisualiserDisplay::setVisible (Consumer& consumer, bool showing)
{
    if (showing)
    {
        if (! visible.insert (&consumer).second) return;
        if (visible.size() == 1)
        {
            feed.setVisible (*this, true);
            if (! frozen) sample();
        }
        consumer.displayChanged();
    }
    else if (visible.erase (&consumer) && visible.empty())
    {
        feed.setVisible (*this, false);
        if (! frozen)
        {
            frame = feed.snapshotPtr();
            polar.reset();
        }
    }
}

void AudioVisualiserDisplay::sample()
{
    const auto next = feed.snapshotPtr();
    frame = next;
    updateSpectrum (false);
    peaks.fill (0);
    if (peakToken != 0)
        for (const auto& held : frame->peakHolds)
            if (held.token == peakToken && held.revision == peakRevision)
                std::copy_n (held.bands.begin(), std::min (held.bands.size(), bandCount), peaks.begin());
    updatePolar();
}

void AudioVisualiserDisplay::updateSpectrum (bool rebuild)
{
    if (rebuild || bankSampleRate != frame->sampleRate)
    {
        bankSampleRate = frame->sampleRate;
        // Mel sums a fixed-width triangular band; retain its analysis bandwidth.
        bandCount = preferences.spectrum == SpectrumMode::bars ? static_cast<size_t> (preferences.bands)
            : preferences.spectrumFrequency.scale == VisualiserScale::mel ? AudioVisualiserSnapshot::melBands : levels.size();
        const auto& f = preferences.spectrumFrequency;
        bank.prepare (frame->sampleRate, f.maximumHz, f.scale, static_cast<int> (bandCount));
    }
    const auto boundary = clearBoundary();
    const auto latestEnd = frame->history.empty() ? uint64_t { 0 }
        : frame->streamStartSample + static_cast<uint64_t> (std::llround (frame->history.back().seconds * frame->sampleRate));
    if (boundary != 0 && latestEnd < boundary + AudioVisualiserSnapshot::fftSize)
        levels.fill (0);
    else
        bank.project (frame->spectrumPower, std::span (levels).first (bandCount));
}

void AudioVisualiserDisplay::updatePolar()
{
    if (! isPolarStereoMode (preferences.stereo)) return;
    if (! polar) polar = std::make_unique<VisualiserPolarHistory>();
    polar->update (*frame, raw(), juce::Time::getMillisecondCounterHiRes() * 0.001);
}

const VisualiserPolarHistory& AudioVisualiserDisplay::polarHistory() const
{
    static const VisualiserPolarHistory empty;
    return polar ? *polar : empty;
}

void AudioVisualiserDisplay::feedChanged()
{
    if (! frozen)
    {
        if (visible.empty()) frame = feed.snapshotPtr();
        else sample();
    }
    notify();
}

void AudioVisualiserDisplay::notify()
{
    for (auto* consumer : visible) consumer->displayChanged();
    observers.call ([] (Consumer& observer) { observer.displayChanged(); });
}

void AudioVisualiserDisplay::setOptions (const VisualiserOptions& next)
{
    if (preferences == next) return;
    const bool rebuild = preferences.spectrum != next.spectrum || preferences.bands != next.bands
        || preferences.spectrumFrequency.scale != next.spectrumFrequency.scale
        || preferences.spectrumFrequency.maximumHz != next.spectrumFrequency.maximumHz;
    const bool reset = rebuild || preferences.peakHold != next.peakHold;
    preferences = next;
    if (! isPolarStereoMode (preferences.stereo)) polar.reset();
    else if (! polar && ! visible.empty()) updatePolar();
    if (reset)
    {
        updateSpectrum (rebuild);
        peaks.fill (0);
        if (next.peakHold)
        {
            const auto& f = next.spectrumFrequency;
            if (peakToken == 0)
            {
                peakToken = feed.addPeakHold (f.scale, f.maximumHz, static_cast<int> (bandCount), clearBoundary());
                peakRevision = 1;
            }
            else
                peakRevision = feed.updatePeakHold (peakToken, f.scale, f.maximumHz, static_cast<int> (bandCount));
            peaks = levels;
        }
        else if (peakToken != 0)
        {
            feed.removePeakHold (peakToken);
            peakToken = 0;
        }
    }
    if (onOptionsChanged) onOptionsChanged (preferences);
    notify();
}

void AudioVisualiserDisplay::setFrozen (bool hold)
{
    if (frozen == hold) return;
    frozen = hold;
    if (! frozen && polar) polar->resume (juce::Time::getMillisecondCounterHiRes() * 0.001);
    sample();
    notify();
}

void AudioVisualiserDisplay::clear()
{
    frame = feed.snapshotPtr();
    clearEpoch = frame->epoch;
    clearNextSample = frame->nextInputSample;
    if (peakToken != 0) peakRevision = feed.clearPeakHold (peakToken);
    levels.fill (0);
    peaks.fill (0);
    if (polar) polar->reset();
    notify();
}

uint64_t AudioVisualiserDisplay::clearBoundary() const
{
    return frame->epoch == clearEpoch ? clearNextSample : 0;
}

std::span<const VisualiserHistoryRow> AudioVisualiserDisplay::history() const
{
    auto rows = std::span (frame->history);
    const auto boundary = clearBoundary();
    if (boundary == 0) return rows;
    size_t first = 0;
    while (first < rows.size())
    {
        const auto& row = rows[first];
        const auto end = frame->streamStartSample + static_cast<uint64_t> (std::llround (row.seconds * frame->sampleRate));
        if (end >= boundary + std::max (row.sampleCount, static_cast<uint32_t> (AudioVisualiserSnapshot::fftSize))) break;
        ++first;
    }
    return rows.subspan (first);
}

std::span<const AudioVisualiserSnapshot::StereoSample> AudioVisualiserDisplay::clippedSamples
    (const std::vector<AudioVisualiserSnapshot::StereoSample>& source, double endSeconds, int stride) const
{
    auto samples = std::span (source);
    const auto boundary = clearBoundary();
    if (samples.empty() || boundary == 0) return samples;
    const auto end = static_cast<int64_t> (frame->streamStartSample) + static_cast<int64_t> (std::llround (endSeconds * frame->sampleRate));
    const auto start = end - static_cast<int64_t> (samples.size() - 1) * stride;
    const auto skip = std::clamp ((static_cast<int64_t> (boundary) - start + stride - 1) / stride,
                                int64_t { 0 }, static_cast<int64_t> (samples.size()));
    return samples.subspan (static_cast<size_t> (skip));
}

std::span<const AudioVisualiserSnapshot::StereoSample> AudioVisualiserDisplay::raw() const
{ return clippedSamples (frame->raw, frame->rawEndSeconds, 1); }
std::span<const AudioVisualiserSnapshot::StereoSample> AudioVisualiserDisplay::trail() const
{ return clippedSamples (frame->trail, frame->trailEndSeconds, frame->trailStride); }
std::span<const AudioVisualiserSnapshot::StereoSample> AudioVisualiserDisplay::xy() const
{
    const auto samples = raw();
    return samples.last (std::min (samples.size(), frame->xy.size()));
}

float AudioVisualiserDisplay::correlation() const
{
    const auto samples = raw();
    const auto tail = samples.last (std::min (samples.size(), static_cast<size_t> (AudioVisualiserSnapshot::fftSize)));
    double cross = 0, left = 0, right = 0;
    for (const auto& sample : tail)
    {
        cross += static_cast<double> (sample[0]) * sample[1];
        left += static_cast<double> (sample[0]) * sample[0];
        right += static_cast<double> (sample[1]) * sample[1];
    }
    return left * right > 0 ? static_cast<float> (cross / std::sqrt (left * right)) : 0.f;
}
