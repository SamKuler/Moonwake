#include "HeadTrackerHID.h"
#import <Foundation/Foundation.h>
#include <CoreAudio/HostTime.h>

namespace Spatial::HID
{
std::optional<Address> bluetoothAddress (const juce::String& uid)
{
    // Core Audio appends the stream direction to the Bluetooth address.
    const auto text = (uid.endsWithIgnoreCase (":output") ? uid.dropLastCharacters (7) : uid).replaceCharacter (':', '-');
    if (text.length() != 17) return {};
    Address address {};
    for (int i = 0; i < 6; ++i)
    {
        const auto offset = 3 * i;
        const auto byte = text.substring (offset, offset + 2);
        if (! byte.containsOnly ("0123456789abcdefABCDEF") || (i > 0 && text[offset - 1] != '-')) return {};
        address[static_cast<size_t> (i)] = static_cast<uint8_t> (byte.getHexValue32());
    }
    return address;
}

bool paired (std::span<const uint8_t> info, const Address& address)
{
    constexpr std::string_view protocol = "#AndroidHeadTracker#1.0";
    constexpr std::array<uint8_t, 10> bluetooth { 0, 0, 0, 0, 0, 0, 0, 0, 'B', 'T' };
    return info.size() == 40 && info.front() == 2
        && std::equal (protocol.begin(), protocol.end(), info.begin() + 1)
        && std::equal (bluetooth.begin(), bluetooth.end(), info.begin() + 24)
        && std::equal (address.begin(), address.end(), info.begin() + 34);
}

std::optional<Sample> decode (std::span<const uint8_t> input)
{
    if (input.size() == 14 && input.front() == 1) input = input.subspan (1);
    if (input.size() != 13) return {};

    // rx,ry,rz form one axis-angle vector. Angular velocity can be absent
    // even while orientation is changing.
    const auto component = [&] (size_t i)
    {
        return static_cast<int16_t> (input[i] | (input[i + 1] << 8));
    };
    const simd_double3 vector { static_cast<double> (component (0)), static_cast<double> (component (2)),
                                static_cast<double> (component (4)) };
    const auto length = simd_length (vector);
    if (length > 32767.0 + std::sqrt (3.0) / 2) return {}; // Allow half an LSB per axis.
    const auto q = length < 1 ? simd_quaternion (0., 0., 0., 1.)
                              : simd_quaternion (length * (std::numbers::pi / 32767.), vector / length);
    return Sample { q, input[12] };
}

namespace
{
constexpr uint8_t streamBits = 0x03; // Report all events, full power. Preserve the interval.

bool matches (IOHIDDeviceRef device, const Address& address)
{
    const auto serial = IOHIDDeviceGetProperty (device, CFSTR (kIOHIDSerialNumberKey));
    return serial && CFGetTypeID (serial) == CFStringGetTypeID()
        && bluetoothAddress (juce::String::fromCFString (static_cast<CFStringRef> (serial))) == address;
}

bool standardLayout (IOHIDDeviceRef device)
{
    // The protocol allows custom field widths and report IDs. Only use the
    // packed control and input reports described by the v1 reference layout.
    NSArray* elements = CFBridgingRelease (IOHIDDeviceCopyMatchingElements (device, nullptr, 0));
    const auto field = [&] (uint32_t usage, uint32_t reportID, uint32_t bits, uint32_t count)
    {
        for (id object in elements)
        {
            const auto e = (__bridge IOHIDElementRef) object;
            if (IOHIDElementGetUsagePage (e) == 0x20 && IOHIDElementGetUsage (e) == usage
                && IOHIDElementGetReportID (e) == reportID && IOHIDElementGetReportSize (e) == bits
                && IOHIDElementGetReportCount (e) == count)
                return true;
        }
        return false;
    };
    return field (0x308, 2, 184, 23) && field (0x302, 2, 128, 16)
        && field (0x841, 1, 1, 1) && field (0x851, 1, 1, 1) && field (0x30e, 1, 6, 1)
        && field (0x544, 1, 48, 3) && field (0x545, 1, 48, 3) && field (0x546, 1, 8, 1);
}

IOReturn readFeature (IOHIDDeviceRef device, std::span<uint8_t> bytes)
{
    const auto reportID = bytes.front();
    auto length = static_cast<CFIndex> (bytes.size());
    const auto result = IOHIDDeviceGetReport (device, kIOHIDReportTypeFeature, reportID, bytes.data(), &length);
    if (result != kIOReturnSuccess) return result;
    return length == static_cast<CFIndex> (bytes.size()) && bytes.front() == reportID ? kIOReturnSuccess : kIOReturnBadMessageID;
}

IOReturn setMode (IOHIDDeviceRef device, uint8_t mode)
{
    const uint8_t bytes[] { 1, mode };
    return IOHIDDeviceSetReport (device, kIOHIDReportTypeFeature, 1, bytes, 2);
}

IOHIDManagerRef sensorManager()
{
    const auto manager = IOHIDManagerCreate (nullptr, kIOHIDManagerOptionIndependentDevices);
    if (manager)
        IOHIDManagerSetDeviceMatching (manager, (__bridge CFDictionaryRef) @{
            @kIOHIDPrimaryUsagePageKey: @0x20, @kIOHIDPrimaryUsageKey: @0xe1
        });
    return manager;
}
}

Discovery::Discovery (const juce::String& uid) : address (bluetoothAddress (uid))
{
    if (! address) return;
    manager = sensorManager();
    if (! manager) return;
    NSSet* devices = CFBridgingRelease (IOHIDManagerCopyDevices (manager));
    for (id object in devices)
    {
        const auto device = (__bridge IOHIDDeviceRef) object;
        if (matches (device, *address) && standardLayout (device)) { found = true; break; }
    }
    IOHIDManagerRegisterDeviceMatchingCallback (manager, [] (void* ctx, IOReturn result, void*, IOHIDDeviceRef device)
    {
        auto& watcher = *static_cast<Discovery*> (ctx);
        if (result == kIOReturnSuccess && matches (device, *watcher.address) && standardLayout (device))
            watcher.found = true;
    }, this);
    IOHIDManagerScheduleWithRunLoop (manager, CFRunLoopGetMain(), kCFRunLoopDefaultMode);
}

Discovery::~Discovery() { stopWatching(); }

void Discovery::stopWatching()
{
    if (! manager) return;
    IOHIDManagerUnscheduleFromRunLoop (manager, CFRunLoopGetMain(), kCFRunLoopDefaultMode);
    CFRelease (manager);
    manager = nullptr;
    found = false;
}

std::unique_ptr<Tracker> Discovery::start (MotionReceiver& receiver)
{
    stopWatching();
    // The worker owns its run loop and handles subsequent reconnects.
    const auto devices = sensorManager();
    if (! devices) { receiver.fail (TrackingState::failed); return {}; }
    std::unique_ptr<Tracker> tracker (new Tracker (devices, *address, receiver));
    if (! tracker->startThread()) receiver.fail (TrackingState::failed);
    return tracker;
}

Tracker::Tracker (IOHIDManagerRef devices, Address selected, MotionReceiver& destination)
    : juce::Thread ("Headphone motion"), manager (devices), address (selected), receiver (destination) {}

Tracker::~Tracker()
{
    stopThread (-1);
    CFRelease (manager);
}

void Tracker::run()
{
    IOHIDManagerRegisterDeviceMatchingCallback (manager, [] (void* ctx, IOReturn result, void*, IOHIDDeviceRef device)
    {
        if (result == kIOReturnSuccess) static_cast<Tracker*> (ctx)->connect (device);
    }, this);
    IOHIDManagerRegisterDeviceRemovalCallback (manager, [] (void* ctx, IOReturn, void*, IOHIDDeviceRef device)
    {
        auto& tracker = *static_cast<Tracker*> (ctx);
        if (device == tracker.active) tracker.disconnect();
    }, this);
    IOHIDManagerScheduleWithRunLoop (manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    while (! threadShouldExit())
        @autoreleasepool { CFRunLoopRunInMode (kCFRunLoopDefaultMode, .025, false); }
    IOHIDManagerUnscheduleFromRunLoop (manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    disconnect();
}

void Tracker::connect (IOHIDDeviceRef device)
{
    if (active || ! matches (device, address) || ! standardLayout (device)) return;
    receiver.connection (true);
    auto result = IOHIDDeviceOpen (device, kIOHIDOptionsTypeNone);
    const bool opened = result == kIOReturnSuccess;
    uint8_t info[40] { 2 }, mode[2] { 1 };
    if (opened) result = readFeature (device, info);
    if (result == kIOReturnSuccess && paired (info, address))
        result = readFeature (device, mode);
    else if (result == kIOReturnSuccess)
        result = kIOReturnUnsupported;

    if (result == kIOReturnSuccess && ! threadShouldExit())
    {
        originalMode = mode[1];
        if ((originalMode & streamBits) != streamBits)
            result = setMode (device, originalMode | streamBits);
        if (result == kIOReturnSuccess)
        {
            active = device;
            CFRetain (active);
            IOHIDDeviceRegisterInputReportWithTimeStampCallback (active, input.data(), static_cast<CFIndex> (input.size()),
                                                                  report, this);
            IOHIDDeviceScheduleWithRunLoop (active, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
            return;
        }
    }
    if (opened) IOHIDDeviceClose (device, kIOHIDOptionsTypeNone);
    receiver.fail (result == kIOReturnNotPermitted || result == kIOReturnNotPrivileged
                       ? TrackingState::hidDenied : TrackingState::failed);
}

void Tracker::disconnect()
{
    if (! active) return;
    receiver.connection (false);
    IOHIDDeviceUnscheduleFromRunLoop (active, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    const auto enabled = originalMode | streamBits;
    if (enabled != originalMode)
    {
        uint8_t mode[2] { 1 };
        if (readFeature (active, mode) == kIOReturnSuccess && mode[1] == enabled)
            setMode (active, originalMode);
    }
    IOHIDDeviceClose (active, kIOHIDOptionsTypeNone);
    CFRelease (active);
    active = nullptr;
}

void Tracker::report (void* ctx, IOReturn result, void*, IOHIDReportType type, uint32_t reportID,
                      uint8_t* bytes, CFIndex size, uint64_t timestamp)
{
    if (result != kIOReturnSuccess || type != kIOHIDReportTypeInput || reportID != 1 || size <= 0) return;
    if (const auto sample = decode ({ bytes, static_cast<size_t> (size) }))
    {
        const double now = NSProcessInfo.processInfo.systemUptime;
        const auto time = timestamp ? static_cast<double> (AudioConvertHostTimeToNanos (timestamp)) * 1.e-9 : now;
        static_cast<Tracker*> (ctx)->receiver.receive (sample->attitude, time, now, sample->frame);
    }
}
}
