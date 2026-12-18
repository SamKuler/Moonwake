#include "app/PrivateSystemPlayer.h"
#import "app/media/MediaSessionReader.h"
#import "app/media/MediaChangeObserver.h"

@interface MWFixturePath : NSObject
@property (copy) NSString* bundleIdentifier;
@property (copy) NSString* parentApplicationBundleIdentifier;
@property (copy) NSString* identifier;
@property (copy) NSDictionary* nowPlayingInfo;
@property (strong) MWFixturePath* metadata;
@property (strong) MWFixturePath* player;
@property (copy) NSString* title;
@property (copy) NSString* trackArtistName;
@property BOOL hasElapsedTime, hasPlaybackRate, hasDuration;
@property double elapsedTime, duration;
@property float playbackRate;
@property int processIdentifier;
@end

@implementation MWFixturePath
- (MWFixturePath*)client { return self; }
@end

static MWFixturePath* current;
static MWFixturePath* replacement;
static NSNumber* reportedPlaying;

@interface MWFixtureReader : MWMediaSessionReader
@end
@implementation MWFixtureReader
- (NSNumber*)applicationPlaying { return reportedPlaying; }
@end

@interface MWFixtureRequest : NSObject
@end

@implementation MWFixtureRequest
+ (id)localNowPlayingPlayerPath { return current; }
+ (id)localNowPlayingItem
{
    auto* item = current;
    if (replacement) { current = replacement; replacement = nil; }
    return item;
}
@end

@interface MWFixtureListener : NSObject <NSXPCListenerDelegate>
@property (nonatomic) BOOL stall;
@end

@interface MWStalledReader : NSObject <MWSessionProtocol>
@end
@implementation MWStalledReader
- (void)snapshot:(void (^)(MWReadState, NSDictionary*))reply
{
    dispatch_after (dispatch_time (DISPATCH_TIME_NOW, 850 * NSEC_PER_MSEC), dispatch_get_global_queue (0, 0),
                    ^{ reply (MWReadState::missing, @{}); });
}
- (void)transport:(MWTransport)command seconds:(double)seconds token:(NSString*)token reply:(void (^)(BOOL))reply
{
    reply (NO);
}
@end

@implementation MWFixtureListener
- (BOOL)listener:(NSXPCListener*)listener shouldAcceptNewConnection:(NSXPCConnection*)connection
{
    if (_stall)
    {
        connection.exportedInterface = MWSessionInterface();
        connection.exportedObject = [MWStalledReader new];
    }
    else
        [[[MWFixtureReader alloc] initWithRequestClass:MWFixtureRequest.class] attachToConnection:connection];
    [connection resume];
    return YES;
}
@end

namespace
{
MWFixturePath* track (NSString* source, NSString* item)
{
    auto* path = [MWFixturePath new];
    path.bundleIdentifier = source;
    path.identifier = item;
    path.nowPlayingInfo = @{
        @"kMRMediaRemoteNowPlayingInfoTitle": @"Daybreak",
        @"kMRMediaRemoteNowPlayingInfoArtist": @"Ensemble",
        @"kMRMediaRemoteNowPlayingInfoAlbum": @"First light",
        @"kMRMediaRemoteNowPlayingInfoDuration": @165,
        @"kMRMediaRemoteNowPlayingInfoElapsedTime": @12.75,
        @"kMRMediaRemoteNowPlayingInfoPlaybackRate": @1
    };
    return path;
}

struct AuthorisedPlayer final : SystemPlayerAdapter
{
    SystemPlayerUpdate result;
    juce::String requested;
    int reads = 0;
    void reset() override {}
    SystemPlayerUpdate read (const juce::String& preferred) override
    {
        ++reads;
        requested = preferred;
        return result;
    }
    bool send (const SystemNowPlayingSnapshot& state, SystemMediaCommand, double) override
    {
        return state.source == result.fields["bundleIdentifier"].toString();
    }
};

class MediaSessionTests final : public juce::UnitTest
{
public:
    MediaSessionTests() : UnitTest ("Direct media session", "media") {}
    void runTest() override
    {
        @autoreleasepool
        {
            beginTest ("A change burst wakes the reader once, and closing the observer cancels pending delivery");
            auto* center = [NSNotificationCenter new];
            auto signal = dispatch_semaphore_create (0);
            __attribute__((objc_precise_lifetime)) MWMediaChangeObserver* changes = [[MWMediaChangeObserver alloc] initWithCenter:center
                names:@[ @"recording", @"transport" ] changed:^{ dispatch_semaphore_signal (signal); }];
            __weak MWMediaChangeObserver* subscription = changes;
            for (int i = 0; i < 8; ++i)
                [center postNotificationName:(i % 2 ? @"recording" : @"transport") object:nil];
            expect (dispatch_semaphore_wait (signal, dispatch_time (DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC)) == 0);
            [center postNotificationName:@"recording" object:nil];
            changes = nil;
            expect (subscription == nil);
            expect (dispatch_semaphore_wait (signal, dispatch_time (DISPATCH_TIME_NOW, 160 * NSEC_PER_MSEC)) != 0);

            auto* listener = NSXPCListener.anonymousListener;
            auto* delegate = [MWFixtureListener new];
            listener.delegate = delegate;
            [listener resume];
            const juce::ScopeGuard close ([&] { [listener invalidate]; current = replacement = nil; });
            auto reader = createPrivateSystemPlayer (listener.endpoint);
            SystemNowPlayingProjection projection;
            using Status = SystemPlayerStatus;

            beginTest ("A session with no application PID still supplies a stable recording and clock over XPC");
            current = track (@"org.example.stream", @"live-1");
            auto state = projection.apply (reader->read ({}));
            expect (state->hasMedia() && state->source == "org.example.stream" && state->title == "Daybreak");
            expect (state->playing && state->diagnostics.pathBased && state->diagnostics.session == Status::playing);
            expectWithinAbsoluteError (state->durationSeconds, 165.0, 0.0001);
            expectWithinAbsoluteError (state->positionAt (state->sampledAtSeconds + 0.2), 12.95, 0.0001);
            const auto original = state->identity;
            NSMutableDictionary* paused = current.nowPlayingInfo.mutableCopy;
            paused[@"kMRMediaRemoteNowPlayingInfoPlaybackRate"] = @0;
            paused[@"kMRMediaRemoteNowPlayingInfoProhibitsSkip"] = @YES;
            current.nowPlayingInfo = paused;
            state = projection.apply (reader->read ({}));
            expect (state->identity == original && ! state->playing && ! state->canSeek && ! state->canSkip);
            expectWithinAbsoluteError (state->positionAt (state->sampledAtSeconds + 4), 12.75, 0.0001);
            current = track (@"org.example.stream", @"live-2");
            expect (projection.apply (reader->read ({}))->identity != original);

            beginTest ("The reported transport state takes priority over a stale or missing playback rate");
            reportedPlaying = @NO;
            state = projection.apply (reader->read ({}));
            expect (! state->playing && state->diagnostics.session == Status::paused);
            NSMutableDictionary* noRate = current.nowPlayingInfo.mutableCopy;
            [noRate removeObjectForKey:@"kMRMediaRemoteNowPlayingInfoPlaybackRate"];
            current.nowPlayingInfo = noRate;
            reportedPlaying = @YES;
            state = projection.apply (reader->read ({}));
            expect (state->playing && state->diagnostics.session == Status::playing);
            expectWithinAbsoluteError (state->positionAt (state->sampledAtSeconds + 1), 13.75, 0.001);
            reportedPlaying = nil;

            beginTest ("Unchanged session samples do not rewind the running clock, and a new seek still applies");
            current = track (@"org.example.stream", @"live-3");
            state = projection.apply (reader->read ({}));
            const auto repeated = reader->read ({});
            expect (repeated.diff && ! repeated.fields.contains ("elapsedTimeMicros"));
            const auto resumed = projection.apply (repeated);
            expectWithinAbsoluteError (resumed->positionSeconds, state->positionAt (resumed->sampledAtSeconds), 0.000001);
            NSMutableDictionary* seek = current.nowPlayingInfo.mutableCopy;
            seek[@"kMRMediaRemoteNowPlayingInfoElapsedTime"] = @2.5;
            current.nowPlayingInfo = seek;
            expectWithinAbsoluteError (projection.apply (reader->read ({}))->positionSeconds, 2.5, 0.001);

            beginTest ("Structured item metadata can supply timing when the legacy dictionary is empty");
            current.nowPlayingInfo = @{};
            current.metadata = [MWFixturePath new];
            current.metadata.title = @"Second light";
            current.metadata.trackArtistName = @"A duo";
            current.metadata.hasElapsedTime = current.metadata.hasDuration = current.metadata.hasPlaybackRate = YES;
            current.metadata.elapsedTime = 45.5;
            current.metadata.playbackRate = 1.25f;
            current.metadata.duration = 180;
            state = projection.apply (reader->read ({}));
            expect (state->title == "Second light" && state->artist == "A duo" && state->playing);
            expectWithinAbsoluteError (state->positionAt (state->sampledAtSeconds + 2), 48.0, 0.0001);
            current.metadata.hasElapsedTime = NO;
            state = projection.apply (reader->read ({}));
            expect (! state->canSeek);
            current.metadata.nowPlayingInfo = @{@"kMRMediaRemoteNowPlayingInfoElapsedTime": @62.25};
            state = projection.apply (reader->read ({}));
            expectWithinAbsoluteError (state->positionSeconds, 62.25, 0.001);
            current.metadata.title = nil;
            state = projection.apply (reader->read ({}));
            expect (! state->hasMedia() && state->diagnostics.pathBased && state->diagnostics.session == Status::noMedia);
            current = track (@"org.example.stream", @"live-3");
            beginTest ("Discard mixed snapshots on source change, suppress self playback and recover after an empty session");
            replacement = track (@"org.example.browser.helper", @"movie");
            replacement.parentApplicationBundleIdentifier = @"org.example.browser";
            auto changed = projection.apply (reader->read ({}));
            expect (! changed->hasMedia() && changed->diagnostics.session == Status::changed);
            expect (projection.apply (reader->read ({}))->source == "org.example.browser");
            current.player = track (@"org.example.browser", @"tab-a");
            replacement = track (current.bundleIdentifier, current.identifier);
            replacement.parentApplicationBundleIdentifier = current.parentApplicationBundleIdentifier;
            replacement.player = track (@"org.example.browser", @"tab-b");
            expect (reader->read ({}).diagnostics.session == Status::changed);
            current.parentApplicationBundleIdentifier = @"com.samkuler.moonwake";
            expect (! projection.apply (reader->read ({}))->hasMedia());
            current = nil;
            expect (reader->read ({}).diagnostics.session == Status::noSession);
            current = track (@"org.example.player", @"clip");
            expect (projection.apply (reader->read ({}))->hasMedia());

            beginTest ("A media notification wakes the worker before its next polling interval");
            {
                SystemNowPlayingService service (createPrivateSystemPlayer (listener.endpoint));
                const auto waitForItem = [&] (const juce::String& id, double limit)
                {
                    const auto until = juce::Time::getMillisecondCounterHiRes() + limit;
                    while (! service.snapshot()->identity.contains (id)
                           && juce::Time::getMillisecondCounterHiRes() < until)
                        juce::Thread::sleep (5);
                    return service.snapshot()->identity.contains (id);
                };
                service.setEnabled (true);
                expect (waitForItem ("clip", 2000));
                current = track (@"org.example.player", @"next-recording");
                for (int i = 0; i < 8; ++i)
                    [NSNotificationCenter.defaultCenter postNotificationName:@"kMRMediaRemoteNowPlayingInfoDidChangeNotification" object:nil];
                expect (waitForItem ("next-recording", 500));
                service.setEnabled (false);
                expect (! service.snapshot()->hasMedia());
            }

            beginTest ("An incomplete active session can recover its clock only from the matching player and track");
            auto authorised = std::make_unique<AuthorisedPlayer>();
            auto& player = *authorised;
            auto automatic = createPrivateSystemPlayer (listener.endpoint, std::move (authorised));
            current = track (@"com.apple.Music", @"music-1");
            state = projection.apply (automatic->read ({}));
            expect (state->source == "com.apple.Music" && state->diagnostics.session == Status::playing && player.reads == 0);
            NSMutableDictionary* incomplete = current.nowPlayingInfo.mutableCopy;
            [incomplete removeObjectForKey:@"kMRMediaRemoteNowPlayingInfoElapsedTime"];
            current.nowPlayingInfo = incomplete;
            player.result.diagnostics.publicPlayer = Status::playing;
            player.result.fields.set ("bundleIdentifier", "com.spotify.client");
            player.result.fields.set ("title", "Daybreak");
            player.result.fields.set ("elapsedTimeMicros", 8250000);
            player.result.fields.set ("durationMicros", 165000000);
            player.result.fields.set ("playing", true);
            state = projection.apply (automatic->read ({}));
            expect (player.requested == "com.apple.Music" && state->source == "com.apple.Music" && ! state->canSeek);
            player.result.fields.set ("bundleIdentifier", "com.apple.Music");
            player.result.fields.set ("title", "Another song");
            expect (! projection.apply (automatic->read ({}))->canSeek);
            player.result.fields.set ("title", "Daybreak");
            player.result.fields.set ("artist", "Another ensemble");
            expect (! projection.apply (automatic->read ({}))->hasPosition);
            player.result.fields.set ("artist", "Ensemble");
            state = projection.apply (automatic->read ({}));
            expect (state->canSeek && state->diagnostics.pathBased && state->diagnostics.publicPlayer == Status::playing);
            expectWithinAbsoluteError (state->positionSeconds, 8.25, 0.001);
            if (state->canSeek) expect (automatic->send (*state, SystemMediaCommand::seek, 1));

            beginTest ("A confirmed active owner with no title cannot borrow another player's song");
            current = track (@"com.spotify.client", @"stream");
            current.nowPlayingInfo = @{};
            reportedPlaying = @YES;
            state = projection.apply (automatic->read ({}));
            expect (! state->hasMedia() && state->diagnostics.session == Status::noMedia);
            player.result.fields.set ("bundleIdentifier", "com.spotify.client");
            state = projection.apply (automatic->read ({}));
            expect (state->source == "com.spotify.client" && state->hasPosition && ! state->diagnostics.sessionSelected);
            reportedPlaying = nil;
            player.result.fields.set ("bundleIdentifier", "com.apple.Music");

            beginTest ("A hidden paused player restores its artwork once after the foreground player stops");
            current = track (@"org.example.stream", @"paused-1");
            NSMutableDictionary* hidden = current.nowPlayingInfo.mutableCopy;
            hidden[@"kMRMediaRemoteNowPlayingInfoPlaybackRate"] = @0;
            hidden[@"kMRMediaRemoteNowPlayingInfoArtworkData"] = [NSData dataWithBytes:"abc" length:3];
            current.nowPlayingInfo = hidden;
            expect (projection.apply (automatic->read ({}))->source == "com.apple.Music" && player.requested.isEmpty());
            player.result = {};
            player.result.diagnostics.publicPlayer = Status::notRunning;
            const auto restored = automatic->read ({});
            const auto* cover = restored.fields["artworkData"].getBinaryData();
            expect (cover && cover->matches ("abc", 3));
            expect (restored.diagnostics.session == Status::paused && ! automatic->read ({}).fields.contains ("artworkData"));
            automatic->reset();
            expect (automatic->read ("com.spotify.client").diagnostics.session == Status::skipped
                    && player.requested == "com.spotify.client");

            beginTest ("Timeout drops the connection and suppresses immediate retries, then a reset reconnects");
            delegate.stall = YES;
            reader->reset();
            expect (reader->read ({}).diagnostics.session == Status::timedOut);
            delegate.stall = NO;
            expect (reader->read ({}).diagnostics.session == Status::timedOut);
            reader->reset();
            expect (projection.apply (reader->read ({}))->hasMedia());
        }
    }
};

MediaSessionTests tests;
}
