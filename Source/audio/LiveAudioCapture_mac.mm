#include "LiveAudioCapture.h"

#if JUCE_MAC
#import <AVFoundation/AVFoundation.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreAudio/CATapDescription.h>
#import <CoreAudio/AudioHardwareTapping.h>
#import <Foundation/Foundation.h>

#include <array>
#include <cstring>
#include <cmath>
#include <thread>
#include <unistd.h>

namespace moonwake::live
{
MicrophoneAccess microphoneAccess (bool requestIfNeeded)
{
    const auto status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if (status == AVAuthorizationStatusAuthorized) return MicrophoneAccess::granted;
    if (status != AVAuthorizationStatusNotDetermined) return MicrophoneAccess::denied;
    // The capture polls on the control thread. Stopping it also cancels the pending start.
    if (requestIfNeeded)
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL) {}];
    return MicrophoneAccess::pending;
}

namespace
{
AudioObjectPropertyAddress address (AudioObjectPropertySelector selector,
                                    AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal)
{
    return { selector, scope, kAudioObjectPropertyElementMain };
}

template <typename Value>
OSStatus readProperty (AudioObjectID object, AudioObjectPropertyAddress property, Value& value)
{
    auto size = static_cast<UInt32> (sizeof (Value));
    return AudioObjectGetPropertyData (object, &property, 0, nullptr, &size, &value);
}

juce::String audioError (const juce::String& action, OSStatus error)
{
    const auto code = juce::String (static_cast<int> (error));
    if (error == kAudioDevicePermissionsError)
        return "System audio capture was denied (Core Audio " + code
             + "). Check System Settings > Privacy & Security > Screen & System Audio Recording, then try again.";
    return action + " (Core Audio " + code + ").";
}

bool isFloatPCM (const AudioStreamBasicDescription& value)
{
    const auto planar = (value.mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    const auto expectedBytes = static_cast<UInt32> (sizeof (float)) * (planar ? 1 : value.mChannelsPerFrame);
    return value.mFormatID == kAudioFormatLinearPCM
        && (value.mFormatFlags & kAudioFormatFlagIsFloat) != 0
        && (value.mFormatFlags & kAudioFormatFlagIsPacked) != 0
        && (value.mFormatFlags & kAudioFormatFlagIsBigEndian) == kAudioFormatFlagsNativeEndian
        && value.mBitsPerChannel == 32 && value.mFramesPerPacket == 1
        && value.mChannelsPerFrame > 0 && value.mChannelsPerFrame <= maximumInputChannels
        && value.mBytesPerFrame == expectedBytes && value.mBytesPerPacket == expectedBytes;
}

bool sameFormat (const AudioStreamBasicDescription& a, const AudioStreamBasicDescription& b)
{
    return std::abs (a.mSampleRate - b.mSampleRate) < 0.01 && a.mFormatID == b.mFormatID
        && a.mFormatFlags == b.mFormatFlags && a.mBytesPerPacket == b.mBytesPerPacket
        && a.mFramesPerPacket == b.mFramesPerPacket && a.mBytesPerFrame == b.mBytesPerFrame
        && a.mChannelsPerFrame == b.mChannelsPerFrame && a.mBitsPerChannel == b.mBitsPerChannel;
}

class API_AVAILABLE(macos(14.2)) SystemCapture final : public LiveAudioCapture
{
public:
    explicit SystemCapture (CaptureSink& sink) : state (std::make_unique<State> (sink)) {}

    ~SystemCapture() override
    {
        stop();
        // A failed HAL removal can leave Core Audio owning its callback context.
        // Retain that stopped context so a delayed callback never touches freed memory.
        if (aggregate != kAudioObjectUnknown || tap != kAudioObjectUnknown || hasListeners())
            state.release();
    }

    juce::String open()
    {
        @autoreleasepool
        {
            auto pid = getpid();
            AudioObjectID process = kAudioObjectUnknown;
            auto property = address (kAudioHardwarePropertyTranslatePIDToProcessObject);
            auto size = static_cast<UInt32> (sizeof (process));
            auto result = AudioObjectGetPropertyData (kAudioObjectSystemObject, &property,
                static_cast<UInt32> (sizeof (pid)), &pid, &size, &process);
            if (result != noErr)
                return audioError ("Could not identify Moonwake's audio output", result);
            if (process == kAudioObjectUnknown)
                return "Start Moonwake's audio output before capturing system audio.";

            CATapDescription* description = [[CATapDescription alloc]
                initStereoGlobalTapButExcludeProcesses:@[@(process)]];
            description.name = @"Moonwake System Audio";
            description.privateTap = YES;
            description.muteBehavior = CATapMutedWhenTapped;
            result = AudioHardwareCreateProcessTap (description, &tap);
            if (result != noErr)
                return audioError ("Could not create the system audio tap", result);

            AudioStreamBasicDescription tapFormat {};
            result = readProperty (tap, address (kAudioTapPropertyFormat), tapFormat);
            if (result != noErr)
                return audioError ("Could not read the system audio format", result);
            if (! isFloatPCM (tapFormat) || tapFormat.mChannelsPerFrame != 2)
                return "System audio capture requires stereo 32-bit floating-point PCM. Check the source device's audio format.";

            CFStringRef tapUID = nullptr;
            result = readProperty (tap, address (kAudioTapPropertyUID), tapUID);
            if (result != noErr || tapUID == nullptr)
                return audioError ("Could not identify the system audio tap", result);
            NSDictionary* aggregateDescription = @{
                @kAudioAggregateDeviceNameKey: @"Moonwake System Audio Input",
                @kAudioAggregateDeviceUIDKey: [[NSUUID UUID] UUIDString],
                @kAudioAggregateDeviceIsPrivateKey: @YES,
                @kAudioAggregateDeviceTapAutoStartKey: @YES,
                @kAudioAggregateDeviceTapListKey: @[@{
                    @kAudioSubTapUIDKey: (__bridge NSString*) tapUID,
                    @kAudioSubTapDriftCompensationKey: @YES
                }]
            };
            result = AudioHardwareCreateAggregateDevice ((__bridge CFDictionaryRef) aggregateDescription, &aggregate);
            CFRelease (tapUID);
            if (result != noErr)
                return audioError ("Could not open the system audio input", result);

            result = readProperty (aggregate,
                address (kAudioDevicePropertyStreamFormat, kAudioObjectPropertyScopeInput), state->format);
            if (result != noErr)
                return audioError ("Could not read the system audio input format", result);
            if (! isFloatPCM (state->format)
                || std::abs (state->format.mSampleRate - tapFormat.mSampleRate) >= 0.01
                || state->format.mChannelsPerFrame != tapFormat.mChannelsPerFrame)
                return "The system audio input format is changing. Wait for the output device to settle, then start it again.";
            originalTapFormat = tapFormat;
            UInt32 blockSize = 0;
            result = readProperty (aggregate, address (kAudioDevicePropertyBufferFrameSize), blockSize);
            if (result != noErr)
                return audioError ("Could not read the system audio buffer size", result);
            formatValue = { state->format.mSampleRate, static_cast<int> (state->format.mChannelsPerFrame),
                            static_cast<int> (blockSize), juce::AudioChannelSet::stereo() };

            registrations = {{
                { tap, address (kAudioTapPropertyFormat), false },
                { aggregate, address (kAudioDevicePropertyNominalSampleRate), false },
                { aggregate, address (kAudioDevicePropertyDeviceIsAlive), false },
                { aggregate, address (kAudioDevicePropertyStreamFormat, kAudioObjectPropertyScopeInput), false },
                { aggregate, address (kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeInput), false }
            }};
            for (auto& registration : registrations)
            {
                result = AudioObjectAddPropertyListener (registration.object, &registration.property,
                                                         propertyChanged, state.get());
                if (result != noErr)
                    return audioError ("Could not monitor the system audio input", result);
                registration.installed = true;
            }
            result = AudioDeviceCreateIOProcID (aggregate, inputCallback, state.get(), &ioProc);
            if (result != noErr)
                return audioError ("Could not prepare system audio capture", result);
            return {};
        }
    }

    const CaptureFormat& format() const noexcept override { return formatValue; }
    juce::String displayName() const override { return "System audio"; }

    juce::String start() override
    {
        state->stopping.store (false);
        state->changes.fetch_add (1);
        const auto result = AudioDeviceStart (aggregate, ioProc);
        if (result != noErr)
            return audioError ("Could not start system audio capture", result);
        running = true;
        // Validate any notifications delivered while the tap was starting.
        poll();
        return {};
    }

    juce::String stop() override
    {
        state->stopping.store (true);
        OSStatus firstError = noErr;
        const auto record = [&firstError] (OSStatus result)
        {
            if (firstError == noErr && result != noErr)
                firstError = result;
        };
        if (running)
        {
            const auto result = AudioDeviceStop (aggregate, ioProc);
            record (result);
            if (result == noErr)
                running = false;
        }
        for (auto& registration : registrations)
            if (registration.installed)
            {
                const auto result = AudioObjectRemovePropertyListener (
                    registration.object, &registration.property, propertyChanged, state.get());
                record (result);
                if (result == noErr)
                    registration.installed = false;
            }
        if (ioProc != nullptr)
        {
            const auto result = AudioDeviceDestroyIOProcID (aggregate, ioProc);
            record (result);
            if (result == noErr)
            {
                ioProc = nullptr;
                running = false;
            }
        }
        if (aggregate != kAudioObjectUnknown)
        {
            const auto result = AudioHardwareDestroyAggregateDevice (aggregate);
            record (result);
            if (result == noErr)
            {
                for (auto& registration : registrations)
                    if (registration.object == aggregate)
                        registration.installed = false;
                aggregate = kAudioObjectUnknown;
                ioProc = nullptr;
                running = false;
            }
        }
        if (tap != kAudioObjectUnknown)
        {
            const auto result = AudioHardwareDestroyProcessTap (tap);
            record (result);
            if (result == noErr)
            {
                for (auto& registration : registrations)
                    if (registration.object == tap)
                        registration.installed = false;
                tap = kAudioObjectUnknown;
            }
        }
        while (state->callbacks.load() != 0)
            std::this_thread::yield();
        if (firstError != noErr)
        {
            state->sink.failed (CaptureFailure::cleanupFailed);
            return "System audio did not stop completely (Core Audio "
                 + juce::String (static_cast<int> (firstError))
                 + "). Quit Moonwake to release the audio capture and restore source sound.";
        }
        return {};
    }

    void poll() override
    {
        if (state->stopping.load())
            return;
        const auto revision = state->changes.load();
        if (revision == state->validatedChanges.load())
            return;
        AudioStreamBasicDescription tapFormat {}, inputFormat {};
        Float64 rate = 0.0;
        UInt32 alive = 0;
        const auto valid = readProperty (tap, address (kAudioTapPropertyFormat), tapFormat) == noErr
            && readProperty (aggregate, address (kAudioDevicePropertyStreamFormat, kAudioObjectPropertyScopeInput), inputFormat) == noErr
            && readProperty (aggregate, address (kAudioDevicePropertyNominalSampleRate), rate) == noErr
            && readProperty (aggregate, address (kAudioDevicePropertyDeviceIsAlive), alive) == noErr;
        if (! valid || alive == 0)
        {
            state->sink.failed (CaptureFailure::deviceStopped);
            return;
        }
        if (! sameFormat (tapFormat, originalTapFormat) || ! sameFormat (inputFormat, state->format)
            || std::abs (rate - state->format.mSampleRate) >= 0.01)
        {
            state->sink.failed (CaptureFailure::formatChanged);
            return;
        }
        state->validatedChanges.store (revision);
    }

private:
    struct State
    {
        explicit State (CaptureSink& sinkToUse) : sink (sinkToUse) {}
        CaptureSink& sink;
        AudioStreamBasicDescription format {};
        std::atomic_bool stopping { true };
        std::atomic<int> callbacks { 0 };
        std::atomic<uint64_t> changes { 0 }, validatedChanges { 0 };
    };

    struct Registration
    {
        AudioObjectID object = kAudioObjectUnknown;
        AudioObjectPropertyAddress property {};
        bool installed = false;
    };

    struct CallbackScope
    {
        explicit CallbackScope (State& s) : state (s) { state.callbacks.fetch_add (1); }
        ~CallbackScope() { state.callbacks.fetch_sub (1); }
        State& state;
    };

    static OSStatus propertyChanged (AudioObjectID, UInt32,
                                     const AudioObjectPropertyAddress*, void* context)
    {
        auto& s = *static_cast<State*> (context);
        const CallbackScope scope (s);
        if (! s.stopping.load())
            s.changes.fetch_add (1);
        return noErr;
    }

    static OSStatus inputCallback (AudioObjectID, const AudioTimeStamp*, const AudioBufferList* input,
                                   const AudioTimeStamp*, AudioBufferList* output,
                                   const AudioTimeStamp*, void* context)
    {
        auto& s = *static_cast<State*> (context);
        const CallbackScope scope (s);
        if (output != nullptr)
            for (UInt32 index = 0; index < output->mNumberBuffers; ++index)
                if (output->mBuffers[index].mData != nullptr)
                    std::memset (output->mBuffers[index].mData, 0, output->mBuffers[index].mDataByteSize);
        if (s.stopping.load() || s.changes.load() != s.validatedChanges.load())
            return noErr;
        const auto planar = (s.format.mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
        const auto channels = s.format.mChannelsPerFrame;
        const auto buffers = planar ? channels : 1u;
        if (input == nullptr || input->mNumberBuffers != buffers)
        {
            s.sink.failed (CaptureFailure::invalidBuffer);
            return noErr;
        }
        std::array<const float*, maximumInputChannels> pointers {};
        std::array<int, maximumInputChannels> strides {};
        UInt32 frames = 0;
        for (UInt32 buffer = 0; buffer < buffers; ++buffer)
        {
            const auto& data = input->mBuffers[buffer];
            const auto expectedChannels = planar ? 1u : channels;
            const auto frameCount = data.mDataByteSize / s.format.mBytesPerFrame;
            if (data.mNumberChannels != expectedChannels
                || data.mDataByteSize % s.format.mBytesPerFrame != 0
                || (buffer != 0 && frameCount != frames)
                || (frameCount > 0 && data.mData == nullptr)
                || frameCount >= 16384)
            {
                s.sink.failed (CaptureFailure::invalidBuffer);
                return noErr;
            }
            frames = frameCount;
            const auto* samples = static_cast<const float*> (data.mData);
            if (planar)
            {
                pointers[buffer] = samples;
                strides[buffer] = 1;
            }
            else
                for (UInt32 channel = 0; channel < channels; ++channel)
                {
                    pointers[channel] = samples != nullptr ? samples + channel : nullptr;
                    strides[channel] = static_cast<int> (channels);
                }
        }
        s.sink.push (pointers.data(), strides.data(), static_cast<int> (channels), static_cast<int> (frames));
        return noErr;
    }

    bool hasListeners() const noexcept
    {
        for (const auto& registration : registrations)
            if (registration.installed)
                return true;
        return false;
    }

    std::unique_ptr<State> state;
    CaptureFormat formatValue;
    AudioStreamBasicDescription originalTapFormat {};
    AudioObjectID tap = kAudioObjectUnknown, aggregate = kAudioObjectUnknown;
    AudioDeviceIOProcID ioProc = nullptr;
    std::array<Registration, 5> registrations {};
    bool running = false;
};
} // namespace

bool systemAudioAvailable() noexcept
{
    if (@available(macOS 14.2, *))
        return true;
    return false;
}

std::unique_ptr<LiveAudioCapture> openSystemAudioCapture (CaptureSink& sink, juce::String& error)
{
    if (@available(macOS 14.2, *))
    {
        auto capture = std::make_unique<SystemCapture> (sink);
        error = capture->open();
        if (error.isNotEmpty())
        {
            const auto stopError = capture->stop();
            if (stopError.isNotEmpty()) error = stopError;
            return {};
        }
        return capture;
    }
    error = "System audio capture requires macOS 14.2 or later. Select a virtual audio input on this Mac.";
    return {};
}
} // namespace moonwake::live
#endif
