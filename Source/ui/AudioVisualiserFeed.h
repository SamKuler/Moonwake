#pragma once

#include "audio/AudioVisualiser.h"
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
    explicit AudioVisualiserFeed (AudioVisualiser&);
    ~AudioVisualiserFeed() override;
    void addConsumer (Consumer&, VisualiserInput = {});
    void removeConsumer (Consumer&);
    void setVisible (Consumer&, bool);
    void setBackgroundRecording (Consumer&, bool);
    void setTrack (const juce::String& title, const juce::String& artist);
    void selectInput (Consumer&, VisualiserInput);
    void poll();
    [[nodiscard]] const juce::String& trackCaption() const { return track; }
    [[nodiscard]] const AudioVisualiserSnapshot& snapshot() const { return *frame; }
    [[nodiscard]] std::shared_ptr<const AudioVisualiserSnapshot> snapshotPtr() const { return frame; }
    [[nodiscard]] const AudioVisualiserSnapshot& snapshot (const Consumer& c) const { return *snapshotPtr (c); }
    [[nodiscard]] std::shared_ptr<const AudioVisualiserSnapshot> snapshotPtr (const Consumer&) const;
    [[nodiscard]] size_t visibleConsumers() const { return visible.size(); }
    AudioVisualiser::PeakToken addPeakHold (VisualiserScale, double maximumHz, int bands, uint64_t firstSample = 0);
    AudioVisualiser::PeakToken addPeakHold (const Consumer&, VisualiserScale, double maximumHz, int bands,
                                          uint64_t firstSample = 0, bool combineChannels = false);
    uint64_t updatePeakHold (AudioVisualiser::PeakToken, VisualiserScale, double maximumHz, int bands, bool combineChannels = false);
    uint64_t clearPeakHold (AudioVisualiser::PeakToken);
    void removePeakHold (AudioVisualiser::PeakToken);

private:
    void timerCallback() override { poll(); }
    void notify();
    void updateActivity();
    void releaseInput (AudioVisualiser::InputToken);
    AudioVisualiser& analyser;
    std::shared_ptr<const AudioVisualiserSnapshot> frame;
    std::map<const Consumer*, AudioVisualiser::InputToken> inputs;
    std::map<AudioVisualiser::InputToken, std::shared_ptr<const AudioVisualiserSnapshot>> frames;
    std::set<Consumer*> visible;
    std::set<Consumer*> backgroundRecording;
    juce::ListenerList<Consumer> consumers;
    juce::String track;
};
