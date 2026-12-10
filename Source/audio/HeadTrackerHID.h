#pragma once

#include "HeadMotionReference.h"
#include <juce_core/juce_core.h>
#include <IOKit/hid/IOHIDManager.h>
#include <array>
#include <span>

namespace Spatial::HID
{
struct Sample
{
    simd_quatd attitude;
    uint8_t frame;
};

// Android Head Tracker 1.0, Bluetooth Classic, standard two-feature layout.
using Address = std::array<uint8_t, 6>;
std::optional<Address> bluetoothAddress (const juce::String& uid);
bool paired (std::span<const uint8_t> info, const Address&);
std::optional<Sample> decode (std::span<const uint8_t> input);

class Tracker final : private juce::Thread
{
public:
    static std::unique_ptr<Tracker> forOutput (const juce::String& uid, MotionReceiver&);
    ~Tracker() override;

private:
    Tracker (IOHIDManagerRef, Address, MotionReceiver&);
    void run() override;
    void connect (IOHIDDeviceRef);
    void disconnect();
    static void report (void*, IOReturn, void*, IOHIDReportType, uint32_t, uint8_t*, CFIndex, uint64_t);

    IOHIDManagerRef manager;
    const Address address;
    MotionReceiver& receiver;
    IOHIDDeviceRef active = nullptr;
    std::array<uint8_t, 14> input {};
    uint8_t originalMode = 0;
};
}
