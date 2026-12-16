#include "ExclusiveOutput.h"

#if JUCE_MAC
#include "CoreAudioDevice.h"
#include <unistd.h>
#endif

namespace
{
constexpr auto unavailable = "Exclusive access is unavailable for this device. Continuing with shared output.";
constexpr auto inUse = "Another app is using this audio device. Continuing with shared output.";
constexpr auto releaseFailed = "Could not release exclusive access to the previous output. Turn off exclusive output to retry.";
}

ExclusiveOutput::~ExclusiveOutput()
{
    release();
}

bool ExclusiveOutput::activeFor (const juce::String& uid) const
{
    return acquired.isNotEmpty() && acquired == uid && hal->owner (acquired) == Owner::thisProcess;
}

ExclusiveOutput::Usage ExclusiveOutput::usageFor (const juce::String& uid) const
{
    if (! hal || uid.isEmpty()) return Usage::unknown;
    const auto owner = hal->owner (uid);
    if (owner == Owner::otherProcess) return Usage::busy;
    // A pre-existing same-process lease may belong to another audio client.
    if (owner == Owner::thisProcess && acquired == uid) return Usage::alone;
    return owner == Owner::shared ? hal->usage (uid) : Usage::unknown;
}

juce::String ExclusiveOutput::automaticRateChangeError (const juce::String& uid) const
{
    if (! hal) return {};
    const auto usage = usageFor (uid);
    if (usage == Usage::alone) return {};
    if (usage == Usage::busy) return "Another app is using this device. Keeping its current sample rate.";
    return "Core Audio could not verify other clients on this device. Keeping its current sample rate.";
}

juce::String ExclusiveOutput::acquire (const juce::String& uid, bool requireIdle)
{
    if (activeFor (uid)) return {};
    if (auto error = release(); error.isNotEmpty()) return error;
    const auto usage = usageFor (uid);
    if (usage == Usage::busy) return inUse;
    if (usage != (requireIdle ? Usage::idle : Usage::alone) || ! hal->toggle (uid, Owner::shared)) return unavailable;

    acquired = uid;
    if (activeFor (uid)) return {};
    if (auto error = release(); error.isNotEmpty()) return error;
    return unavailable;
}

juce::String ExclusiveOutput::release()
{
    if (acquired.isEmpty()) return {};
    auto owner = hal->owner (acquired);
    if (owner == Owner::thisProcess)
    {
        hal->toggle (acquired, Owner::thisProcess);
        owner = hal->owner (acquired);
    }
    if (owner == Owner::unknown || owner == Owner::thisProcess) return releaseFailed;
    acquired.clear();
    return {};
}

#if JUCE_MAC
namespace
{
using namespace moonwake::coreAudio;

class CoreAudioHAL final : public ExclusiveOutput::HAL
{
    using Owner = ExclusiveOutput::Owner;
    using Usage = ExclusiveOutput::Usage;

    Owner owner (const juce::String& uid) const override
    {
        const auto device = resolveDevice (uid);
        if (! device) return Owner::unknown;
        if (*device == kAudioObjectUnknown) return Owner::disconnected;
        pid_t pid = -1;
        if (! readValue (*device, kAudioDevicePropertyHogMode, pid)) return Owner::unknown;
        if (pid == -1) return Owner::shared;
        return pid == getpid() ? Owner::thisProcess : Owner::otherProcess;
    }

    Usage usage (const juce::String& uid) const override
    {
        const auto device = resolveDevice (uid);
        if (! device || *device == kAudioObjectUnknown) return Usage::unknown;
        UInt32 deviceRunning = 0;
        if (! readValue (*device, kAudioDevicePropertyDeviceIsRunningSomewhere, deviceRunning)) return Usage::unknown;
        if (deviceRunning == 0) return Usage::idle;
        std::vector<AudioObjectID> processes, devices;
        if (! readObjects (kAudioObjectSystemObject, address (kAudioHardwarePropertyProcessObjectList), processes))
            return Usage::unknown;

        bool playingHere = false;
        for (const auto process : processes)
        {
            UInt32 running = 0;
            if (! readValue (process, kAudioProcessPropertyIsRunning, running)) return Usage::unknown;
            if (running == 0) continue;
            pid_t pid = 0;
            if (! readValue (process, kAudioProcessPropertyPID, pid)) return Usage::unknown;
            // Hog mode covers both directions of a duplex interface.
            for (const auto scope : { kAudioObjectPropertyScopeOutput, kAudioObjectPropertyScopeInput })
            {
                if (! readObjects (process, address (kAudioProcessPropertyDevices, scope), devices))
                    return Usage::unknown;
                if (std::find (devices.begin(), devices.end(), *device) == devices.end()) continue;
                if (pid != getpid()) return Usage::busy;
                if (scope == kAudioObjectPropertyScopeOutput) playingHere = true;
            }
        }
        return playingHere ? Usage::alone : Usage::unknown;
    }

    bool toggle (const juce::String& uid, Owner expected) override
    {
        const auto device = resolveDevice (uid);
        if (! device || *device == kAudioObjectUnknown) return false;
        const auto property = address (kAudioDevicePropertyHogMode);
        // A HAL write toggles ownership. Recheck the PID after the client scan.
        pid_t pid = -1;
        if (! readValue (*device, kAudioDevicePropertyHogMode, pid)
            || pid != (expected == Owner::shared ? -1 : getpid())) return false;
        pid = expected == Owner::shared ? getpid() : -1;
        return AudioObjectSetPropertyData (*device, &property, 0, nullptr, sizeof (pid), &pid) == noErr;
    }
};
}

std::unique_ptr<ExclusiveOutput::HAL> ExclusiveOutput::makeCoreAudioHAL()
{
    return std::make_unique<CoreAudioHAL>();
}
#endif
