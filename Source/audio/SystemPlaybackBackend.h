#pragma once

#include "audio/SystemMediaSource.h"
#include <memory>
#include <optional>

struct SystemPlaybackDevice
{
    bool followsSystemDefault = true;
    juce::String identifier;
    juce::String name;
};

struct SystemPlaybackStatus
{
    bool ready = false;
    bool buffering = false;
    bool ended = false;
    double positionSeconds = 0.0;
    double durationSeconds = 0.0;
    juce::String error;
};

// Control-thread API. Native callbacks retain their session state until cancellation completes.
class SystemPlaybackBackend
{
public:
    virtual ~SystemPlaybackBackend() = default;
    virtual juce::Result open (const SystemPlaybackMedia&, const SystemPlaybackDevice&, double startSeconds) = 0;
    virtual void close() = 0;
    virtual void setPlaying (bool) = 0;
    virtual bool seek (double seconds) = 0;
    virtual void setGain (double gain) = 0;
    virtual juce::Result setDevice (const SystemPlaybackDevice&) = 0;
    virtual bool isDeviceChangePending() const { return false; }
    virtual std::optional<juce::Result> pollDeviceChange() { return {}; }
    virtual SystemPlaybackStatus poll() = 0;
};

std::unique_ptr<SystemPlaybackBackend> createSystemPlaybackBackend();
