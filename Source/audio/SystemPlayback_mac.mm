#include "SystemPlaybackBackend.h"
#include "SystemMediaAsset_mac.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreAudio/CoreAudio.h>

#include <atomic>
#include <cmath>
#include <optional>

@interface MoonwakePlayerEvents : NSObject
@property (atomic) BOOL ended;
@property (atomic, copy) NSString* failure;
@end

@implementation MoonwakePlayerEvents
@end

namespace
{
double secondsOf (CMTime time)
{
    return CMTIME_IS_NUMERIC (time) ? juce::jmax (0.0, CMTimeGetSeconds (time)) : 0.0;
}

class MacSystemPlayback final : public SystemPlaybackBackend
{
public:
    ~MacSystemPlayback() override { close(); }

    juce::Result open (const SystemPlaybackMedia& media, const SystemPlaybackDevice& device,
                       double startSeconds) override
    {
        close();
        player = [[AVPlayer alloc] init];
        player.volume = gain;
        if (auto result = setDevice (device); result.failed())
        {
            close();
            return result;
        }

        AVURLAsset* asset = nil;
        if (media.stream)
        {
            player.automaticallyWaitsToMinimizeStalling = NO;
            resourceLoader = [[MoonwakeSystemMediaLoader alloc] initWithStream:media.stream];
            asset = [resourceLoader makeAsset];
        }
        else
        {
            NSURL* url = [NSURL fileURLWithFileSystemRepresentation:media.file.getFullPathName().toRawUTF8()
                                                       isDirectory:NO relativeToURL:nil];
            asset = [AVURLAsset URLAssetWithURL:url options:@{
                AVURLAssetReferenceRestrictionsKey: @(AVAssetReferenceRestrictionForbidAll) }];
        }
        AVPlayerItem* item = [AVPlayerItem playerItemWithAsset:asset];
        events = [MoonwakePlayerEvents new];
        MoonwakePlayerEvents* current = events;
        auto* centre = [NSNotificationCenter defaultCenter];
        endObserver = [centre addObserverForName:AVPlayerItemDidPlayToEndTimeNotification
            object:item queue:nil usingBlock:^(NSNotification*) { current.ended = YES; }];
        failureObserver = [centre addObserverForName:AVPlayerItemFailedToPlayToEndTimeNotification
            object:item queue:nil usingBlock:^(NSNotification* notification) {
                NSError* error = notification.userInfo[AVPlayerItemFailedToPlayToEndTimeErrorKey];
                current.failure = error != nil ? error.localizedDescription
                                               : @"The system player could not finish this track.";
            }];
        if (startSeconds > 0.0) target = startSeconds;
        [player replaceCurrentItemWithPlayerItem:item];
        return juce::Result::ok();
    }

    void close() override
    {
        [player pause];
        [resourceLoader cancel];
        resourceLoader = nil;
        if (endObserver != nil) [[NSNotificationCenter defaultCenter] removeObserver:endObserver];
        if (failureObserver != nil) [[NSNotificationCenter defaultCenter] removeObserver:failureObserver];
        endObserver = nil;
        failureObserver = nil;
        [player.currentItem cancelPendingSeeks];
        [player replaceCurrentItemWithPlayerItem:nil];
        player = nil;
        events = nil;
        seekResult.reset();
        target.reset();
        wantsPlay = ready = false;
    }

    void setPlaying (bool play) override
    {
        wantsPlay = play;
        if (! play) [player pause];
        else if (ready && events.failure == nil && ! events.ended) [player play];
    }

    bool seek (double seconds) override
    {
        if (player == nil || ! std::isfinite (seconds) || events.failure != nil) return false;
        [player pause];
        [player.currentItem cancelPendingSeeks];
        ready = false;
        events.ended = NO;
        seekResult.reset();
        target = juce::jmax (0.0, seconds);
        return true;
    }

    void setGain (double value) override
    {
        gain = static_cast<float> (juce::jlimit (0.0, 1.0, value));
        player.volume = gain;
    }

    juce::Result setDevice (const SystemPlaybackDevice& device) override
    {
        NSString* identifier = nil;
        if (! device.followsSystemDefault)
        {
            identifier = [NSString stringWithUTF8String:device.identifier.toRawUTF8()];
            const auto uid = (__bridge CFStringRef) identifier;
            AudioObjectPropertyAddress address { kAudioHardwarePropertyTranslateUIDToDevice,
                kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
            AudioDeviceID output = kAudioObjectUnknown;
            UInt32 size = sizeof (output);
            if (identifier.length == 0
                || AudioObjectGetPropertyData (kAudioObjectSystemObject, &address, sizeof (uid),
                                               &uid, &size, &output) != noErr
                || output == kAudioObjectUnknown)
            {
                return juce::Result::fail ("The selected system playback output is unavailable.");
            }
        }
        player.audioOutputDeviceUniqueID = identifier;
        return juce::Result::ok();
    }

    SystemPlaybackStatus poll() override
    {
        SystemPlaybackStatus status;
        if (player == nil) return status;
        AVPlayerItem* item = player.currentItem;
        if (item.status == AVPlayerItemStatusFailed || player.status == AVPlayerStatusFailed)
        {
            NSError* error = item.error != nil ? item.error : player.error;
            events.failure = error != nil ? error.localizedDescription : @"The system player could not open this track.";
        }

        status.durationSeconds = secondsOf (item.duration);
        if (item.status == AVPlayerItemStatusReadyToPlay && events.failure == nil && ! ready)
        {
            if (target.has_value() && ! seekResult)
            {
                auto seconds = *target;
                if (status.durationSeconds > 0.0) seconds = juce::jmin (seconds, status.durationSeconds);
                auto completion = std::make_shared<std::atomic<int>> (0);
                seekResult = completion;
                [player seekToTime:CMTimeMakeWithSeconds (seconds, 1000000000)
                    toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero completionHandler:^(BOOL finished) {
                        completion->store (finished ? 1 : -1);
                    }];
            }
            const auto result = seekResult ? seekResult->load() : 1;
            if (result < 0)
                events.failure = @"The system player could not seek to the requested position.";
            else if (result > 0)
            {
                target.reset();
                seekResult.reset();
                ready = true;
                if (wantsPlay) [player play];
            }
        }
        if (NSString* error = events.failure)
        {
            [player pause];
            status.error = juce::String::fromUTF8 (error.UTF8String);
            return status;
        }
        status.ready = ready;
        status.ended = ready && events.ended;
        status.buffering = ! ready || (wantsPlay && ! status.ended
                            && player.timeControlStatus == AVPlayerTimeControlStatusWaitingToPlayAtSpecifiedRate);
        status.positionSeconds = target.value_or (secondsOf (player.currentTime));
        return status;
    }

private:
    AVPlayer* player = nil;
    MoonwakeSystemMediaLoader* resourceLoader = nil;
    MoonwakePlayerEvents* events = nil;
    id endObserver = nil, failureObserver = nil;
    std::shared_ptr<std::atomic<int>> seekResult;
    std::optional<double> target;
    float gain = 1.0f;
    bool wantsPlay = false, ready = false;
};
} // namespace

std::unique_ptr<SystemPlaybackBackend> createSystemPlaybackBackend()
{
    return std::make_unique<MacSystemPlayback>();
}
