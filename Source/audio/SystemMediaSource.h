#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <functional>
#include <memory>

// Byte-range reads may block on the shared cache. Call from a platform media worker, never the audio callback.
class SystemMediaStream
{
public:
    virtual ~SystemMediaStream() = default;
    virtual juce::int64 length() const = 0;
    virtual juce::String mimeType() const = 0;
    virtual juce::String fileExtension() const = 0;
    virtual int readAt (juce::int64 offset, void* destination, int bytes, const std::atomic_bool* cancelled = nullptr) = 0;
    virtual juce::String error() const = 0;
};

struct SystemPlaybackMedia
{
    juce::File file;
    std::shared_ptr<SystemMediaStream> stream;
};

struct PreparedSystemMediaStatus
{
    bool ready = false;
    SystemPlaybackMedia media;
    juce::String error;
};

// Retains the original representation and cancels its network reads when playback releases it.
class PreparedSystemMedia
{
public:
    virtual ~PreparedSystemMedia() = default;
    virtual PreparedSystemMediaStatus poll() const = 0;
    // A replacement gets a fresh native session, never a range in the old asset.
    virtual bool retry (const juce::String&) { return false; }
};
using SystemMediaFactory = std::function<std::shared_ptr<PreparedSystemMedia>()>;
