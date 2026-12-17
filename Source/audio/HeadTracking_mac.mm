#include "HeadMotionReference.h"
#include "HeadTrackerHID.h"
#include <juce_events/juce_events.h>

#import <CoreMotion/CoreMotion.h>
#import <Foundation/Foundation.h>

namespace
{
using Spatial::HeadPose;
using Spatial::MotionReceiver;
using Spatial::TrackingState;

TrackingState permission() API_AVAILABLE(macos(14.0))
{
    const auto status = [CMHeadphoneMotionManager authorizationStatus];
    if (status == CMAuthorizationStatusDenied || status == CMAuthorizationStatusRestricted)
        return TrackingState::denied;
    return status == CMAuthorizationStatusNotDetermined ? TrackingState::permission : TrackingState::waiting;
}
}

API_AVAILABLE(macos(14.0))
@interface MoonwakeMotionDelegate : NSObject <CMHeadphoneMotionManagerDelegate>
{
@public
    std::shared_ptr<MotionReceiver> receiver;
    dispatch_source_t sampling;
}
- (void)start:(CMHeadphoneMotionManager*)manager;
- (void)stop:(CMHeadphoneMotionManager*)manager;
@end

@implementation MoonwakeMotionDelegate
- (void)start:(CMHeadphoneMotionManager*)manager
{
    if (! manager.isDeviceMotionAvailable || sampling) return;
    [manager startDeviceMotionUpdates];
    // Pull the newest sample on a coalescing timer. A delayed worker skips
    // intermediate poses instead of replaying them against newer audio.
    auto destination = receiver;
    sampling = dispatch_source_create (DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                       dispatch_get_global_queue (QOS_CLASS_USER_INITIATED, 0));
    dispatch_source_set_timer (sampling, DISPATCH_TIME_NOW, 10 * NSEC_PER_MSEC, NSEC_PER_MSEC);
    __block double lastTimestamp = 0;
    dispatch_source_set_event_handler (sampling, ^{
        @autoreleasepool
        {
            CMDeviceMotion* motion = manager.deviceMotion;
            if (! motion || motion.timestamp <= lastTimestamp) return;
            lastTimestamp = motion.timestamp;
            const auto q = motion.attitude.quaternion;
            destination->receive (simd_quaternion (q.x, q.y, q.z, q.w), lastTimestamp, NSProcessInfo.processInfo.systemUptime);
        }
    });
    dispatch_activate (sampling);
}

- (void)stop:(CMHeadphoneMotionManager*)manager
{
    if (sampling) dispatch_source_cancel (sampling);
    sampling = nil;
    [manager stopDeviceMotionUpdates];
}

- (void)headphoneMotionManagerDidConnect:(CMHeadphoneMotionManager*)manager
{
    dispatch_async (dispatch_get_main_queue(), ^{
        if (manager.delegate != self) return;
        self->receiver->connection (true);
        [self start:manager];
    });
}

- (void)headphoneMotionManagerDidDisconnect:(CMHeadphoneMotionManager*)manager
{
    receiver->connection (false);
    dispatch_async (dispatch_get_main_queue(), ^{
        if (manager.delegate == self) [self stop:manager];
    });
}
@end

namespace Spatial
{
struct HeadTracking::Device final : private juce::Timer
{
    Device (std::atomic<HeadPose>& destination, const juce::String& outputUID)
        : output (destination), discovery (outputUID), receiver (std::make_shared<MotionReceiver> (output))
    {
        output.store ({ TrackingState::waiting });
        startTimer (150);
        if (discovery.available())
        {
            hid = discovery.start (*receiver);
            return;
        }

        if (@available (macOS 14.0, *))
        {
            const auto state = permission();
            if (state == TrackingState::denied)
            {
                output.store ({ state });
                return;
            }
            manager = [CMHeadphoneMotionManager new];
            output.store ({ manager.isDeviceMotionAvailable ? state : TrackingState::noSensor });
            delegate = [MoonwakeMotionDelegate new];
            delegate->receiver = receiver;
            manager.delegate = delegate;
            [manager startConnectionStatusUpdates];
            [delegate start:manager];
        }
        else output.store ({ TrackingState::unavailable });
    }

    ~Device() override
    {
        stopTimer();
        stopMotion();
    }

    void stopMotion()
    {
        receiver->stop();
        if (delegate == nil) return;
        manager.delegate = nil;
        [delegate stop:manager];
        [manager stopConnectionStatusUpdates];
        delegate = nil;
        manager = nil;
    }

    void timerCallback() override
    {
        if (discovery.available())
        {
            // Queued Core Motion callbacks retain the detached receiver.
            stopMotion();
            output.store ({ TrackingState::waiting });
            receiver = std::make_shared<MotionReceiver> (output);
            hid = discovery.start (*receiver);
        }
        if (hid || manager)
        {
            const auto current = output.load();
            if (current.state == TrackingState::noSensor) return;
            const auto state = hid || current.live() ? TrackingState::waiting : permission();
            receiver->check (NSProcessInfo.processInfo.systemUptime, state);
            if (state == TrackingState::denied && delegate && delegate->sampling)
                [delegate stop:manager];
        }
    }

    std::atomic<HeadPose>& output;
    HID::Discovery discovery;
    std::shared_ptr<MotionReceiver> receiver;
    std::unique_ptr<HID::Tracker> hid;
    CMHeadphoneMotionManager* manager = nil;
    MoonwakeMotionDelegate* delegate = nil;
};

HeadTracking::HeadTracking() = default;
HeadTracking::~HeadTracking() = default;

void HeadTracking::start (const juce::String& outputUID)
{
    if (! device) device = std::make_unique<Device> (pose, outputUID);
}

void HeadTracking::stop()
{
    device.reset();
    pose.store ({});
}

void HeadTracking::recenter()
{
    if (device) device->receiver->recenter();
}

juce::String HeadTracking::diagnostics() const
{
    if (! device) return "Head tracking off";
    const auto stats = device->receiver->statistics();
    juce::String report;
    const auto state = read().state;
    if (state == TrackingState::noSensor) report << "No connected motion sensor";
    else if (state == TrackingState::hidDenied) report << "HID access denied";
    else if (state == TrackingState::denied) report << "Motion access denied";
    else report << (device->hid ? "HID" : "Core Motion")
                << (state == TrackingState::tracking ? " tracking" : " inactive");
    report << " | samples " << static_cast<juce::int64> (stats.samples)
           << " | pose updates " << static_cast<juce::int64> (stats.updates)
           << "\nMax sample interval " << juce::String (stats.maxGap * 1000, 1)
           << " ms | max age " << juce::String (stats.maxAge * 1000, 1)
           << " ms\nTimeouts " << static_cast<juce::int64> (stats.timeouts)
           << " | disconnects " << static_cast<juce::int64> (stats.disconnects)
           << " | invalid samples " << static_cast<juce::int64> (stats.invalid);
    return report;
}
}
