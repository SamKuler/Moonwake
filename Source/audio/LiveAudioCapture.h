#pragma once

#include "LiveAudioInput.h"

#include <atomic>

namespace moonwake::live
{
inline constexpr int maximumInputChannels = 64;
inline constexpr auto systemAudioDeviceID = "moonwake:system-audio";

enum class CaptureFailure
{
    none,
    deviceStopped,
    deviceError,
    formatChanged,
    invalidBuffer,
    cleanupFailed,
    unsupportedOutput,
    inputPermission
};

struct CaptureFormat
{
    double sampleRate = 0.0;
    int channels = 0, blockSize = 0;
    juce::AudioChannelSet layout;
};

// The producer owns its write cursor; the output callback owns its read cursor.
// Each channel pointer advances by strides[channel] float samples per frame.
class CaptureSink
{
public:
    virtual ~CaptureSink() = default;
    virtual void push (const float* const* channels, const int* strides,
                       int channelCount, int frames) noexcept = 0;
    virtual void failed (CaptureFailure) noexcept = 0;
};

class LiveAudioCapture
{
public:
    virtual ~LiveAudioCapture() = default;
    virtual const CaptureFormat& format() const noexcept = 0;
    virtual juce::String displayName() const = 0;
    virtual juce::String start() = 0;
    // Success means the producer and all callbacks/listeners are detached.
    // Native cleanup failures return an actionable error.
    virtual juce::String stop() = 0;
    // Called on the control thread to validate deferred native property changes.
    virtual void poll() {}
    virtual bool waiting() const noexcept { return false; }
};

#if defined (MOONWAKE_TEST_LIVE_CAPTURE)
inline std::unique_ptr<LiveAudioCapture> (*systemCaptureFixture) (CaptureSink&) = nullptr;
#endif
std::vector<LiveInputDevice> inputDevices();
std::unique_ptr<LiveAudioCapture> openCapture (const juce::String& id, CaptureSink&,
                                             juce::String& error);
#if JUCE_MAC
enum class MicrophoneAccess { pending, granted, denied };
MicrophoneAccess microphoneAccess (bool requestIfNeeded);
bool systemAudioAvailable() noexcept;
std::unique_ptr<LiveAudioCapture> openSystemAudioCapture (CaptureSink&, juce::String& error);
#endif
} // namespace moonwake::live
