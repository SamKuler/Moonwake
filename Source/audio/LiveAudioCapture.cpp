#include "LiveAudioCapture.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <array>
#include <cmath>

namespace moonwake::live
{
namespace
{
std::unique_ptr<juce::AudioIODeviceType> createInputType()
{
#if JUCE_MAC
    return std::unique_ptr<juce::AudioIODeviceType> (juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio());
#elif JUCE_WINDOWS
    return std::unique_ptr<juce::AudioIODeviceType> (
        juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::shared));
#elif JUCE_LINUX || JUCE_BSD
    return std::unique_ptr<juce::AudioIODeviceType> (juce::AudioIODeviceType::createAudioIODeviceType_ALSA());
#else
    return {};
#endif
}

juce::String deviceID (const juce::String& type, const juce::String& name)
{
    return "moonwake:input:" + juce::Base64::toBase64 (type) + ":" + juce::Base64::toBase64 (name);
}

class DeviceCapture final : public LiveAudioCapture,
                            private juce::AudioIODeviceCallback,
                            private juce::AudioIODeviceType::Listener
{
public:
    DeviceCapture (std::unique_ptr<juce::AudioIODeviceType> typeToUse,
                   juce::String nameToUse, CaptureSink& sinkToUse)
        : type (std::move (typeToUse)), name (std::move (nameToUse)), sink (sinkToUse) {}

    ~DeviceCapture() override { stop(); }

    juce::String open()
    {
        device.reset (type->createDevice ({}, name));
        if (device == nullptr)
            return "The selected input is unavailable. Refresh the input list and select it again.";

        const auto channels = device->getInputChannelNames().size();
        if (channels <= 0 || channels > maximumInputChannels)
            return "Select an audio input with between 1 and 64 channels.";

        juce::BigInteger inputs;
        inputs.setRange (0, channels, true);
        const auto rates = device->getAvailableSampleRates();
        if (rates.isEmpty())
            return "The selected input has no available sample rate. Check its audio device settings.";
        auto rate = device->getCurrentSampleRate();
        if (! rates.contains (rate))
            rate = rates.contains (48000.0) ? 48000.0 : rates.getFirst();

        const auto currentBlockSize = device->getCurrentBufferSizeSamples();
        const auto blockSize = currentBlockSize > 0 ? currentBlockSize : device->getDefaultBufferSize();
        auto error = device->open (inputs, {}, rate, blockSize);
        if (error.isNotEmpty())
            return "Could not open " + name + ": " + error;

        formatValue.sampleRate = device->getCurrentSampleRate();
        formatValue.channels = device->getActiveInputChannels().countNumberOfSetBits();
        formatValue.blockSize = device->getCurrentBufferSizeSamples();
        if (formatValue.channels != channels || ! device->getActiveOutputChannels().isZero())
            return "The selected device could not open all input channels independently. Check its audio configuration.";
        formatValue.layout = channels == 1 ? juce::AudioChannelSet::mono()
                           : channels == 2 ? juce::AudioChannelSet::stereo()
                                           : juce::AudioChannelSet::discreteChannels (channels);
        return {};
    }

    const CaptureFormat& format() const noexcept override { return formatValue; }
    juce::String displayName() const override { return name; }

    juce::String start() override
    {
#if JUCE_MAC
        switch (microphoneAccess (true))
        {
            case MicrophoneAccess::pending: awaitingPermission = true; return {};
            case MicrophoneAccess::denied:  sink.failed (CaptureFailure::inputPermission); return {};
            case MicrophoneAccess::granted: break;
        }
#endif
        return startDevice();
    }

#if JUCE_MAC
    bool waiting() const noexcept override { return awaitingPermission; }
    void poll() override
    {
        if (! awaitingPermission) return;
        const auto access = microphoneAccess (false);
        if (access == MicrophoneAccess::pending) return;
        awaitingPermission = false;
        if (access == MicrophoneAccess::denied) sink.failed (CaptureFailure::inputPermission);
        else if (startDevice().isNotEmpty()) sink.failed (CaptureFailure::deviceError);
    }
#endif

    juce::String startDevice()
    {
        stopping.store (false);
        startedOnce.store (false);
        type->addListener (this);
        listening = true;
        device->start (this);
        if (! device->isPlaying())
        {
            stop();
            return "Could not start " + name + ". Check input permissions and the device connection.";
        }
        return {};
    }

    juce::String stop() override
    {
        stopping.store (true);
        if (listening)
        {
            type->removeListener (this);
            listening = false;
        }
        if (device != nullptr)
        {
            device->stop();
            device->close();
        }
        return {};
    }

private:
    void audioDeviceIOCallbackWithContext (const float* const* inputs, int inputChannels,
                                           float* const* outputs, int outputChannels, int frames,
                                           const juce::AudioIODeviceCallbackContext&) override
    {
        for (int channel = 0; channel < outputChannels; ++channel)
            if (outputs[channel] != nullptr)
                juce::FloatVectorOperations::clear (outputs[channel], frames);
        if (stopping.load (std::memory_order_relaxed))
            return;
        if (inputChannels != formatValue.channels)
        {
            sink.failed (CaptureFailure::formatChanged);
            return;
        }
        std::array<int, maximumInputChannels> strides;
        strides.fill (1);
        sink.push (inputs, strides.data(), inputChannels, frames);
    }

    void audioDeviceAboutToStart (juce::AudioIODevice* current) override
    {
        if (startedOnce.exchange (true)
            || std::abs (current->getCurrentSampleRate() - formatValue.sampleRate) >= 0.01
            || current->getActiveInputChannels().countNumberOfSetBits() != formatValue.channels)
            sink.failed (CaptureFailure::formatChanged);
    }

    void audioDeviceStopped() override
    {
        if (! stopping.load())
            sink.failed (CaptureFailure::deviceStopped);
    }

    void audioDeviceError (const juce::String&) override
    {
        sink.failed (CaptureFailure::deviceError);
    }

    void audioDeviceListChanged() override
    {
        if (! stopping.load() && ! type->getDeviceNames (true).contains (name))
            sink.failed (CaptureFailure::deviceStopped);
    }

    // The device is destroyed before the type that created it.
    std::unique_ptr<juce::AudioIODeviceType> type;
    std::unique_ptr<juce::AudioIODevice> device;
    juce::String name;
    CaptureSink& sink;
    CaptureFormat formatValue;
    std::atomic_bool stopping { true }, startedOnce { false };
    bool listening = false;
#if JUCE_MAC
    bool awaitingPermission = false;
#endif
};
} // namespace

std::vector<LiveInputDevice> inputDevices()
{
    std::vector<LiveInputDevice> result;
#if defined (MOONWAKE_TEST_LIVE_CAPTURE)
    if (systemCaptureFixture) return { { systemAudioDeviceID, "System audio", 2, true } };
#endif
#if JUCE_MAC
    if (systemAudioAvailable())
        result.push_back ({ systemAudioDeviceID, "System audio", 2, true });
#endif
    if (auto type = createInputType())
    {
        type->scanForDevices();
        // Channel metadata is read when capture opens; Core Audio device creation
        // also creates an aggregate device and must stay out of list refreshes.
        for (const auto& name : type->getDeviceNames (true))
            result.push_back ({ deviceID (type->getTypeName(), name), name, 0, false });
    }
    return result;
}

std::unique_ptr<LiveAudioCapture> openCapture (const juce::String& id, CaptureSink& sink,
                                             juce::String& error)
{
    error.clear();
    if (id == systemAudioDeviceID)
    {
#if defined (MOONWAKE_TEST_LIVE_CAPTURE)
        if (systemCaptureFixture) return systemCaptureFixture (sink);
#endif
#if JUCE_MAC
        return openSystemAudioCapture (sink, error);
#else
        error = "Select a virtual audio input connected to the system audio source.";
        return {};
#endif
    }
    if (auto type = createInputType())
    {
        type->scanForDevices();
        for (const auto& name : type->getDeviceNames (true))
        {
            if (deviceID (type->getTypeName(), name) == id)
            {
                auto capture = std::make_unique<DeviceCapture> (std::move (type), name, sink);
                error = capture->open();
                return error.isEmpty() ? std::move (capture) : nullptr;
            }
        }
    }
    error = "The selected input is unavailable. Refresh the input list and select an available device.";
    return {};
}
} // namespace moonwake::live
