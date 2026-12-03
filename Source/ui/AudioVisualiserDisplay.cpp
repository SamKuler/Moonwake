#include "AudioVisualiserDisplay.h"

AudioVisualiserDisplay::AudioVisualiserDisplay (AudioVisualiserFeed& source)
    : feed (source)
{
    feed.addConsumer (*this, preferences.input);
    frame = feed.snapshotPtr (*this);
    updateSpectrum (true);
}

AudioVisualiserDisplay::~AudioVisualiserDisplay()
{
    if (peakToken != 0) feed.removePeakHold (peakToken);
    feed.removeConsumer (*this);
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
        if (! frozen) frame = feed.snapshotPtr (*this);
    }
}

void AudioVisualiserDisplay::sample()
{
    const auto next = feed.snapshotPtr (*this);
    frame = next;
    updateSpectrum (false);
    for (auto& channel : peaks) channel.fill (0);
    if (peakToken != 0)
        for (const auto& held : frame->peakHolds)
            if (held.token == peakToken && held.revision == peakRevision)
            {
                std::copy_n (held.bands.begin(), std::min (held.bands.size(), bandCount), peaks[0].begin());
                std::copy_n (held.bandsSecondary.begin(), std::min (held.bandsSecondary.size(), bandCount), peaks[1].begin());
            }
    updatePolar();
}

void AudioVisualiserDisplay::updateSpectrum (bool rebuild)
{
    if (rebuild || ! juce::exactlyEqual (bankSampleRate, frame->sampleRate))
    {
        bankSampleRate = frame->sampleRate;
        // Mel sums a fixed-width triangular band; retain its analysis bandwidth.
        bandCount = preferences.spectrum == SpectrumMode::bars ? static_cast<size_t> (preferences.bands)
            : preferences.spectrumFrequency.scale == VisualiserScale::mel ? AudioVisualiserSnapshot::melBands : AudioVisualiserSnapshot::curveBands;
        const auto& f = preferences.spectrumFrequency;
        bank.prepare (frame->sampleRate, f.maximumHz, f.scale, static_cast<int> (bandCount));
    }
    const auto boundary = clearBoundary();
    const auto latestEnd = frame->history.empty() ? uint64_t { 0 }
        : frame->streamStartSample + static_cast<uint64_t> (std::llround (frame->history.back().seconds * frame->sampleRate));
    if (boundary != 0 && latestEnd < boundary + AudioVisualiserSnapshot::fftSize)
        for (auto& channel : levels) channel.fill (0);
    else
    {
        if (preferences.separateSpectrumChannels)
        {
            bank.project (frame->spectrumPower, std::span (levels[0]).first (bandCount));
            bank.project (frame->spectrumPowerSecondary, std::span (levels[1]).first (bandCount));
        }
        else
        {
            bank.projectCombined (frame->spectrumPower, frame->spectrumPowerSecondary,
                                  std::span (levels[0]).first (bandCount), frame->inputMode);
            levels[1].fill (0);
        }
    }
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
        if (visible.empty()) frame = feed.snapshotPtr (*this);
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
    const auto previousInput = effectiveInput();
    const bool reset = rebuild || preferences.peakHold != next.peakHold
        || preferences.separateSpectrumChannels != next.separateSpectrumChannels;
    preferences = next;
    const bool inputChanged = previousInput != effectiveInput();
    if (inputChanged) changeInput();
    if (! isPolarStereoMode (preferences.stereo)) polar.reset();
    else if (! polar && ! visible.empty()) updatePolar();
    if (reset || inputChanged)
    {
        updateSpectrum (rebuild);
        for (auto& channel : peaks) channel.fill (0);
        if (next.peakHold)
        {
            const auto& f = next.spectrumFrequency;
            if (peakToken == 0)
            {
                peakToken = feed.addPeakHold (*this, f.scale, f.maximumHz, static_cast<int> (bandCount), clearBoundary(), ! next.separateSpectrumChannels);
                peakRevision = 1;
            }
            else
                peakRevision = feed.updatePeakHold (peakToken, f.scale, f.maximumHz, static_cast<int> (bandCount), ! next.separateSpectrumChannels);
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

void AudioVisualiserDisplay::selectFirstChannel (int channel)
{
    auto pair = availablePair();
    if (pair.right == channel) std::swap (pair.left, pair.right);
    else pair.left = channel;
    selectPair (pair);
}

void AudioVisualiserDisplay::selectSecondChannel (int channel)
{
    auto pair = availablePair();
    if (pair.left == channel) std::swap (pair.left, pair.right);
    else pair.right = channel;
    selectPair (pair);
}

VisualiserInput AudioVisualiserDisplay::effectiveInput() const
{
    auto input = preferences.input;
    if (spatial) input.mode = VisualiserChannelMode::leftRight;
    return input;
}

void AudioVisualiserDisplay::changeInput()
{
    if (peakToken != 0) { feed.removePeakHold (peakToken); peakToken = 0; }
    feed.selectInput (*this, effectiveInput());
    frame = feed.snapshotPtr (*this);
    polar.reset();
    updateSpectrum (true);
    for (auto& channel : peaks) channel.fill (0);
    updatePolar();
}

void AudioVisualiserDisplay::setSpatial (bool value)
{
    if (spatial == value) return;
    const auto previous = effectiveInput();
    spatial = value;
    if (previous != effectiveInput())
    {
        changeInput();
        if (preferences.peakHold)
        {
            const auto& f = preferences.spectrumFrequency;
            peakToken = feed.addPeakHold (*this, f.scale, f.maximumHz, static_cast<int> (bandCount), clearBoundary(), ! preferences.separateSpectrumChannels);
            peakRevision = 1;
            peaks = levels;
        }
        notify();
    }
}

int AudioVisualiserDisplay::signalCount() const
{
    return frame->inputMode == VisualiserChannelMode::leftRight
        || frame->inputMode == VisualiserChannelMode::midSide ? 2 : 1;
}

juce::String AudioVisualiserDisplay::signalLabel (int channel) const
{
    const auto mode = frame->inputMode;
    if (mode == VisualiserChannelMode::mid || (mode == VisualiserChannelMode::midSide && channel == 0)) return "M";
    if (mode == VisualiserChannelMode::side || (mode == VisualiserChannelMode::midSide && channel == 1)) return "S";
    const auto index = mode == VisualiserChannelMode::right || channel == 1 ? frame->pair.right : frame->pair.left;
    return outputLabel (index);
}

juce::String AudioVisualiserDisplay::outputLabel (int channel) const
{
    const auto label = frame->channelLabels[channel];
    return label.isNotEmpty() ? label : "Channel " + juce::String (channel + 1);
}

juce::String AudioVisualiserDisplay::pairCaption() const
{
    return outputLabel (frame->pair.left) + " / " + outputLabel (frame->pair.right);
}

juce::String AudioVisualiserDisplay::inputCaption() const
{
    auto caption = signalLabel (0);
    if (signalCount() == 2) caption += " / " + signalLabel (1);
    const auto mode = frame->inputMode;
    if (mode == VisualiserChannelMode::midSide || mode == VisualiserChannelMode::mid || mode == VisualiserChannelMode::side)
        caption += " (" + pairCaption() + ")";
    return caption;
}

void AudioVisualiserDisplay::setFrozen (bool hold)
{
    if (frozen == hold) return;
    frozen = hold;
    if (! frozen && polar) polar->resume (juce::Time::getMillisecondCounterHiRes() * 0.001);
    sample();
    notify();
}

void AudioVisualiserDisplay::copyPresentationFrom (const AudioVisualiserDisplay& source)
{
    setSpatial (source.spatial);
    setOptions (source.preferences);
    frame = source.frame;
    bank = source.bank;
    bankSampleRate = source.bankSampleRate;
    levels = source.levels;
    peaks = source.peaks;
    bandCount = source.bandCount;
    clearEpoch = source.clearEpoch;
    clearNextSample = source.clearNextSample;
    polar = source.polar ? std::make_unique<VisualiserPolarHistory> (*source.polar) : nullptr;
    frozen = source.frozen;
    notify();
}

void AudioVisualiserDisplay::clear()
{
    frame = feed.snapshotPtr (*this);
    clearEpoch = frame->epoch;
    clearNextSample = frame->nextInputSample;
    if (peakToken != 0) peakRevision = feed.clearPeakHold (peakToken);
    for (auto& channel : levels) channel.fill (0);
    for (auto& channel : peaks) channel.fill (0);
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

std::array<double, 64> AudioVisualiserDisplay::fanRadii() const
{
    std::array<double, 64> energy {};
    const auto samples = raw();
    const auto tail = samples.last (std::min<size_t> (samples.size(), AudioVisualiserSnapshot::fftSize));
    for (const auto& lr : tail)
    {
        const auto point = VisualiserPolarHistory::project (lr[0], lr[1]);
        // Both horizontal endpoints represent the same undirected axis.
        const auto position = point.angle / juce::MathConstants<float>::pi + 0.5f;
        const auto bin = static_cast<size_t> (std::lround (position * energy.size())) % energy.size();
        energy[bin] += static_cast<double> (point.mid) * point.mid + static_cast<double> (point.side) * point.side;
    }
    const auto peak = *std::max_element (energy.begin(), energy.end());
    if (peak > 0)
        for (auto& value : energy) value = std::sqrt (value / peak);
    return energy;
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
