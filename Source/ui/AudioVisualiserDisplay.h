#pragma once

#include "app/VisualiserOptions.h"
#include "AudioVisualiserFeed.h"
#include "VisualiserEnvelope.h"
#include "VisualiserPolarHistory.h"
#include <set>

// Each display retains an immutable source frame and its own presentation state.
class AudioVisualiserDisplay final : private AudioVisualiserFeed::Consumer
{
public:
    struct Consumer
    {
        virtual ~Consumer() = default;
        virtual void displayChanged() = 0;
    };

    explicit AudioVisualiserDisplay (AudioVisualiserFeed&);
    ~AudioVisualiserDisplay() override;
    void setVisible (Consumer&, bool visible);
    void addObserver (Consumer& c) { observers.add (&c); }
    void removeObserver (Consumer& c) { observers.remove (&c); }
    // Actions consume the latest feed capture; batches poll once before iterating.
    void setFrozen (bool);
    void setBackgroundRecording (bool enabled) { feed.setBackgroundRecording (*this, enabled); }
    void copyPresentationFrom (const AudioVisualiserDisplay&);
    void clear();
    [[nodiscard]] const AudioVisualiserFeed& sources() const { return feed; }
    [[nodiscard]] VisualiserTap tap() const { return feed.resolveTap (preferences.tap); }
    void selectTap (VisualiserTap tapToUse) { auto next = preferences; next.tap = tapToUse; setOptions (next); }
    void selectPair (VisualiserChannelPair pair) { auto next = preferences; next.input.pair = pair; setOptions (next); }
    void selectFirstChannel (int channel);
    void selectSecondChannel (int channel);
    void setSpatial (bool);
    [[nodiscard]] int signalCount() const;
    [[nodiscard]] juce::String signalLabel (int channel) const;
    [[nodiscard]] juce::String inputCaption() const;
    [[nodiscard]] juce::String pairCaption() const;
    [[nodiscard]] const juce::StringArray& availableChannels() const { return feed.snapshot (*this).channelLabels; }
    [[nodiscard]] VisualiserChannelPair availablePair() const { return feed.snapshot (*this).pair; }
    void setOptions (const VisualiserOptions&);
    void setTrack (const juce::String& title, const juce::String& artist) { feed.setTrack (title, artist); }
    const juce::String& trackCaption() const { return feed.trackCaption(); }
    [[nodiscard]] const VisualiserOptions& options() const { return preferences; }
    // References and spans remain valid until this display accepts another frame.
    [[nodiscard]] const AudioVisualiserSnapshot& snapshot() const { return *frame; }
    [[nodiscard]] std::span<const VisualiserHistoryRow> history() const;
    [[nodiscard]] VisualiserEnvelope waveform() const;
    [[nodiscard]] std::span<const AudioVisualiserSnapshot::StereoSample> raw() const;
    [[nodiscard]] std::span<const AudioVisualiserSnapshot::TrailSample> trail() const;
    [[nodiscard]] std::span<const AudioVisualiserSnapshot::StereoSample> xy() const;
    [[nodiscard]] int observationMs() const;
    [[nodiscard]] float correlation() const;
    [[nodiscard]] std::array<double, 64> fanRadii() const;
    [[nodiscard]] std::span<const float> spectrum (size_t channel = 0) const { return { levels[channel].data(), bandCount }; }
    [[nodiscard]] std::span<const float> peakSpectrum (size_t channel = 0) const { return { peaks[channel].data(), bandCount }; }
    [[nodiscard]] const VisualiserPolarHistory& polarHistory() const;
    [[nodiscard]] bool isFrozen() const { return frozen; }
    std::function<void (const VisualiserOptions&)> onOptionsChanged;

private:
    void feedChanged() override;
    void sample();
    void captureWaveformBoundary();
    void notify();
    void updateSpectrum (bool rebuild);
    void configurePeakHold();
    void updatePolar (bool optionsOnly = false);
    VisualiserInput effectiveInput() const;
    juce::String channelLabel (int channel) const;
    void resetDisplay();
    [[nodiscard]] uint64_t clearBoundary() const;
    AudioVisualiserFeed& feed;
    std::shared_ptr<const AudioVisualiserSnapshot> frame;
    VisualiserOptions preferences;
    VisualiserFilterBank bank;
    double bankSampleRate = 0;
    std::unique_ptr<VisualiserPolarHistory> polar;
    std::array<std::array<float, AudioVisualiserSnapshot::curveBands>, 2> levels {}, peaks {};
    size_t bandCount = AudioVisualiserSnapshot::curveBands;
    uint64_t peakRevision = 0, clearEpoch = 0, clearNextSample = 0;
    std::optional<VisualiserHistoryRow> trimmedWaveform;
    std::set<Consumer*> visible;
    juce::ListenerList<Consumer> observers;
    bool frozen = false, spatial = false;
};
