#pragma once

#include "audio/AudioVisualiser.h"
#include "app/VisualiserOptions.h"
#include <juce_events/juce_events.h>
#include <map>
#include <set>

// Message-thread owner of shared collection and independently subscribed displays.
class AudioVisualiserFeed final : private juce::Timer
{
public:
    struct Consumer
    {
        virtual ~Consumer() = default;
        virtual void feedChanged() = 0;
    };
    explicit AudioVisualiserFeed (AudioVisualiser& output, AudioVisualiser* input = nullptr);
    ~AudioVisualiserFeed() override;
    [[nodiscard]] bool hasInput() const { return input != nullptr; }
    void addConsumer (Consumer&, VisualiserInput = {});
    void removeConsumer (Consumer&);
    void setVisible (Consumer&, bool);
    void setBackgroundRecording (Consumer&, bool);
    void setTrack (const juce::String& title, const juce::String& artist);
    void selectInput (Consumer&, VisualiserTap, VisualiserInput);
    void poll();
    [[nodiscard]] const juce::String& trackCaption() const { return track; }
    [[nodiscard]] const AudioVisualiserSnapshot& snapshot (VisualiserTap tap = VisualiserTap::output) const { return *stream (tap).frames.at (0); }
    [[nodiscard]] std::shared_ptr<const AudioVisualiserSnapshot> snapshotPtr() const { return output.frames.at (0); }
    [[nodiscard]] const AudioVisualiserSnapshot& snapshot (const Consumer& c) const { return *snapshotPtr (c); }
    [[nodiscard]] std::shared_ptr<const AudioVisualiserSnapshot> snapshotPtr (const Consumer&) const;
    [[nodiscard]] size_t visibleConsumers() const { return visible.size(); }
    [[nodiscard]] AudioVisualiser::PeakToken peakToken (const Consumer& c) const { return inputs.at (&c).peak; }
    uint64_t configurePeakHold (const Consumer&, VisualiserScale, double maximumHz, int bands,
                                uint64_t firstSample, bool combineChannels);
    uint64_t clearPeakHold (const Consumer&);
    void removePeakHold (const Consumer&);

private:
    // Channel and peak tokens are scoped to the analyser that issued them.
    struct Stream
    {
        explicit Stream (AudioVisualiser&);
        void capture();
        AudioVisualiser& analyser;
        std::map<AudioVisualiser::InputToken, std::shared_ptr<const AudioVisualiserSnapshot>> frames;
        bool active = false;
    };
    struct Subscription
    {
        Stream* stream;
        AudioVisualiser::InputToken token;
        AudioVisualiser::PeakToken peak = 0;
    };
    void timerCallback() override { poll(); }
    void notify();
    void updateActivity();
    void subscribe (Consumer&, Stream&, VisualiserInput);
    void unsubscribe (Consumer&);
    void release (const Subscription&);
    const Stream& stream (VisualiserTap tap) const { return tap == VisualiserTap::input && input ? *input : output; }
    Stream output;
    std::unique_ptr<Stream> input;
    std::map<const Consumer*, Subscription> inputs;
    std::set<Consumer*> visible;
    std::set<Consumer*> backgroundRecording;
    juce::ListenerList<Consumer> consumers;
    juce::String track;
};
