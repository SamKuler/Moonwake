#include "AudioVisualiserFeed.h"

AudioVisualiserFeed::AudioVisualiserFeed (AudioVisualiser& source)
    : analyser (source), frame (std::make_shared<const AudioVisualiserSnapshot> (source.capture())) {}

AudioVisualiserFeed::~AudioVisualiserFeed()
{
    stopTimer();
    analyser.setActive (false);
    for (const auto& [consumer, input] : inputs) { juce::ignoreUnused (consumer); analyser.removeInput (input); }
}

void AudioVisualiserFeed::addConsumer (Consumer& consumer, VisualiserInput selection)
{
    if (inputs.contains (&consumer)) return;
    const auto token = analyser.addInput (selection);
    inputs.emplace (&consumer, token);
    if (! frames.contains (token))
        frames.emplace (token, token == 0 ? frame : std::make_shared<const AudioVisualiserSnapshot> (analyser.capture (token)));
    consumers.add (&consumer);
}
void AudioVisualiserFeed::releaseInput (AudioVisualiser::InputToken token)
{
    analyser.removeInput (token);
    if (std::none_of (inputs.begin(), inputs.end(), [token] (const auto& item) { return item.second == token; }))
        frames.erase (token);
}
void AudioVisualiserFeed::removeConsumer (Consumer& consumer)
{
    consumers.remove (&consumer);
    setBackgroundRecording (consumer, false);
    setVisible (consumer, false);
    const auto it = inputs.find (&consumer);
    if (it == inputs.end()) return;
    const auto token = it->second;
    inputs.erase (it);
    releaseInput (token);
}
void AudioVisualiserFeed::updateActivity()
{
    analyser.setActive (! visible.empty() || ! backgroundRecording.empty());
}
void AudioVisualiserFeed::setBackgroundRecording (Consumer& consumer, bool enabled)
{
    const bool changed = enabled ? backgroundRecording.insert (&consumer).second : backgroundRecording.erase (&consumer) != 0;
    if (! changed) return;
    updateActivity();
}
void AudioVisualiserFeed::setVisible (Consumer& consumer, bool showing)
{
    if (showing)
    {
        if (! visible.insert (&consumer).second) return;
        if (visible.size() == 1)
        {
            updateActivity();
            poll();
            startTimerHz (AudioVisualiserSnapshot::framesPerSecond);
        }
    }
    else if (visible.erase (&consumer) && visible.empty())
    {
        stopTimer();
        updateActivity();
        poll();
    }
}
void AudioVisualiserFeed::poll()
{
    std::vector<AudioVisualiser::InputToken> tokens { 0 };
    tokens.reserve (frames.size() + 1);
    for (const auto& [token, latest] : frames)
    {
        juce::ignoreUnused (latest);
        if (token != 0) tokens.push_back (token);
    }
    auto captured = analyser.captureInputs (tokens);
    frame = std::make_shared<const AudioVisualiserSnapshot> (std::move (captured.front()));
    size_t index = 1;
    for (auto& [token, latest] : frames)
        latest = token == 0 ? frame : std::make_shared<const AudioVisualiserSnapshot> (std::move (captured[index++]));
    notify();
}
void AudioVisualiserFeed::notify()
{
    consumers.call ([] (Consumer& consumer) { consumer.feedChanged(); });
}
void AudioVisualiserFeed::selectInput (Consumer& consumer, VisualiserInput selection)
{
    const auto it = inputs.find (&consumer);
    if (it == inputs.end()) return;
    const auto old = it->second;
    inputs.erase (it);
    releaseInput (old);
    const auto token = analyser.addInput (selection);
    inputs.emplace (&consumer, token);
    if (! frames.contains (token))
        frames.emplace (token, token == 0 ? frame : std::make_shared<const AudioVisualiserSnapshot> (analyser.capture (token)));
}
std::shared_ptr<const AudioVisualiserSnapshot> AudioVisualiserFeed::snapshotPtr (const Consumer& consumer) const
{
    return frames.at (inputs.at (&consumer));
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
AudioVisualiser::PeakToken AudioVisualiserFeed::addPeakHold (const Consumer& consumer, VisualiserScale scale,
                                                          double maximumHz, int bands, uint64_t firstSample, bool combineChannels)
{ return analyser.addPeakHold (scale, maximumHz, bands, firstSample, inputs.at (&consumer), combineChannels); }
uint64_t AudioVisualiserFeed::updatePeakHold (AudioVisualiser::PeakToken token, VisualiserScale scale, double maximumHz, int bands, bool combineChannels)
{ return analyser.updatePeakHold (token, scale, maximumHz, bands, combineChannels); }
uint64_t AudioVisualiserFeed::clearPeakHold (AudioVisualiser::PeakToken token) { return analyser.clearPeakHold (token); }
void AudioVisualiserFeed::removePeakHold (AudioVisualiser::PeakToken token) { analyser.removePeakHold (token); }
