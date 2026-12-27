#include "AudioVisualiserDisplay.h"
#include "i18n/TranslationManager.h"

AudioVisualiserDisplay::AudioVisualiserDisplay (AudioVisualiserFeed& source)
    : feed (source)
{
    feed.addConsumer (*this, preferences.input);
    frame = feed.snapshotPtr (*this);
    updateSpectrum (true);
}

AudioVisualiserDisplay::~AudioVisualiserDisplay()
{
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
    if (clearBoundary() != 0 && ! trimmedWaveform) captureWaveformBoundary();
    updateSpectrum (false);
    for (auto& channel : peaks) channel.fill (0);
    if (const auto peakToken = feed.peakToken (*this); peakToken != 0)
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
        bandCount = preferences.spectrum == SpectrumMode::bars ? static_cast<size_t> (preferences.bands)
                                                              : AudioVisualiserSnapshot::curveBands;
        const auto& f = preferences.spectrumFrequency;
        bank.prepare (frame->sampleRate, f.maximumHz, f.scale, static_cast<int> (bandCount), f.measure);
    }
    if (clearBoundary() != 0 && history().empty())
        for (auto& channel : levels) channel.fill (0);
    else
    {
        const auto lowLeft = frame->bass (0, clearBoundary()), lowRight = frame->bass (1, clearBoundary());
        if (preferences.separateSpectrumChannels)
        {
            bank.project (frame->spectrumPower, std::span (levels[0]).first (bandCount), lowLeft);
            bank.project (frame->spectrumPowerSecondary, std::span (levels[1]).first (bandCount), lowRight);
        }
        else
        {
            bank.projectCombined (frame->spectrumPower, frame->spectrumPowerSecondary,
                                  std::span (levels[0]).first (bandCount), frame->inputMode, lowLeft, lowRight);
            levels[1].fill (0);
        }
    }
}

void AudioVisualiserDisplay::updatePolar (bool optionsOnly)
{
    if (! isPolarStereoMode (preferences.stereo) && ! (spatial && preferences.stereo == StereoMode::midSide))
    {
        polar.reset();
        return;
    }
    if (optionsOnly && (polar || visible.empty())) return;
    if (! polar) polar = std::make_unique<VisualiserPolarHistory>();
    const auto now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    polar->update (*frame, raw(), now, preferences.polarDetection, preferences.tracePersistenceMs());
}

const VisualiserPolarHistory& AudioVisualiserDisplay::polarHistory() const
{
    static const VisualiserPolarHistory empty;
    return polar ? *polar : empty;
}

void AudioVisualiserDisplay::feedChanged()
{
    if (frozen) return;
    if (visible.empty()) frame = feed.snapshotPtr (*this);
    else sample();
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
        || preferences.spectrumFrequency.measure != next.spectrumFrequency.measure
        || preferences.spectrumFrequency.scale != next.spectrumFrequency.scale
        || preferences.spectrumFrequency.maximumHz != next.spectrumFrequency.maximumHz;
    const auto previousInput = effectiveInput();
    const auto previousTap = tap();
    const bool historyChanged = preferences.polarDetection != next.polarDetection
        || preferences.tracePersistenceMs() != next.tracePersistenceMs();
    const bool reset = rebuild || preferences.peakHold != next.peakHold
        || preferences.separateSpectrumChannels != next.separateSpectrumChannels;
    preferences = next;
    if (previousTap != tap()) clearEpoch = clearNextSample = 0;
    if (previousTap != tap() || previousInput != effectiveInput())
    {
        feed.selectInput (*this, tap(), effectiveInput());
        resetDisplay();
    }
    else
    {
        if (historyChanged && frozen && polar) polar->resume (juce::Time::getMillisecondCounterHiRes() * 0.001);
        updatePolar (! historyChanged);
        if (reset)
        {
            updateSpectrum (rebuild);
            configurePeakHold();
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

void AudioVisualiserDisplay::configurePeakHold()
{
    if (preferences.peakHold)
    {
        const auto& f = preferences.spectrumFrequency;
        peakRevision = feed.configurePeakHold (*this, f, static_cast<int> (bandCount),
                                               clearBoundary(), ! preferences.separateSpectrumChannels);
        peaks = levels;
    }
    else
    {
        feed.removePeakHold (*this);
        for (auto& channel : peaks) channel.fill (0);
    }
}

void AudioVisualiserDisplay::resetDisplay()
{
    frame = feed.snapshotPtr (*this);
    polar.reset();
    updateSpectrum (true);
    configurePeakHold();
    updatePolar();
}

void AudioVisualiserDisplay::setSpatial (bool value)
{
    if (spatial == value) return;
    const auto previous = effectiveInput();
    spatial = value;
    if (previous != effectiveInput())
    {
        feed.selectInput (*this, tap(), effectiveInput());
        resetDisplay();
        notify();
    }
    else updatePolar (true);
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
    return channelLabel (index);
}

juce::String AudioVisualiserDisplay::channelLabel (int channel) const
{
    const auto label = frame->channelLabels[channel];
    return label.isNotEmpty() ? label : I18n::tr ("studio.channel") + juce::String (channel + 1);
}

juce::String AudioVisualiserDisplay::pairCaption() const
{
    return channelLabel (frame->pair.left) + " / " + channelLabel (frame->pair.right);
}

juce::String AudioVisualiserDisplay::inputCaption() const
{
    auto caption = signalLabel (0);
    if (signalCount() == 2) caption += " / " + signalLabel (1);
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
    trimmedWaveform = source.trimmedWaveform;
    polar = source.polar ? std::make_unique<VisualiserPolarHistory> (*source.polar) : nullptr;
    frozen = source.frozen;
    notify();
}

void AudioVisualiserDisplay::clear()
{
    frame = feed.snapshotPtr (*this);
    clearEpoch = frame->epoch;
    clearNextSample = frame->nextInputSample;
    trimmedWaveform.reset();
    if (preferences.peakHold) peakRevision = feed.clearPeakHold (*this);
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
        if (end >= boundary + row.spectrumSamples) break;
        ++first;
    }
    return rows.subspan (first);
}

void AudioVisualiserDisplay::captureWaveformBoundary()
{
    // A Clear can split a waveform interval shared with other panels. Retain
    // just the post-Clear extrema and RMS before that PCM leaves the raw ring.
    const auto rows = std::span (frame->history);
    const auto boundary = clearBoundary();
    const auto endOf = [this] (const auto& row)
    {
        return frame->streamStartSample + static_cast<uint64_t> (std::llround (row.seconds * frame->sampleRate));
    };
    const auto first = std::ranges::upper_bound (rows, boundary, {}, endOf);
    if (first == rows.end()) return;
    auto& partial = trimmedWaveform.emplace();
    const auto end = endOf (*first);
    if (end - boundary >= first->sampleCount) return;
    const auto samples = raw();
    if (frame->rawEndPosition() - samples.size() != boundary || end - boundary > samples.size()) return;
    partial.seconds = first->seconds;
    partial.sampleCount = static_cast<uint32_t> (end - boundary);
    for (size_t channel = 0; channel < 2; ++channel)
    {
        double squares = 0;
        partial.minimum[channel] = partial.maximum[channel] = samples.front()[channel];
        for (const auto& pair : samples.first (partial.sampleCount))
        {
            const auto value = pair[channel];
            partial.minimum[channel] = std::min (partial.minimum[channel], value);
            partial.maximum[channel] = std::max (partial.maximum[channel], value);
            squares += static_cast<double> (value) * value;
        }
        partial.rms[channel] = static_cast<float> (std::sqrt (squares / partial.sampleCount));
    }
}

VisualiserEnvelope AudioVisualiserDisplay::waveform() const
{
    auto result = VisualiserEnvelope::visible (*frame, preferences.overviewSeconds);
    const auto boundary = clearBoundary();
    if (boundary == 0) return result;
    while (! result.rows.empty())
    {
        const auto& row = result.rows.front();
        const auto end = frame->streamStartSample + static_cast<uint64_t> (std::llround (row.seconds * frame->sampleRate));
        if (end >= boundary + row.sampleCount) break;
        if (trimmedWaveform && trimmedWaveform->sampleCount > 0 && juce::exactlyEqual (trimmedWaveform->seconds, row.seconds))
        {
            result.trimmedFirst = &*trimmedWaveform;
            break;
        }
        result.rows = result.rows.subspan (1);
    }
    return result;
}

std::span<const AudioVisualiserSnapshot::StereoSample> AudioVisualiserDisplay::raw() const
{
    auto samples = std::span (frame->raw);
    const auto boundary = clearBoundary();
    if (samples.empty() || boundary == 0) return samples;
    const auto end = frame->rawEndPosition();
    return samples.last (static_cast<size_t> (std::min<uint64_t> (samples.size(), end > boundary ? end - boundary : 0)));
}

std::span<const AudioVisualiserSnapshot::TrailSample> AudioVisualiserDisplay::trail() const
{
    const auto samples = std::span (frame->trail);
    const auto first = std::lower_bound (samples.begin(), samples.end(), clearBoundary(),
        [] (const auto& point, uint64_t boundary) { return point.position < boundary; });
    return { first, samples.end() };
}

std::span<const AudioVisualiserSnapshot::StereoSample> AudioVisualiserDisplay::xy() const
{
    return frame->observation (raw(), observationMs());
}

int AudioVisualiserDisplay::observationMs() const
{
    for (const int ms : { 200, 100, 80, 50 })
        if (ms <= preferences.observationMs && frame->sampleRate * ms <= 1000 * AudioVisualiserSnapshot::rawCapacity)
            return ms;
    return std::max (1, static_cast<int> (1000 * AudioVisualiserSnapshot::rawCapacity / frame->sampleRate));
}

std::array<double, 64> AudioVisualiserDisplay::fanRadii() const
{
    std::array<double, 64> energy {};
    std::array<int, 64> hits {};
    for (const auto& lr : xy())
    {
        const auto point = VisualiserPolarHistory::project (lr[0], lr[1]);
        if (juce::exactlyEqual (point.radius, 0.f)) continue;
        // Both horizontal endpoints represent the same undirected axis.
        const auto position = point.angle / juce::MathConstants<float>::pi + 0.5f;
        const auto bin = static_cast<size_t> (std::lround (position * energy.size())) % energy.size();
        const auto power = static_cast<double> (point.mid) * point.mid + static_cast<double> (point.side) * point.side;
        if (preferences.fanMeasure == FanMeasure::peak) energy[bin] = std::max (energy[bin], power);
        else energy[bin] += power;
        ++hits[bin];
    }
    if (preferences.fanMeasure == FanMeasure::rms)
        for (size_t i = 0; i < energy.size(); ++i)
            if (hits[i] > 0) energy[i] /= hits[i];
    const auto peak = *std::max_element (energy.begin(), energy.end());
    if (peak > 0)
        for (auto& value : energy) value = std::sqrt (value / peak);
    return energy;
}

float AudioVisualiserDisplay::correlation() const
{
    return AudioVisualiserSnapshot::correlationOf (xy());
}
