#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <cstdint>
#include <memory>
#include <vector>

struct PlaybackInputTap;

struct LiveInputDevice
{
    juce::String id, name;
    int channels = 0;
    bool isSystemAudio = false;
};

struct LiveInputStatus
{
    bool active = false;
    juce::String name, error;
    double sampleRate = 0.0;
    int channels = 0;
    uint64_t underruns = 0, overruns = 0;
    bool waitingForInput = false;
    bool cleanupErrorPending = false;
};

// Control methods and status snapshots run on the message thread. AudioSource
// preparation/release run with the output render callback detached, as in JUCE.
class LiveAudioInput final : public juce::AudioSource
{
public:
    LiveAudioInput();
    ~LiveAudioInput() override;

    static std::vector<LiveInputDevice> availableDevices();
    juce::String start (const juce::String& id, const juce::AudioChannelSet& outputLayout);
    void stop();
    // Survives changes to the selected input. Only consumed on the control thread.
    juce::String takeCleanupError();
    void setInputTap (PlaybackInputTap*) noexcept;
    void setOutputLayout (const juce::AudioChannelSet&);
    bool isActive() const noexcept;
    LiveInputStatus status() const;

    void prepareToPlay (int blockSize, double outputSampleRate) override;
    void releaseResources() override;
    void getNextAudioBlock (const juce::AudioSourceChannelInfo&) override;

private:
    class Impl;
    std::unique_ptr<Impl> impl;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LiveAudioInput)
};
