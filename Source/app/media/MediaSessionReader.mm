#import "MediaSessionReader.h"
#import "MediaChangeObserver.h"
#import <AppKit/AppKit.h>
#include <dlfcn.h>
#include <cmath>

// Resolve optional framework entry points only in the direct edition's service.
@protocol MWRequest <NSObject>
+ (id)localNowPlayingPlayerPath;
+ (id)localNowPlayingItem;
@end

namespace
{
using State = MWReadState;
using GetPid = void (*) (dispatch_queue_t, void (^)(int));
using GetInfo = void (*) (dispatch_queue_t, void (^)(NSDictionary*));
using GetPlaying = void (*) (dispatch_queue_t, void (^)(bool));
using Register = void (*) (dispatch_queue_t);
using Unregister = void (*) ();
using Send = bool (*) (int, id);
using Seek = void (*) (double);

struct Framework
{
    void* image = dlopen ("/System/Library/PrivateFrameworks/MediaRemote.framework/MediaRemote", RTLD_LOCAL | RTLD_LAZY);
    template<typename Function> Function load (const char* symbol) const
    {
        return image ? reinterpret_cast<Function> (dlsym (image, symbol)) : nullptr;
    }
    Class<MWRequest> request = (Class<MWRequest>) NSClassFromString (@"MRNowPlayingRequest");
    GetPid pid = load<GetPid> ("MRMediaRemoteGetNowPlayingApplicationPID");
    GetInfo info = load<GetInfo> ("MRMediaRemoteGetNowPlayingInfo");
    GetPlaying playing = load<GetPlaying> ("MRMediaRemoteGetNowPlayingApplicationIsPlaying");
    Register subscribe = load<Register> ("MRMediaRemoteRegisterForNowPlayingNotifications");
    Unregister unsubscribe = load<Unregister> ("MRMediaRemoteUnregisterForNowPlayingNotifications");
    Send send = load<Send> ("MRMediaRemoteSendCommand");
    Seek seek = load<Seek> ("MRMediaRemoteSetElapsedTime");
    dispatch_queue_t queue = dispatch_queue_create ("com.samkuler.moonwake.media-replies", DISPATCH_QUEUE_SERIAL);
};

const Framework& framework()
{
    static const Framework api;
    return api;
}

NSString* text (id value)
{
    if ([value isKindOfClass:NSNumber.class]) value = [value stringValue];
    return [value isKindOfClass:NSString.class] && [value length] <= 4096 ? value : @"";
}

double number (id value)
{
    const double n = [value isKindOfClass:NSNumber.class] ? [value doubleValue] : 0;
    return std::isfinite (n) && n > 0 ? n : 0;
}

id property (id object, NSString* key)
{
    return [object respondsToSelector:NSSelectorFromString (key)] ? [object valueForKey:key] : nil;
}

NSString* sourceForClient (id client)
{
    NSString* bundle = text (property (client, @"bundleIdentifier"));
    NSString* parent = text (property (client, @"parentApplicationBundleIdentifier"));
    if ([bundle isEqualToString:@"com.samkuler.moonwake"] || [parent isEqualToString:@"com.samkuler.moonwake"])
        return @"";
    return parent.length ? parent : bundle;
}

int legacyOwner()
{
    const auto& api = framework();
    __block int owner = 0;
    auto ready = dispatch_semaphore_create (0);
    api.pid (api.queue, ^(int value) { owner = value; dispatch_semaphore_signal (ready); });
    return dispatch_semaphore_wait (ready, dispatch_time (DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC)) == 0 ? owner : -1;
}

struct Session
{
    NSString* source = nil;
    NSString* itemID = nil;
    NSDictionary* info = nil;
    int pid = 0;
    bool modern = false;
    NSString* playerID = @"";
    NSNumber* playing = nil;
    bool hasItem = false;
    bool hasInfo = false;
};

NSDictionary* itemInfo (id item)
{
    id raw = property (item, @"nowPlayingInfo");
    id metadata = property (item, @"metadata");
    id nested = property (metadata, @"nowPlayingInfo");
    NSMutableDictionary* info = [nested isKindOfClass:NSDictionary.class] ? [nested mutableCopy] : [NSMutableDictionary dictionary];
    if ([raw isKindOfClass:NSDictionary.class]) [info addEntriesFromDictionary:raw];
    const auto fill = ^(NSString* name, NSString* field)
    {
        auto* key = [@"kMRMediaRemoteNowPlayingInfo" stringByAppendingString:name];
        if (! text (info[key]).length)
        {
            NSString* detail = text (property (metadata, field));
            if (detail.length) info[key] = detail;
        }
    };
    fill (@"Title", @"title");
    fill (@"Artist", @"trackArtistName");
    fill (@"Artist", @"albumArtistName");
    fill (@"Album", @"albumName");
    const auto timedField = ^(NSString* name, NSString* field)
    {
        auto* key = [@"kMRMediaRemoteNowPlayingInfo" stringByAppendingString:name];
        if ([info[key] isKindOfClass:NSNumber.class]
            || ! [property (metadata, [@"has" stringByAppendingString:name]) boolValue]) return;
        id n = property (metadata, field);
        if ([n isKindOfClass:NSNumber.class]) info[key] = n;
    };
    timedField (@"ElapsedTime", @"elapsedTime");
    timedField (@"Duration", @"duration");
    timedField (@"PlaybackRate", @"playbackRate");
    if (! info[@"kMRMediaRemoteNowPlayingInfoArtworkData"])
    {
        id bytes = property (property (item, @"artwork"), @"imageData");
        if ([bytes isKindOfClass:NSData.class]) info[@"kMRMediaRemoteNowPlayingInfoArtworkData"] = bytes;
    }
    return info;
}

State currentInfo (Session& session)
{
    const auto& api = framework();
    auto done = dispatch_semaphore_create (0);
    __block NSDictionary* info = nil;
    api.info (api.queue, ^(NSDictionary* value) { info = [value copy]; dispatch_semaphore_signal (done); });
    if (dispatch_semaphore_wait (done, dispatch_time (DISPATCH_TIME_NOW, 180 * NSEC_PER_MSEC))) return State::timedOut;
    session.hasInfo |= [info isKindOfClass:NSDictionary.class] && info.count > 0;
    if (! [info isKindOfClass:NSDictionary.class] || ! text (info[@"kMRMediaRemoteNowPlayingInfoTitle"]).length)
        return State::empty;
    session.info = info;
    return State::available;
}

using ReadPlaying = NSNumber* (^)();
State sessionByPath (Class<MWRequest> request, Session& session, bool canQueryInfo, ReadPlaying playing)
{
    if (! [request respondsToSelector:@selector(localNowPlayingPlayerPath)]
        || ! [request respondsToSelector:@selector(localNowPlayingItem)]) return State::unsupported;

    // A player path can identify a browser or a remote playback session even
    // when the legacy "now playing application" API reports a zero PID.
    id path = [request localNowPlayingPlayerPath];
    id first = property (path, @"client");
    auto* source = sourceForClient (first);
    if (source.length == 0) return State::missing;
    const int pid = [property (first, @"processIdentifier") intValue];
    NSString* playerID = text (property (property (path, @"player"), @"identifier"));
    id item = [request localNowPlayingItem];
    session.modern = true;
    session.hasItem = item != nil;
    session.info = itemInfo (item);
    session.hasInfo = session.info.count > 0;
    session.itemID = text (property (item, @"identifier"));
    auto result = State::available;
    if (! text (session.info[@"kMRMediaRemoteNowPlayingInfoTitle"]).length)
    {
        result = canQueryInfo ? currentInfo (session) : State::empty;
        session.itemID = @"";
    }
    session.playing = playing();
    id confirmed = [request localNowPlayingPlayerPath];
    id last = property (confirmed, @"client");
    if (! [source isEqualToString:sourceForClient (last)]
        || pid != [property (last, @"processIdentifier") intValue]
        || ! [playerID isEqualToString:text (property (property (confirmed, @"player"), @"identifier"))]
        || ! [text (property (first, @"bundleIdentifier")) isEqualToString:text (property (last, @"bundleIdentifier"))])
        return State::changed;
    session.source = source;
    session.pid = pid;
    session.playerID = playerID;
    return result;
}

State readSession (Session& session, Class<MWRequest> request, ReadPlaying playing)
{
    if (request) return sessionByPath (request, session, false, playing);
    const auto& api = framework();
    const auto initial = sessionByPath (api.request, session, api.info != nullptr, playing);
    if (session.modern || ! api.pid || ! api.info) return initial;
    const int pid = legacyOwner();
    if (pid < 0) return State::timedOut;
    if (pid == 0) return State::missing;
    auto* app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    NSString* source = app.bundleIdentifier;
    if (! source.length || [source isEqualToString:@"com.samkuler.moonwake"]) return State::missing;
    const auto state = currentInfo (session);
    if (state == State::timedOut) return state;
    session.playing = playing();
    const int confirmed = legacyOwner();
    if (confirmed < 0) return State::timedOut;
    if (app.terminated || confirmed != pid) return State::changed;
    session.source = source;
    session.itemID = @"";
    session.pid = pid;
    return state;
}

id value (const Session& session, NSString* key)
{
    return session.info[[@"kMRMediaRemoteNowPlayingInfo" stringByAppendingString:key]];
}

NSArray* identity (const Session& session)
{
    return @[ session.source, @(session.pid), session.playerID, session.itemID, text (value (session, @"UniqueIdentifier")),
              text (value (session, @"ContentItemIdentifier")), text (value (session, @"Title")),
              text (value (session, @"Artist")), text (value (session, @"Album")) ];
}
}

@implementation MWMediaSessionReader
{
    NSArray* _identity;
    NSString* _token;
    NSData* _cover;
    Class<MWRequest> _request;
    MWMediaChangeObserver* _changes;
}

- (instancetype)initWithRequestClass:(Class)request
{
    if ((self = [super init])) _request = (Class<MWRequest>)request;
    return self;
}

- (void)attachToConnection:(NSXPCConnection*)connection
{
    __weak NSXPCConnection* weak = connection;
    connection.remoteObjectInterface = [NSXPCInterface interfaceWithProtocol:@protocol(MWSessionObserver)];
    connection.exportedInterface = MWSessionInterface();
    connection.exportedObject = self;
    _changes = [[MWMediaChangeObserver alloc] initWithCenter:NSNotificationCenter.defaultCenter
        names:@[ @"kMRMediaRemoteNowPlayingInfoDidChangeNotification",
                 @"kMRMediaRemoteNowPlayingApplicationIsPlayingDidChangeNotification",
                 @"kMRMediaRemoteNowPlayingApplicationDidChangeNotification" ]
        changed:^{
            id<MWSessionObserver> observer = [weak remoteObjectProxy];
            [observer sessionDidChange];
        }];
    if (! _request)
    {
        // Registration is process-wide. Connections may overlap during reconnection.
        static dispatch_once_t once;
        dispatch_once (&once, ^{
            const auto& api = framework();
            if (api.subscribe && api.unsubscribe)
            {
                api.subscribe (api.queue);
                atexit ([] { framework().unsubscribe(); });
            }
        });
    }
}

- (NSNumber*)applicationPlaying
{
    const auto& api = framework();
    if (! api.playing || _request) return nil;
    __block BOOL playing = NO;
    auto done = dispatch_semaphore_create (0);
    api.playing (api.queue, ^(bool active) { playing = active; dispatch_semaphore_signal (done); });
    if (dispatch_semaphore_wait (done, dispatch_time (DISPATCH_TIME_NOW, 75 * NSEC_PER_MSEC))) return nil;
    return @(playing);
}

- (void)snapshot:(void (^)(MWReadState, NSDictionary*))reply
{
    @autoreleasepool
    {
        Session session;
        auto state = readSession (session, _request, ^{ return [self applicationPlaying]; });
        NSString* title = text (value (session, @"Title"));
        if (state == State::available && title.length == 0) state = State::empty;
        if (state != State::available)
        {
            _identity = nil;
            _token = nil;
            _cover = nil;
            NSMutableDictionary* fields = [@{ @"pathBased": @(session.modern), @"hasItem": @(session.hasItem),
                @"hasInfo": @(session.hasInfo), @"stateReported": @(session.playing != nil) } mutableCopy];
            if (state == State::empty && session.playing.boolValue && session.source.length)
                fields[@"activeOwner"] = session.source;
            reply (state, fields);
            return;
        }

        auto* key = identity (session);
        if (! [_identity isEqual:key])
        {
            _identity = key;
            _token = NSUUID.UUID.UUIDString;
            _cover = nil;
        }

        const auto& api = framework();
        const auto rate = number (value (session, @"PlaybackRate"));
        const bool active = session.playing ? session.playing.boolValue : rate > 0;
        const auto duration = number (value (session, @"Duration"));
        const bool skipBlocked = number (value (session, @"ProhibitsSkip")) > 0;
        id position = value (session, @"ElapsedTime");
        const bool timed = [position isKindOfClass:NSNumber.class] && std::isfinite ([position doubleValue])
                        && [position doubleValue] >= 0;
        NSString* content = text (value (session, @"ContentItemIdentifier"));
        NSMutableDictionary* fields = [@{
            @"token": _token, @"pathBased": @(session.modern),
            @"hasItem": @(session.hasItem), @"hasInfo": @(session.hasInfo),
            @"stateReported": @(session.playing != nil),
            @"bundleIdentifier": session.source, @"title": title,
            @"artist": text (value (session, @"Artist")), @"album": text (value (session, @"Album")),
            @"uniqueIdentifier": text (value (session, @"UniqueIdentifier")),
            @"contentItemIdentifier": content.length ? content : session.itemID,
            @"playbackRate": @(active ? (rate > 0 ? rate : 1.0) : 0.0), @"playing": @(active),
            @"durationMicros": @(duration * 1.0e6),
            @"prohibitsPlayPause": @(api.send == nullptr),
            @"prohibitsSkip": @(! api.send || skipBlocked),
            @"prohibitsSeek": @(! api.seek || ! timed || skipBlocked)
        } mutableCopy];
        if (timed)
        {
            fields[@"elapsedTimeMicros"] = @(number (position) * 1.0e6);
            id timestamp = value (session, @"Timestamp");
            if ([timestamp isKindOfClass:NSDate.class])
                fields[@"timestampEpochMicros"] = @([(NSDate*)timestamp timeIntervalSince1970] * 1.0e6);
        }
        if (api.send)
        {
            fields[@"shuffleMode"] = @(number (value (session, @"ShuffleMode")));
            fields[@"repeatMode"] = @(number (value (session, @"RepeatMode")));
        }
        id data = value (session, @"ArtworkData");
        NSData* cover = [data isKindOfClass:NSData.class] && [data length] > 0 && [data length] <= 8 * 1024 * 1024 ? data : nil;
        if (cover != _cover && ! [cover isEqualToData:_cover])
        {
            _cover = [cover copy];
            fields[@"artworkData"] = _cover ? _cover : [NSData data];
        }
        reply (state, fields);
    }
}

- (void)transport:(MWTransport)command seconds:(double)seconds token:(NSString*)token reply:(void (^)(BOOL))reply
{
    @autoreleasepool
    {
        Session session;
        if (_request || ! [_token isEqualToString:token] || readSession (session, nil, ^NSNumber* { return nil; }) != State::available
            || ! [_identity isEqual:identity (session)]) return reply (NO);
        if ((command == MWTransport::previous || command == MWTransport::next)
            && number (value (session, @"ProhibitsSkip")) > 0) return reply (NO);
        const auto& api = framework();
        if (command == MWTransport::seek)
        {
            if (! api.seek || ! std::isfinite (seconds) || seconds < 0 || seconds > number (value (session, @"Duration"))
                || number (value (session, @"ProhibitsSkip")) > 0) return reply (NO);
            api.seek (seconds);
            return reply (YES);
        }
        if (! api.send) return reply (NO);
        switch (command)
        {
            case MWTransport::previous: return reply (api.send (5, nil));
            case MWTransport::next: return reply (api.send (4, nil));
            case MWTransport::playPause: return reply (api.send (2, nil));
            case MWTransport::shuffle: return reply (api.send (6, nil));
            case MWTransport::repeat: return reply (api.send (7, nil));
            case MWTransport::seek: break;
        }
        reply (NO);
    }
}
@end
