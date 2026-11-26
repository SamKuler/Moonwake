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
        if (! frozen) frame = {};
    }
}

void AudioVisualiserDisplay::sample()
{
    auto next = analyser.snapshot();
    const bool reset = next.epoch != frame.epoch || next.droppedFrames != frame.droppedFrames;
    const bool rebuild = next.sampleRate != frame.sampleRate;
    frame = std::move (next);
    updateSpectrum (reset, rebuild);
}

void AudioVisualiserDisplay::updateSpectrum (bool reset, bool rebuild)
{
    if (rebuild)
    {
        bandCount = preferences.spectrum == SpectrumMode::bars ? static_cast<size_t> (preferences.bands) : levels.size();
        const auto& f = preferences.spectrumFrequency;
        bank.prepare (frame.sampleRate, f.maximumHz, f.scale, static_cast<int> (bandCount));
    }
    bank.project (frame.spectrumPower, std::span (levels).first (bandCount));
    if (reset) peaks = levels;
    if (preferences.peakHold)
        for (size_t i = 0; i < bandCount; ++i) peaks[i] = std::max (peaks[i], levels[i]);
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
}

void AudioVisualiserDisplay::setOptions (const VisualiserOptions& next)
{
    if (preferences == next) return;
    const bool rebuild = preferences.spectrum != next.spectrum || preferences.bands != next.bands
        || preferences.spectrumFrequency.scale != next.spectrumFrequency.scale
        || preferences.spectrumFrequency.maximumHz != next.spectrumFrequency.maximumHz;
    const bool reset = rebuild || preferences.peakHold != next.peakHold;
    preferences = next;
    if (reset) updateSpectrum (true, rebuild);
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
