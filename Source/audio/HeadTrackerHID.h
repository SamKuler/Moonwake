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

class Tracker;

// Bluetooth audio and the motion service may be published in either order.
// Keep discovery on the main run loop until the selected output is present.
class Discovery
{
public:
    explicit Discovery (const juce::String& outputUID);
    ~Discovery();
    Discovery (const Discovery&) = delete;
    Discovery& operator= (const Discovery&) = delete;
    bool available() const { return found; }
    std::unique_ptr<Tracker> start (MotionReceiver&);

private:
    void stopWatching();
    std::optional<Address> address;
    IOHIDManagerRef manager = nullptr;
    bool found = false;
};

class Tracker final : private juce::Thread
{
public:
    friend class Discovery;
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
