#include "DopOutput.h"

#if JUCE_MAC
#include "CoreAudioDevice.h"
#include "DopTransport.h"
#include "DsdAudioFormat.h"
#include "ExclusiveOutput.h"

#include <Block.h>
#include <thread>

namespace
{
using namespace moonwake::coreAudio;
using Transport = Dsd::DopTransport;
using State = Transport::State;

struct Endpoint
{
    AudioDeviceID device;
    AudioStreamID stream;
    int rate;
    Dsd::Packing packing;
    bool operator== (const Endpoint&) const = default;
};

bool separateOutput (AudioDeviceID device)
{
    AudioDeviceID normal = 0, alerts = 0;
    return readValue (kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, normal)
        && readValue (kAudioObjectSystemObject, kAudioHardwarePropertyDefaultSystemOutputDevice, alerts)
        && normal != device && alerts != device;
}

std::optional<Endpoint> inspect (AudioDeviceID device)
{
    UInt32 transport = 0, alive = 0, running = 0;
    double nominal = 0.0;
    if (! readValue (device, kAudioDevicePropertyTransportType, transport) || transport != kAudioDeviceTransportTypeUSB
        || ! readValue (device, kAudioDevicePropertyDeviceIsAlive, alive) || alive == 0
        || ! readValue (device, kAudioDevicePropertyDeviceIsRunningSomewhere, running) || running != 0
        || ! separateOutput (device)
        || ! readValue (device, kAudioDevicePropertyNominalSampleRate, nominal)) return {};

    // Only a fixed-level stereo link is eligible. Leave every device control untouched.
    for (const auto selector : { kAudioDevicePropertyVolumeScalar, kAudioDevicePropertyMute })
        for (UInt32 channel = 0; channel <= 2; ++channel)
        {
            const AudioObjectPropertyAddress property { selector, kAudioObjectPropertyScopeOutput, channel };
            if (AudioObjectHasProperty (device, &property)) return {};
        }

    std::vector<AudioObjectID> streams;
    if (! readObjects (device, address (kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput), streams)
        || streams.size() != 1) return {};
    AudioStreamBasicDescription client {}, physical {};
    if (! readValue (streams.front(), kAudioStreamPropertyVirtualFormat, client)
        || ! readValue (streams.front(), kAudioStreamPropertyPhysicalFormat, physical)
        || (client.mFormatFlags & kAudioFormatFlagIsNonMixable) == 0) return {};
    for (const auto rate : { 176400, 352800, 705600, 1411200 })
        if (std::abs (nominal - rate) < 0.01)
            if (const auto packing = Dsd::dopPacking (client, rate); packing && packing == Dsd::dopPacking (physical, rate))
                return Endpoint { device, streams.front(), rate, *packing };
    return {};
}

juce::String readText (AudioDeviceID device, AudioObjectPropertySelector selector)
{
    CFStringRef value = nullptr;
    if (! readValue (device, selector, value) || ! value) return {};
    const auto text = juce::String::fromCFString (value);
    CFRelease (value);
    return text;
}

juce::String stoppedReason (State state)
{
    switch (state)
    {
        case State::changed: return "DoP stopped because the DAC or its output configuration changed.";
        case State::systemRouteChanged: return "DoP stopped after a system output change. Use other outputs for system audio and alerts.";
        case State::exclusiveLost: return "DoP stopped because exclusive access to the DAC could not be verified.";
        case State::underrun: return "DoP stopped because the audio buffer ran dry.";
        case State::readFailed: return "Could not read complete DoP frames from the DSD file.";
        case State::running:
        case State::finished:
        case State::stopped: return {};
    }
    return {};
}
}

std::vector<DopOutput::Device> DopOutput::availableDevices()
{
    std::vector<Device> result;
    std::vector<AudioObjectID> devices;
    if (readObjects (kAudioObjectSystemObject, address (kAudioHardwarePropertyDevices), devices))
        for (const auto id : devices)
        {
            pid_t owner = -1;
            const auto output = inspect (id);
            if (! output || ! readValue (id, kAudioDevicePropertyHogMode, owner) || owner != -1) continue;
            Device device { readText (id, kAudioDevicePropertyDeviceUID), readText (id, kAudioObjectPropertyName), output->rate };
            if (device.uid.isNotEmpty() && device.name.isNotEmpty()) result.push_back (std::move (device));
        }
    return result;
}

struct DopOutput::Session
{
    ~Session() { close(); }

    juce::String uid;
    std::unique_ptr<juce::AudioFormatReader> reader;
    int rate = 0;
    juce::int64 first = 0, length = 0;
    ExclusiveOutput lease { ExclusiveOutput::makeCoreAudioHAL() };
    AudioDeviceID device = kAudioObjectUnknown;
    AudioDeviceIOProcID proc = nullptr;
    AudioObjectPropertyListenerBlock listener = nullptr;
    std::vector<std::pair<AudioObjectID, AudioObjectPropertyAddress>> properties;
    std::shared_ptr<Transport> transport;
    std::thread worker;
    juce::WaitableEvent prepared;
    bool started = false;

    juce::String open()
    {
        const auto id = resolveDevice (uid);
        if (! id || *id == kAudioObjectUnknown || readText (*id, kAudioDevicePropertyDeviceUID) != uid)
            return "The selected DoP DAC is unavailable.";
        const auto output = inspect (*id);
        if (! output || output->rate != rate)
            return "Select an idle, fixed-level USB DAC with a separate non-mixable 24-bit stereo output at "
                + juce::String (rate) + " Hz.";
        if (lease.acquire (uid, true).isNotEmpty()) return "DoP requires exclusive access to the selected DAC.";

        device = *id;
        transport = std::make_shared<Transport> (output->packing, first, length);
        const auto data = transport;
        listener = Block_copy (^(UInt32 count, const AudioObjectPropertyAddress* changed)
        {
            for (UInt32 i = 0; i < count; ++i)
                if (changed[i].mSelector == kAudioHardwarePropertyDefaultOutputDevice
                    || changed[i].mSelector == kAudioHardwarePropertyDefaultSystemOutputDevice)
                    return data->fail (State::systemRouteChanged);
            data->fail (State::changed);
        });
        const auto monitor = [&] (AudioObjectID object, AudioObjectPropertyAddress property)
        {
            if (AudioObjectAddPropertyListenerBlock (object, &property, nullptr, listener) != noErr) return false;
            properties.emplace_back (object, property);
            return true;
        };
        if (! monitor (kAudioObjectSystemObject, address (kAudioHardwarePropertyDefaultOutputDevice))
            || ! monitor (kAudioObjectSystemObject, address (kAudioHardwarePropertyDefaultSystemOutputDevice))
            || ! monitor (device, address (kAudioDevicePropertyHogMode))
            || ! monitor (device, address (kAudioDevicePropertyDeviceIsAlive))
            || ! monitor (device, address (kAudioDevicePropertyNominalSampleRate))
            || ! monitor (device, address (kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput))
            || ! monitor (device, address (kAudioDevicePropertyIOStoppedAbnormally))
            || ! monitor (output->stream, address (kAudioStreamPropertyVirtualFormat))
            || ! monitor (output->stream, address (kAudioStreamPropertyPhysicalFormat)))
            return "Could not monitor the DoP output for device changes.";

        const auto readAhead = [this, data]
        {
            try
            {
                const Dsd::DopTarget target { juce::AudioChannelSet::stereo(), rate, true, true, true, true, true };
                const auto read = [&] (juce::int64 offset, std::span<uint32_t> dest)
                {
                    return Dsd::readDop24 (*reader, target, offset, dest);
                };
                data->fill (read);
                prepared.signal();
                while (data->state.load() == State::running)
                    if (! data->fill (read)) std::this_thread::sleep_for (std::chrono::milliseconds (2));
            }
            catch (...)
            {
                data->fail (State::readFailed);
                prepared.signal();
            }
        };
        try { worker = std::thread (readAhead); }
        catch (const std::system_error&) { return "Could not start the DoP file reader."; }
        prepared.wait (-1);
        if (auto error = stoppedReason (data->state.load()); error.isNotEmpty()) return error;

        const auto result = AudioDeviceCreateIOProcIDWithBlock (&proc, device, nullptr,
            ^(const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*, AudioBufferList* out,
              const AudioTimeStamp*)
            {
                if (! out || out->mNumberBuffers != 1 || out->mBuffers[0].mNumberChannels != 2)
                    return data->fail (State::changed);
                data->render (out->mBuffers[0].mData, out->mBuffers[0].mDataByteSize);
            });
        if (result != noErr || ! proc) return "Could not create the DoP output callback.";
        if (! separateOutput (device)) return stoppedReason (State::systemRouteChanged);
        if (! lease.activeFor (uid)) return stoppedReason (State::exclusiveLost);
        if (resolveDevice (uid) != device || inspect (device) != output) return stoppedReason (State::changed);
        if (const auto state = data->state.load(); state != State::running)
        {
            const auto reason = stoppedReason (state);
            return reason.isEmpty() ? stoppedReason (State::changed) : reason;
        }
        if (AudioDeviceStart (device, proc) != noErr) return "Could not start the DoP output.";
        started = true;
        return {};
    }

    juce::String close()
    {
        if (transport) transport->fail (State::stopped);
        bool failed = false;
        if (started && AudioDeviceStop (device, proc) != noErr) failed = true;
        started = false;
        if (proc && AudioDeviceDestroyIOProcID (device, proc) != noErr) failed = true;
        proc = nullptr;
        for (const auto& [object, property] : properties)
            if (AudioObjectRemovePropertyListenerBlock (object, &property, nullptr, listener) != noErr) failed = true;
        properties.clear();
        if (listener) Block_release (listener);
        listener = nullptr;
        const auto releaseError = lease.release();
        if (worker.joinable()) worker.join();
        if (transport) first = transport->position.load();
        transport.reset();
        if (releaseError.isNotEmpty()) return "Could not confirm that DoP released exclusive access to the DAC. Check whether the device is still in use.";
        return failed ? "Could not close the DoP output cleanly." : juce::String {};
    }
};

DopOutput::DopOutput() = default;
DopOutput::~DopOutput() = default;

juce::String DopOutput::start (const juce::File& file, const juce::String& uid,
                               const juce::String& confirmed, double seconds)
{
    if (auto error = stop(); error.isNotEmpty()) return error;
    if (uid.isEmpty() || uid != confirmed) return "Confirm DoP support for the selected DAC.";
    juce::AudioFormatManager formats;
    Dsd::registerFormat (formats);
    auto next = std::make_unique<Session>();
    next->reader.reset (formats.createReaderFor (file));
    if (! next->reader || next->reader->getChannelLayout() != juce::AudioChannelSet::stereo()
        || (next->length = Dsd::dopFrameCount (*next->reader)) <= 0)
        return "DoP requires a complete, uncompressed stereo DSF or DFF file.";
    next->uid = uid;
    next->rate = Dsd::sourceRate (*next->reader) / 16;
    session = std::move (next);
    if (auto error = seek (seconds); error.isNotEmpty()) { stop(); return error; }
    return resume();
}

juce::String DopOutput::resume()
{
    if (! session) return "Select a DSD file and confirm the DoP DAC.";
    if (session->transport) return poll();
    if (session->first == session->length) session->first = 0;
    if (auto error = session->open(); error.isNotEmpty())
    {
        const auto cleanup = stop();
        return cleanup.isEmpty() ? error : "Could not start DoP: " + error + " Cleanup: " + cleanup;
    }
    return {};
}

juce::String DopOutput::pause()
{
    if (! session) return {};
    auto reason = session->transport ? session->transport->state.load() : State::stopped;
    if (reason == State::changed)
    {
        if (! separateOutput (session->device)) reason = State::systemRouteChanged;
        else if (! session->lease.activeFor (session->uid)) reason = State::exclusiveLost;
    }
    const auto error = stoppedReason (reason);
    const auto cleanup = session->close();
    if (error.isNotEmpty() || cleanup.isNotEmpty()) session.reset();
    return cleanup.isNotEmpty() ? cleanup : error;
}

juce::String DopOutput::stop()
{
    auto old = std::move (session);
    return old ? old->close() : juce::String {};
}

juce::String DopOutput::seek (double seconds)
{
    if (! session || ! std::isfinite (seconds) || seconds < 0.0
        || seconds >= static_cast<double> (session->length) / session->rate)
        return "Choose a position within the DSD file.";
    const bool restart = session->transport != nullptr;
    if (auto error = pause(); error.isNotEmpty()) return error;
    session->first = static_cast<juce::int64> (seconds * session->rate) & ~juce::int64 { 1 };
    return restart ? resume() : juce::String {};
}

juce::String DopOutput::poll()
{
    if (! session || ! session->transport) return {};
    if (! separateOutput (session->device)) session->transport->fail (State::systemRouteChanged);
    else if (! session->lease.activeFor (session->uid)) session->transport->fail (State::exclusiveLost);
    return session->transport->state.load() == State::running ? juce::String {} : pause();
}

DopOutput::Progress DopOutput::progress() const
{
    if (! session) return {};
    const auto& transport = session->transport;
    const auto position = transport ? transport->position.load() : session->first;
    return { transport && transport->state.load() == State::running, position == session->length,
             static_cast<double> (position) / session->rate, static_cast<double> (session->length) / session->rate,
             session->rate };
}

#else
struct DopOutput::Session {};
DopOutput::DopOutput() = default;
DopOutput::~DopOutput() = default;
std::vector<DopOutput::Device> DopOutput::availableDevices() { return {}; }
juce::String DopOutput::start (const juce::File&, const juce::String&, const juce::String&, double) { return resume(); }
juce::String DopOutput::pause() { return {}; }
juce::String DopOutput::resume() { return "DoP output requires macOS."; }
juce::String DopOutput::stop() { return {}; }
juce::String DopOutput::seek (double) { return resume(); }
juce::String DopOutput::poll() { return {}; }
DopOutput::Progress DopOutput::progress() const { return {}; }
#endif
