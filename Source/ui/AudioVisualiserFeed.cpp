#include "AudioVisualiserFeed.h"

AudioVisualiserFeed::Stream::Stream (AudioVisualiser& source) : analyser (source)
{
    frames.emplace (0, std::make_shared<const AudioVisualiserSnapshot> (source.capture()));
}

void AudioVisualiserFeed::Stream::capture()
{
    std::vector<AudioVisualiser::InputToken> tokens;
    tokens.reserve (frames.size());
    for (const auto& entry : frames) tokens.push_back (entry.first);
    auto captured = analyser.captureInputs (tokens);
    size_t index = 0;
    for (auto& entry : frames)
        entry.second = std::make_shared<const AudioVisualiserSnapshot> (std::move (captured[index++]));
}

AudioVisualiserFeed::AudioVisualiserFeed (AudioVisualiser& master, AudioVisualiser* source)
    : output (master), input (source ? std::make_unique<Stream> (*source) : nullptr) {}

AudioVisualiserFeed::~AudioVisualiserFeed()
{
    stopTimer();
    output.analyser.setActive (false);
    if (input) input->analyser.setActive (false);
    for (const auto& entry : inputs) release (entry.second);
}

void AudioVisualiserFeed::addConsumer (Consumer& consumer, VisualiserInput selection)
{
    if (inputs.contains (&consumer)) return;
    subscribe (consumer, output, selection);
    consumers.add (&consumer);
}

void AudioVisualiserFeed::subscribe (Consumer& consumer, Stream& source, VisualiserInput selection)
{
    const auto token = source.analyser.addInput (selection);
    inputs.emplace (&consumer, Subscription { &source, token });
    if (! source.frames.contains (token))
        source.frames.emplace (token, std::make_shared<const AudioVisualiserSnapshot> (source.analyser.capture (token)));
}

void AudioVisualiserFeed::release (const Subscription& subscription)
{
    auto& analyser = subscription.stream->analyser;
    if (subscription.peak != 0) analyser.removePeakHold (subscription.peak);
    analyser.removeInput (subscription.token);
}

void AudioVisualiserFeed::unsubscribe (Consumer& consumer)
{
    const auto node = inputs.extract (&consumer);
    if (node.empty()) return;
    const auto& previous = node.mapped();
    release (previous);
    if (previous.token != 0 && std::none_of (inputs.begin(), inputs.end(), [&] (const auto& item)
        { return item.second.stream == previous.stream && item.second.token == previous.token; }))
        previous.stream->frames.erase (previous.token);
}

void AudioVisualiserFeed::removeConsumer (Consumer& consumer)
{
    consumers.remove (&consumer);
    setBackgroundRecording (consumer, false);
    setVisible (consumer, false);
    unsubscribe (consumer);
}
void AudioVisualiserFeed::updateActivity()
{
    const auto update = [this] (Stream& source)
    {
        const auto uses = [&] (const Consumer* consumer) { return inputs.at (consumer).stream == &source; };
        const bool active = std::any_of (visible.begin(), visible.end(), uses)
                         || std::any_of (backgroundRecording.begin(), backgroundRecording.end(), uses);
        if (active == source.active) return;
        source.active = active;
        source.analyser.setActive (active);
        source.capture();
    };
    update (output);
    if (input) update (*input);
}

void AudioVisualiserFeed::setBackgroundRecording (Consumer& consumer, bool enabled)
{
    const bool changed = enabled ? backgroundRecording.insert (&consumer).second : backgroundRecording.erase (&consumer) != 0;
    if (! changed) return;
    updateActivity();
}
void AudioVisualiserFeed::setVisible (Consumer& consumer, bool showing)
{
    const bool changed = showing ? visible.insert (&consumer).second : visible.erase (&consumer) != 0;
    if (! changed) return;
    updateActivity();
    if (visible.empty())
        stopTimer();
    else if (! isTimerRunning())
    {
        poll();
        startTimerHz (AudioVisualiserSnapshot::framesPerSecond);
    }
}

void AudioVisualiserFeed::poll()
{
    if (output.active) output.capture();
    if (input && input->active) input->capture();
    notify();
}

void AudioVisualiserFeed::notify()
{
    consumers.call ([] (Consumer& consumer) { consumer.feedChanged(); });
}
void AudioVisualiserFeed::selectInput (Consumer& consumer, VisualiserTap tap, VisualiserInput selection)
{
    auto& next = tap == VisualiserTap::input && input ? *input : output;
    const bool changingSource = inputs.at (&consumer).stream != &next;
    unsubscribe (consumer);
    subscribe (consumer, next, selection);
    if (changingSource) updateActivity();
}

std::shared_ptr<const AudioVisualiserSnapshot> AudioVisualiserFeed::snapshotPtr (const Consumer& consumer) const
{
    const auto& subscription = inputs.at (&consumer);
    return subscription.stream->frames.at (subscription.token);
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
uint64_t AudioVisualiserFeed::configurePeakHold (const Consumer& consumer, VisualiserScale scale, double maximumHz,
                                                int bands, uint64_t firstSample, bool combineChannels)
{
    auto& subscription = inputs.at (&consumer);
    if (subscription.peak != 0)
        return subscription.stream->analyser.updatePeakHold (subscription.peak, scale, maximumHz, bands, combineChannels);
    subscription.peak = subscription.stream->analyser.addPeakHold (scale, maximumHz, bands, firstSample, subscription.token, combineChannels);
    return 1;
}
uint64_t AudioVisualiserFeed::clearPeakHold (const Consumer& consumer)
{
    const auto& subscription = inputs.at (&consumer);
    return subscription.stream->analyser.clearPeakHold (subscription.peak);
}
void AudioVisualiserFeed::removePeakHold (const Consumer& consumer)
{
    auto& subscription = inputs.at (&consumer);
    if (subscription.peak != 0) subscription.stream->analyser.removePeakHold (std::exchange (subscription.peak, 0));
}
