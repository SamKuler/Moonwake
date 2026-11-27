#pragma once

#include "app/VisualiserOptions.h"
#include "AudioVisualiserFeed.h"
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
    void clear();
    void selectPair (VisualiserChannelPair pair) { feed.selectPair (pair); }
    void setOptions (const VisualiserOptions&);
    void setTrack (const juce::String& title, const juce::String& artist) { feed.setTrack (title, artist); }
    const juce::String& trackCaption() const { return feed.trackCaption(); }
    [[nodiscard]] const VisualiserOptions& options() const { return preferences; }
    // References and spans remain valid until this display accepts another frame.
    [[nodiscard]] const AudioVisualiserSnapshot& snapshot() const { return *frame; }
    [[nodiscard]] std::span<const VisualiserHistoryRow> history() const;
    [[nodiscard]] std::span<const AudioVisualiserSnapshot::StereoSample> raw() const;
    [[nodiscard]] std::span<const AudioVisualiserSnapshot::StereoSample> trail() const;
    [[nodiscard]] std::span<const AudioVisualiserSnapshot::StereoSample> xy() const;
    [[nodiscard]] float correlation() const;
    [[nodiscard]] std::span<const float> spectrum() const { return { levels.data(), bandCount }; }
    [[nodiscard]] std::span<const float> peakSpectrum() const { return { peaks.data(), bandCount }; }
    [[nodiscard]] const VisualiserPolarHistory& polarHistory() const;
    [[nodiscard]] bool isFrozen() const { return frozen; }
    std::function<void (const VisualiserOptions&)> onOptionsChanged;

private:
    void feedChanged() override;
    void sample();
    void notify();
    void updateSpectrum (bool rebuild);
    void updatePolar();
    [[nodiscard]] uint64_t clearBoundary() const;
    [[nodiscard]] std::span<const AudioVisualiserSnapshot::StereoSample> clippedSamples
        (const std::vector<AudioVisualiserSnapshot::StereoSample>&, double endSeconds, int stride) const;
    AudioVisualiserFeed& feed;
    std::shared_ptr<const AudioVisualiserSnapshot> frame;
    VisualiserOptions preferences;
    VisualiserFilterBank bank;
    double bankSampleRate = 0;
    std::unique_ptr<VisualiserPolarHistory> polar;
    std::array<float, AudioVisualiserSnapshot::curveBands> levels {}, peaks {};
    size_t bandCount = levels.size();
    AudioVisualiser::PeakToken peakToken = 0;
    uint64_t peakRevision = 0, clearEpoch = 0, clearNextSample = 0;
    std::set<Consumer*> visible;
    juce::ListenerList<Consumer> observers;
    bool frozen = false;
};
