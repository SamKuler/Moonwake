#include "OutputCalibrationProcessor.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
double effectiveBandFrequency (const OutputEqBand& band, double rate)
{
    return juce::jmin (band.frequencyHz, rate * 0.49);
}

// Emit the same fixed-order cascade for the response plot and the audio banks.
void forEachSection (const OutputEqBand& band, double rate, auto emit) noexcept
{
    using Coefficients = juce::dsp::IIR::ArrayCoefficients<double>;
    const auto frequency = effectiveBandFrequency (band, rate);
    if (band.usesGain())
    {
        const auto gain = juce::Decibels::decibelsToGain (band.gainDb);
        if (band.type == OutputEqType::lowShelf) return emit (Coefficients::makeLowShelf (rate, frequency, band.q, gain));
        if (band.type == OutputEqType::highShelf) return emit (Coefficients::makeHighShelf (rate, frequency, band.q, gain));
        return emit (Coefficients::makePeakFilter (rate, frequency, band.q, gain));
    }

    const auto high = band.type == OutputEqType::highPass;
    const int order = band.slopeDbPerOctave / 6;
    if (order % 2 != 0)
    {
        const auto first = high ? Coefficients::makeFirstOrderHighPass (rate, frequency)
                                : Coefficients::makeFirstOrderLowPass (rate, frequency);
        emit (std::array<double, 6> { first[0], first[1], 0.0, first[2], first[3], 0.0 });
    }

    // Butterworth pole pairs, lowest Q first. Vary just the most resonant pair
    // so the combined magnitude at cutoff remains Q for every order above one.
    for (int pair = order / 2 - 1; pair >= 0; --pair)
    {
        const double angle = juce::MathConstants<double>::halfPi * (2 * pair + 1) / order;
        const double scale = pair == 0 ? band.q * juce::MathConstants<double>::sqrt2 : 1.0;
        const double q = order == 2 ? band.q : scale / (2.0 * std::sin (angle));
        emit (high ? Coefficients::makeHighPass (rate, frequency, q) : Coefficients::makeLowPass (rate, frequency, q));
    }
}
}

OutputEqualizerResponse calculateOutputEqualizerResponse (const OutputEqualizer& settings, double actualRate)
{
    const auto sampleRate = actualRate > 2.0 * minimumOutputEqFrequencyHz ? actualRate : 48000.0;
    OutputEqualizerResponse response;
    response.nyquistHz = sampleRate * 0.5;
    constexpr size_t gridPoints = 192;
    response.points.reserve (gridPoints + settings.bands.size());
    const auto frequencyRatio = response.nyquistHz / minimumOutputEqFrequencyHz;
    for (size_t index = 0; index + 1 < gridPoints; ++index)
        response.points.push_back ({ minimumOutputEqFrequencyHz
            * std::pow (frequencyRatio, static_cast<double> (index) / static_cast<double> (gridPoints - 1)) });
    response.points.push_back ({ response.nyquistHz });
    if (settings.bypassed) return response;

    // Near Nyquist, a narrow peak can fall between the logarithmic grid samples.
    for (const auto& band : settings.bands)
    {
        const auto centre = effectiveBandFrequency (band, sampleRate);
        if (centre >= minimumOutputEqFrequencyHz && band.isActive())
            response.points.push_back ({ centre });
    }
    std::ranges::sort (response.points, {}, &OutputEqualizerResponse::Point::frequencyHz);

    for (const auto& band : settings.bands)
    {
        if (! band.isActive()) continue;
        forEachSection (band, sampleRate, [&] (const auto& raw)
        {
            const juce::dsp::IIR::Coefficients<double> coefficients (raw);
            for (auto& point : response.points)
            {
                const auto magnitude = coefficients.getMagnitudeForFrequency (point.frequencyHz, sampleRate);
                point.gainDb += static_cast<float> (juce::Decibels::gainToDecibels (magnitude));
            }
        });
    }
    return response;
}

bool isValidOutputEqualizer (const OutputEqualizer& settings)
{
    return std::ranges::all_of (settings.bands, [] (const auto& band)
    {
        return band.type >= OutputEqType::lowShelf && band.type <= OutputEqType::lowPass
            && std::ranges::find (outputEqSlopes, band.slopeDbPerOctave) != outputEqSlopes.end()
            && band.frequencyHz >= minimumOutputEqFrequencyHz && band.frequencyHz <= maximumOutputEqFrequencyHz
            && band.gainDb >= minimumOutputEqGainDb && band.gainDb <= maximumOutputEqGainDb
            && band.q >= minimumOutputEqQ && band.q <= maximumOutputEqQ;
    });
}

bool isValidOutputCalibration (const OutputChannelCalibration& setting)
{
    if (! std::isfinite (setting.trimDb) || setting.trimDb < minimumCalibrationTrimDb
        || setting.trimDb > maximumCalibrationTrimDb || ! std::isfinite (setting.delayMs)
        || setting.delayMs < 0.0 || setting.delayMs > maximumCalibrationDelayMs
        || ! isValidOutputEqualizer (setting.equalizer))
        return false;
    for (const auto& layout : outputLayouts())
        if (layout.channels.getChannelIndexForType (setting.channel) >= 0) return true;
    return false;
}

std::vector<OutputChannelCalibration> defaultOutputCalibration()
{
    std::vector<OutputChannelCalibration> result;
    for (const auto& layout : outputLayouts())
        for (const auto channel : layout.channels.getChannelTypes())
            if (std::none_of (result.begin(), result.end(), [channel] (const auto& setting)
                { return setting.channel == channel; }))
                result.push_back ({ channel });
    return result;
}

void OutputCalibrationProcessor::EqualizerTargets::store (const OutputEqualizer& settings) noexcept
{
    revision.fetch_add (1, std::memory_order_acq_rel);
    for (size_t index = 0; index < bands.size(); ++index)
    {
        const auto& band = settings.bands[index];
        bands[index].frequencyHz.store (band.frequencyHz, std::memory_order_relaxed);
        bands[index].gainDb.store (band.gainDb, std::memory_order_relaxed);
        bands[index].q.store (band.q, std::memory_order_relaxed);
        bands[index].slopeDbPerOctave.store (band.slopeDbPerOctave, std::memory_order_relaxed);
        bands[index].type.store (band.type, std::memory_order_relaxed);
        bands[index].bypassed.store (band.bypassed, std::memory_order_relaxed);
    }
    bypassed.store (settings.bypassed, std::memory_order_relaxed);
    revision.fetch_add (1, std::memory_order_release);
}

void OutputCalibrationProcessor::EqualizerTargets::read (unsigned& observed, OutputEqualizer& settings) const noexcept
{
    const auto current = revision.load (std::memory_order_acquire);
    if (current == observed || (current & 1U) != 0) return;

    OutputEqualizer candidate;
    for (size_t index = 0; index < bands.size(); ++index)
    {
        auto& band = candidate.bands[index];
        band.frequencyHz = bands[index].frequencyHz.load (std::memory_order_relaxed);
        band.gainDb = bands[index].gainDb.load (std::memory_order_relaxed);
        band.q = bands[index].q.load (std::memory_order_relaxed);
        band.slopeDbPerOctave = bands[index].slopeDbPerOctave.load (std::memory_order_relaxed);
        band.type = bands[index].type.load (std::memory_order_relaxed);
        band.bypassed = bands[index].bypassed.load (std::memory_order_relaxed);
    }
    candidate.bypassed = bypassed.load (std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_acquire);
    if (revision.load (std::memory_order_relaxed) == current)
    {
        settings = candidate;
        observed = current;
    }
}

OutputEqualizerProcessor::Coefficients::Coefficients (const OutputEqualizer& settings, double rate) noexcept
{
    if (settings.bypassed) return;
    for (size_t index = 0; index < settings.bands.size(); ++index)
    {
        const auto& band = settings.bands[index];
        if (! band.isActive()) continue;
        size_t slot = index * sectionsPerBand;
        forEachSection (band, rate, [&] (const auto& raw)
        {
            const auto normalise = 1.0 / raw[3];
            activeSections |= 1U << slot;
            sections[slot++] = { raw[0] * normalise, raw[1] * normalise, raw[2] * normalise,
                                 raw[4] * normalise, raw[5] * normalise };
        });
    }
}

void OutputEqualizerProcessor::Bank::configure (const Coefficients& next, const Bank* previous) noexcept
{
    coefficients = next;
    reset();
    if (previous == nullptr) return;
    for (auto shared = next.activeSections & previous->coefficients.activeSections; shared != 0; shared &= shared - 1)
    {
        const auto index = static_cast<size_t> (std::countr_zero (shared));
        if (next.sections[index] == previous->coefficients.sections[index])
            filters[index] = previous->filters[index];
    }
}

void OutputEqualizerProcessor::Bank::reset() noexcept
{
    filters = {};
}

double OutputEqualizerProcessor::Bank::process (double sample) noexcept
{
    for (auto enabled = coefficients.activeSections; enabled != 0; enabled &= enabled - 1)
    {
        const auto index = static_cast<size_t> (std::countr_zero (enabled));
        auto& filter = filters[index];
        const auto& [b0, b1, b2, a1, a2] = coefficients.sections[index];
        const auto output = b0 * sample + filter.state1;
        filter.state1 = b1 * sample - a1 * output + filter.state2;
        filter.state2 = b2 * sample - a2 * output;
        sample = output;
    }
    return sample;
}

template<size_t Width>
void OutputCalibrationProcessor::EqualizerState<Width>::prepare (const EqualizerTargets& settings, double rate) noexcept
{
    settings.read (observed, target);
    applied = target;
    const OutputEqualizerProcessor::Coefficients coefficients (target, rate);
    for (auto& filter : filters) filter.prepare (coefficients, rate);
}

template<size_t Width>
void OutputCalibrationProcessor::EqualizerState<Width>::update (const EqualizerTargets& settings, double rate) noexcept
{
    settings.read (observed, target);
    if (target == applied || filters.front().isSmoothing()) return;
    applied = target;
    const OutputEqualizerProcessor::Coefficients coefficients (target, rate);
    for (auto& filter : filters) filter.update (coefficients);
}

void OutputEqualizerProcessor::prepare (const Coefficients& settings, double rate) noexcept
{
    active.configure (settings);
    mix.reset (rate, 0.02);
    mix.setCurrentAndTargetValue (0.0);
}

void OutputEqualizerProcessor::update (const Coefficients& settings) noexcept
{
    if (active.coefficients.activeSections == 0 && settings.activeSections == 0) return;
    incoming.configure (settings, &active);
    mix.setCurrentAndTargetValue (0.0);
    mix.setTargetValue (1.0);
}

void OutputEqualizerProcessor::reset() noexcept
{
    active.reset();
    incoming.reset();
}

float OutputEqualizerProcessor::process (float sample) noexcept
{
    const auto previous = active.process (sample);
    if (! mix.isSmoothing()) return static_cast<float> (previous);
    const auto next = incoming.process (sample);
    const auto amount = mix.getNextValue();
    if (! mix.isSmoothing()) active = incoming;
    return static_cast<float> (previous + amount * (next - previous));
}

void OutputEqualizerProcessor::process (float* samples, int count) noexcept
{
    if (active.coefficients.activeSections == 0 && ! mix.isSmoothing()) return;
    const juce::ScopedNoDenormals noDenormals;
    for (int i = 0; i < count; ++i) samples[i] = process (samples[i]);
}

OutputCalibrationProcessor::OutputCalibrationProcessor()
{
    static_assert (std::atomic<float>::is_always_lock_free);
    static_assert (std::atomic<double>::is_always_lock_free);
    static_assert (std::atomic<unsigned>::is_always_lock_free);
    static_assert (std::atomic<bool>::is_always_lock_free);
    static_assert (std::atomic<OutputEqType>::is_always_lock_free);
    for (auto& gain : gainTargets) gain.store (1.0f);
    for (auto& delay : delayTargets) delay.store (0.0);
}

void OutputCalibrationProcessor::setCalibration (
    const juce::AudioChannelSet& layout, const std::vector<OutputChannelCalibration>& settings)
{
    channelLayout = layout;
    for (int channel = 0; channel < maximumOutputChannels; ++channel)
    {
        const auto speaker = channel < layout.size() ? layout.getTypeOfChannel (channel)
                                                     : juce::AudioChannelSet::unknown;
        const auto found = std::find_if (settings.begin(), settings.end(), [speaker] (const auto& setting)
            { return setting.channel == speaker; });
        const auto gain = found != settings.end() ? juce::Decibels::decibelsToGain (found->trimDb)
            * (found->inverted ? -1.0f : 1.0f) : 1.0f;
        gainTargets[static_cast<size_t> (channel)].store (gain, std::memory_order_relaxed);
        delayTargets[static_cast<size_t> (channel)].store (
            found != settings.end() ? found->delayMs : 0.0, std::memory_order_relaxed);
        equalizerTargets[static_cast<size_t> (channel)].store (
            found != settings.end() ? found->equalizer : OutputEqualizer {});
    }
}

void OutputCalibrationProcessor::prepare (double rate)
{
    sampleRate = rate;
    history.setSize (maximumOutputChannels,
                     static_cast<int> (std::ceil (rate * maximumCalibrationDelayMs / 1000.0)) + 2);
    history.clear();
    writePosition = 0;
    lastOutput.fill (0.0f);
    stopFadeRemaining = 0;
    stopFadeLength = juce::jmax (1, static_cast<int> (rate * 0.005));
    for (size_t channel = 0; channel < gains.size(); ++channel)
    {
        equalizers[channel].prepare (equalizerTargets[channel], rate);
        gains[channel].reset (rate, 0.02);
        gains[channel].setCurrentAndTargetValue (gainTargets[channel].load (std::memory_order_relaxed));
        delays[channel].reset (rate, 0.02);
        delays[channel].setCurrentAndTargetValue (delayTargets[channel].load (std::memory_order_relaxed) * rate / 1000.0);
    }
    signalEnvelope.reset (rate, 0.02);
    signalEnvelope.setCurrentAndTargetValue (0.0f);
    testPeakEnvelope.setAttackTime (0.0f);
    testPeakEnvelope.setReleaseTime (80.0f);
    testPeakEnvelope.prepare ({ rate, 1, 1 });
}

void OutputCalibrationProcessor::prepareHeadphones (double rate) noexcept
{
    sampleRate = rate;
    headphones.prepare (headphoneTargets, rate);
}

void OutputCalibrationProcessor::processHeadphones (juce::AudioBuffer<float>& buffer, int frames) noexcept
{
    // Read the linked curve once so both ears start each crossfade on the same sample.
    headphones.update (headphoneTargets, sampleRate);
    for (size_t ear = 0; ear < headphones.filters.size(); ++ear)
        headphones.filters[ear].process (buffer.getWritePointer (static_cast<int> (ear)), frames);
}

void OutputCalibrationProcessor::setTestSignal (CalibrationTestSignal signal) noexcept
{
    signalRevision.fetch_add (1, std::memory_order_acq_rel);
    signalGain.store (juce::Decibels::decibelsToGain (signal.levelDbFS), std::memory_order_relaxed);
    signalFrequency.store (signal.frequencyHz, std::memory_order_relaxed);
    signalLowFrequency.store (signal.channel == juce::AudioChannelSet::LFE
        || signal.channel == juce::AudioChannelSet::LFE2, std::memory_order_relaxed);
    signalChannel.store (channelLayout.getChannelIndexForType (signal.channel), std::memory_order_relaxed);
    signalKind.store (static_cast<int> (signal.kind), std::memory_order_relaxed);
    signalRevision.fetch_add (1, std::memory_order_release);
}

void OutputCalibrationProcessor::stopTestSignal() noexcept
{
    if (signalKind.load (std::memory_order_relaxed) == 0) return;
    signalRevision.fetch_add (1, std::memory_order_acq_rel);
    signalKind.store (0, std::memory_order_relaxed);
    signalRevision.fetch_add (1, std::memory_order_release);
}

bool OutputCalibrationProcessor::isTestSignalActive() const noexcept
{
    return signalKind.load (std::memory_order_relaxed) != 0;
}

float OutputCalibrationProcessor::nextWhiteNoise() noexcept
{
    noiseSeed ^= noiseSeed << 13;
    noiseSeed ^= noiseSeed >> 17;
    noiseSeed ^= noiseSeed << 5;
    return static_cast<float> (static_cast<double> (noiseSeed) / 2147483648.0 - 1.0);
}

bool OutputCalibrationProcessor::renderTestSignal (juce::AudioBuffer<float>& buffer) noexcept
{
    auto revision = signalRevision.load (std::memory_order_acquire);
    if ((revision & 1U) == 0 && observedSignalRevision != revision)
    {
        const auto kind = static_cast<CalibrationTestSignal::Kind> (signalKind.load (std::memory_order_relaxed));
        const auto channel = signalChannel.load (std::memory_order_relaxed);
        const auto gain = signalGain.load (std::memory_order_relaxed);
        const auto frequency = signalFrequency.load (std::memory_order_relaxed);
        const auto lowFrequency = signalLowFrequency.load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (signalRevision.load (std::memory_order_relaxed) == revision)
        {
            activeSignalKind = kind;
            activeSignalChannel = channel;
            activeSignalGain = gain;
            activeSignalFrequency = frequency;
            activeSignalLowFrequency = lowFrequency;
        }
        else
            revision = observedSignalRevision;
    }
    else
        revision = observedSignalRevision;
    const auto active = activeSignalKind != CalibrationTestSignal::Kind::off;
    if (observedSignalRevision != revision)
    {
        // Test history must never enter music or a different speaker after a test change.
        history.clear();
        for (auto& equalizer : equalizers) equalizer.filters.front().reset();
        testPeakEnvelope.reset();
        writePosition = 0;
        stopOutput = lastOutput;
        stopFadeRemaining = wasTestSignalActive ? stopFadeLength : 0;
        observedSignalRevision = revision;
        phase = 0.0;
        noiseCounter = 0;
        noiseRows.fill (0.0f);
        lowPass = 0.0f;
        signalEnvelope.setCurrentAndTargetValue (0.0f);
        signalEnvelope.setTargetValue (active ? 1.0f : 0.0f);
        wasTestSignalActive = active;
    }
    if (! active) return false;
    buffer.clear();
    const auto channel = activeSignalChannel;
    if (channel < 0 || channel >= buffer.getNumChannels()) return true;
    const auto gain = activeSignalGain;
    const auto phaseStep = juce::MathConstants<double>::twoPi * activeSignalFrequency / sampleRate;
    const auto lowFrequency = activeSignalLowFrequency;
    const auto lowPassCoefficient = static_cast<float> (1.0 - std::exp (-juce::MathConstants<double>::twoPi * 120.0 / sampleRate));
    auto* samples = buffer.getWritePointer (channel);
    for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
    {
        float value;
        if (activeSignalKind == CalibrationTestSignal::Kind::sine)
        {
            value = static_cast<float> (std::sin (phase));
            phase += phaseStep;
            if (phase >= juce::MathConstants<double>::twoPi) phase -= juce::MathConstants<double>::twoPi;
        }
        else
        {
            // Octave-spaced sample-and-hold rows produce a bounded pink spectrum.
            const auto row = static_cast<size_t> (std::countr_zero (++noiseCounter));
            if (row < noiseRows.size()) noiseRows[row] = nextWhiteNoise();
            value = nextWhiteNoise();
            for (const auto held : noiseRows) value += held;
            value /= 17.0f;
            if (lowFrequency)
            {
                lowPass += lowPassCoefficient * (value - lowPass);
                value = lowPass;
            }
        }
        samples[sample] = value * gain * signalEnvelope.getNextValue();
    }
    return true;
}

void OutputCalibrationProcessor::process (juce::AudioBuffer<float>& buffer) noexcept
{
    if (history.getNumSamples() == 0) return;
    const juce::ScopedNoDenormals noDenormals;
    const auto testing = activeSignalKind == CalibrationTestSignal::Kind::off ? -1 : activeSignalChannel;
    const auto channels = juce::jmin (maximumOutputChannels, buffer.getNumChannels());
    for (int channel = 0; channel < channels; ++channel)
    {
        const auto index = static_cast<size_t> (channel);
        equalizers[index].update (equalizerTargets[index], sampleRate);
        gains[index].setTargetValue (gainTargets[index].load (std::memory_order_relaxed));
        delays[index].setTargetValue (delayTargets[index].load (std::memory_order_relaxed) * sampleRate / 1000.0);
    }
    const auto size = history.getNumSamples();
    for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
    {
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto index = static_cast<size_t> (channel);
            auto* delayLine = history.getWritePointer (channel);
            delayLine[writePosition] = buffer.getSample (channel, sample);
            const auto delay = delays[index].getNextValue();
            const auto whole = static_cast<int> (delay);
            const auto fraction = static_cast<float> (delay - whole);
            auto recent = writePosition - whole;
            if (recent < 0) recent += size;
            const auto older = recent == 0 ? size - 1 : recent - 1;
            auto output = (delayLine[recent] + fraction * (delayLine[older] - delayLine[recent]))
                * gains[index].getNextValue();
            output = equalizers[index].filters.front().process (output);
            if (stopFadeRemaining > 0)
                output += stopOutput[index] * static_cast<float> (stopFadeRemaining) / static_cast<float> (stopFadeLength);
            // A live test can combine generator level, speaker trim and several EQ boosts.
            // Follow peaks immediately to keep it within full scale and recover gain gradually.
            if (channel == testing)
                output /= juce::jmax (1.0f, testPeakEnvelope.processSample (0, output));
            buffer.setSample (channel, sample, output);
            lastOutput[index] = output;
        }
        if (stopFadeRemaining > 0) --stopFadeRemaining;
        if (++writePosition == size) writePosition = 0;
    }
}
