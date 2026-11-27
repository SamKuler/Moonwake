#include "AudioVisualiserDisplay.h"

AudioVisualiserDisplay::~AudioVisualiserDisplay()
{
    stopTimer();
    analyser.setActive (false);
}

void AudioVisualiserDisplay::setVisible (Consumer& consumer, bool showing)
{
    if (showing)
    {
        if (! visible.insert (&consumer).second) return;
        if (visible.size() == 1)
        {
            analyser.setActive (true);
            if (! frozen) sample();
            startTimerHz (AudioVisualiserSnapshot::framesPerSecond);
        }
        consumer.displayChanged();
    }
    else if (visible.erase (&consumer) && visible.empty())
    {
        stopTimer();
        analyser.setActive (false);
        if (! frozen) sample();
        notify();
    }
}

void AudioVisualiserDisplay::sample()
{
    auto next = analyser.snapshot();
    const bool rebuild = next.sampleRate != frame.sampleRate;
    frame = std::move (next);
    updateSpectrum (rebuild);
    peaks = frame.peakBands;
}

void AudioVisualiserDisplay::updateSpectrum (bool rebuild)
{
    if (rebuild)
    {
        // Mel sums a fixed-width triangular band; retain its analysis bandwidth.
        bandCount = preferences.spectrum == SpectrumMode::bars ? static_cast<size_t> (preferences.bands)
            : preferences.spectrumFrequency.scale == VisualiserScale::mel ? AudioVisualiserSnapshot::melBands : levels.size();
        const auto& f = preferences.spectrumFrequency;
        bank.prepare (frame.sampleRate, f.maximumHz, f.scale, static_cast<int> (bandCount));
    }
    bank.project (frame.spectrumPower, std::span (levels).first (bandCount));
}

void AudioVisualiserDisplay::timerCallback()
{
    if (frozen) return;
    sample();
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
    if (reset)
    {
        updateSpectrum (rebuild);
        peaks = levels;
        const auto& f = next.spectrumFrequency;
        analyser.configurePeakHold (f.scale, f.maximumHz, next.peakHold ? static_cast<int> (bandCount) : 0);
    }
    if (onOptionsChanged) onOptionsChanged (preferences);
    notify();
}

void AudioVisualiserDisplay::setFrozen (bool hold)
{
    if (frozen == hold) return;
    frozen = hold;
    if (! frozen) sample();
    notify();
}

void AudioVisualiserDisplay::clear()
{
    analyser.reset();
    sample();
    notify();
}

void AudioVisualiserDisplay::selectPair (VisualiserChannelPair pair)
{
    analyser.configure (pair, AudioVisualiserSnapshot::maxHistorySeconds);
    frozen = false;
    sample();
    notify();
}

void AudioVisualiserDisplay::setTrack (const juce::String& title, const juce::String& artist)
{
    auto caption = title;
    if (artist.isNotEmpty())
    {
        if (caption.isNotEmpty()) caption += juce::String::fromUTF8 (" · ");
        caption += artist;
    }
    if (track == caption) return;
    track = std::move (caption);
    notify();
}
