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
    NSOperationQueue* queue;
}
- (void)start:(CMHeadphoneMotionManager*)manager;
@end

@implementation MoonwakeMotionDelegate
- (void)start:(CMHeadphoneMotionManager*)manager
{
    if (! manager.isDeviceMotionAvailable || manager.isDeviceMotionActive) return;
    auto destination = receiver;
    [manager startDeviceMotionUpdatesToQueue:queue withHandler:^(CMDeviceMotion* motion, NSError* error) {
        if (error)
        {
            const auto state = error.code == CMErrorNotAuthorized || error.code == CMErrorMotionActivityNotAuthorized
                             ? TrackingState::denied
                             : error.code == CMErrorNotAvailable ? TrackingState::waiting : TrackingState::failed;
            destination->fail (state);
        }
        else if (motion)
        {
            const auto q = motion.attitude.quaternion;
            destination->receive (simd_quaternion (q.x, q.y, q.z, q.w), motion.timestamp, NSProcessInfo.processInfo.systemUptime);
        }
    }];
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
        if (manager.delegate == self) [manager stopDeviceMotionUpdates];
    });
}
@end

namespace Spatial
{
struct HeadTracking::Device final : private juce::Timer
{
    Device (std::atomic<HeadPose>& output, const juce::String& outputUID)
        : receiver (std::make_shared<MotionReceiver> (output))
    {
        output.store ({ TrackingState::waiting });
        hid = HID::Tracker::forOutput (outputUID, *receiver);
        if (hid)
        {
            startTimer (150);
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
            output.store ({ manager.isDeviceMotionAvailable ? state : TrackingState::waiting });
            delegate = [MoonwakeMotionDelegate new];
            delegate->receiver = receiver;
            delegate->queue = [NSOperationQueue new];
            delegate->queue.maxConcurrentOperationCount = 1;
            delegate->queue.qualityOfService = NSQualityOfServiceUserInteractive;
            manager.delegate = delegate;
            [manager startConnectionStatusUpdates];
            [delegate start:manager];
            startTimer (150);
        }
        else output.store ({ TrackingState::unavailable });
    }

    ~Device() override
    {
        stopTimer();
        receiver->stop();
        if (delegate == nil) return;
        manager.delegate = nil;
        [manager stopDeviceMotionUpdates];
        [manager stopConnectionStatusUpdates];
        [delegate->queue cancelAllOperations];
    }

    void timerCallback() override
    {
        receiver->check (NSProcessInfo.processInfo.systemUptime, hid ? TrackingState::waiting : permission());
    }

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
    if (! device) return;
    device.reset();
    pose.store ({});
}

void HeadTracking::recenter()
{
    if (device) device->receiver->recenter();
}
}
