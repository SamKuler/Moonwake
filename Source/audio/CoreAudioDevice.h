#pragma once

#include <juce_core/juce_core.h>

#if JUCE_MAC
#include <CoreAudio/CoreAudio.h>

namespace moonwake::coreAudio
{
inline AudioObjectPropertyAddress address (AudioObjectPropertySelector selector,
                                           AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal)
{
    return { selector, scope, kAudioObjectPropertyElementMain };
}

template <typename Value>
bool readValue (AudioObjectID object, AudioObjectPropertySelector selector, Value& result)
{
    const auto property = address (selector);
    UInt32 bytes = sizeof (result);
    return AudioObjectGetPropertyData (object, &property, 0, nullptr, &bytes, &result) == noErr;
}

inline bool readObjects (AudioObjectID object, AudioObjectPropertyAddress property, std::vector<AudioObjectID>& result)
{
    UInt32 bytes = 0;
    if (AudioObjectGetPropertyDataSize (object, &property, 0, nullptr, &bytes) != noErr) return false;
    result.resize (bytes / sizeof (AudioObjectID));
    if (bytes == 0) return true;
    if (AudioObjectGetPropertyData (object, &property, 0, nullptr, &bytes, result.data()) != noErr) return false;
    result.resize (bytes / sizeof (AudioObjectID));
    return true;
}

inline std::optional<AudioDeviceID> resolveDevice (const juce::String& uid)
{
    const auto property = address (kAudioHardwarePropertyTranslateUIDToDevice);
    const auto value = uid.toCFString();
    AudioDeviceID device = kAudioObjectUnknown;
    UInt32 bytes = sizeof (device);
    const auto status = AudioObjectGetPropertyData (kAudioObjectSystemObject, &property, sizeof (value),
                                                   &value, &bytes, &device);
    CFRelease (value);
    if (status != noErr) return {};
    return device;
}
}
#endif
