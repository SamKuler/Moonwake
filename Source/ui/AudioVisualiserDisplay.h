#pragma once

#include "app/VisualiserOptions.h"
#include <juce_events/juce_events.h>
#include <set>

class AudioVisualiserDisplay final : private juce::Timer
{
public:
    struct Consumer
    {
        virtual ~Consumer() = default;
        virtual void displayChanged() = 0;
    };

    explicit AudioVisualiserDisplay (AudioVisualiser& source) : analyser (source) {}
    ~AudioVisualiserDisplay() override;
    void setVisible (Consumer&, bool visible);
    void addObserver (Consumer& c) { observers.add (&c); }
    void removeObserver (Consumer& c) { observers.remove (&c); }
    void setFrozen (bool);
    void clear();
    void selectPair (VisualiserChannelPair);
    void setOptions (const VisualiserOptions&);
    void setTrack (const juce::String& title, const juce::String& artist);
    const juce::String& trackCaption() const { return track; }
    [[nodiscard]] const VisualiserOptions& options() const { return preferences; }
    [[nodiscard]] const AudioVisualiserSnapshot& snapshot() const { return frame; }
    [[nodiscard]] std::span<const float> spectrum() const { return { levels.data(), bandCount }; }
    [[nodiscard]] std::span<const float> peakSpectrum() const { return { peaks.data(), bandCount }; }
    [[nodiscard]] bool isFrozen() const { return frozen; }
    std::function<void (const VisualiserOptions&)> onOptionsChanged;

private:
    void timerCallback() override;
    void sample();
    void notify();
    void updateSpectrum (bool rebuild);
    AudioVisualiser& analyser;
    AudioVisualiserSnapshot frame;
    VisualiserOptions preferences;
    VisualiserFilterBank bank;
    std::array<float, AudioVisualiserSnapshot::curveBands> levels {}, peaks {};
    size_t bandCount = levels.size();
    std::set<Consumer*> visible;
    juce::ListenerList<Consumer> observers;
    juce::String track;
    bool frozen = false;
};
