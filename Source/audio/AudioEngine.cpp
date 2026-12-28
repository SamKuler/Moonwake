#include "AudioEngine.h"
#include "audio/PlaybackFormats.h"
#include "ChannelRouter.h"
#include "LiveAudioRoute_windows.h"
#include "LiveAudioCapture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <exception>
#include <set>

#if JUCE_MAC
#include <CoreAudio/CoreAudio.h>
#endif

namespace
{
int currentGraphLatency (const ConsoleGraph* plan, int masterLatency)
{
    // The master can adopt new latency without rebuilding the upstream routing plan.
    return (plan ? plan->getLatencySamples() - plan->getMasterLatencySamples() : 0) + masterLatency;
}

#if JUCE_MAC
juce::String coreAudioString (AudioDeviceID device, AudioObjectPropertySelector selector)
{
    AudioObjectPropertyAddress address { selector, kAudioObjectPropertyScopeGlobal,
                                        kAudioObjectPropertyElementMain };
    CFStringRef value = nullptr;
    UInt32 size = sizeof (value);
    if (AudioObjectGetPropertyData (device, &address, 0, nullptr, &size, &value) != noErr
        || value == nullptr)
        return {};
    const auto text = juce::String::fromCFString (value);
    CFRelease (value);
    return text;
}

AudioDeviceID coreAudioOutputDevice (const juce::String& displayName)
{
    AudioObjectPropertyAddress address { kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &address, 0, nullptr, &size) != noErr)
        return kAudioObjectUnknown;
    std::vector<AudioDeviceID> devices (size / sizeof (AudioDeviceID));
    if (AudioObjectGetPropertyData (kAudioObjectSystemObject, &address, 0, nullptr, &size, devices.data()) != noErr)
        return kAudioObjectUnknown;
    const auto matchesDisplayName = [&displayName] (const juce::String& name)
    {
        if (! displayName.startsWith (name)) return false;
        auto suffix = displayName.substring (name.length());
        while (suffix.isNotEmpty())
        {
            if (! suffix.startsWith (" (")) return false;
            const auto end = suffix.indexOfChar (')');
            if (end < 3) return false;
            const auto number = suffix.substring (2, end);
            if (! number.containsOnly ("0123456789") || number.getLargeIntValue() <= 0
                || number != juce::String (number.getLargeIntValue())) return false;
            suffix = suffix.substring (end + 1);
        }
        return true;
    };
    std::vector<std::pair<AudioDeviceID, juce::String>> candidates;
    for (const auto device : devices)
    {
        const auto name = coreAudioString (device, kAudioDevicePropertyDeviceNameCFString);
        if (name.isNotEmpty() && matchesDisplayName (name))
            candidates.emplace_back (device, name);
    }
    // The name comes from JUCE's output-device list. A unique match needs no
    // additional stream query, which some drivers block while an output is open.
    if (candidates.size() == 1 && candidates.front().second == displayName)
        return candidates.front().first;
    juce::StringArray names;
    std::vector<AudioDeviceID> outputs;
    for (const auto& [device, name] : candidates)
    {
        AudioObjectPropertyAddress streams { kAudioDevicePropertyStreamConfiguration,
            kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain };
        UInt32 streamSize = 0;
        if (AudioObjectGetPropertyDataSize (device, &streams, 0, nullptr, &streamSize) != noErr)
            continue;
        juce::HeapBlock<char> storage (streamSize);
        if (AudioObjectGetPropertyData (device, &streams, 0, nullptr, &streamSize, storage.getData()) != noErr)
            continue;
        const auto* buffers = reinterpret_cast<const AudioBufferList*> (storage.getData());
        unsigned channelCount = 0;
        for (UInt32 index = 0; index < buffers->mNumberBuffers; ++index)
            channelCount += buffers->mBuffers[index].mNumberChannels;
        if (channelCount == 0) continue;
        names.add (name);
        outputs.push_back (device);
    }
    // JUCE disambiguates duplicate CoreAudio names in the same device order.
    names.appendNumbersToDuplicates (false, true);
    const auto index = names.indexOf (displayName);
    return index >= 0 ? outputs[static_cast<size_t> (index)] : kAudioObjectUnknown;
}

bool openConfigurationBundle (const juce::String& identifier)
{
    if (identifier.isEmpty()) return false;
    juce::ChildProcess launcher;
    return launcher.start (juce::StringArray { "/usr/bin/open", "-b", identifier }, 0)
        && launcher.waitForProcessToFinish (3000) && launcher.getExitCode() == 0;
}
#endif

constexpr auto systemProcessingHint = "Switch off System playback to change Moonwake output processing.";

class AudioDeviceManagerBackend final : public IAudioDeviceBackend, private juce::AudioIODeviceType::Listener
{
public:
    AudioDeviceManagerBackend()
    {
#if JUCE_MAC
        AudioObjectPropertyAddress address { kAudioHardwarePropertyDefaultOutputDevice,
            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        defaultListenerInstalled = AudioObjectAddPropertyListener (kAudioObjectSystemObject, &address,
            defaultOutputChanged, this) == noErr;
#endif
    }

    ~AudioDeviceManagerBackend() override
    {
        for (auto* type : manager.getAvailableDeviceTypes()) type->removeListener (this);
#if JUCE_MAC
        if (defaultListenerInstalled)
        {
            AudioObjectPropertyAddress address { kAudioHardwarePropertyDefaultOutputDevice,
                kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
            AudioObjectRemovePropertyListener (kAudioObjectSystemObject, &address, defaultOutputChanged, this);
        }
#endif
    }

    juce::String initialiseWithDefaultDevices (int inputChannels,
                                                int outputChannels) override
    {
#if JUCE_MAC
        nativeDevice = kAudioObjectUnknown;
#endif
        const auto error = manager.initialiseWithDefaultDevices (inputChannels, outputChannels);
        for (auto* type : manager.getAvailableDeviceTypes()) type->addListener (this);
        return error;
    }

    juce::StringArray getOutputDeviceNames() const override
    {
        if (auto* type = manager.getCurrentDeviceTypeObject())
        {
            type->scanForDevices();
            // Explicit scans may consume WASAPI's delayed list-change notification.
            defaultOutputChange.store (true);
            return type->getDeviceNames (false);
        }
        return {};
    }

    bool supportsSystemDefaultOutput() const override
    {
        const auto* type = manager.getCurrentDeviceTypeObject();
#if JUCE_MAC
        return defaultListenerInstalled && type != nullptr && type->getTypeName() == "CoreAudio";
#elif JUCE_WINDOWS
        return type != nullptr && (type->getTypeName() == "Windows Audio"
            || type->getTypeName() == "Windows Audio (Low Latency Mode)"
            || type->getTypeName() == "Windows Audio (Exclusive Mode)");
#else
        juce::ignoreUnused (type);
        return false;
#endif
    }

    juce::String getSystemDefaultOutputDevice() const override
    {
        if (! supportsSystemDefaultOutput()) return {};
        auto* type = manager.getCurrentDeviceTypeObject();
        type->scanForDevices();
        const auto names = type->getDeviceNames (false);
        const auto index = type->getDefaultDeviceIndex (false);
        if (! juce::isPositiveAndBelow (index, names.size())) return {};
#if JUCE_MAC
        AudioObjectPropertyAddress address { kAudioHardwarePropertyDefaultOutputDevice,
            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        AudioDeviceID native = kAudioObjectUnknown;
        UInt32 size = sizeof (native);
        if (AudioObjectGetPropertyData (kAudioObjectSystemObject, &address, 0, nullptr, &size, &native) != noErr
            || native == kAudioObjectUnknown || coreAudioOutputDevice (names[index]) != native) return {};
#elif JUCE_WINDOWS
        if (! moonwake::live::isWindowsSystemDefaultOutput (names[index])) return {};
#endif
        return names[index];
    }

    bool takeSystemDefaultOutputChange() override { return defaultOutputChange.exchange (false); }
    int getXRunCount() const noexcept override { return manager.getXRunCount(); }

    AudioDeviceBackendState getCurrentDeviceState() const override
    {
        AudioDeviceBackendState result;
        if (auto* device = manager.getCurrentAudioDevice())
        {
            result.open = device->isOpen();
            result.name = device->getName();
            result.sampleRate = device->getCurrentSampleRate();
            result.sampleRates = device->getAvailableSampleRates();
            result.bufferSize = device->getCurrentBufferSizeSamples();
            result.bufferSizes = device->getAvailableBufferSizes();
            result.outputChannelNames = device->getOutputChannelNames();
            result.availableOutputChannels = result.outputChannelNames.size();
            result.activeOutputChannels = device->getActiveOutputChannels();
#if JUCE_MAC
            const auto deviceId = currentNativeDevice (result.name);
            if (deviceId != kAudioObjectUnknown)
                result.identifier = coreAudioString (deviceId, kAudioDevicePropertyDeviceUID);
#endif
        }
        return result;
    }

    juce::AudioDeviceManager::AudioDeviceSetup getAudioDeviceSetup() const override
    {
        return manager.getAudioDeviceSetup();
    }

    juce::String setAudioDeviceSetup (
        const juce::AudioDeviceManager::AudioDeviceSetup& setup,
        bool chosen) override
    {
#if JUCE_MAC
        nativeDevice = kAudioObjectUnknown;
#endif
        return manager.setAudioDeviceSetup (setup, chosen);
    }

    void closeAudioDevice() override { manager.closeAudioDevice(); }

#if JUCE_MAC
    std::unique_ptr<ExclusiveOutput::HAL> createExclusiveOutputHAL() override
    {
        return ExclusiveOutput::makeCoreAudioHAL();
    }
#endif

    juce::String getOutputDeviceIdentifier (const juce::String& name) const override
    {
#if JUCE_MAC
        const auto id = coreAudioOutputDevice (name);
        if (id != kAudioObjectUnknown) return coreAudioString (id, kAudioDevicePropertyDeviceUID);
#else
        juce::ignoreUnused (name);
#endif
        return {};
    }

    void addAudioCallback (juce::AudioIODeviceCallback* callback) override
    {
        manager.addAudioCallback (callback);
    }

    void removeAudioCallback (juce::AudioIODeviceCallback* callback) override
    {
        manager.removeAudioCallback (callback);
    }

    juce::String validateLiveInputOutput (const juce::String& inputId) const override
    {
#if JUCE_MAC
        const auto* device = manager.getCurrentAudioDevice();
        const auto native = device != nullptr ? currentNativeDevice (device->getName()) : kAudioObjectUnknown;
        AudioObjectPropertyAddress address { kAudioDevicePropertyTransportType,
            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        UInt32 transport = kAudioDeviceTransportTypeUnknown, size = sizeof (transport);
        if (native == kAudioObjectUnknown
            || AudioObjectGetPropertyData (native, &address, 0, nullptr, &size, &transport) != noErr)
            return "Could not verify the audio output. Select your speakers, headphones or audio interface.";
        if (transport == kAudioDeviceTransportTypeVirtual || transport == kAudioDeviceTransportTypeAggregate)
            return "Select a physical audio output before monitoring live input to avoid an audio feedback loop.";
#elif JUCE_WINDOWS
        const auto* device = manager.getCurrentAudioDevice();
        if (device == nullptr) return "Select a Windows audio output before monitoring.";
        bool wasapi = false;
        for (const auto mode : { juce::WASAPIDeviceMode::shared, juce::WASAPIDeviceMode::sharedLowLatency,
                                 juce::WASAPIDeviceMode::exclusive })
        {
            const std::unique_ptr<juce::AudioIODeviceType> type (juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (mode));
            wasapi |= type != nullptr && type->getTypeName() == device->getTypeName();
        }
        if (! wasapi) return "Select a Windows Audio output backend before monitoring live input.";
        return moonwake::live::validateWindowsLiveOutput (inputId, device->getName());
#endif
        juce::ignoreUnused (inputId);
        return {};
    }

    juce::String openDeviceConfiguration() override
    {
#if JUCE_MAC
        juce::String application;
        if (auto* device = manager.getCurrentAudioDevice())
            if (const auto deviceId = currentNativeDevice (device->getName());
                deviceId != kAudioObjectUnknown)
                application = coreAudioString (deviceId, kAudioDevicePropertyConfigurationApplication);
        if (openConfigurationBundle (application)) return {};
        if (application != "com.apple.audio.AudioMIDISetup"
            && openConfigurationBundle ("com.apple.audio.AudioMIDISetup")) return {};
        return "Could not open the device configuration application or Audio MIDI Setup.";
#elif JUCE_WINDOWS
        if (auto* device = manager.getCurrentAudioDevice(); device != nullptr && device->hasControlPanel())
            if (device->showControlPanel()) return {};
        return juce::Process::openDocument ("ms-settings:sound", {})
            ? juce::String{} : "Could not open Windows sound settings.";
#else
        return IAudioDeviceBackend::openDeviceConfiguration();
#endif
    }

private:
    void audioDeviceListChanged() override { defaultOutputChange.store (true); }
    mutable std::atomic_bool defaultOutputChange { true };
#if JUCE_MAC
    bool defaultListenerInstalled = false;
    static OSStatus defaultOutputChanged (AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* context)
    {
        static_cast<AudioDeviceManagerBackend*> (context)->defaultOutputChange.store (true);
        return noErr;
    }
    AudioDeviceID currentNativeDevice (const juce::String& name) const
    {
        if (nativeDeviceName != name || nativeDevice == kAudioObjectUnknown
            || coreAudioString (nativeDevice, kAudioDevicePropertyDeviceUID).isEmpty())
        {
            nativeDeviceName = name;
            nativeDevice = coreAudioOutputDevice (name);
        }
        return nativeDevice;
    }
    mutable juce::String nativeDeviceName;
    mutable AudioDeviceID nativeDevice = kAudioObjectUnknown;
#endif
    mutable juce::AudioDeviceManager manager;
};

bool sameOutputDeviceState (const AudioDeviceBackendState& actual, const AudioDeviceBackendState& expected)
{
    const auto identity = [] (const auto& state) { return state.identifier.isNotEmpty() ? state.identifier : state.name; };
    return actual.open && identity (actual) == identity (expected)
        && actual.activeOutputChannels == expected.activeOutputChannels
        && std::abs (actual.sampleRate - expected.sampleRate) < 0.01
        && actual.bufferSize == expected.bufferSize;
}

template <typename Player>
class ScopedAudioCallbackPause final
{
public:
    ScopedAudioCallbackPause (IAudioDeviceBackend& backendToUse,
                              Player& callbackToUse)
        : backend (backendToUse), callback (callbackToUse),
          previousSetup (backend.getAudioDeviceSetup()), previousState (backend.getCurrentDeviceState()),
          wasIsolated (callback.isOutputIsolated())
    {
        callback.beginConfiguration();
        backend.removeAudioCallback (&callback);
        callback.deviceDetached();
    }

    ~ScopedAudioCallbackPause()
    {
        backend.addAudioCallback (&callback);
        callback.endConfiguration();
    }

    juce::Result prepareOutput (bool force = false)
    {
        const auto state = backend.getCurrentDeviceState();
        if (! state.open) return juce::Result::fail ("No audio output device is active.");
        const auto error = callback.prepareOutput (state.sampleRate, state.bufferSize, force);
        preparationFailed = error.isNotEmpty();
        return error.isEmpty() ? juce::Result::ok() : juce::Result::fail (error);
    }

    juce::String recoverPreparation()
    {
        return preparationFailed && ! wasIsolated ? prepareOutput().getErrorMessage() : juce::String {};
    }

    juce::String restoreDevice()
    {
        auto error = backend.setAudioDeviceSetup (previousSetup, true);
        const auto restored = backend.getCurrentDeviceState();
        if (error.isEmpty() && (backend.getAudioDeviceSetup() != previousSetup
            || ! sameOutputDeviceState (restored, previousState)))
            error = "the previous device setup could not be restored";
        if (error.isNotEmpty())
        {
            callback.isolateOutput();
            error += ". Outputs are disconnected; select an available device and output routing";
        }
        return error;
    }

private:
    IAudioDeviceBackend& backend;
    Player& callback;
    juce::AudioDeviceManager::AudioDeviceSetup previousSetup;
    AudioDeviceBackendState previousState;
    bool wasIsolated = false, preparationFailed = false;
};

bool containsSampleRate (const juce::Array<double>& rates, double requested)
{
    return std::any_of (rates.begin(), rates.end(), [requested] (double available)
    {
        return std::abs (available - requested) < 0.01;
    });
}

juce::String setupFailureMessage (const juce::String& change,
                                  const juce::String& error,
                                  const juce::String& rollbackError)
{
    return "The audio device rejected " + change + ": " + error
        + (rollbackError.isNotEmpty()
               ? " Previous device setup also reported: " + rollbackError
               : juce::String{});
}

bool hasExactOutputRouting (
    const juce::AudioDeviceManager::AudioDeviceSetup& applied,
    const juce::AudioDeviceManager::AudioDeviceSetup& requested)
{
    return applied.useDefaultOutputChannels == requested.useDefaultOutputChannels
        && applied.outputChannels == requested.outputChannels;
}

std::vector<int> sequentialRouting (int channels)
{
    std::vector<int> result (static_cast<size_t> (channels));
    std::iota (result.begin(), result.end(), 0);
    return result;
}

auto findOutputRoute (const std::vector<AudioOutputRoute>& routes, OutputLayout layout,
                      const AudioDeviceBackendState& device)
{
    const auto identifier = device.identifier.isNotEmpty() ? device.identifier : device.name;
    return std::find_if (routes.begin(), routes.end(), [&] (const auto& route)
    {
        return route.layout == layout && route.deviceIdentifier == identifier;
    });
}

juce::String outputRoutingMask (const std::vector<int>& routing, int logicalChannels,
                               const AudioDeviceBackendState& state, juce::BigInteger& mask)
{
    if (! state.open) return "No audio output device is active.";
    if (routing.size() != static_cast<size_t> (logicalChannels))
        return "Output routing must contain one destination for every logical speaker.";
    for (const auto port : routing)
    {
        if (port < -1 || port >= state.availableOutputChannels)
            return "Output routing refers to an unavailable physical output.";
        if (port < 0) continue;
        if (mask[port]) return "Each physical output can be assigned to only one logical speaker.";
        mask.setBit (port);
    }
    if (state.availableOutputChannels == 0)
        return "The current audio device has no physical output ports.";
    // An active silent output keeps the device clock running when all speakers are disconnected.
    if (mask.isZero()) mask.setBit (0);
    return {};
}
} // namespace

AudioEngine::AudioEngine()
    : AudioEngine (std::make_unique<AudioDeviceManagerBackend>())
{
}

AudioEngine::AudioEngine (std::unique_ptr<IAudioDeviceBackend> backend)
    : AudioEngine (std::move (backend), supportsSystemPlayback() ? &createSystemPlaybackBackend : nullptr)
{
}

AudioEngine::AudioEngine (std::unique_ptr<IAudioDeviceBackend> backend,
                          std::function<std::unique_ptr<SystemPlaybackBackend>()> factory)
    : deviceBackend (std::move (backend)),
      exclusiveOutput (deviceBackend ? deviceBackend->createExclusiveOutputHAL() : nullptr),
      systemPlaybackAvailable (static_cast<bool> (factory)),
      systemPlayback (std::move (factory)),
      effectProcessingSource (playbackSource, liveInput, inputRoute, liveInputOutputRevision, deviceConfigurationRevision, outputPeakLevels, outputGain, outputMeter, visualiser),
      deviceOutputSource (effectProcessingSource), sourcePlayer (deviceOutputSource, deviceConfigurationRevision)
{
    jassert (deviceBackend != nullptr);
    registerPlaybackFormats (formatManager);
    updateOutputCalibrationTargets();
}

AudioEngine::~AudioEngine()
{
    shutdown();
}

AudioEngine::ScopedPlaybackEdit::ScopedPlaybackEdit (AudioEngine& engineToUse)
    : engine (&engineToUse)
{
    engine->effectProcessingSource.beginPlaybackEdit();
}

AudioEngine::ScopedPlaybackEdit::~ScopedPlaybackEdit() { release(); }

void AudioEngine::ScopedPlaybackEdit::releaseWhenDeviceDetaches() noexcept
{
    engine->sourcePlayer.occurrenceGate = this;
}

void AudioEngine::ScopedPlaybackEdit::release() noexcept
{
    if (auto* owner = std::exchange (engine, nullptr))
    {
        if (owner->sourcePlayer.occurrenceGate == this) owner->sourcePlayer.occurrenceGate = nullptr;
        owner->effectProcessingSource.endPlaybackEdit();
    }
}

juce::String AudioEngine::initialise()
{
    if (initialised)
        return {};

    if (! deviceBackend) return "Audio device backend is unavailable.";
    const auto error = deviceBackend->initialiseWithDefaultDevices (0, getChannelCount (getDeviceOutputLayout()));
    if (error.isNotEmpty())
        return error;

    initialised = true;
    followSystemDefault = deviceBackend->supportsSystemDefaultOutput();
    const auto device = deviceBackend->getCurrentDeviceState();
    observedSystemDefaultOutput = device.name;
    selectHeadphoneEqualizer (device);
    if (isSystemPlaybackActive()) suspendPcmOutput (false);
    else deviceBackend->addAudioCallback (&sourcePlayer);
    return {};
}

void AudioEngine::shutdown()
{
    stopDop();
    const PluginControlScope control;
    headTracking().stop();
    stopLiveInput();
    stopCalibrationTestSignal();
    if (initialised)
    {
        if (! isSystemPlaybackActive()) deviceBackend->removeAudioCallback (&sourcePlayer);
        initialised = false;
    }

    unload();
    readAheadThread.stopThread (1000);
    sourcePlayer.resetDeviceState();
}

bool AudioEngine::supportsSystemPlayback() noexcept
{
#if JUCE_MAC || JUCE_WINDOWS
    return true;
#else
    return false;
#endif
}

void AudioEngine::suspendPcmOutput (bool callbackAttached)
{
    updateExclusiveOutput (false);
    stopCalibrationTestSignal();
    if (initialised)
    {
        const auto device = deviceBackend->getCurrentDeviceState();
        suspendedDeviceSetup = deviceBackend->getAudioDeviceSetup();
        systemPlaybackDevice = { followSystemDefault, device.identifier,
            device.name.isNotEmpty() ? device.name : suspendedDeviceSetup.outputDeviceName };
        systemDeviceRoutes.clear();
        if (callbackAttached)
        {
            sourcePlayer.beginConfiguration();
            deviceBackend->removeAudioCallback (&sourcePlayer);
            sourcePlayer.deviceDetached();
            sourcePlayer.resetDeviceState();
            sourcePlayer.endConfiguration();
        }
        deviceBackend->closeAudioDevice();
    }
    effectProcessingSource.stopPlayback (false);
    effectProcessingSource.discardPendingFade();
    playbackSource.clear();
    effectProcessingSource.sourceMonitor.clear();
    resetPlaybackMeasurements();
}

void AudioEngine::clearSystemPlayback()
{
    systemPlayback.clear();
    pendingSystemDevice.reset();
    pendingSystemRoutes.clear();
    systemDeviceChangeResult.reset();
}

juce::String AudioEngine::restorePcmOutput()
{
    clearSystemPlayback();
    if (! initialised) return {};
    auto requested = suspendedDeviceSetup;
    const auto target = followSystemDefault ? deviceBackend->getSystemDefaultOutputDevice() : systemPlaybackDevice.name;
    if (target.isEmpty()) return "The selected audio output is unavailable.";
    const bool deviceChanged = target != requested.outputDeviceName;
    if (deviceChanged)
    {
        requested.outputDeviceName = target;
        requested.sampleRate = 0.0;
        requested.bufferSize = 0;
        // The new device exposes its physical ports after opening. Keep its callback detached while routing.
        requested.useDefaultOutputChannels = false;
        requested.outputChannels.clear();
        requested.outputChannels.setBit (0);
    }
    auto error = deviceBackend->setAudioDeviceSetup (requested, true);
    const auto device = deviceBackend->getCurrentDeviceState();
    if (error.isEmpty() && (! device.open || device.name != target
        || (requested.sampleRate > 0.0 && std::abs (device.sampleRate - requested.sampleRate) >= 0.01)
        || (requested.bufferSize > 0 && device.bufferSize != requested.bufferSize)
        || (! followSystemDefault && systemPlaybackDevice.identifier.isNotEmpty()
            && device.identifier != systemPlaybackDevice.identifier)))
        error = "The audio device could not restore the selected outputs.";
    if (error.isEmpty())
    {
        const auto previousRoutes = outputRouting;
        const auto savedRoute = findOutputRoute (systemDeviceRoutes, getDeviceOutputLayout(), device);
        auto routes = savedRoute != systemDeviceRoutes.end() ? savedRoute->channels
            : deviceChanged ? sequentialRouting (getChannelCount (getDeviceOutputLayout())) : previousRoutes;
        for (auto& port : routes)
            if (port >= device.availableOutputChannels) port = -1;
        juce::BigInteger mask;
        error = outputRoutingMask (routes, getChannelCount (getDeviceOutputLayout()), device, mask);
        if (error.isEmpty() && (routes != previousRoutes || mask != device.activeOutputChannels))
            error = applyOutputRouting (routes, mask);
        if (error.isEmpty()) error = sourcePlayer.prepareOutput (device.sampleRate, device.bufferSize);
        if (error.isNotEmpty())
        {
            outputRouting = previousRoutes;
            deviceOutputSource.setRouting (previousRoutes);
            updateOutputChannelMixTargets();
        }
    }
    if (error.isNotEmpty())
    {
        deviceBackend->closeAudioDevice();
        return error;
    }
    selectHeadphoneEqualizer (device);
    deviceBackend->addAudioCallback (&sourcePlayer);
    observedSystemDefaultOutput = target;
    return {};
}

juce::String AudioEngine::setSystemPlaybackEnabled (bool enabled)
{
    if (systemPlaybackEnabled == enabled) return {};
    if (enabled && ! systemPlaybackAvailable) return "System playback is unavailable on this platform.";
    if (enabled) stopDop();
    if (! isLiveInputSelected())
    {
        if (enabled) suspendPcmOutput();
        else if (auto error = restorePcmOutput(); error.isNotEmpty()) return error;
    }
    systemPlaybackEnabled = enabled;
    if (isSystemPlaybackActive()) headTracking().stop();
    return {};
}

juce::String AudioEngine::selectLiveInput (const juce::String& deviceId)
{
    const bool selected = deviceId.isNotEmpty();
    if (selected) stopDop();
    const ScopedPlaybackEdit edit (*this);
    if (! selected) stopLiveInput();
    if (selected != isLiveInputSelected() && systemPlaybackEnabled)
    {
        if (selected)
        {
            if (auto error = restorePcmOutput(); error.isNotEmpty()) return error;
        }
        else
            suspendPcmOutput();
    }
    selectedLiveInputId = deviceId;
    const auto route = ! selected ? InputRoute::library
                     : deviceId == moonwake::live::systemAudioDeviceID ? InputRoute::systemAudio : InputRoute::hardware;
    if (inputRoute.exchange (route) == InputRoute::systemAudio || route == InputRoute::systemAudio)
        playbackSource.resetSourceRender();
    effectProcessingSource.livePositionSeconds.store (0.0);
    if (! supportsHeadTracking()) headTracking().stop();
    updateExclusiveOutput (effectProcessingSource.isPlaying());
    effectProcessingSource.sourceMonitor.clear();
    if (selected) setLoudnessComparisonEnabled (false);
    resetPlaybackMeasurements();
    return {};
}

juce::String AudioEngine::startLiveInput()
{
    const auto& id = selectedLiveInputId;
    if (! isLiveInputSelected()) return "Select an audio input before starting monitoring.";
    liveInputOutputError.clear();
    const auto state = deviceBackend->getCurrentDeviceState();
    if (! initialised || ! state.open || state.sampleRate <= 0.0 || sourcePlayer.isOutputIsolated())
        liveInputOutputError = "Select an available audio output before starting monitoring.";
    else
        liveInputOutputError = deviceBackend->validateLiveInputOutput (id);
    if (liveInputOutputError.isNotEmpty()) return liveInputOutputError;
    stopCalibrationTestSignal();
    const ScopedPlaybackEdit edit (*this);
    effectProcessingSource.sourceMonitor.clear();
    if (inputRoute.load() == InputRoute::systemAudio) playbackSource.resetSourceRender();
    else effectProcessingSource.livePositionSeconds.store (0.0);
    const auto error = liveInput.start (id, toAudioChannelSet (outputLayout));
    liveInputOutputRevision = getDeviceConfigurationRevision();
    resetPlaybackMeasurements();
    return error;
}

void AudioEngine::stopLiveInput()
{
    liveInput.stop();
    if (isLiveInputSelected())
    {
        const ScopedPlaybackEdit edit (*this);
        effectProcessingSource.sourceMonitor.clear();
        effectProcessingSource.clearConsoleMeters();
    }
    liveInputOutputError.clear();
}

void AudioEngine::pollLiveInput()
{
    const auto revision = getDeviceConfigurationRevision();
    if (! liveInput.isActive() || revision == liveInputOutputRevision) return;
    const auto state = deviceBackend->getCurrentDeviceState();
    const auto error = ! state.open || state.sampleRate <= 0.0 || sourcePlayer.isOutputIsolated()
        ? juce::String ("Audio output disconnected. Select an output and resume monitoring.")
        : deviceBackend->validateLiveInputOutput (selectedLiveInputId);
    if (error.isNotEmpty())
    {
        stopLiveInput();
        liveInputOutputError = error;
    }
    else
        liveInputOutputRevision.store (revision);
}

LiveInputStatus AudioEngine::getLiveInputStatus() const
{
    auto status = liveInput.status();
    if (! status.cleanupErrorPending && liveInputOutputError.isNotEmpty()) status.error = liveInputOutputError;
    return status;
}

bool AudioEngine::loadFile (const juce::File& file)
{
    return loadPlaybackPlan ({ { { file, 0 } }, -1 });
}

bool AudioEngine::loadPlaybackPlan (AudioPlaybackPlan plan, double startSeconds)
{
    stopDop();
    if (isSystemPlaybackActive())
    {
        clearSystemPlayback();
        return systemPlayback.loadPlan (std::move (plan), systemPlaybackDevice, getGain(), startSeconds);
    }
    if (! readAheadThread.isThreadRunning() && ! readAheadThread.startThread())
        return false;
    effectProcessingSource.stopPlayback (initialised && ! sourcePlayer.isOutputIsolated());
    updateExclusiveOutput (false);
    const ScopedPlaybackEdit edit (*this);
    effectProcessingSource.discardPendingFade();
    const auto loaded = playbackSource.loadPlan (std::move (plan), startSeconds);
    if (! isLiveInputSelected()) effectProcessingSource.sourceMonitor.clear();
    if (loaded) resetPlaybackMeasurements();
    return loaded;
}

void AudioEngine::setSongTransitionSettings (SongTransitionSettings settings)
{
    playbackSource.setSongTransitionSettings (settings);
}

bool AudioEngine::setUpcomingPlayback (std::vector<AudioPlaybackItem> items, int repeatFrom,
                                       std::optional<AudioPlaybackProgress> expected)
{
    if (isSystemPlaybackActive()) return systemPlayback.setUpcoming (std::move (items), repeatFrom, expected);
    auto mix = getObjectMix();
    if (! playbackSource.setUpcoming (std::move (items), repeatFrom, expected)) return false;
    const auto now = playbackSource.progress();
    if (mix.active() && mix.token == now.token)
    {
        mix.generation = now.generation;
        playbackSource.setObjectMix (mix);
    }
    return true;
}

AudioPlaybackProgress AudioEngine::getPlaybackProgress() const
{
    return isSystemPlaybackActive() ? systemPlayback.progress() : playbackSource.progress();
}

ObjectAudio::ObjectMix AudioEngine::getObjectMix() const
{
    const auto now = playbackSource.progress();
    const auto& mix = playbackSource.objectMix();
    if (mix.matches (now.generation, now.token)) return mix;
    ObjectAudio::ObjectMix clean;
    clean.generation = now.generation;
    clean.token = now.token;
    return clean;
}

bool AudioEngine::setObjectMix (const ObjectAudio::ObjectMix& mix)
{
    const auto now = playbackSource.progress();
    if (! now.targetSpecific || ! mix.matches (now.generation, now.token)) return false;
    for (const auto& edit : mix.edits)
    {
        if (! (edit.gainDb >= -60 && edit.gainDb <= 12)) return false;
        if (const auto& p = edit.position; p && ! (p->x >= 0 && p->x <= 1 && p->y >= 0 && p->y <= 1
                                                    && p->z >= -1 && p->z <= 1)) return false;
    }
    playbackSource.setObjectMix (mix);
    return true;
}

ObjectAudio::Scene AudioEngine::getObjectScene() const
{
    if (isSystemPlaybackActive() || isLiveInputSelected()) return {};
    return playbackSource.objectScene();
}

Spatial::Monitor AudioEngine::spatialMonitor() const
{
    if (! isLiveInputSelected()) return playbackSource.spatialMonitor();
    Spatial::Monitor live;
    if (inputRoute.load() == InputRoute::systemAudio) live.input = Spatial::Input::stereo;
    return live;
}

bool AudioEngine::supportsHeadTracking() const
{
    if (! initialised || isSystemPlaybackActive()) return false;
    if (isPostMonitor (getMonitorMode())) return true;
    return getMonitorMode() == MonitorMode::before && inputRoute.load() != InputRoute::hardware;
}

void AudioEngine::setSpatialSettings (Spatial::Settings settings)
{
    playbackSource.setSpatialSettings (std::move (settings));
    if (headTracking().read().state != Spatial::TrackingState::off && ! supportsHeadTracking())
        headTracking().stop();
}

void AudioEngine::setHeadTrackingEnabled (bool enabled)
{
    if (! enabled || ! supportsHeadTracking()) return headTracking().stop();

    const auto output = deviceBackend->getCurrentDeviceState();
    if (output.open && headTracking().read().state == Spatial::TrackingState::off)
    {
        trackingStartRevision = getDeviceConfigurationRevision();
        trackingStartXRuns = deviceBackend->getXRunCount();
        headTracking().start (output.identifier);
    }
}

juce::String AudioEngine::audioDiagnostics()
{
    const auto output = deviceBackend->getCurrentDeviceState();
    const auto xruns = deviceBackend->getXRunCount();
    juce::String text;
    text << "Mix " << outputLayoutDisplayName (outputLayout) << " | " << monitorModeDisplayName (getMonitorMode())
         << " | " << juce::String (output.sampleRate, 0) << " Hz | " << output.bufferSize << " frames";
    if (xruns >= 0) text << "\nOutput XRuns " << xruns;
   #if JUCE_MAC
    if (headTracking().read().state != Spatial::TrackingState::off)
    {
        const auto changes = getDeviceConfigurationRevision() - trackingStartRevision;
        if (changes == 0 && trackingStartXRuns >= 0 && xruns >= trackingStartXRuns)
            text << " (" << xruns - trackingStartXRuns << " since tracking started)";
        text << "\nOutput lifecycle events while tracking " << static_cast<juce::int64> (changes);
    }
    text << "\n" << headTracking().diagnostics();
   #endif
    return text;
}

std::vector<AudioPreparationFailure> AudioEngine::drainPreparationFailures()
{
    if (isSystemPlaybackActive()) return {};
    return playbackSource.drainPreparationFailures();
}

void AudioEngine::pollPlayback()
{
    if (exclusivePlayback && (! effectProcessingSource.isPlaying() || exclusiveDeviceRevision != getDeviceConfigurationRevision()))
        updateExclusiveOutput (effectProcessingSource.isPlaying());
    if (! isSystemPlaybackActive()) return;
    systemPlayback.poll();
    if (auto result = systemPlayback.takeDeviceChangeResult())
    {
        if (pendingSystemDevice && result->wasOk())
        {
            systemPlaybackDevice = *pendingSystemDevice;
            followSystemDefault = systemPlaybackDevice.followsSystemDefault;
            if (followSystemDefault) observedSystemDefaultOutput = systemPlaybackDevice.name;
            systemDeviceRoutes = std::move (pendingSystemRoutes);
            ++deviceConfigurationRevision;
        }
        pendingSystemDevice.reset();
        pendingSystemRoutes.clear();
        systemDeviceChangeResult = std::move (result);
    }
}

juce::String AudioEngine::getPlaybackReadError() const
{
    return isSystemPlaybackActive() ? systemPlayback.error() : juce::String {};
}

void AudioEngine::unload()
{
    stopDop();
    updateExclusiveOutput (false);
    if (isSystemPlaybackActive()) { clearSystemPlayback(); return; }
    effectProcessingSource.stopPlayback (initialised && ! sourcePlayer.isOutputIsolated());
    const ScopedPlaybackEdit edit (*this);
    effectProcessingSource.discardPendingFade();
    playbackSource.clear();
    if (! isLiveInputSelected()) effectProcessingSource.sourceMonitor.clear();
    resetPlaybackMeasurements();
}

void AudioEngine::stopDop()
{
    if (dopOutput.progress().carrierRate > 0)
        if (auto error = dopOutput.stop(); error.isNotEmpty()) dopStopError = error;
}

void AudioEngine::play()
{
    stopDop();
    if (isSystemPlaybackActive()) systemPlayback.play();
    else
    {
        updateExclusiveOutput (true);
        effectProcessingSource.startPlayback();
    }
}

void AudioEngine::pause()
{
    if (isSystemPlaybackActive()) { systemPlayback.pause(); return; }
    effectProcessingSource.stopPlayback (initialised && ! sourcePlayer.isOutputIsolated());
    updateExclusiveOutput (false);
    if (! isLiveInputSelected())
    {
        const ScopedPlaybackEdit edit (*this);
        effectProcessingSource.sourceMonitor.silence();
        effectProcessingSource.clearConsoleMeters();
    }
}

void AudioEngine::stop()
{
    pause();
    static_cast<void> (seekToSeconds (0.0));
}

bool AudioEngine::seekToSeconds (double seconds)
{
    stopDop();
    if (isSystemPlaybackActive()) return systemPlayback.seek (seconds);
    const ScopedPlaybackEdit edit (*this);
    effectProcessingSource.discardPendingFade();
    const auto sought = playbackSource.seekToSeconds (juce::jmax (0.0, seconds));
    if (sought && ! isLiveInputSelected()) effectProcessingSource.sourceMonitor.clear();
    if (sought) resetPlaybackMeasurements();
    return sought;
}

void AudioEngine::setGain (double gainToUse)
{
    const auto gain = juce::jlimit (0.0, 1.0, gainToUse);
    outputGain.store (static_cast<float> (gain), std::memory_order_relaxed);
    if (isSystemPlaybackActive()) systemPlayback.setGain (gain);
}

std::vector<OutputChannelMix> AudioEngine::getOutputChannelMix() const
{
    return outputChannelMix;
}

bool AudioEngine::setOutputChannelMix (juce::AudioChannelSet::ChannelType channel,
                                      float gain, bool muted, bool solo)
{
    if (isSystemPlaybackActive()) return false;
    const OutputChannelMix requested { channel, gain, muted, solo };
    if (! isValidOutputChannelMix (requested))
        return false;
    const auto found = std::find_if (outputChannelMix.begin(), outputChannelMix.end(),
        [channel] (const auto& mix) { return mix.channel == channel; });
    jassert (found != outputChannelMix.end());
    if (*found == requested) return true;
    auto state = effectProcessingSource.consoleState;
    if (! state.findChannel (consoleSpeakerId (channel)))
        for (const auto& description : outputLayouts())
            if (description.channels.getChannelIndexForType (channel) >= 0)
            {
                ensureConsoleSpeakersForLayout (state, description.layout);
                break;
            }
    auto* strip = state.findChannel (consoleSpeakerId (channel));
    strip->faderDb = gain <= 0 ? -60.0f : juce::Decibels::gainToDecibels (gain, -1000.0f);
    strip->muted = muted;
    strip->solo = solo;
    const auto result = setConsoleState (state);
    if (result.wasOk()) { *found = requested; resetLoudnessComparison(); }
    return result.wasOk();
}

void AudioEngine::resetOutputChannelMix()
{
    auto state = effectProcessingSource.consoleState;
    for (auto& c : state.channels)
        if (c.kind == ConsoleChannelKind::speaker) { c.faderDb = 0; c.muted = c.solo = false; }
    static_cast<void> (setConsoleState (state));
}

void AudioEngine::updateOutputChannelMixTargets()
{
    effectProcessingSource.setDualMono (outputLayout == OutputLayout::dualMono);
    playbackSource.setDualMono (outputLayout == OutputLayout::dualMono);
    if (! supportsHeadTracking()) headTracking().stop();
    const auto& source = effectProcessingSource;
    const auto layout = toAudioChannelSet (outputLayout);
    const auto dormant = std::any_of (source.stripInserts.begin(), source.stripInserts.end(), [&] (const auto& entry)
    {
        const auto* strip = source.consoleState.findChannel (entry.first);
        return strip && strip->kind == ConsoleChannelKind::speaker && layout.getChannelIndexForType (strip->speaker) < 0;
    });
    if (dormant || effectProcessingSource.consoleLayout != outputLayout)
    {
        auto state = effectProcessingSource.consoleState;
        ensureConsoleSpeakersForLayout (state, outputLayout);
        static_cast<void> (setConsoleState (state));
    }
}

std::vector<OutputChannelCalibration> AudioEngine::getOutputCalibration() const
{
    return outputCalibration;
}

juce::String AudioEngine::setOutputCalibration (juce::AudioChannelSet::ChannelType channel,
                                                float trimDb, double delayMs, bool inverted)
{
    const auto found = std::find_if (outputCalibration.begin(), outputCalibration.end(),
        [channel] (const auto& setting) { return setting.channel == channel; });
    return setOutputCalibration ({ channel, trimDb, delayMs, inverted,
        found == outputCalibration.end() ? OutputEqualizer {} : found->equalizer });
}

juce::String AudioEngine::setOutputCalibration (const OutputChannelCalibration& requested)
{
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (! isValidOutputCalibration (requested))
        return "Channel strip settings are outside the supported speaker, trim, delay or EQ ranges.";
    const auto found = std::find_if (outputCalibration.begin(), outputCalibration.end(),
        [&requested] (const auto& setting) { return setting.channel == requested.channel; });
    *found = requested;
    updateOutputCalibrationTargets();
    return {};
}

void AudioEngine::resetOutputCalibration()
{
    for (auto& setting : outputCalibration) setting = { setting.channel };
    updateOutputCalibrationTargets();
}

void AudioEngine::updateOutputCalibrationTargets()
{
    effectProcessingSource.calibration.setCalibration (toAudioChannelSet (outputLayout), outputCalibration);
}

OutputEqualizer AudioEngine::getHeadphoneEqualizer() const
{
    const auto found = headphoneEqualizers.find (headphoneDeviceId);
    return found == headphoneEqualizers.end() ? OutputEqualizer {} : found->second;
}

juce::Result AudioEngine::setHeadphoneEqualizer (const OutputEqualizer& eq)
{
    if (isSystemPlaybackActive()) return juce::Result::fail (systemProcessingHint);
    if (! initialised || headphoneDeviceId.isEmpty()) return juce::Result::fail ("Choose an active PCM output first.");
    if (! isValidOutputEqualizer (eq)) return juce::Result::fail ("Headphone EQ settings are outside the supported ranges.");
    if (eq == OutputEqualizer {}) headphoneEqualizers.erase (headphoneDeviceId);
    else headphoneEqualizers[headphoneDeviceId] = eq;
    effectProcessingSource.calibration.setHeadphoneEqualizer (eq);
    return juce::Result::ok();
}

void AudioEngine::restoreHeadphoneEqualizers (HeadphoneEqualizers settings)
{
    headphoneEqualizers = std::move (settings);
    effectProcessingSource.calibration.setHeadphoneEqualizer (getHeadphoneEqualizer());
}

void AudioEngine::selectHeadphoneEqualizer (const AudioDeviceBackendState& device)
{
    // Commit only after the hardware switch succeeds, while the callback is still detached.
    headphoneDeviceId = device.identifier.isNotEmpty() ? device.identifier : device.name;
    auto& calibration = effectProcessingSource.calibration;
    calibration.setHeadphoneEqualizer (getHeadphoneEqualizer());
    if (getMonitorMode() != MonitorMode::speakers) calibration.prepareHeadphones (device.sampleRate);
}

juce::String AudioEngine::validateCalibrationTestSignal (const CalibrationTestSignal& signal) const
{
    if (signal.kind == CalibrationTestSignal::Kind::off) return {};
    if (getMonitorMode() != MonitorMode::speakers)
        return "Select Direct out in Monitoring to test physical speaker calibration.";
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (! initialised)
        return "No audio output device is active.";
    const auto device = deviceBackend->getCurrentDeviceState();
    if (! device.open || ! std::isfinite (device.sampleRate) || device.sampleRate <= 0.0)
        return "No audio output device is active.";
    if (sourcePlayer.isOutputIsolated())
        return "Restore an audio output device before starting a calibration test.";
    if ((signal.kind != CalibrationTestSignal::Kind::pinkNoise && signal.kind != CalibrationTestSignal::Kind::sine)
        || toAudioChannelSet (outputLayout).getChannelIndexForType (signal.channel) < 0
        || ! std::isfinite (signal.levelDbFS) || signal.levelDbFS < -60.0f || signal.levelDbFS > -12.0f
        || ! std::isfinite (signal.frequencyHz) || signal.frequencyHz < 20.0
        || signal.frequencyHz > juce::jmin (20000.0, device.sampleRate * 0.45))
        return "Choose an active speaker, a -60 to -12 dBFS test level and a supported test frequency.";
    const auto logicalChannel = toAudioChannelSet (outputLayout).getChannelIndexForType (signal.channel);
    const auto physicalOutput = outputRouting[static_cast<size_t> (logicalChannel)];
    if (physicalOutput < 0 || physicalOutput >= device.availableOutputChannels
        || ! device.activeOutputChannels[physicalOutput])
        return "This speaker has no physical output. Connect it to an output port in Settings before starting a test.";
    return {};
}

juce::String AudioEngine::setCalibrationTestSignal (CalibrationTestSignal signal)
{
    if (const auto error = validateCalibrationTestSignal (signal); error.isNotEmpty()) return error;
    if (signal.kind == CalibrationTestSignal::Kind::off)
    {
        stopCalibrationTestSignal();
        return {};
    }
    stopDop();
    if ((signal.channel == juce::AudioChannelSet::LFE || signal.channel == juce::AudioChannelSet::LFE2)
        && signal.frequencyHz > 120.0)
        signal.frequencyHz = 60.0;
    if (effectProcessingSource.calibration.isTestSignalActive()
        && signal.kind == calibrationTestSignal.kind && signal.channel == calibrationTestSignal.channel
        && juce::exactlyEqual (signal.levelDbFS, calibrationTestSignal.levelDbFS)
        && juce::exactlyEqual (signal.frequencyHz, calibrationTestSignal.frequencyHz))
        return {};
    calibrationTestSignal = signal;
    effectProcessingSource.calibration.setTestSignal (signal);
    return {};
}

void AudioEngine::stopCalibrationTestSignal() noexcept
{
    calibrationTestSignal.kind = CalibrationTestSignal::Kind::off;
    effectProcessingSource.calibration.stopTestSignal();
}

CalibrationTestSignal AudioEngine::getCalibrationTestSignal() const
{
    auto result = calibrationTestSignal;
    if (! effectProcessingSource.calibration.isTestSignalActive()) result.kind = CalibrationTestSignal::Kind::off;
    return result;
}

namespace
{
juce::AudioChannelSet stripLayout (const ConsoleChannelState& strip, OutputLayout layout)
{
    if (strip.kind == ConsoleChannelKind::speaker || strip.busFormat == ConsoleBusFormat::mono)
        return juce::AudioChannelSet::mono();
    return strip.busFormat == ConsoleBusFormat::stereo ? juce::AudioChannelSet::stereo() : toAudioChannelSet (layout);
}
}

std::unique_ptr<EffectGraph> AudioEngine::prepareEffectGraph (
    std::vector<PreparedEffect> effects, const juce::AudioChannelSet& layout,
    double sampleRate, int bufferSize, juce::String& error)
{
    try
    {
        auto graph = std::make_unique<EffectGraph> (effectProcessingSource.stateChanges);
        graph->suspendReconfiguration();
        if (! graph->setChannelLayout (layout, error)) return {};
        graph->prepareToPlay (sampleRate > 0.0 ? sampleRate : 48000.0,
                              bufferSize > 0 ? bufferSize : 512, layout);
        for (auto& effect : effects)
        {
            if (! graph->addProcessor (effect.slotId, std::move (effect.plugin), error, effect.scope))
                return {};
            static_cast<void> (graph->setBypassed (effect.slotId, effect.bypassed));
        }
        return graph;
    }
    catch (const std::exception& exception)
    {
        error = "Could not prepare the effect chain: " + juce::String (exception.what());
    }
    catch (...)
    {
        error = "Could not prepare the effect chain.";
    }
    return {};
}

class AudioEngine::EffectProcessingSource::GraphReplacement final
{
public:
    GraphReplacement (EffectProcessingSource& source, std::unique_ptr<EffectGraph>& candidate,
                      const juce::AudioChannelSet& layout, double previousRate, int previousBlock)
        : owner (source), otherGraph (candidate), oldGraph (source.effectGraph.get()),
          fresh (std::make_unique<PluginReconfigurationTransition>()),
          candidateCallbacks (source.callbacksFor (candidate.get())), otherLayout (layout),
          oldOutput { oldGraph, oldGraph->getConfigurationEpoch(), previousRate,
                      source.channelLayout.size(), previousBlock, oldGraph->getLatencySamples() },
          previousStaged (source.stagedOutput), previousReplacing (source.replacingGraph)
    {
        owner.retiringGraphs.reserve (owner.retiringGraphs.size() + 2);
        oldGraph->suspendReconfiguration();
        owner.replacingGraph = true;
    }

    ~GraphReplacement()
    {
        if (committed) return;
        restore();
        fresh.reset();
        owner.retireGraph (std::move (otherGraph));
        owner.stagedOutput = previousStaged;
        owner.replacingGraph = previousReplacing;
        oldGraph->resumeReconfiguration();
    }

    juce::Result stage (double rate, int block)
    {
        std::unique_ptr<ConsoleGraph> plan;
        try
        {
            plan = std::make_unique<ConsoleGraph> (owner.consoleState, owner.consoleLayout,
                rate > 0.0 ? rate : owner.consoleRate, block > 0 ? block : owner.consoleBlock,
                owner.stripInserts, otherGraph.get());
        }
        catch (const std::exception& e) { return juce::Result::fail (e.what()); }
        if (rate > 0.0 && block > 0)
            if (const auto result = owner.transition.prepareReplacementAfterJoin (*fresh, rate, otherLayout.size(),
                                                                                 plan->getLatencySamples()); result.failed())
                return result;
        oldConsole = std::move (owner.consolePlan);
        owner.consolePlan = std::move (plan);
        owner.publishedPlan.store (owner.consolePlan.get());
        oldPending = std::move (owner.pendingPlan);
        oldTopologySerial = std::exchange (owner.topologySerial, 0);
        oldRestarting.swap (owner.restartingChains);
        oldSucceeded = std::exchange (owner.restartSucceeded, true);
        oldClear = std::exchange (owner.restartClearHistory, false);
        oldCallbacks = oldGraph->takeReconfigurationCallbacks();
        owner.effectGraph.swap (otherGraph);
        owner.transition.swapAfterJoin (*fresh);
        std::swap (owner.channelLayout, otherLayout);
        std::swap (owner.lastTransitionSerial, otherSerial);
        std::swap (owner.latchedMode, otherMode);
        owner.stagedOutput = StagedOutput { owner.effectGraph.get(), owner.effectGraph->getConfigurationEpoch(),
            rate, owner.channelLayout.size(), block, owner.effectGraph->getLatencySamples() };
        swapped = true;
        return juce::Result::ok();
    }

    void restore() noexcept
    {
        if (! swapped) return;
        owner.consolePlan.swap (oldConsole);
        owner.pendingPlan.swap (oldPending);
        owner.topologySerial = oldTopologySerial;
        oldRestarting.swap (owner.restartingChains);
        owner.restartSucceeded = oldSucceeded;
        owner.restartClearHistory = oldClear;
        owner.publishedPlan.store (owner.consolePlan.get());
        owner.effectGraph.swap (otherGraph);
        owner.transition.swapAfterJoin (*fresh);
        std::swap (owner.channelLayout, otherLayout);
        std::swap (owner.lastTransitionSerial, otherSerial);
        std::swap (owner.latchedMode, otherMode);
        owner.stagedOutput = oldOutput;
        fresh.reset();
        owner.effectGraph->setReconfigurationCallbacks (std::move (oldCallbacks));
        swapped = false;
    }

    void commit()
    {
        jassert (swapped);
        fresh.reset();
        owner.effectGraph->setStateTracking (true);
        owner.effectGraph->setReconfigurationCallbacks (std::move (candidateCallbacks));
        owner.stagedOutput = previousStaged;
        owner.replacingGraph = previousReplacing;
        committed = true;
        owner.effectGraph->resumeReconfiguration();
        owner.retireGraph (std::move (otherGraph));
    }

private:
    const PluginControlScope control;
    EffectProcessingSource& owner;
    std::unique_ptr<EffectGraph>& otherGraph;
    EffectGraph* oldGraph;
    std::unique_ptr<PluginReconfigurationTransition> fresh;
    std::unique_ptr<ConsoleGraph> oldConsole, oldPending;
    uint64_t oldTopologySerial = 0;
    std::set<EffectGraph*> oldRestarting;
    bool oldSucceeded = true, oldClear = false;
    EffectGraph::ReconfigurationCallbacks candidateCallbacks, oldCallbacks;
    juce::AudioChannelSet otherLayout;
    StagedOutput oldOutput;
    std::optional<StagedOutput> previousStaged;
    bool previousReplacing = false, swapped = false, committed = false;
    uint64_t otherSerial = 0;
    PluginReconfigurationMode otherMode = PluginReconfigurationMode::fadeToSilence;
};

std::unique_ptr<AudioEngine::EffectProcessingSource::GraphReplacement>
AudioEngine::EffectProcessingSource::makeGraphReplacement (std::unique_ptr<EffectGraph>& candidate,
    const juce::AudioChannelSet& layout, double previousRate, int previousBlock, juce::String& error)
{
    try
    {
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
        if (beforeReplacementAllocation) beforeReplacementAllocation();
#endif
        return std::make_unique<GraphReplacement> (*this, candidate, layout, previousRate, previousBlock);
    }
    catch (const std::bad_alloc&) { error = "Could not allocate the effect-chain replacement state."; }
    catch (const std::exception& failure) { error = "Could not prepare the effect-chain replacement: " + juce::String (failure.what()); }
    return {};
}

juce::String AudioEngine::replaceEffectPlugins (std::vector<PreparedEffect> effects)
{
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (initialised && sourcePlayer.isOutputIsolated())
        return "Restore an audio output device before replacing the effect chain.";
    juce::String error;
    const auto layout = toAudioChannelSet (outputLayout);
    auto graph = prepareEffectGraph (std::move (effects), layout,
                                    getCurrentAudioSampleRate(), getCurrentAudioBufferSize(), error);
    if (graph == nullptr) return error;
    auto replacement = effectProcessingSource.makeGraphReplacement (graph, layout,
        getCurrentAudioSampleRate(), getCurrentAudioBufferSize(), error);
    if (replacement == nullptr) return error;
    if (initialised)
    {
        stopCalibrationTestSignal();
        ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
        const auto result = replacement->stage (getCurrentAudioSampleRate(), getCurrentAudioBufferSize());
        if (result.wasOk()) replacement->commit();
        replacement.reset();
        if (result.failed()) return result.getErrorMessage();
    }
    else
    {
        const auto result = replacement->stage (0.0, 0);
        if (result.wasOk()) replacement->commit();
        replacement.reset();
        if (result.failed()) return result.getErrorMessage();
    }
    resetPlaybackMeasurements();
    return {};
}

bool AudioEngine::matchesListeningOutput (const ListeningOutputConfiguration& configuration) const
{
    if (! initialised || isSystemPlaybackActive() || sourcePlayer.isOutputIsolated()
        || configuration.layout != outputLayout || configuration.monitorMode != getMonitorMode()
        || configuration.routing != outputRouting || configuration.followsSystemDefault != followSystemDefault)
        return false;
    const auto device = deviceBackend->getCurrentDeviceState();
    const auto uid = device.identifier.isNotEmpty() ? device.identifier : device.name;
    const auto setup = deviceBackend->getAudioDeviceSetup();
    juce::BigInteger mask;
    return (configuration.deviceIdentifier.isNotEmpty() ? configuration.deviceIdentifier == uid
                                                          : configuration.deviceName == device.name)
        && (! followSystemDefault || deviceBackend->getSystemDefaultOutputDevice() == device.name)
        && (configuration.sampleRate <= 0 || std::abs (configuration.sampleRate - device.sampleRate) < .01)
        && (configuration.bufferSize == 0 || configuration.bufferSize == device.bufferSize)
        && outputRoutingMask (outputRouting, getChannelCount (getDeviceOutputLayout()), device, mask).isEmpty()
        && (setup.useDefaultOutputChannels || setup.outputChannels == mask) && device.activeOutputChannels == mask;
}

juce::String AudioEngine::applyListeningConfiguration (const ListeningOutputConfiguration& configuration,
                                                       std::vector<PreparedEffect> effects, std::shared_ptr<PreparedAudioReader> replacement,
                                                       const ConsoleState* console, bool keepOutput,
                                                       std::optional<AudioPlaybackProgress> expected)
{
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (! initialised) return "Audio is not initialised.";
    if (keepOutput && ! matchesListeningOutput (configuration)) return "The audio output changed during preset preparation.";
    if (std::none_of (outputLayouts().begin(), outputLayouts().end(), [&] (const auto& layout)
        { return layout.layout == configuration.layout; })) return "The requested output layout is unavailable.";
    if (! std::isfinite (configuration.sampleRate) || configuration.sampleRate < 0.0 || configuration.bufferSize < 0)
        return "The listening configuration contains invalid device timing.";
    if (! supportsMonitorLayout (configuration.layout, configuration.monitorMode)) return "Rendering for headphones first requires a stereo mix.";
    const auto layout = toAudioChannelSet (configuration.layout);
    const int ports = getChannelCount (deviceLayoutFor (configuration.layout, configuration.monitorMode));
    if (configuration.routing.size() != static_cast<size_t> (ports))
        return "Output routing must contain one destination for every logical speaker.";
    auto nextMix = defaultOutputChannelMix();
    auto nextCalibration = defaultOutputCalibration();
    std::set<juce::AudioChannelSet::ChannelType> mixSpeakers, calibrationSpeakers;
    for (const auto& mix : configuration.channelMix)
    {
        if (! isValidOutputChannelMix (mix) || ! mixSpeakers.insert (mix.channel).second)
            return "The listening configuration contains invalid channel mix settings.";
        *std::find_if (nextMix.begin(), nextMix.end(), [&] (const auto& value) { return value.channel == mix.channel; }) = mix;
    }
    for (const auto& setting : configuration.calibration)
    {
        if (! isValidOutputCalibration (setting) || ! calibrationSpeakers.insert (setting.channel).second)
            return "The listening configuration contains invalid speaker calibration.";
        *std::find_if (nextCalibration.begin(), nextCalibration.end(), [&] (const auto& value)
            { return value.channel == setting.channel; }) = setting;
    }
    const auto before = deviceBackend->getCurrentDeviceState();
    if (! before.open) return "No audio output device is active.";
    const auto beforeIdentifier = before.identifier.isNotEmpty() ? before.identifier : before.name;
    const auto deviceName = configuration.followsSystemDefault ? deviceBackend->getSystemDefaultOutputDevice()
        : configuration.deviceIdentifier == beforeIdentifier ? before.name : configuration.deviceName;
    if (configuration.followsSystemDefault && deviceName.isEmpty())
        return "The system default audio output is unavailable.";
    if (! deviceBackend->getOutputDeviceNames().contains (deviceName))
        return "Audio output device is not available: " + deviceName;
    const auto previousSetup = deviceBackend->getAudioDeviceSetup();
    auto requested = previousSetup;
    requested.outputDeviceName = deviceName;
    requested.sampleRate = configuration.sampleRate;
    requested.bufferSize = configuration.bufferSize;
    requested.useDefaultOutputChannels = false;
    requested.outputChannels.clear();
    for (const auto port : configuration.routing)
    {
        if (port < -1 || (deviceName == before.name && port >= before.availableOutputChannels))
            return "Output routing refers to an unavailable physical output.";
        if (port >= 0)
        {
            if (requested.outputChannels[port]) return "Each physical output can be assigned to only one logical speaker.";
            requested.outputChannels.setBit (port);
        }
    }
    if (requested.outputChannels.isZero()) requested.outputChannels.setBit (0);
    juce::String error;
    auto nextConsole = console ? *console : makeDefaultConsoleState();
    ensureConsoleSpeakersForLayout (nextConsole, configuration.layout);
    if (! console)
        for (const auto& mix : nextMix)
            if (auto* strip = nextConsole.findChannel (consoleSpeakerId (mix.channel)))
            {
                strip->faderDb = mix.gain == 0.0f ? -60.0f : juce::Decibels::gainToDecibels (mix.gain, -1000.0f);
                strip->muted = mix.muted;
                strip->solo = mix.solo;
            }
    if (auto valid = validateConsoleState (nextConsole, configuration.layout); valid.failed()) return valid.getErrorMessage();
    const auto occurrenceChanged = [&]
    {
        if (! expected) return false;
        const auto now = getPlaybackProgress();
        return now.generation != expected->generation || now.token != expected->token
            || now.sequence != expected->sequence || now.finished || now.readError;
    };
    if (keepOutput && effects.empty() && getEffectPluginCount() == 0 && effectProcessingSource.stripInserts.empty())
    {
        std::optional<ScopedPlaybackEdit> edit;
        if (expected) edit.emplace (*this);
        if (occurrenceChanged()) return "Playback changed before the listening profile was ready.";
        if (const auto result = setConsoleState (nextConsole); result.failed()) return result.getErrorMessage();
        outputChannelMix = std::move (nextMix);
        outputCalibration = std::move (nextCalibration);
        updateOutputCalibrationTargets();
        return {};
    }
    ConsoleGraph::Inserts nextInserts;
    std::map<ConsoleChannelId, std::vector<PreparedEffect>> perChannel;
    for (auto& effect : effects) perChannel[effect.channelId].push_back (std::move (effect));
    effects = std::move (perChannel["master"]);
    perChannel.erase ("master");
    for (auto& [id, chain] : perChannel)
    {
        const auto* strip = nextConsole.findChannel (id);
        if (! strip || (strip->kind == ConsoleChannelKind::speaker && layout.getChannelIndexForType (strip->speaker) < 0))
            return "Cannot instantiate a plug-in on an inactive console channel.";
        auto candidate = prepareEffectGraph (std::move (chain), stripLayout (*strip, configuration.layout),
            requested.sampleRate > 0.0 ? requested.sampleRate : before.sampleRate,
            requested.bufferSize > 0 ? requested.bufferSize : before.bufferSize, error);
        if (! candidate) return error;
        nextInserts[id] = effectProcessingSource.ownStripGraph (std::move (candidate));
    }
    auto graph = prepareEffectGraph (std::move (effects), layout,
        requested.sampleRate > 0.0 ? requested.sampleRate : before.sampleRate,
        requested.bufferSize > 0 ? requested.bufferSize : before.bufferSize, error);
    if (graph == nullptr) return error;

    auto graphReplacement = effectProcessingSource.makeGraphReplacement (graph, layout,
        before.sampleRate, before.bufferSize, error);
    if (graphReplacement == nullptr) return error;
    auto nextRouting = configuration.routing;
    const auto previousLayout = outputLayout;
    const auto previousMode = getMonitorMode();
    const auto previousMix = outputChannelMix;
    const auto previousCalibration = outputCalibration;
    if (deviceName != before.name) stopLiveInput();
    stopCalibrationTestSignal();
    const juce::ScopeGuard refreshExclusive { [this] { updateExclusiveOutput (effectProcessingSource.isPlaying()); } };
    ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
    if (occurrenceChanged())
    {
        graphReplacement.reset();
        return "Playback changed before the listening profile was ready.";
    }
    std::swap (effectProcessingSource.consoleState, nextConsole);
    effectProcessingSource.stripInserts.swap (nextInserts);
    const auto savedConsoleLayout = std::exchange (effectProcessingSource.consoleLayout, configuration.layout);
    const auto publishGraph = [&]
    {
        for (auto& [id, chain] : nextInserts) chain->setStateTracking (false);
        for (auto& [id, chain] : effectProcessingSource.stripInserts)
        {
            effectProcessingSource.bindGraph (*chain);
            chain->resumeReconfiguration();
        }
        graphReplacement->commit();
        graphReplacement.reset();
        resetPlaybackMeasurements();
    };
    if (keepOutput)
    {
        // Join only for graph publication. The device clock and current reader stay in place.
        if (auto result = graphReplacement->stage (before.sampleRate, before.bufferSize); result.failed())
        {
            std::swap (effectProcessingSource.consoleState, nextConsole);
            effectProcessingSource.stripInserts.swap (nextInserts);
            effectProcessingSource.consoleLayout = savedConsoleLayout;
            graphReplacement.reset();
            return result.getErrorMessage();
        }
        outputChannelMix = std::move (nextMix);
        outputCalibration = std::move (nextCalibration);
        updateOutputCalibrationTargets();
        publishGraph();
        return {};
    }
    error = deviceBackend->setAudioDeviceSetup (requested, true);
    const auto applied = deviceBackend->getCurrentDeviceState();
    const auto appliedSetup = deviceBackend->getAudioDeviceSetup();
    const auto identifier = applied.identifier.isNotEmpty() ? applied.identifier : applied.name;
    juce::BigInteger actualMask;
    if (error.isEmpty()) error = outputRoutingMask (configuration.routing, ports, applied, actualMask);
    if (error.isEmpty() && (! applied.open || applied.name != deviceName
        || (! configuration.followsSystemDefault && configuration.deviceIdentifier.isNotEmpty() && identifier != configuration.deviceIdentifier)
        || appliedSetup.outputDeviceName != deviceName || ! hasExactOutputRouting (appliedSetup, requested)
        || applied.activeOutputChannels != actualMask || applied.sampleRate <= 0.0 || applied.bufferSize <= 0
        || (configuration.sampleRate > 0.0 && std::abs (applied.sampleRate - configuration.sampleRate) >= 0.01)
        || (configuration.bufferSize > 0 && applied.bufferSize != configuration.bufferSize)))
        error = "the applied audio device configuration did not match the listening configuration";
    if (error.isEmpty())
    {
        try
        {
            graph->prepareToPlay (applied.sampleRate, applied.bufferSize, layout);
            for (auto& [id, chain] : effectProcessingSource.stripInserts)
                chain->prepareToPlay (applied.sampleRate, applied.bufferSize,
                    stripLayout (*effectProcessingSource.consoleState.findChannel (id), configuration.layout));
        }
        catch (...) { error = "the effect chain could not prepare for the applied audio device"; }
    }
    if (error.isEmpty())
    {
        try
        {
            error = playbackSource.reconfigureOutput (layout, applied.sampleRate, [&]
            {
                const auto staged = graphReplacement->stage (applied.sampleRate, applied.bufferSize);
                if (staged.failed()) return staged;
                deviceOutputSource.setRouting (configuration.routing);
                outputLayout = configuration.layout;
                effectProcessingSource.monitorMode = configuration.monitorMode;
                outputChannelMix = nextMix;
                outputCalibration = nextCalibration;
                updateOutputCalibrationTargets();
                return callbackPause.prepareOutput (true);
            }, std::move (replacement)).getErrorMessage();
        }
        catch (const std::exception& failure) { error = "the listening output could not prepare: " + juce::String (failure.what()); }
        catch (...) { error = "the listening output could not prepare"; }
    }
    if (error.isNotEmpty())
    {
        graphReplacement->restore();
        std::swap (effectProcessingSource.consoleState, nextConsole);
        effectProcessingSource.stripInserts.swap (nextInserts);
        effectProcessingSource.consoleLayout = savedConsoleLayout;
        outputLayout = previousLayout;
        effectProcessingSource.monitorMode = previousMode;
        outputChannelMix = previousMix;
        outputCalibration = previousCalibration;
        updateOutputCalibrationTargets();
        deviceOutputSource.setRouting (outputRouting);
        updateOutputChannelMixTargets();
        auto rollbackError = callbackPause.restoreDevice();
        if (rollbackError.isEmpty()) rollbackError = callbackPause.recoverPreparation();
        if (rollbackError.isNotEmpty())
        {
            outputRouting.assign (static_cast<size_t> (getChannelCount (getDeviceOutputLayout())), -1);
            deviceOutputSource.setRouting (outputRouting);
            updateOutputChannelMixTargets();
        }
        graphReplacement.reset();
        return setupFailureMessage ("the listening configuration", error, rollbackError);
    }
    selectHeadphoneEqualizer (applied);
    followSystemDefault = configuration.followsSystemDefault;
    if (followSystemDefault) observedSystemDefaultOutput = deviceName;
    outputRouting.swap (nextRouting);
    updateOutputChannelMixTargets();
    publishGraph();
    return {};
}

void AudioEngine::EffectProcessingSource::installMonitor (MonitorMode mode, std::unique_ptr<MonitorRenderer> renderer,
                                                          double rate)
{
    // The device callback is detached. Keep the source scene intact for returning to direct monitoring.
    playback.setMonitorMode (mode);
    monitorMode = mode;
    monitorRenderer = std::move (renderer);
    if (mode == MonitorMode::speakers) calibration.prepare (rate);
    else calibration.prepareHeadphones (rate);
    monitorVisualiser.prepare (rate, monitorRenderer ? stereoMonitorLayout : channelLayout);
    monitorVisualiser.reset();
    for (auto& peak : monitorPeaks) peak.store (0.f);
    monitorFailed.store (false);
    monitorMuted = false;
}

std::array<float, 2> AudioEngine::getMonitorPeaks() const noexcept
{
    if (! sourcePlayer.isRendering()) return {};
    const auto& peaks = effectProcessingSource.monitorPeaks;
    return { peaks[0].load (std::memory_order_relaxed), peaks[1].load (std::memory_order_relaxed) };
}

juce::String AudioEngine::setMonitorMode (MonitorMode mode, const std::vector<AudioOutputRoute>& savedRoutes)
{
    if (mode == getMonitorMode()) return {};
    if (! supportsMonitorLayout (outputLayout, mode)) return "Rendering for headphones first requires a stereo mix.";
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (dopOutput.progress().carrierRate > 0) return "Stop DSD over PCM before switching monitoring.";
    const auto physical = deviceLayoutFor (outputLayout, mode);
    const int ports = getChannelCount (physical);
    if (! initialised)
    {
        effectProcessingSource.monitorMode = mode;
        playbackSource.setMonitorMode (mode);
        outputRouting = sequentialRouting (ports);
        deviceOutputSource.setRouting (outputRouting);
        return {};
    }

    const auto device = deviceBackend->getCurrentDeviceState();
    if (! device.open || sourcePlayer.isOutputIsolated()) return "Restore the audio device before changing monitoring.";
    if (device.availableOutputChannels < ports)
        return monitorModeDisplayName (mode) + " requires " + juce::String (ports)
             + " outputs. Choose a smaller mix layout or another output device.";

    auto routing = outputRouting;
    const auto saved = findOutputRoute (savedRoutes, physical, device);
    if (saved != savedRoutes.end()) routing = saved->channels;
    else if (getDeviceOutputLayout() != physical) routing = sequentialRouting (ports);
    juce::BigInteger mask;
    if (auto error = outputRoutingMask (routing, ports, device, mask); error.isNotEmpty()) return error;

    // Build the new binaural filters before interrupting the current monitor. The plug-in
    // graph, media reader, and transport remain live when only the listening method changes.
    std::unique_ptr<MonitorRenderer> renderer;
    if (isPostMonitor (mode))
    {
        renderer = std::make_unique<MonitorRenderer>();
        auto result = renderer->prepare (mode, toAudioChannelSet (outputLayout), device.sampleRate, device.bufferSize);
        if (result.failed()) return result.getErrorMessage();
    }
    ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
    if (routing != outputRouting || device.activeOutputChannels != mask)
        if (const auto error = applyOutputRouting (routing, mask); error.isNotEmpty()) return error;
    stopCalibrationTestSignal();
    effectProcessingSource.installMonitor (mode, std::move (renderer), device.sampleRate);
    if (! supportsHeadTracking()) headTracking().stop();
    return {};
}

juce::String AudioEngine::setOutputLayout (OutputLayout layout,
                                          const std::vector<AudioOutputRoute>& savedRoutes,
                                          juce::String* routingWarning,
                                          std::shared_ptr<PreparedAudioReader> replacement,
                                          std::optional<MonitorMode> nextMonitor)
{
    if (routingWarning != nullptr) routingWarning->clear();
    const auto previousMode = getMonitorMode();
    const auto mode = nextMonitor.value_or (previousMode);
    if (! supportsMonitorLayout (layout, mode)) return "Rendering for headphones first requires a stereo mix.";
    if (mode != previousMode && dopOutput.progress().carrierRate > 0)
        return "Stop DSD over PCM before switching monitoring.";
    if (layout == outputLayout && mode != previousMode) return setMonitorMode (mode, savedRoutes);
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (layout == outputLayout)
    {
        if (initialised && ! savedRoutes.empty())
        {
            stopCalibrationTestSignal();
            ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
            const auto warning = restoreOutputRouting (savedRoutes);
            if (routingWarning != nullptr) *routingWarning = warning;
        }
        return {};
    }

    anchorConsoleRoutes (effectProcessingSource.consoleState, outputLayout);
    auto nextConsole = effectProcessingSource.consoleState;
    ensureConsoleSpeakersForLayout (nextConsole, layout);
    if (const auto valid = validateConsoleState (nextConsole, layout); valid.failed()) return valid.getErrorMessage();
    const auto requestedChannelLayout = toAudioChannelSet (layout);
    const auto physicalLayout = deviceLayoutFor (layout, mode);
    const auto ports = getChannelCount (physicalLayout);
    const auto previousOutputLayout = outputLayout;
    const auto previousChannelLayout = toAudioChannelSet (outputLayout);
    if (! initialised)
    {
        const auto result = playbackSource.reconfigureOutput (requestedChannelLayout, playbackSource.outputSampleRate(), [&]
        {
            juce::String error;
            return effectProcessingSource.setChannelLayout (requestedChannelLayout, error)
                ? juce::Result::ok() : juce::Result::fail (error);
        }, replacement);
        if (result.failed()) return result.getErrorMessage();
        outputLayout = layout;
        effectProcessingSource.monitorMode = mode;
        playbackSource.setMonitorMode (mode);
        updateOutputCalibrationTargets();
        outputRouting = sequentialRouting (ports);
        deviceOutputSource.setRouting (outputRouting);
        updateOutputChannelMixTargets();
        return {};
    }

    const auto device = deviceBackend->getCurrentDeviceState();
    if (! device.open)
        return "No audio output device is active.";

    const auto availableChannels = device.availableOutputChannels;
    if (availableChannels < ports)
        return "The current output device, " + device.name + ", exposes "
            + juce::String (availableChannels) + " output channel"
            + (availableChannels == 1 ? juce::String{} : "s") + "; "
            + requestedChannelLayout.getDescription() + " requires "
            + juce::String (ports) + ".";

    const auto previousSetup = deviceBackend->getAudioDeviceSetup();
    const auto savedRoute = findOutputRoute (savedRoutes, physicalLayout, device);
    juce::BigInteger currentMask;
    if (mode == previousMode && ! sourcePlayer.isOutputIsolated() && requestedChannelLayout == previousChannelLayout
        && (savedRoute == savedRoutes.end() || savedRoute->channels == outputRouting)
        && outputRoutingMask (outputRouting, ports, device, currentMask).isEmpty()
        && ! previousSetup.useDefaultOutputChannels && previousSetup.outputChannels == currentMask
        && device.activeOutputChannels == currentMask)
    {
        stopCalibrationTestSignal();
        outputLayout = layout;
        updateOutputChannelMixTargets();
        resetPlaybackMeasurements();
        return {};
    }
    const bool retainPorts = mode != MonitorMode::speakers && physicalLayout == getDeviceOutputLayout();
    auto requestedSetup = previousSetup;
    requestedSetup.useDefaultOutputChannels = false;
    auto nextRouting = retainPorts ? outputRouting : sequentialRouting (ports);
    // Validate the final map before changing both the graph and the device.
    if (mode != previousMode && ! retainPorts && savedRoute != savedRoutes.end())
        nextRouting = savedRoute->channels;
    requestedSetup.outputChannels.clear();
    if (const auto error = outputRoutingMask (nextRouting, ports, device, requestedSetup.outputChannels); error.isNotEmpty())
        return error;

    stopCalibrationTestSignal();
    ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);

    auto deviceError = retainPorts ? juce::String {} : deviceBackend->setAudioDeviceSetup (requestedSetup, true);
    if (! retainPorts && deviceError.isEmpty()
        && deviceBackend->getAudioDeviceSetup() != requestedSetup)
        deviceError = "the applied audio device setup did not match the request";
    bool graphChanged = false;
    if (deviceError.isEmpty())
        deviceError = playbackSource.reconfigureOutput (requestedChannelLayout,
            deviceBackend->getCurrentDeviceState().sampleRate, [&]
        {
            juce::String graphError;
            try
            {
                if (! effectProcessingSource.setChannelLayout (requestedChannelLayout, graphError))
                    return juce::Result::fail (graphError);
                graphChanged = true;
                if (! retainPorts) deviceOutputSource.setRouting (nextRouting);
                effectProcessingSource.monitorMode = mode;
                outputLayout = layout;
                updateOutputCalibrationTargets();
                return callbackPause.prepareOutput (true);
            }
            catch (...)
            {
                graphChanged = true;
                sourcePlayer.invalidatePreparedOutput();
                return juce::Result::fail ("The effect chain could not prepare the requested output layout.");
            }
        }, replacement).getErrorMessage();
    if (deviceError.isNotEmpty())
    {
        outputLayout = previousOutputLayout;
        effectProcessingSource.monitorMode = previousMode;
        playbackSource.setMonitorMode (previousMode);
        updateOutputCalibrationTargets();
        deviceOutputSource.setRouting (outputRouting);
        updateOutputChannelMixTargets();
        const auto rollbackError = retainPorts ? juce::String {} : callbackPause.restoreDevice();
        if (graphChanged)
        {
            juce::String graphError;
            try
            {
                if (! effectProcessingSource.setChannelLayout (previousChannelLayout, graphError)
                    || (rollbackError.isEmpty() && callbackPause.prepareOutput().failed()))
                    sourcePlayer.invalidatePreparedOutput();
            }
            catch (...) { sourcePlayer.invalidatePreparedOutput(); }
        }
        return setupFailureMessage (requestedChannelLayout.getDescription(),
                                    deviceError, rollbackError);
    }

    outputLayout = layout;
    updateOutputCalibrationTargets();
    outputRouting = std::move (nextRouting);
    deviceOutputSource.setRouting (outputRouting);
    updateOutputChannelMixTargets();
    if (! supportsHeadTracking()) headTracking().stop();
    const auto warning = retainPorts || mode != previousMode ? juce::String {} : restoreOutputRouting (savedRoutes);
    if (routingWarning != nullptr) *routingWarning = warning;
    resetPlaybackMeasurements();
    return {};
}

uint64_t AudioEngine::getDeviceConfigurationRevision() const noexcept
{
    return deviceConfigurationRevision.load (std::memory_order_relaxed);
}

juce::String AudioEngine::setExclusiveOutputEnabled (bool enabled)
{
    exclusiveOutputEnabled = enabled;
    exclusiveOutputError.clear();
    updateExclusiveOutput (effectProcessingSource.isPlaying());
    return std::exchange (exclusiveOutputError, {});
}

bool AudioEngine::isExclusiveOutputActive() const
{
    return exclusiveOutput.hasLease() && exclusiveOutput.activeFor (deviceBackend->getCurrentDeviceState().identifier);
}

juce::String AudioEngine::automaticRateChangeError() const
{
    return exclusiveOutput.automaticRateChangeError (deviceBackend->getCurrentDeviceState().identifier);
}

void AudioEngine::updateExclusiveOutput (bool playing)
{
    exclusivePlayback = exclusiveOutputEnabled && playing && initialised && playbackSource.isLoaded()
        && ! isSystemPlaybackActive() && ! isLiveInputSelected();
    exclusiveDeviceRevision = getDeviceConfigurationRevision();
    if (exclusivePlayback && ! sourcePlayer.isOutputIsolated())
    {
        const auto state = deviceBackend->getCurrentDeviceState();
        if (state.open)
        {
            exclusiveOutputError = exclusiveOutput.acquire (state.identifier);
            return;
        }
    }
    if (auto error = exclusiveOutput.release(); error.isNotEmpty()) exclusiveOutputError = error;
}

juce::String AudioEngine::takeOutputError()
{
    if (auto error = liveInput.takeCleanupError(); error.isNotEmpty()) return error;
    if (effectProcessingSource.monitorFailed.exchange (false))
        return "Headphone rendering failed. Monitoring is muted. Select a different monitor or output device.";
    if (dopStopError.isNotEmpty()) return std::exchange (dopStopError, {});
    if (exclusiveOutputError.isNotEmpty()) return std::exchange (exclusiveOutputError, {});
    for (const auto& [id, chain] : effectProcessingSource.stripInserts)
        if (auto error = chain->takeReconfigurationError(); error.isNotEmpty()) return error;
    return sourcePlayer.takePreparationFailure()
        ? "The audio chain could not prepare after an audio device change. Outputs are disconnected; select an available audio device."
        : effectProcessingSource.takeReconfigurationError();
}

AudioDeviceSettingsView AudioEngine::getDeviceSettings() const
{
    AudioDeviceSettingsView view;
    if (! deviceBackend) return view;
    view.followsSystemDefault = followSystemDefault;
    view.supportsSystemDefault = deviceBackend->supportsSystemDefaultOutput();
    view.devices = deviceBackend->getOutputDeviceNames();
    if (isSystemPlaybackActive())
    {
        view.currentDevice = systemPlaybackDevice.name;
        view.currentDeviceIdentifier = systemPlaybackDevice.identifier.isNotEmpty()
            ? systemPlaybackDevice.identifier : systemPlaybackDevice.name;
        return view;
    }
    const auto state = deviceBackend->getCurrentDeviceState();
    view.exclusiveOutputActive = exclusiveOutput.activeFor (state.identifier);
    view.currentDevice = state.name;
    view.currentDeviceIdentifier = state.identifier.isNotEmpty() ? state.identifier : state.name;
    view.currentSampleRate = state.sampleRate;
    view.sampleRates = state.sampleRates;
    view.currentBufferSize = state.bufferSize;
    view.bufferSizes = state.bufferSizes;
    view.availableOutputChannels = state.open ? state.availableOutputChannels : 0;
    view.outputRouting = outputRouting;
    for (int channel = 0; channel < view.availableOutputChannels; ++channel)
    {
        auto name = channel < state.outputChannelNames.size()
                        ? state.outputChannelNames[channel].trim() : juce::String {};
        if (name.isEmpty()) name = "Output " + juce::String (channel + 1);
        view.outputChannels.push_back ({ channel, std::move (name) });
    }
    if (state.open)
        for (auto channel = state.activeOutputChannels.findNextSetBit (0); channel >= 0;
             channel = state.activeOutputChannels.findNextSetBit (channel + 1))
        {
            auto name = channel < state.outputChannelNames.size()
                            ? state.outputChannelNames[channel].trim() : juce::String {};
            if (name.isEmpty()) name = "Output " + juce::String (channel + 1);
            view.activeOutputChannels.push_back ({ channel, std::move (name) });
        }
    return view;
}

juce::String AudioEngine::selectOutputDevice (const juce::String& deviceName,
                                             const std::vector<AudioOutputRoute>& savedRoutes,
                                             juce::String* routingWarning, std::shared_ptr<PreparedAudioReader> replacement)
{
    if (isSystemPlaybackActive())
    {
        if (routingWarning != nullptr) routingWarning->clear();
        return selectSystemPlaybackDevice (deviceName, false, savedRoutes);
    }
    const auto error = applyOutputDevice (deviceName, savedRoutes, routingWarning, std::move (replacement));
    if (error.isEmpty()) followSystemDefault = false;
    return error;
}

juce::String AudioEngine::selectSystemDefaultOutput (const std::vector<AudioOutputRoute>& savedRoutes,
                                                    juce::String* routingWarning, std::shared_ptr<PreparedAudioReader> replacement)
{
    if (! deviceBackend || ! deviceBackend->supportsSystemDefaultOutput())
        return "System default output is unavailable for this audio backend.";
    const auto target = deviceBackend->getSystemDefaultOutputDevice();
    if (target.isEmpty()) return "The system default audio output is unavailable.";
    if (isSystemPlaybackActive())
    {
        if (routingWarning != nullptr) routingWarning->clear();
        return selectSystemPlaybackDevice (target, true, savedRoutes);
    }
    const auto error = applyOutputDevice (target, savedRoutes, routingWarning, std::move (replacement));
    if (error.isEmpty())
    {
        followSystemDefault = true;
        observedSystemDefaultOutput = target;
    }
    return error;
}

std::optional<juce::String> AudioEngine::takeSystemDefaultOutputChange()
{
    if (! initialised || ! deviceBackend->takeSystemDefaultOutputChange() || ! followSystemDefault) return {};
    const auto target = deviceBackend->getSystemDefaultOutputDevice();
    if (target == observedSystemDefaultOutput) return {};
    observedSystemDefaultOutput = target;
    return target;
}

bool AudioEngine::synchronizeSystemDefaultOutput (const std::vector<AudioOutputRoute>& savedRoutes,
                                                 juce::String& error, juce::String* routingWarning)
{
    error.clear();
    if (routingWarning != nullptr) routingWarning->clear();
    const auto changed = takeSystemDefaultOutputChange();
    if (! changed) return false;
    const auto& target = *changed;
    if (target.isEmpty()) error = "The system default audio output is unavailable. The previous output is retained where available.";
    else if (isSystemPlaybackActive())
        error = selectSystemPlaybackDevice (target, true, savedRoutes);
    else
        error = applyOutputDevice (target, savedRoutes, routingWarning);
    pollLiveInput();
    return true;
}

juce::String AudioEngine::selectSystemPlaybackDevice (const juce::String& name, bool followsDefault,
                                                     const std::vector<AudioOutputRoute>& savedRoutes)
{
    if (! deviceBackend->getOutputDeviceNames().contains (name))
        return "Audio output device is not available: " + name;
    auto identifier = deviceBackend->getOutputDeviceIdentifier (name);
    if (identifier.isEmpty() && name == systemPlaybackDevice.name) identifier = systemPlaybackDevice.identifier;
    SystemPlaybackDevice requested { followsDefault, identifier, name };
    pendingSystemDevice.reset();
    pendingSystemRoutes.clear();
    systemDeviceChangeResult.reset();
    if (auto result = systemPlayback.setDevice (requested); result.failed()) return result.getErrorMessage();
    if (systemPlayback.isDeviceChangePending())
    {
        pendingSystemDevice = std::move (requested);
        pendingSystemRoutes = savedRoutes;
        return {};
    }
    systemPlaybackDevice = std::move (requested);
    followSystemDefault = followsDefault;
    if (followSystemDefault) observedSystemDefaultOutput = name;
    systemDeviceRoutes = savedRoutes;
    return {};
}

juce::String AudioEngine::applyOutputDevice (const juce::String& deviceName,
                                             const std::vector<AudioOutputRoute>& savedRoutes,
                                             juce::String* routingWarning, std::shared_ptr<PreparedAudioReader> replacement)
{
    if (routingWarning != nullptr) routingWarning->clear();
    if (! initialised)
        return "Audio is not initialised.";
    const auto devices = deviceBackend->getOutputDeviceNames();
    if (! devices.contains (deviceName))
        return "Audio output device is not available: " + deviceName;

    stopDop();
    const auto previous = deviceBackend->getAudioDeviceSetup();
    const auto current = deviceBackend->getCurrentDeviceState();
    juce::BigInteger expectedMask;
    const auto routingError = outputRoutingMask (outputRouting, getChannelCount (getDeviceOutputLayout()), current, expectedMask);
    if (current.name == deviceName && ! sourcePlayer.isOutputIsolated()
        && current.availableOutputChannels >= getChannelCount (getDeviceOutputLayout())
        && routingError.isEmpty() && current.activeOutputChannels == expectedMask
        && ! previous.useDefaultOutputChannels && previous.outputChannels == expectedMask)
    {
        if (! savedRoutes.empty())
        {
            stopCalibrationTestSignal();
            ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
            const auto warning = restoreOutputRouting (savedRoutes);
            if (routingWarning != nullptr) *routingWarning = warning;
        }
        return {};
    }
    auto requested = previous;
    requested.outputDeviceName = deviceName;
    requested.sampleRate = 0.0;
    requested.bufferSize = 0;
    requested.useDefaultOutputChannels = false;
    requested.outputChannels.clear();
    requested.outputChannels.setRange (0, getChannelCount (getDeviceOutputLayout()), true);

    stopCalibrationTestSignal();
    const juce::ScopeGuard refreshExclusive { [this] { updateExclusiveOutput (effectProcessingSource.isPlaying()); } };
    ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
    auto error = deviceBackend->setAudioDeviceSetup (requested, true);
    if (error.isEmpty())
    {
        const auto applied = deviceBackend->getCurrentDeviceState();
        const auto appliedSetup = deviceBackend->getAudioDeviceSetup();
        if (applied.open
            && applied.name == deviceName
            && appliedSetup.outputDeviceName == deviceName
            && hasExactOutputRouting (appliedSetup, requested)
            && applied.availableOutputChannels >= getChannelCount (getDeviceOutputLayout()))
        {
            error = playbackSource.reconfigureOutput (toAudioChannelSet (outputLayout), applied.sampleRate, [&]
            {
                deviceOutputSource.setRouting (sequentialRouting (getChannelCount (getDeviceOutputLayout())));
                return callbackPause.prepareOutput();
            }, std::move (replacement)).getErrorMessage();
            if (error.isEmpty())
            {
                if (current.identifier != applied.identifier || current.name != applied.name)
                    headTracking().stop();
                selectHeadphoneEqualizer (applied);
                outputRouting = sequentialRouting (getChannelCount (getDeviceOutputLayout()));
                deviceOutputSource.setRouting (outputRouting);
                updateOutputChannelMixTargets();
                const auto warning = restoreOutputRouting (savedRoutes);
                if (routingWarning != nullptr) *routingWarning = warning;
                resetPlaybackMeasurements();
                return {};
            }
        }
    }
    deviceOutputSource.setRouting (outputRouting);
    updateOutputChannelMixTargets();
    auto rollbackError = callbackPause.restoreDevice();
    if (rollbackError.isEmpty()) rollbackError = callbackPause.recoverPreparation();
    if (rollbackError.isNotEmpty()) headTracking().stop();
    return setupFailureMessage ("output device " + deviceName,
                                error.isNotEmpty()
                                    ? error
                                    : "the device does not expose enough output channels",
                                rollbackError);
}

std::vector<int> AudioEngine::defaultOutputRouting() const
{
    return sequentialRouting (getChannelCount (getDeviceOutputLayout()));
}

juce::String AudioEngine::setOutputRouting (const std::vector<int>& physicalOutputs)
{
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (! initialised)
        return "Audio is not initialised.";
    const auto state = deviceBackend->getCurrentDeviceState();
    juce::BigInteger mask;
    if (const auto error = outputRoutingMask (physicalOutputs, getChannelCount (getDeviceOutputLayout()), state, mask);
        error.isNotEmpty()) return error;
    const auto previous = deviceBackend->getAudioDeviceSetup();
    auto requested = previous;
    requested.useDefaultOutputChannels = false;
    requested.outputChannels = mask;
    if (physicalOutputs == outputRouting && previous == requested
        && state.activeOutputChannels == mask)
        return {};
    stopCalibrationTestSignal();
    ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
    return applyOutputRouting (physicalOutputs, mask);
}

juce::String AudioEngine::applyOutputRouting (const std::vector<int>& physicalOutputs,
                                             const juce::BigInteger& mask)
{
    const auto previous = deviceBackend->getAudioDeviceSetup();
    const auto previousState = deviceBackend->getCurrentDeviceState();
    auto expectedState = previousState;
    expectedState.activeOutputChannels = mask;
    auto requested = previous;
    requested.useDefaultOutputChannels = false;
    requested.outputChannels = mask;
    auto error = deviceBackend->setAudioDeviceSetup (requested, true);
    if (error.isEmpty()
        && (deviceBackend->getAudioDeviceSetup() != requested
            || ! sameOutputDeviceState (deviceBackend->getCurrentDeviceState(), expectedState)))
        error = "the applied output routing did not match the request";
    if (error.isNotEmpty())
    {
        auto rollbackError = deviceBackend->setAudioDeviceSetup (previous, true);
        if (rollbackError.isEmpty() && (deviceBackend->getAudioDeviceSetup() != previous
            || ! sameOutputDeviceState (deviceBackend->getCurrentDeviceState(), previousState)))
            rollbackError = "the previous output setup could not be restored";
        if (rollbackError.isNotEmpty())
        {
            sourcePlayer.isolateOutput();
            rollbackError += ". Outputs are disconnected; restore an audio output device";
        }
        return setupFailureMessage ("output routing", error, rollbackError);
    }
    outputRouting = physicalOutputs;
    deviceOutputSource.setRouting (outputRouting);
    updateOutputChannelMixTargets();
    resetPlaybackMeasurements();
    return {};
}

juce::String AudioEngine::restoreOutputRouting (const std::vector<AudioOutputRoute>& savedRoutes)
{
    if (savedRoutes.empty()) return {};
    const auto state = deviceBackend->getCurrentDeviceState();
    const auto found = findOutputRoute (savedRoutes, getDeviceOutputLayout(), state);
    if (found == savedRoutes.end()) return {};
    juce::BigInteger mask;
    auto error = outputRoutingMask (found->channels, getChannelCount (getDeviceOutputLayout()), state, mask);
    if (error.isEmpty()) error = applyOutputRouting (found->channels, mask);
    if (error.isEmpty()) return {};

    const std::vector<int> silent (static_cast<size_t> (getChannelCount (getDeviceOutputLayout())), -1);
    juce::BigInteger silentMask;
    silentMask.setBit (0);
    const auto fallbackError = state.open && state.availableOutputChannels > 0
        ? applyOutputRouting (silent, silentMask) : juce::String {};
    // Even a failed hardware rollback must not expose default output ports.
    outputRouting = silent;
    deviceOutputSource.setRouting (outputRouting);
    updateOutputChannelMixTargets();
    return "Could not restore output routing. Outputs are disconnected; choose available ports in Settings. "
        + error + (fallbackError.isNotEmpty() ? " " + fallbackError : juce::String {});
}

juce::String AudioEngine::openDeviceConfiguration()
{
    return deviceBackend ? deviceBackend->openDeviceConfiguration()
                         : "Audio device backend is unavailable.";
}

juce::String AudioEngine::setSampleRate (double sampleRate, std::shared_ptr<PreparedAudioReader> replacement)
{
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (! initialised)
        return "Audio is not initialised.";
    const auto state = deviceBackend->getCurrentDeviceState();
    if (! state.open) return "No audio output device is active.";
    if (! std::isfinite (sampleRate)
        || ! containsSampleRate (state.sampleRates, sampleRate))
        return "The current audio device does not support "
            + juce::String (sampleRate, 0) + " Hz.";
    if (std::abs (state.sampleRate - sampleRate) < 0.01 && ! sourcePlayer.isOutputIsolated()) return {};

    const auto previous = deviceBackend->getAudioDeviceSetup();
    auto requested = previous;
    requested.sampleRate = sampleRate;
    stopCalibrationTestSignal();
    ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
    auto error = deviceBackend->setAudioDeviceSetup (requested, true);
    if (error.isEmpty()
        && deviceBackend->getAudioDeviceSetup() == requested
        && std::abs (deviceBackend->getCurrentDeviceState().sampleRate
                     - sampleRate) < 0.01)
    {
        error = playbackSource.reconfigureOutput (toAudioChannelSet (outputLayout), sampleRate,
            [&] { return callbackPause.prepareOutput(); }, std::move (replacement)).getErrorMessage();
        if (error.isEmpty()) { resetPlaybackMeasurements(); return {}; }
    }
    auto rollbackError = callbackPause.restoreDevice();
    if (rollbackError.isEmpty()) rollbackError = callbackPause.recoverPreparation();
    return setupFailureMessage (juce::String (sampleRate, 0) + " Hz sample rate",
                                error.isNotEmpty()
                                    ? error : "the applied rate did not match",
                                rollbackError);
}

void AudioEngine::DeviceOutputSource::setRouting (const std::vector<int>& mapping)
{
    routes = mapping;
}

void AudioEngine::DeviceOutputSource::setActiveOutputs (const juce::BigInteger& activeOutputs)
{
    packedDestinations.fill (-1);
    for (size_t logical = 0; logical < routes.size(); ++logical)
    {
        const auto physical = routes[logical];
        if (physical < 0 || ! activeOutputs[physical]) continue;
        auto packed = 0;
        for (auto port = activeOutputs.findNextSetBit (0); port >= 0 && port < physical;
             port = activeOutputs.findNextSetBit (port + 1))
            ++packed;
        packedDestinations[logical] = packed;
    }
}

int AudioEngine::DeviceOutputSource::getLogicalChannelCount() const noexcept
{
    return logicalSource.channelLayout.size();
}

void AudioEngine::DeviceOutputSource::prepareToPlay (int blockSize, double sampleRate)
{
    logicalBuffer.setSize (getLogicalChannelCount(), juce::jmax (1, blockSize));
    logicalSource.prepareToPlay (blockSize, sampleRate);
}

void AudioEngine::DeviceOutputSource::releaseResources()
{
    logicalSource.releaseResources();
}

void AudioEngine::DeviceOutputSource::renderingStoppedAfterJoin() noexcept { logicalSource.renderingStoppedAfterJoin(); }
void AudioEngine::DeviceOutputSource::renderingStarted() noexcept { logicalSource.renderingStarted(); }

void AudioEngine::DeviceOutputSource::render (float* const* outputs, int channels, int frames)
{
    std::array<float*, maximumOutputChannels> destinations {};
    for (int index = 0, packed = 0; index < channels; ++index)
        if (auto* output = outputs[index])
        {
            juce::FloatVectorOperations::clear (output, frames);
            for (size_t ch = 0; ch < routes.size(); ++ch)
                if (packedDestinations[static_cast<size_t> (ch)] == packed)
                    destinations[static_cast<size_t> (ch)] = output;
            ++packed;
        }
    for (int offset = 0; offset < frames;)
    {
        const int count = std::min (logicalBuffer.getNumSamples(), frames - offset);
        const auto epoch = logicalSource.monitorVisualiser.beginBlock();
        if (logicalSource.monitorRenderer) logicalSource.headphoneBuffer.clear (0, count);
        logicalSource.getNextAudioBlock ({ &logicalBuffer, 0, count });
        const auto& monitor = logicalSource.monitorRenderer ? logicalSource.headphoneBuffer : logicalBuffer;
        logicalSource.monitorVisualiser.push (monitor, 0, count, epoch);
        for (size_t ch = 0; ch < routes.size(); ++ch)
            if (auto* dest = destinations[ch])
                juce::FloatVectorOperations::copy (dest + offset, monitor.getReadPointer (static_cast<int> (ch)), count);
        offset += count;
    }
}

void AudioEngine::RoutedSourcePlayer::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    LifecycleChange change;
    change.started = true;
    change.sampleRate = device->getCurrentSampleRate();
    change.blockSize = device->getCurrentBufferSizeSamples();
    change.outputLatency = device->getOutputLatencyInSamples();
    change.activeOutputs = device->getActiveOutputChannels();
    submitLifecycle (std::move (change));
}

void AudioEngine::RoutedSourcePlayer::audioDeviceStopped()
{
    LifecycleChange change;
    change.release = ! retainingResources && ! isolated;
    submitLifecycle (std::move (change));
}

void AudioEngine::RoutedSourcePlayer::submitLifecycle (LifecycleChange change)
{
    // JUCE delivers device lifecycle notifications after its active I/O callback exits.
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
    if (willSubmitLifecycle) willSubmitLifecycle (lifecycleProbeContext);
#endif
    {
        const std::lock_guard lock (lifecycleMutex);
        outputSource.renderingStoppedAfterJoin();
        renderingEnabled.store (false, std::memory_order_release);
        change.revision = deviceRevision.fetch_add (1, std::memory_order_acq_rel) + 1;
        if (pendingLifecycle) change.release = change.release || pendingLifecycle->release;
        pendingLifecycle = std::move (change);
    }
    // Native device notifications may hold the device callback lock. Preparing a
    // hosted VST3 there can wait for the message thread while it waits to detach.
    if (juce::MessageManager::getInstance()->isThisTheMessageThread())
    {
        cancelPendingUpdate();
        handleAsyncUpdate();
    }
    else
        triggerAsyncUpdate();
}

void AudioEngine::RoutedSourcePlayer::handleAsyncUpdate()
{
    std::optional<LifecycleChange> change;
    {
        const std::lock_guard lock (lifecycleMutex);
        if (pendingLifecycle && PluginControlScope::isActive())
        {
            // A native control call can dispatch this message while holding its
            // process mutex. Keep the latest device state until that stack exits.
            startTimer (10);
            return;
        }
        change.swap (pendingLifecycle);
    }
    stopTimer();
    if (change)
    {
        const PluginControlScope control;
        applyLifecycle (*change);
    }
}

void AudioEngine::RoutedSourcePlayer::applyLifecycle (const LifecycleChange& change)
{
    if (change.release)
    {
        prepared = false;
        outputSource.releaseResources();
    }
    if (! change.started) return;
    outputLatencySamples = change.outputLatency;
    outputSource.setActiveOutputs (change.activeOutputs);
    if (retainingResources || isolated)
    {
        if (! matchesPreparedOutput (change.sampleRate, change.blockSize)) isolateOutput();
    }
    else if (prepareOutput (change.sampleRate, change.blockSize).isNotEmpty())
        preparationFailurePending.store (true, std::memory_order_release);

    const std::lock_guard lock (lifecycleMutex);
    if (deviceRevision.load (std::memory_order_acquire) == change.revision)
    {
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
        if (beforeLifecycleCommit) beforeLifecycleCommit (lifecycleProbeContext);
#endif
        if (! isolated && prepared) outputSource.renderingStarted();
        renderingEnabled.store (! isolated && prepared, std::memory_order_release);
    }
}

bool AudioEngine::RoutedSourcePlayer::matchesPreparedOutput (double sampleRate, int blockSize) const noexcept
{
    return prepared && std::abs (sampleRate - preparedSampleRate) < 0.01
        && blockSize == preparedBlockSize && outputSource.getLogicalChannelCount() == preparedChannels;
}

juce::String AudioEngine::RoutedSourcePlayer::prepareOutput (double sampleRate, int blockSize, bool force)
{
    if (! std::isfinite (sampleRate) || sampleRate <= 0.0 || blockSize <= 0)
    {
        isolateOutput();
        return "The audio device has no valid sample rate or buffer size.";
    }
    if (! force && matchesPreparedOutput (sampleRate, blockSize))
    {
        isolated = false;
        preparationFailurePending.store (false, std::memory_order_release);
        return {};
    }
    prepared = false;
    try
    {
        outputSource.prepareToPlay (blockSize, sampleRate);
        preparedSampleRate = sampleRate;
        preparedBlockSize = blockSize;
        preparedChannels = outputSource.getLogicalChannelCount();
        prepared = true;
        isolated = false;
        preparationFailurePending.store (false, std::memory_order_release);
        return {};
    }
    catch (...)
    {
        isolateOutput();
        return "The audio chain could not prepare for the device. Outputs are disconnected; restore an audio output device.";
    }
}

void AudioEngine::RoutedSourcePlayer::isolateOutput() noexcept
{
    isolated = true;
    renderingEnabled.store (false, std::memory_order_release);
}

void AudioEngine::RoutedSourcePlayer::resetDeviceState()
{
    stopTimer();
    cancelPendingUpdate();
    {
        const std::lock_guard lock (lifecycleMutex);
        pendingLifecycle.reset();
    }
    // A temporary isolation retains the graph when the backend detaches it.
    if (prepared || isolated) outputSource.releaseResources();
    prepared = false;
    isolated = false;
    renderingEnabled.store (false, std::memory_order_release);
    preparationFailurePending.store (false, std::memory_order_release);
}

void AudioEngine::RoutedSourcePlayer::audioDeviceIOCallbackWithContext (
    const float* const*, int, float* const* outputs, int outputCount, int samples,
    const juce::AudioIODeviceCallbackContext&)
{
    if (renderingEnabled.load (std::memory_order_acquire))
        outputSource.render (outputs, outputCount, samples);
    else
        for (int channel = 0; channel < outputCount; ++channel)
            if (outputs[channel] != nullptr) juce::FloatVectorOperations::clear (outputs[channel], samples);
}

juce::String AudioEngine::setBufferSize (int bufferSize)
{
    if (isSystemPlaybackActive()) return systemProcessingHint;
    if (! initialised)
        return "Audio is not initialised.";
    const auto state = deviceBackend->getCurrentDeviceState();
    if (! state.open) return "No audio output device is active.";
    if (sourcePlayer.isOutputIsolated())
        return "Restore an audio output device or sample rate before changing the buffer size.";
    if (! state.bufferSizes.contains (bufferSize))
        return "The current audio device does not support a "
            + juce::String (bufferSize) + "-sample buffer.";
    if (state.bufferSize == bufferSize) return {};

    const auto previous = deviceBackend->getAudioDeviceSetup();
    auto requested = previous;
    requested.bufferSize = bufferSize;
    stopCalibrationTestSignal();
    ScopedAudioCallbackPause callbackPause (*deviceBackend, sourcePlayer);
    auto error = deviceBackend->setAudioDeviceSetup (requested, true);
    if (error.isEmpty()
        && deviceBackend->getAudioDeviceSetup() == requested
        && deviceBackend->getCurrentDeviceState().bufferSize == bufferSize
        && std::abs (deviceBackend->getCurrentDeviceState().sampleRate - state.sampleRate) < 0.01)
    {
        error = callbackPause.prepareOutput().getErrorMessage();
        if (error.isEmpty()) { resetPlaybackMeasurements(); return {}; }
    }
    auto rollbackError = callbackPause.restoreDevice();
    if (rollbackError.isEmpty()) rollbackError = callbackPause.recoverPreparation();
    return setupFailureMessage (juce::String (bufferSize) + "-sample buffer",
                                error.isNotEmpty()
                                    ? error : "the applied buffer size did not match",
                                rollbackError);
}

bool AudioEngine::isPlaying() const
{
    return isSystemPlaybackActive() ? systemPlayback.isPlaying() : effectProcessingSource.isPlaying();
}

bool AudioEngine::hasReadError() const
{
    return getPlaybackProgress().readError;
}

bool AudioEngine::hasStreamFinished() const
{
    return getPlaybackProgress().finished;
}

double AudioEngine::getCurrentPositionSeconds() const
{
    return getPlaybackProgress().positionSeconds;
}

double AudioEngine::outputLatencySeconds() const
{
    if (isSystemPlaybackActive() || ! sourcePlayer.isRendering()) return 0;
    const auto& source = effectProcessingSource;
    const auto graphDelay = source.areAllBypassed() && ! source.comparison.isEnabled()
                            ? 0 : currentGraphLatency (source.consolePlan.get(), source.effectGraph->getLatencySamples());
    const int monitorDelay = source.monitorRenderer && ! getSpatialSettings().monitorBypassed
                           ? source.monitorRenderer->latencySamples() : 0;
    return (sourcePlayer.outputLatencySamples + graphDelay + monitorDelay) / source.consoleRate;
}

double AudioEngine::getLengthInSeconds() const
{
    return getPlaybackProgress().lengthSeconds;
}

double AudioEngine::getGain() const
{
    return static_cast<double> (outputGain.load (std::memory_order_relaxed));
}

OutputLayout AudioEngine::getOutputLayout() const
{
    return outputLayout;
}

int AudioEngine::getAvailableOutputChannelCount() const
{
    if (isSystemPlaybackActive() || ! deviceBackend) return 0;
    const auto state = deviceBackend->getCurrentDeviceState();
    return state.open ? state.availableOutputChannels : 0;
}

juce::String AudioEngine::getCurrentAudioDeviceName() const
{
    if (isSystemPlaybackActive()) return systemPlaybackDevice.name;
    return deviceBackend ? deviceBackend->getCurrentDeviceState().name
                         : juce::String{};
}

double AudioEngine::getCurrentAudioSampleRate() const
{
    return deviceBackend && ! isSystemPlaybackActive() ? deviceBackend->getCurrentDeviceState().sampleRate : 0.0;
}

int AudioEngine::getCurrentAudioBufferSize() const
{
    return deviceBackend && ! isSystemPlaybackActive() ? deviceBackend->getCurrentDeviceState().bufferSize : 0;
}

std::array<float, maximumOutputChannels> AudioEngine::getOutputPeakLevels() const
{
    std::array<float, maximumOutputChannels> result {};
    for (size_t channel = 0; channel < result.size(); ++channel)
        result[channel] = outputPeakLevels[channel].load (std::memory_order_relaxed);

    return result;
}

OutputMeterReadings AudioEngine::getOutputMeterReadings() const
{
    return outputMeter.getReadings();
}

SourceMonitorReadings AudioEngine::getSourceMonitor() const noexcept
{
    const bool live = isLiveInputSelected();
    if (live && ! liveInput.isActive()) return {};
    auto result = effectProcessingSource.sourceMonitor.readings();
    const auto active = live ? liveInputOutputRevision.load() == deviceConfigurationRevision.load()
                             : effectProcessingSource.isPlaying();
    if (! sourcePlayer.isRendering() || ! active || effectProcessingSource.calibration.isTestSignalActive())
        result.peaks.fill (0.0f);
    return result;
}

void AudioEngine::resetPlaybackMeasurements() noexcept
{
    effectProcessingSource.comparison.reset();
    effectProcessingSource.resetMonitor.store (true);
    resetOutputMeter();
}

void AudioEngine::resetOutputMeter() noexcept
{
    outputMeter.reset();
    // Before the first meter frame the UI reads these peaks by channel index.
    // The same index can belong to a different speaker after a mix change.
    for (auto& level : outputPeakLevels)
        level.store (0.0f, std::memory_order_relaxed);
    effectProcessingSource.clearConsoleMeters();
}

void AudioEngine::EffectProcessingSource::publishPlan (std::unique_ptr<ConsoleGraph> plan)
{
    if (consolePlan) retiredPlans.push_back (std::move (consolePlan));
    consolePlan = std::move (plan);
    publishedPlan.store (consolePlan.get());
    if (renderReaders.load() == 0 && ! retiredPlans.empty())
    {
        // Native editor or plug-in destruction can pump messages and publish another plan.
        auto reclaim = std::exchange (retiredPlans, {});
    }
}

juce::Result AudioEngine::EffectProcessingSource::rebuildConsole (bool transitionTopology)
{
    try
    {
        auto plan = std::make_unique<ConsoleGraph> (consoleState, consoleLayout, consoleRate, consoleBlock,
                                                    stripInserts, effectGraph.get());
        if (preparingOutput && pendingPlan && restartingChains.empty())
        {
            // The device stopped during a console edit. Keep its transition ticket
            // until the new bus and delay history are ready to receive this plan.
            pendingPlan = std::move (plan);
            return juce::Result::ok();
        }
        if (transitionTopology && consolePlan && renderSampleRate > 0.0 && ! preparingOutput && ! replacingGraph)
        {
            pendingPlan = std::move (plan);
            if (! topologySerial)
            {
                if (restartingChains.empty()) lastTransitionSerial = transition.request (reconfigurationMode.load());
                topologySerial = lastTransitionSerial;
            }
            return serviceConsoleEdit();
        }
        pendingPlan.reset();
        topologySerial = 0;
        publishPlan (std::move (plan));
        return juce::Result::ok();
    }
    catch (const std::exception& error) { return juce::Result::fail (error.what()); }
}

juce::Result AudioEngine::EffectProcessingSource::serviceConsoleEdit()
{
    std::erase_if (restartingChains, [this] (EffectGraph* candidate)
    {
        return candidate != effectGraph.get() && std::none_of (stripInserts.begin(), stripInserts.end(),
            [candidate] (const auto& entry) { return entry.second.get() == candidate; });
    });
    if (! pendingPlan || ! restartingChains.empty() || ! transition.isQuiescent (topologySerial)) return juce::Result::ok();
    const auto result = transition.complete (topologySerial, pendingPlan->getLatencySamples(), effectGraph->getPublishedRevision(),
                                             effectGraph->getConfigurationEpoch(), restartSucceeded, restartClearHistory);
    restartSucceeded = true; restartClearHistory = false;
    if (result.wasOk()) publishPlan (std::move (pendingPlan));
    topologySerial = 0;
    pendingPlan.reset();
    return result;
}

EffectGraph* AudioEngine::EffectProcessingSource::chainFor (const ConsoleChannelId& id) const
{
    if (id == "master") return effectGraph.get();
    const auto it = stripInserts.find (id);
    return it == stripInserts.end() ? nullptr : it->second.get();
}

std::shared_ptr<EffectGraph> AudioEngine::EffectProcessingSource::ownStripGraph (std::unique_ptr<EffectGraph> graph)
{
    return { graph.release(), [this] (EffectGraph* retired) { retireGraph (std::unique_ptr<EffectGraph> (retired)); } };
}

juce::Result AudioEngine::setConsoleState (const ConsoleState& state)
{
    const auto valid = validateConsoleState (state, outputLayout);
    if (valid.failed()) return valid;
    auto& source = effectProcessingSource;
    const auto oldLayout = source.consoleLayout;
    auto previous = std::exchange (source.consoleState, state);
    source.consoleLayout = outputLayout;
    auto previousInserts = source.stripInserts;
    bool changed = false;
    std::vector<std::pair<EffectGraph*, juce::AudioChannelSet>> modified;
    auto result = juce::Result::ok();
    for (auto it = source.stripInserts.begin(); it != source.stripInserts.end();)
    {
        const auto* strip = state.findChannel (it->first);
        if (! strip || (strip->kind == ConsoleChannelKind::speaker
                        && toAudioChannelSet (outputLayout).getChannelIndexForType (strip->speaker) < 0))
        {
            // A joined layout prepare has already left dormant speakers out of its render plan.
            changed |= ! strip || oldLayout != outputLayout;
            it = source.stripInserts.erase (it);
            continue;
        }
        const auto* old = previous.findChannel (it->first);
        if (old && stripLayout (*old, oldLayout) != stripLayout (*strip, outputLayout))
        {
            juce::String error;
            if (! it->second->setChannelLayout (stripLayout (*strip, outputLayout), error))
            {
                result = juce::Result::fail (error);
                break;
            }
            modified.emplace_back (it->second.get(), stripLayout (*old, oldLayout));
            changed = true;
        }
        ++it;
    }
    auto* targetPlan = source.pendingPlan ? source.pendingPlan.get() : source.consolePlan.get();
    if (result.wasOk() && (changed || oldLayout != outputLayout || ! targetPlan || ! targetPlan->updateParameters (state)))
        result = source.rebuildConsole (initialised && oldLayout == outputLayout);
    if (result.failed())
    {
        source.consoleState = std::move (previous);
        source.consoleLayout = oldLayout;
        source.stripInserts.swap (previousInserts);
        for (auto& [graph, layout] : modified)
        {
            juce::String error;
            graph->setChannelLayout (layout, error);
        }
        return result;
    }
    // A previous render plan can still hold a removed strip during the transition.
    for (auto& [id, chain] : previousInserts)
        if (! source.stripInserts.contains (id)) chain->setStateTracking (false);
    for (auto& mix : outputChannelMix)
        if (const auto* c = state.findChannel (consoleSpeakerId (mix.channel)))
        {
            const auto previousDb = mix.gain <= 0 ? -60.0f : juce::Decibels::gainToDecibels (mix.gain, -1000.0f);
            if (! juce::exactlyEqual (previousDb, c->faderDb))
                mix.gain = juce::exactlyEqual (c->faderDb, -60.0f) ? 0.0f : std::pow (10.0f, c->faderDb / 20.0f);
            mix.muted = c->muted;
            mix.solo = c->solo;
        }
    return result;
}

bool AudioEngine::addChannelEffectPlugin (const ConsoleChannelId& id, int slot, std::unique_ptr<juce::AudioPluginInstance> plugin,
                                           juce::String& error, EffectScope scope)
{
    if (auto* graph = effectProcessingSource.chainFor (id))
    {
        if (graph->addProcessor (slot, std::move (plugin), error, std::move (scope))) return true;
        if (id != "master") error += " Choose a plug-in supporting this channel width, or use a compatible bus.";
        return false;
    }
    std::vector<PreparedEffect> effects;
    effects.push_back ({ slot, std::move (plugin), std::move (scope), false, id });
    error = replaceChannelEffectPlugins (id, std::move (effects));
    return error.isEmpty();
}

juce::String AudioEngine::replaceChannelEffectPlugins (const ConsoleChannelId& id, std::vector<PreparedEffect> effects)
{
    if (id == "master") return replaceEffectPlugins (std::move (effects));
    auto& source = effectProcessingSource;
    const auto* strip = source.consoleState.findChannel (id);
    if (! strip || (strip->kind == ConsoleChannelKind::speaker
                   && toAudioChannelSet (outputLayout).getChannelIndexForType (strip->speaker) < 0))
        return "Choose an active console channel.";
    const auto layout = stripLayout (*strip, outputLayout);
    juce::String error;
    auto candidate = prepareEffectGraph (std::move (effects), layout, source.consoleRate, source.consoleBlock, error);
    if (! candidate) return error + " Choose a plug-in supporting " + layout.getDescription() + " or a compatible bus.";
    auto graph = source.ownStripGraph (std::move (candidate));
    auto old = source.stripInserts;
    source.stripInserts[id] = graph;
    if (const auto result = source.rebuildConsole (initialised); result.failed())
    {
        source.stripInserts.swap (old);
        return result.getErrorMessage();
    }
    if (auto it = old.find (id); it != old.end()) it->second->setStateTracking (false);
    source.bindGraph (*graph);
    graph->resumeReconfiguration();
    return {};
}

bool AudioEngine::replaceChannelEffectPlugin (const ConsoleChannelId& id, int slot,
                                             std::unique_ptr<juce::AudioPluginInstance> plugin, juce::String& error)
{
    if (auto* graph = effectProcessingSource.chainFor (id))
        return graph->replaceProcessor (slot, std::move (plugin), error);
    error = "The insert channel is no longer active.";
    return false;
}

bool AudioEngine::removeChannelEffectPlugin (const ConsoleChannelId& id, int slot)
{
    auto* graph = effectProcessingSource.chainFor (id);
    return graph && graph->removeProcessor (slot);
}

bool AudioEngine::setChannelEffectBypassed (const ConsoleChannelId& id, int slot, bool bypassed)
{
    auto* graph = effectProcessingSource.chainFor (id);
    return graph && graph->setBypassed (slot, bypassed);
}
bool AudioEngine::setChannelEffectOrder (const ConsoleChannelId& id, const std::vector<int>& order)
{
    auto* graph = effectProcessingSource.chainFor (id);
    return graph && graph->setProcessorOrder (order);
}
bool AudioEngine::setChannelEffectScope (const ConsoleChannelId& id, int slot, const EffectScope& scope, juce::String& error)
{
    auto* graph = effectProcessingSource.chainFor (id);
    return graph && graph->setProcessorScope (slot, scope, error);
}
juce::AudioPluginInstance* AudioEngine::getChannelEffectPlugin (const ConsoleChannelId& id, int slot) const
{
    auto* graph = effectProcessingSource.chainFor (id);
    return graph ? dynamic_cast<juce::AudioPluginInstance*> (graph->getProcessor (slot)) : nullptr;
}
juce::AudioProcessorGraph::Node::Ptr AudioEngine::getChannelEffectNode (const ConsoleChannelId& id, int slot) const
{
    auto* graph = effectProcessingSource.chainFor (id);
    return graph ? graph->getProcessorNode (slot) : nullptr;
}
juce::AudioProcessorGraph::Node::Ptr AudioEngine::getCapturedChannelEffectNode (const ConsoleChannelId& id, int slot) const
{
    const auto& captures = effectProcessingSource.captures;
    jassert (! captures.empty());
    for (const auto& [channel, graph] : captures.back())
        if (channel == id) return graph->getProcessorNode (slot);
    return {};
}

ConsoleMeterReading AudioEngine::getConsoleMeter (const ConsoleChannelId& id) const
{
    const auto* graph = effectProcessingSource.consolePlan.get();
    return graph ? graph->getMeter (id) : ConsoleMeterReading {};
}
void AudioEngine::clearConsoleMeter (const ConsoleChannelId& id)
{
    if (auto* graph = effectProcessingSource.consolePlan.get()) graph->clearMeter (id);
}

bool AudioEngine::addEffectPlugin (int slotId,
                                   std::unique_ptr<juce::AudioPluginInstance> plugin,
                                   juce::String& errorMessage,
                                   EffectScope scope)
{
    return effectProcessingSource.addPlugin (slotId, std::move (plugin), errorMessage, std::move (scope));
}

bool AudioEngine::removeEffectPlugin (int slotId)
{
    return effectProcessingSource.removePlugin (slotId);
}

bool AudioEngine::clearEffectPlugins()
{
    if (! effectProcessingSource.clearPlugins()) return false;
    for (auto& [id, chain] : effectProcessingSource.stripInserts)
        if (! chain->clearProcessors()) return false;
    return true;
}

bool AudioEngine::moveEffectPlugin (int fromIndex, int toIndex)
{
    return effectProcessingSource.movePlugin (fromIndex, toIndex);
}

bool AudioEngine::setEffectPluginOrder (const std::vector<int>& orderedSlotIds)
{
    return effectProcessingSource.setPluginOrder (orderedSlotIds);
}

bool AudioEngine::setEffectBypassed (int slotId, bool shouldBypass)
{
    return effectProcessingSource.setBypassed (slotId, shouldBypass);
}

void AudioEngine::setAllEffectsBypassed (bool value) noexcept
{
    effectProcessingSource.setAllBypassed (value);
}

bool AudioEngine::areAllEffectsBypassed() const noexcept
{
    return effectProcessingSource.areAllBypassed();
}

bool AudioEngine::clearEffectTails (juce::String& errorMessage)
{
    if (! effectProcessingSource.clearTails (errorMessage)) return false;
    for (const auto& [id, graph] : effectProcessingSource.stripInserts)
        if (! graph->clearTails (errorMessage)) return false;
    resetPlaybackMeasurements();
    return true;
}

bool AudioEngine::setEffectScope (int slotId, const EffectScope& scope, juce::String& errorMessage)
{
    return effectProcessingSource.setScope (slotId, scope, errorMessage);
}

int AudioEngine::getEffectPluginCount() const
{
    return effectProcessingSource.getPluginCount();
}

juce::AudioPluginInstance* AudioEngine::getEffectPlugin (int slotId) const
{
    return effectProcessingSource.getPlugin (slotId);
}

PluginReconfigurationMode AudioEngine::getPluginReconfigurationMode() const noexcept
{
    return effectProcessingSource.reconfigurationMode.load (std::memory_order_relaxed);
}

void AudioEngine::setPluginReconfigurationMode (PluginReconfigurationMode mode) noexcept
{
    effectProcessingSource.reconfigurationMode.store (mode, std::memory_order_relaxed);
}

bool AudioEngine::beginEffectStateCapture (int timeoutMilliseconds)
{
    return effectProcessingSource.beginStateCapture (timeoutMilliseconds);
}

juce::AudioProcessorGraph::Node::Ptr AudioEngine::getCapturedEffectNode (int slotId) const
{
    return effectProcessingSource.getCapturedNode (slotId);
}

void AudioEngine::endEffectStateCapture() noexcept
{
    effectProcessingSource.endStateCapture();
}

AudioEngine::EffectProcessingSource::EffectProcessingSource (
    GaplessAudioSource& playbackToUse,
    LiveAudioInput& liveInputToUse, std::atomic<InputRoute>& inputRouteToUse,
    std::atomic<uint64_t>& liveOutputRevisionToUse, std::atomic<uint64_t>& deviceRevisionToUse,
    std::array<std::atomic<float>, maximumOutputChannels>& outputPeakLevelsToUse,
    std::atomic<float>& outputGainToUse,
    OutputMeter& outputMeterToUse, AudioVisualiser& visualiserToUse)
    : playback (playbackToUse),
      liveInput (liveInputToUse), inputRoute (inputRouteToUse),
      liveOutputRevision (liveOutputRevisionToUse), deviceRevision (deviceRevisionToUse),
      outputPeakLevels (outputPeakLevelsToUse),
      outputGain (outputGainToUse),
      outputMeter (outputMeterToUse), visualiser (visualiserToUse)
{
    smoothedGain.setCurrentAndTargetValue (outputGain.load (std::memory_order_relaxed));
    playback.setInputTap (&sourceMonitor);
    liveInput.setInputTap (&sourceMonitor);
    bindGraph (*effectGraph);
}

AudioEngine::EffectProcessingSource::~EffectProcessingSource()
{
    playback.setInputTap (nullptr);
    liveInput.setInputTap (nullptr);
    publishedPlan.store (nullptr);
    retiredPlans.clear();
    consolePlan.reset();
    pendingPlan.reset();
    stripInserts.clear();
}

void AudioEngine::EffectProcessingSource::retireGraph (std::unique_ptr<EffectGraph> graph)
{
    if (graph != nullptr && ! graph->retireRestartHandlers())
        retiringGraphs.push_back (std::move (graph));
}

void AudioEngine::EffectProcessingSource::collectRetiringGraphs()
{
    if (collectingRetiringGraphs || retiringGraphs.empty()) return;
    const PluginControlScope control;
    const juce::ScopedValueSetter<bool> collecting (collectingRetiringGraphs, true);
    for (;;)
    {
        const auto found = std::find_if (retiringGraphs.begin(), retiringGraphs.end(),
                                        [] (const auto& graph) { return graph->retireRestartHandlers(); });
        if (found == retiringGraphs.end()) return;
        auto graph = std::move (*found);
        retiringGraphs.erase (found);
        graph.reset();
    }
}

EffectGraph::ReconfigurationCallbacks AudioEngine::EffectProcessingSource::callbacksFor (EffectGraph* boundGraph)
{
    const auto current = [this, boundGraph]
    {
        return ! replacingGraph && (effectGraph.get() == boundGraph || std::any_of (stripInserts.begin(), stripInserts.end(),
            [boundGraph] (const auto& entry) { return entry.second.get() == boundGraph; }));
    };
    const auto refresh = [this, boundGraph] (int reportedLatency, int& total, bool atQuiescence)
    {
        // The master is the final serial stage. Its latency cannot change branch alignment.
        if (boundGraph != effectGraph.get())
        {
            if (const auto result = rebuildConsole (! atQuiescence); result.failed()) return result;
        }
        auto* target = pendingPlan ? pendingPlan.get() : consolePlan.get();
        total = currentGraphLatency (target, boundGraph == effectGraph.get() ? reportedLatency
                                                                            : effectGraph->getLatencySamples());
        return juce::Result::ok();
    };
    return {
        [this, current, boundGraph]() -> uint64_t
        {
            if (! current()) return 0;
            if (restartingChains.empty() && ! pendingPlan)
            {
                if (lastTransitionSerial == 0 || transition.isFinished (lastTransitionSerial))
                    latchedMode = reconfigurationMode.load();
                lastTransitionSerial = transition.request (latchedMode);
                restartSucceeded = true;
                restartClearHistory = false;
            }
            restartingChains.insert (boundGraph);
            return lastTransitionSerial;
        },
        [this, current] (uint64_t serial) { return current() && transition.isQuiescent (serial); },
        [this, current] (uint64_t serial)
        { return current() && (transition.isFinished (serial) || (serial != 0 && serial < lastTransitionSerial)); },
        [this, current, refresh, boundGraph] (uint64_t serial, int latency, uint64_t revision, uint64_t epoch, bool success, bool clearHistory)
        {
            if (! current() || serial != lastTransitionSerial) return juce::Result::ok();
            restartSucceeded &= success;
            restartClearHistory |= clearHistory;
            restartingChains.erase (boundGraph);
            if (! restartingChains.empty()) return juce::Result::ok();
            // All affected plug-ins have adopted their layouts before calculating new edge delays.
            int total = 0;
            juce::Result result = juce::Result::ok();
            if (pendingPlan || ! stripInserts.empty())
            {
                result = rebuildConsole();
                total = consolePlan ? consolePlan->getLatencySamples() : 0;
            }
            else result = refresh (latency, total, true);
            const auto completed = transition.complete (serial, total,
                boundGraph == effectGraph.get() ? revision : effectGraph->getPublishedRevision(),
                boundGraph == effectGraph.get() ? epoch : effectGraph->getConfigurationEpoch(),
                restartSucceeded && result.wasOk(), restartClearHistory);
            restartSucceeded = true; restartClearHistory = false;
            return result.failed() ? result : completed;
        },
        [this, current, refresh, boundGraph] (int latency, uint64_t revision, uint64_t epoch, bool clearHistory)
        {
            if (! current() || preparingOutput) return juce::Result::ok();
            int total = 0;
            if (auto result = refresh (latency, total, false); result.failed()) return result;
            return transition.configureGraph (total, boundGraph == effectGraph.get() ? revision : effectGraph->getPublishedRevision(),
                boundGraph == effectGraph.get() ? epoch : effectGraph->getConfigurationEpoch(), clearHistory);
        },
        [this, current]
        {
            if (! current()) return juce::Result::ok();
            if (renderReaders.load() == 0 && ! retiredPlans.empty())
            {
                auto reclaim = std::exchange (retiredPlans, {});
            }
            collectRetiringGraphs();
            if (const auto result = serviceConsoleEdit(); result.failed()) return result;
            return current() ? transition.service() : juce::Result::ok();
        }
    };
}

void AudioEngine::EffectProcessingSource::bindGraph (EffectGraph& graph)
{
    graph.setStateTracking (true);
    graph.setReconfigurationCallbacks (callbacksFor (&graph));
}

void AudioEngine::EffectProcessingSource::prepareToPlay (int samplesPerBlockExpected, double sampleRate)
{
    const juce::ScopedValueSetter<bool> preparing (preparingOutput, true);
    calibration.stopTestSignal();
    const auto reuse = stagedOutput.has_value();
    if (reuse && (stagedOutput->graph != effectGraph.get()
        || stagedOutput->epoch != effectGraph->getConfigurationEpoch()
        || std::abs (stagedOutput->sampleRate - sampleRate) >= 0.01
        || stagedOutput->channels != channelLayout.size() || stagedOutput->blockSize != samplesPerBlockExpected
        || stagedOutput->latency != effectGraph->getLatencySamples()))
        throw std::runtime_error ("The staged effect graph no longer matches the output format.");
    if (! reuse) effectGraph->prepareToPlay (sampleRate, samplesPerBlockExpected, channelLayout);
    consoleBlock = samplesPerBlockExpected;
    consoleRate = sampleRate;
    if (toAudioChannelSet (consoleLayout) != channelLayout)
        for (const auto& entry : outputLayouts())
            if (entry.channels == channelLayout && entry.layout != OutputLayout::dualMono) { consoleLayout = entry.layout; break; }
    ensureConsoleSpeakersForLayout (consoleState, consoleLayout);
    for (const auto& [id, graph] : stripInserts)
        if (const auto* strip = consoleState.findChannel (id); strip &&
            (strip->kind != ConsoleChannelKind::speaker || channelLayout.getChannelIndexForType (strip->speaker) >= 0))
        {
            const auto layout = stripLayout (*strip, consoleLayout);
            juce::String error;
            if (! graph->setChannelLayout (layout, error)) throw std::runtime_error (error.toStdString());
            if (! reuse) graph->prepareToPlay (sampleRate, samplesPerBlockExpected, layout);
        }
    if (const auto ready = rebuildConsole(); ready.failed()) throw std::runtime_error (ready.getErrorMessage().toStdString());
    rawDry.setSize (channelLayout.size(), samplesPerBlockExpected);
    monitorStereo.setSize (2, samplesPerBlockExpected);
    dryBuffer.setSize (maximumOutputChannels, samplesPerBlockExpected);
    dimGain.reset (sampleRate, 0.02); dimGain.setCurrentAndTargetValue (monitorDim.load() ? 0.1f : 1.0f);
    monoAmount.reset (sampleRate, 0.02); monoAmount.setCurrentAndTargetValue (monitorMono.load() ? 1.0f : 0.0f);
    uncompensatedDry.reset (sampleRate, 0.02);
    uncompensatedDry.setCurrentAndTargetValue (areAllBypassed() && ! comparison.isEnabled() ? 1.0f : 0.0f);
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
    if (hostOutputPreparation) hostOutputPreparation (hostOutputPreparationContext);
#endif
    if (! reuse)
    {
        const auto& preparedPlan = pendingPlan ? pendingPlan : consolePlan;
        const auto history = transition.prepare (sampleRate, channelLayout.size(), preparedPlan->getLatencySamples(),
                                                 effectGraph->getPublishedRevision(), effectGraph->getConfigurationEpoch());
        if (history.failed()) throw std::runtime_error (history.getErrorMessage().toStdString());
        if (const auto edit = serviceConsoleEdit(); edit.failed())
            throw std::runtime_error (edit.getErrorMessage().toStdString());
    }
    effectWetMix.reset (sampleRate, 0.02);
    effectWetMix.setCurrentAndTargetValue (areAllBypassed() ? 0.0f : 1.0f);
    dualMonoMix.reset (sampleRate, 0.02);
    dualMonoMix.setCurrentAndTargetValue (
        channelLayout.size() == 2 && dualMono.load (std::memory_order_relaxed) ? 1.0f : 0.0f);
    outputMeter.prepare (sampleRate, channelLayout);
    visualiser.prepare (sampleRate, channelLayout);
    headphoneBuffer.setSize (2, samplesPerBlockExpected);
    std::unique_ptr<MonitorRenderer> monitor;
    if (isPostMonitor (monitorMode))
    {
        monitor = std::make_unique<MonitorRenderer>();
        if (auto result = monitor->prepare (monitorMode, channelLayout, sampleRate, samplesPerBlockExpected); result.failed())
            throw std::runtime_error (result.getErrorMessage().toStdString());
    }
    installMonitor (monitorMode, std::move (monitor), sampleRate);
    sourceMonitor.prepare (sampleRate);
    comparison.prepare (sampleRate, channelLayout);
    dryMatchGain.reset (sampleRate, 0.02); wetMatchGain.reset (sampleRate, 0.02);
    dryMatchGain.setCurrentAndTargetValue (1.0f); wetMatchGain.setCurrentAndTargetValue (1.0f);
    smoothedGain.reset (sampleRate, 0.02);
    smoothedGain.setCurrentAndTargetValue (outputGain.load (std::memory_order_relaxed));
    // Source preparation publishes replacement PCM, so commit it only after
    // the output processors have prepared successfully.
    liveInput.setOutputLayout (channelLayout);
    liveInput.prepareToPlay (samplesPerBlockExpected, sampleRate);
    renderSampleRate = sampleRate;
    playback.prepareToPlay (samplesPerBlockExpected, sampleRate);
}

void AudioEngine::EffectProcessingSource::releaseResources()
{
    const PluginControlScope control;
    calibration.stopTestSignal();
    for (auto& [id, graph] : stripInserts) graph->releaseResources();
    effectGraph->releaseResources();
    stagedOutput.reset();
    liveInput.releaseResources();
    playback.releaseResources();
    comparison.release();
    outputMeter.release();
    clearConsoleMeters();
    visualiser.release();
    monitorVisualiser.release();
    monitorRenderer.reset();
    sourceMonitor.prepare (0);
    for (auto& level : outputPeakLevels)
        level.store (0.0f, std::memory_order_relaxed);
}

void AudioEngine::EffectProcessingSource::getNextAudioBlock (const juce::AudioSourceChannelInfo& bufferToFill)
{
    const auto graphPermitted = transition.beginBlock();
    struct BlockCompletion
    {
        PluginReconfigurationTransition& transition;
        int frames;
        EffectGraph::RenderResult wet;
        bool programmeSilent = false;
        ~BlockCompletion()
        {
            transition.endBlock (frames, wet.processed, wet.sequenceRevision, wet.wetEpoch, programmeSilent);
        }
    } completion { transition, juce::jmax (0, bufferToFill.numSamples), {}, false };
    const auto meterEpoch = outputMeter.beginBlock();
    const auto visualiserEpoch = visualiser.beginBlock();
    const auto comparisonBlock = comparison.beginBlock();
    bool blockPlaying = false;
    int trackStart = -1;
    bufferToFill.clearActiveBufferRegion();
    // Calibration can audition the output directly; live sources and plug-in tails await route approval.
    const auto liveRoutePending = inputRoute.load() != InputRoute::library && liveOutputRevision.load() != deviceRevision.load();
    completion.programmeSilent = liveRoutePending;
    if (liveRoutePending && ! calibration.isTestSignalActive()) return;
    if (! liveRoutePending && ! calibration.isTestSignalActive() && ! playbackEditRequested.load())
    {
        activeTransportCallbacks.fetch_add (1);
        if (! playbackEditRequested.load())
        {
            sourceMonitor.beginBlock();
            const auto route = inputRoute.load (std::memory_order_relaxed);
            if (route != InputRoute::library)
            {
                lastTransportPositionSeconds = livePositionSeconds.load (std::memory_order_relaxed);
                blockPlaying = liveInput.isActive();
                if (! blockPlaying) sourceMonitor.clear();
                liveInput.getNextAudioBlock (bufferToFill);
                if (blockPlaying && renderSampleRate > 0.0)
                {
                    // Capture has already tapped the resampled inputs. Move the source before strips and Master.
                    if (route == InputRoute::systemAudio)
                        playback.renderSystemAudio (bufferToFill, lastTransportPositionSeconds);
                    livePositionSeconds.store (lastTransportPositionSeconds + bufferToFill.numSamples / renderSampleRate,
                                               std::memory_order_relaxed);
                }
            }
            else
            {
                lastTransportPositionSeconds = playback.progress().positionSeconds;
                blockPlaying = renderPlayback (bufferToFill);
                if (blockPlaying)
                {
                    lastTransportPositionSeconds = playback.getLastBlockStartPositionSeconds();
                    trackStart = playback.getLastBlockTrackStart();
                }
            }
            sourceMonitor.endBlock();
        }
        activeTransportCallbacks.fetch_sub (1);
    }


    if (bufferToFill.buffer == nullptr || bufferToFill.numSamples <= 0)
    {
        completion.frames = 0;
        return;
    }

    std::array<float*, 64> channelPointers {};
    const auto channelCount = juce::jmin (bufferToFill.buffer->getNumChannels(),
                                         static_cast<int> (channelPointers.size()));

    for (int channel = 0; channel < channelCount; ++channel)
        channelPointers[static_cast<size_t> (channel)] = bufferToFill.buffer->getWritePointer (channel,
                                                                                              bufferToFill.startSample);

    juce::AudioBuffer<float> processBuffer (channelPointers.data(),
                                            channelCount,
                                            bufferToFill.numSamples);
    if (! liveRoutePending)
    {
        renderReaders.fetch_add (1);
        struct ReadScope { std::atomic<int>& readers; ~ReadScope() { readers.fetch_sub (1); } } read { renderReaders };
        auto* plan = publishedPlan.load();
        jassert (plan != nullptr);
        if (trackStart >= 0 || (consoleWasPlaying && ! blockPlaying)) plan->clearMeters();
        consoleWasPlaying = blockPlaying;
        const auto meterStart = std::max (0, trackStart);
        const auto bypass = areAllBypassed();
        const auto compare = comparison.isEnabled();
        // Keep the inaudible inserted branch clocked so tails and PDC history follow the transport.
        const auto runWet = graphPermitted;
        const auto position = vuTap.load (std::memory_order_relaxed);
        const auto stripMeters = [&] (bool audible)
        {
            if (! audible || meterEpoch != outputMeter.beginBlock()) return ConsoleGraph::Metering::disabled;
            return stripVuEnabled.load (std::memory_order_relaxed) ? ConsoleGraph::Metering::stripsWithVu
                                                                  : ConsoleGraph::Metering::strips;
        };
        juce::AudioBuffer<float> raw (rawDry.getArrayOfWritePointers(), channelCount, bufferToFill.numSamples);
        plan->render (processBuffer, raw, true, lastTransportPositionSeconds, blockPlaying, 0,
                      stripMeters (! runWet || bypass), meterStart, position);
        transition.pushDry (raw, dryBuffer);
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
        if (afterDryReference) afterDryReference (afterDryContext);
#endif
        if (runWet)
            completion.wet = plan->render (processBuffer, processBuffer, false, lastTransportPositionSeconds,
                                           blockPlaying, transition.requiredRevision(),
                                           stripMeters (! bypass), meterStart, position);
        uncompensatedDry.setTargetValue (bypass && ! compare && ! transition.isTransitioning()
            && effectWetMix.getCurrentValue() == 0.0f ? 1.0f : 0.0f);
        effectWetMix.setTargetValue (bypass || uncompensatedDry.getCurrentValue() > 0.0f ? 0.0f : 1.0f);
        dualMonoMix.setTargetValue (channelCount == 2 && dualMono.load (std::memory_order_relaxed) ? 1.0f : 0.0f);
        // One dual-mono coefficient is shared by the paired programme signals.
        for (int sample = 0; sample < bufferToFill.numSamples; ++sample)
        {
            const auto amount = dualMonoMix.getNextValue();
            if (channelCount == 2 && amount != 0.0f)
            {
                const auto fold = [sample, amount] (juce::AudioBuffer<float>& buffer)
                {
                    const auto left = buffer.getSample (0, sample), right = buffer.getSample (1, sample);
                    const auto mid = 0.5f * left + 0.5f * right;
                    buffer.setSample (0, sample, left + amount * (mid - left));
                    buffer.setSample (1, sample, right + amount * (mid - right));
                };
                fold (processBuffer);
                fold (dryBuffer);
                fold (raw);
            }
        }
        if (compare && completion.wet.processed && ! transition.isTransitioning() && isPlaying()
            && ! calibration.isTestSignalActive() && ! playbackEditRequested.load (std::memory_order_relaxed))
            comparison.push (dryBuffer, processBuffer, bufferToFill.numSamples, comparisonBlock);
        dryMatchGain.setTargetValue (comparison.dryGain());
        wetMatchGain.setTargetValue (comparison.wetGain());
        for (int sample = 0; sample < bufferToFill.numSamples; ++sample)
        {
            const auto wet = effectWetMix.getNextValue();
            const auto immediate = uncompensatedDry.getNextValue();
            const auto dryGain = dryMatchGain.getNextValue(), wetGain = wetMatchGain.getNextValue();
            for (int channel = 0; channel < channelCount; ++channel)
            {
                const auto aligned = dryBuffer.getSample (channel, sample);
                const auto dry = dryGain * (aligned + immediate * (raw.getSample (channel, sample) - aligned));
                const auto mixed = ! completion.wet.processed || wet == 0.0f ? dry
                    : wet == 1.0f ? wetGain * processBuffer.getSample (channel, sample)
                    : wet * wetGain * processBuffer.getSample (channel, sample) + (1.0f - wet) * dry;
                dryBuffer.setSample (channel, sample, dry);
                processBuffer.setSample (channel, sample, mixed);
            }
        }
        transition.mix (processBuffer, dryBuffer);
        if (meterEpoch == outputMeter.beginBlock()) plan->measureMaster (processBuffer, meterStart);
    }

    outputMeter.push (processBuffer, 0, bufferToFill.numSamples, meterEpoch);
    visualiser.push (processBuffer, 0, bufferToFill.numSamples, visualiserEpoch);

    const int frames = bufferToFill.numSamples;
    if (monitorMode != MonitorMode::speakers && resetMonitor.exchange (false))
    {
        if (monitorRenderer) monitorRenderer->reset();
        calibration.prepareHeadphones (renderSampleRate);
    }
    if (monitorRenderer)
    {
        if (! monitorMuted && ! monitorRenderer->process (processBuffer, headphoneBuffer, frames,
                                        playback.monitorSettingsForAudio(), playback.headTracking().read()))
        {
            monitorMuted = true;
            monitorFailed.store (true);
        }
        if (monitorMuted) headphoneBuffer.clear (0, frames);
    }
    auto& listening = monitorRenderer ? headphoneBuffer : processBuffer;
    const int monitorChannels = listening.getNumChannels();
    dimGain.setTargetValue (monitorDim.load() ? 0.1f : 1.0f);
    monoAmount.setTargetValue (monitorMono.load() && monitorChannels >= 2 ? 1.0f : 0.0f);
    smoothedGain.setTargetValue (outputGain.load (std::memory_order_relaxed));
    if (monoAmount.getTargetValue() > 0.0f || monoAmount.isSmoothing())
        ChannelRouter::route (listening, monitorRenderer ? stereoMonitorLayout : channelLayout, monitorStereo, stereoMonitorLayout, 0, frames);
    for (int i = 0; i < frames; ++i)
    {
        const auto mono = monoAmount.getNextValue();
        const auto mid = monitorChannels >= 2 && mono > 0.0f
            ? (monitorStereo.getSample (0, i) + monitorStereo.getSample (1, i)) * 0.5f : 0.0f;
        const auto gain = dimGain.getNextValue() * smoothedGain.getNextValue();
        for (int ch = 0; ch < monitorChannels; ++ch)
        {
            const auto programme = listening.getSample (ch, i);
            const auto folded = ch < 2 ? mid : 0.0f;
            listening.setSample (ch, i, (programme + mono * (folded - programme)) * gain);
        }
    }
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
    if (beforeCalibration) beforeCalibration (beforeCalibrationContext);
#endif
    if (monitorMode == MonitorMode::speakers)
    {
        const auto renderedTestSignal = calibration.renderTestSignal (processBuffer);
        if (liveRoutePending && ! renderedTestSignal) return;
        calibration.process (processBuffer);
    }
    else if (! monitorMuted)
        calibration.processHeadphones (listening, frames);
    for (size_t i = 0; i < monitorPeaks.size(); ++i)
    {
        const auto peak = i < static_cast<size_t> (monitorChannels) ? listening.getMagnitude (static_cast<int> (i), 0, frames) : 0.f;
        monitorPeaks[i].store (std::max (peak, monitorPeaks[i].load (std::memory_order_relaxed) * .88f), std::memory_order_relaxed);
    }

    for (size_t channel = 0; channel < outputPeakLevels.size(); ++channel)
    {
        const auto previous = outputPeakLevels[channel].load (std::memory_order_relaxed);
        const auto current = channel < static_cast<size_t> (channelCount)
                                 ? processBuffer.getMagnitude (static_cast<int> (channel), 0,
                                                               bufferToFill.numSamples)
                                 : 0.0f;
        outputPeakLevels[channel].store (juce::jmax (current, previous * 0.88f),
                                         std::memory_order_relaxed);
    }
}

bool AudioEngine::EffectProcessingSource::isPlaying() const noexcept
{
    return (transportCommand.load() & modeMask) == playing;
}

void AudioEngine::EffectProcessingSource::startPlayback() noexcept
{
    const auto old = transportCommand.load();
    if ((old & modeMask) != playing)
        transportCommand.store (((old & ~modeMask) + 4) | playing);
}

void AudioEngine::EffectProcessingSource::stopPlayback (bool waitForFade)
{
    auto current = transportCommand.load();
    if ((current & modeMask) != playing) return;
    const auto request = ((current & ~modeMask) + 4) | fading;
    if (! transportCommand.compare_exchange_strong (current, request)) return;
    // Only the control thread waits. An inactive device may never acknowledge this block.
    if (waitForFade && playbackEditDepth == 0)
        for (int n = 0; n < 500 && transportCommand.load() == request; ++n)
            juce::Thread::sleep (2);
}

void AudioEngine::EffectProcessingSource::discardPendingFade() noexcept
{
    auto current = transportCommand.load();
    if ((current & modeMask) == fading)
        transportCommand.compare_exchange_strong (current, (current & ~modeMask) | stopped);
}

bool AudioEngine::EffectProcessingSource::renderPlayback (const juce::AudioSourceChannelInfo& block)
{
    const auto initial = transportCommand.load();
    if ((initial & modeMask) == stopped)
    {
        block.clearActiveBufferRegion();
        return false;
    }
    playback.getNextAudioBlock (block);
    auto command = transportCommand.load();
    if ((command & modeMask) == fading)
    {
        const auto length = std::min (256, block.numSamples);
        for (int c = 0; c < block.buffer->getNumChannels(); ++c)
            block.buffer->applyGainRamp (c, block.startSample, length, 1.0f, 0.0f);
        block.buffer->clear (block.startSample + length, block.numSamples - length);
        transportCommand.compare_exchange_strong (command, (command & ~modeMask) | stopped);
    }
    else if (command == initial && (! playback.isLoaded() || playback.progress().finished))
        transportCommand.compare_exchange_strong (command, (command & ~modeMask) | stopped);
    return (initial & modeMask) == playing;
}

void AudioEngine::EffectProcessingSource::beginPlaybackEdit()
{
    if (playbackEditDepth++ > 0) return;
    playbackEditRequested.store (true);
    // The second callback-side check closes the race with entering this gate.
    // Only source consumption is awaited; plug-ins continue processing normally.
    while (activeTransportCallbacks.load() != 0)
        juce::Thread::sleep (1);
}

void AudioEngine::EffectProcessingSource::endPlaybackEdit()
{
    jassert (playbackEditDepth > 0);
    if (--playbackEditDepth == 0)
        playbackEditRequested.store (false);
}

bool AudioEngine::EffectProcessingSource::addPlugin (int slotId,
                                                     std::unique_ptr<juce::AudioPluginInstance> plugin,
                                                     juce::String& errorMessage,
                                                     EffectScope scope)
{
    return effectGraph->addProcessor (slotId, std::move (plugin), errorMessage, std::move (scope));
}

bool AudioEngine::EffectProcessingSource::removePlugin (int slotId)
{
    return effectGraph->removeProcessor (slotId);
}

bool AudioEngine::EffectProcessingSource::clearPlugins()
{
    return effectGraph->clearProcessors();
}

bool AudioEngine::EffectProcessingSource::movePlugin (int fromIndex, int toIndex)
{
    return effectGraph->moveProcessor (fromIndex, toIndex);
}

bool AudioEngine::EffectProcessingSource::setPluginOrder (const std::vector<int>& orderedSlotIds)
{
    return effectGraph->setProcessorOrder (orderedSlotIds);
}

bool AudioEngine::EffectProcessingSource::setBypassed (int slotId, bool shouldBypass)
{
    return effectGraph->setBypassed (slotId, shouldBypass);
}

bool AudioEngine::EffectProcessingSource::setScope (int slotId, const EffectScope& scope, juce::String& errorMessage)
{
    return effectGraph->setProcessorScope (slotId, scope, errorMessage);
}

bool AudioEngine::EffectProcessingSource::setChannelLayout (const juce::AudioChannelSet& layout,
                                                            juce::String& errorMessage)
{
    if (! effectGraph->setChannelLayout (layout, errorMessage))
        return false;

    channelLayout = layout;
    return true;
}

int AudioEngine::EffectProcessingSource::getPluginCount() const
{
    return effectGraph->size();
}

juce::AudioPluginInstance* AudioEngine::EffectProcessingSource::getPlugin (int slotId) const
{
    return dynamic_cast<juce::AudioPluginInstance*> (effectGraph->getProcessor (slotId));
}

bool AudioEngine::EffectProcessingSource::beginStateCapture (
    int timeoutMilliseconds)
{
    auto& acquired = captures.emplace_back();
    acquired.reserve (1 + stripInserts.size());
    if (effectGraph->beginStateCapture (timeoutMilliseconds))
    {
        acquired.emplace_back ("master", effectGraph.get());
        for (const auto& [id, graph] : stripInserts)
        {
            if (! graph->beginStateCapture (timeoutMilliseconds)) { endStateCapture(); return false; }
            acquired.emplace_back (id, graph.get());
        }
        return true;
    }
    captures.pop_back();
    return false;
}

juce::AudioProcessorGraph::Node::Ptr AudioEngine::EffectProcessingSource::getCapturedNode (int slotId) const
{
    jassert (! captures.empty());
    return captures.back().front().second->getProcessorNode (slotId);
}

void AudioEngine::EffectProcessingSource::endStateCapture() noexcept
{
    auto acquired = std::move (captures.back());
    captures.pop_back();
    for (auto it = acquired.rbegin(); it != acquired.rend(); ++it) it->second->endStateCapture();
}

void AudioEngine::setLoudnessComparisonEnabled (bool enabled)
{
    effectProcessingSource.comparison.setEnabled (enabled && ! isLiveInputSelected());
}

void AudioEngine::resetLoudnessComparison() noexcept { effectProcessingSource.comparison.reset(); }
LoudnessComparisonStatus AudioEngine::getLoudnessComparisonStatus()
{
    return effectProcessingSource.comparison.update();
}
