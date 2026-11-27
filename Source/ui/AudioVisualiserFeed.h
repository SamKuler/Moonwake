#pragma once

#include "audio/AudioVisualiser.h"
#include <juce_events/juce_events.h>
#include <set>

// Message-thread owner of shared collection and visible-consumer activity.
class AudioVisualiserFeed final : private juce::Timer
{
public:
    struct Consumer
    {
        virtual ~Consumer() = default;
        virtual void feedChanged() = 0;
    };
    explicit AudioVisualiserFeed (AudioVisualiser&);
    ~AudioVisualiserFeed() override;
    void addConsumer (Consumer&);
    void removeConsumer (Consumer&);
    void setVisible (Consumer&, bool);
    void setTrack (const juce::String& title, const juce::String& artist);
    void selectPair (VisualiserChannelPair);
    void poll();
    [[nodiscard]] const juce::String& trackCaption() const { return track; }
    [[nodiscard]] const AudioVisualiserSnapshot& snapshot() const { return *frame; }
    [[nodiscard]] std::shared_ptr<const AudioVisualiserSnapshot> snapshotPtr() const { return frame; }
    [[nodiscard]] size_t visibleConsumers() const { return visible.size(); }
    AudioVisualiser::PeakToken addPeakHold (VisualiserScale, double maximumHz, int bands, uint64_t firstSample = 0);
    uint64_t updatePeakHold (AudioVisualiser::PeakToken, VisualiserScale, double maximumHz, int bands);
    uint64_t clearPeakHold (AudioVisualiser::PeakToken);
    void removePeakHold (AudioVisualiser::PeakToken);

private:
    void timerCallback() override { poll(); }
    void notify();
    AudioVisualiser& analyser;
    std::shared_ptr<const AudioVisualiserSnapshot> frame;
    std::set<Consumer*> visible;
    juce::ListenerList<Consumer> consumers;
    juce::String track;
};
