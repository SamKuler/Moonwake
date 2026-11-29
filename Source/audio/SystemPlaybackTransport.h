#pragma once

#include "audio/GaplessAudioSource.h"
#include "audio/SystemPlaybackBackend.h"

class SystemPlaybackTransport final
{
public:
    explicit SystemPlaybackTransport (
        std::function<std::unique_ptr<SystemPlaybackBackend>()> factory = createSystemPlaybackBackend);
    ~SystemPlaybackTransport();

    bool loadPlan (AudioPlaybackPlan, SystemPlaybackDevice, double gain, double startSeconds = 0.0);
    bool setUpcoming (std::vector<AudioPlaybackItem>, int repeatFrom,
                      std::optional<AudioPlaybackProgress> expected = {});
    void clear();
    void play();
    void pause();
    void poll();
    bool seek (double seconds);
    void setGain (double);
    juce::Result setDevice (const SystemPlaybackDevice&);

    bool isDeviceChangePending() const { return pendingDevice.has_value(); }
    std::optional<juce::Result> takeDeviceChangeResult() { return std::exchange (deviceChangeResult, {}); }

    AudioPlaybackProgress progress() const { return currentProgress; }
    bool isPlaying() const { return wantsPlay; }
    bool isLoaded() const { return ! plan.items.empty(); }
    juce::String error() const { return playbackError; }

private:
    void beginCurrent (double startSeconds);
    void openCurrent (const SystemPlaybackMedia&);
    void closeCurrent();
    void advance();
    void fail (juce::String);

    std::function<std::unique_ptr<SystemPlaybackBackend>()> createBackend;
    std::unique_ptr<SystemPlaybackBackend> backend;
    std::shared_ptr<PreparedSystemMedia> preparedMedia;
    SystemPlaybackDevice device;
    std::optional<SystemPlaybackDevice> pendingDevice;
    std::optional<juce::Result> deviceChangeResult;
    AudioPlaybackPlan plan;
    AudioPlaybackProgress currentProgress;
    juce::String playbackError;
    size_t currentIndex = 0;
    double gain = 1.0;
    bool nativeSessionOpen = false;
    bool wantsPlay = false;
};
