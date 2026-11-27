#include "AudioVisualiserFeed.h"

AudioVisualiserFeed::AudioVisualiserFeed (AudioVisualiser& source)
    : analyser (source), frame (std::make_shared<const AudioVisualiserSnapshot> (source.capture())) {}

AudioVisualiserFeed::~AudioVisualiserFeed()
{
    stopTimer();
    analyser.setActive (false);
}

void AudioVisualiserFeed::addConsumer (Consumer& consumer) { consumers.add (&consumer); }
void AudioVisualiserFeed::removeConsumer (Consumer& consumer)
{
    consumers.remove (&consumer);
    setVisible (consumer, false);
}

void AudioVisualiserFeed::setVisible (Consumer& consumer, bool showing)
{
    if (showing)
    {
        if (! visible.insert (&consumer).second) return;
        if (visible.size() == 1)
        {
            analyser.setActive (true);
            poll();
            startTimerHz (AudioVisualiserSnapshot::framesPerSecond);
        }
    }
    else if (visible.erase (&consumer) && visible.empty())
    {
        stopTimer();
        analyser.setActive (false);
        poll();
    }
}

void AudioVisualiserFeed::poll()
{
    frame = std::make_shared<const AudioVisualiserSnapshot> (analyser.capture());
    notify();
}

void AudioVisualiserFeed::notify()
{
    consumers.call ([] (Consumer& consumer) { consumer.feedChanged(); });
}

void AudioVisualiserFeed::selectPair (VisualiserChannelPair pair)
{
    analyser.configure (pair, AudioVisualiserSnapshot::maxHistorySeconds);
    poll();
}

void AudioVisualiserFeed::setTrack (const juce::String& title, const juce::String& artist)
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

AudioVisualiser::PeakToken AudioVisualiserFeed::addPeakHold (VisualiserScale scale, double maximumHz, int bands, uint64_t firstSample)
{ return analyser.addPeakHold (scale, maximumHz, bands, firstSample); }
uint64_t AudioVisualiserFeed::updatePeakHold (AudioVisualiser::PeakToken token, VisualiserScale scale, double maximumHz, int bands)
{ return analyser.updatePeakHold (token, scale, maximumHz, bands); }
uint64_t AudioVisualiserFeed::clearPeakHold (AudioVisualiser::PeakToken token) { return analyser.clearPeakHold (token); }
void AudioVisualiserFeed::removePeakHold (AudioVisualiser::PeakToken token) { analyser.removePeakHold (token); }
