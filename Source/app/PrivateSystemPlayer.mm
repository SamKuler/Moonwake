#include "PrivateSystemPlayer.h"
#import "media/MediaSessionProtocol.h"

@interface MWSessionChangeReceiver : NSObject <MWSessionObserver>
@property (copy) void (^notify)();
@end
@implementation MWSessionChangeReceiver
- (void)sessionDidChange { if (self.notify) self.notify(); }
@end

namespace
{
using Status = SystemPlayerStatus;

// This connection belongs to the media worker. Never wait on the UI or audio thread.
class NativeSession final : public SystemPlayerAdapter
{
public:
    NativeSession (NSXPCListenerEndpoint* testEndpoint, std::unique_ptr<SystemPlayerAdapter> fallback)
        : endpoint (testEndpoint), players (std::move (fallback)) {}
    ~NativeSession() override { disconnect(); }

    void setChangeHandler (std::function<void()> changed) override
    {
        receiver.notify = ^{ changed(); };
        if (players) players->setChangeHandler (std::move (changed));
    }

    void reset() override
    {
        disconnect();
        if (players) players->reset();
        usingPlayer = false;
    }

    SystemPlayerUpdate read (const juce::String& preferred) override
    {
        @autoreleasepool
        {
            if (preferred.isNotEmpty())
            {
                usingPlayer = players != nullptr;
                return players ? players->read (preferred) : SystemPlayerUpdate {};
            }
            auto session = readSession();
            const auto status = session.diagnostics.session;
            if (players && (status != Status::playing || ! hasClock (session)))
            {
                // With an active session, only its owner can supply a missing clock.
                // This adapter queries authorised Apple Events targets only.
                const auto owner = status == Status::playing || status == Status::noMedia
                    ? session.fields["bundleIdentifier"].toString() : juce::String {};
                auto player = players->read (owner);
                const auto candidate = player.diagnostics.publicPlayer;
                session.diagnostics.publicPlayer = candidate;
                const bool matchesOwner = owner.isEmpty() || player.fields["bundleIdentifier"].toString() == owner;
                const auto artist = session.fields["artist"].toString();
                const bool betterClock = candidate == status && ! hasClock (session) && hasClock (player)
                    && player.fields["bundleIdentifier"] == session.fields["bundleIdentifier"]
                    && player.fields["title"] == session.fields["title"]
                    && (artist.isEmpty() || player.fields["artist"].toString().isEmpty()
                        || artist == player.fields["artist"].toString());
                if (matchesOwner && ((status != Status::playing && status != Status::paused)
                    || SystemPlayers::prefer (candidate, status) || betterClock))
                {
                    usingPlayer = true;
                    previousFields.clear();
                    player.diagnostics = session.diagnostics;
                    return player;
                }
            }
            if (players) players->reset();
            // The service sends artwork only on change. Republish it once
            // when a hidden session becomes visible again.
            if (usingPlayer && token && cover && ! session.fields.contains ("artworkData"))
                session.fields.set ("artworkData", juce::var (cover.bytes, cover.length));
            usingPlayer = false;
            if (token)
            {
                session.diagnostics.sessionSelected = true;
                publishChanges (session);
            }
            else previousFields.clear();
            return session;
        }
    }

private:
    void publishChanges (SystemPlayerUpdate& session)
    {
        // Repeated snapshots can carry the same time anchor for many seconds.
        // Only advance the anchor when the source changes it or seeks.
        auto& fields = session.fields;
        juce::NamedValueSet next;
        for (int i = 0; i < fields.size(); ++i)
            if (fields.getName (i) != juce::Identifier ("artworkData"))
                next.set (fields.getName (i), fields.getValueAt (i));
        if (! previousFields.isEmpty())
        {
            session.diff = true;
            const bool newTime = previousFields["elapsedTimeMicros"] != next["elapsedTimeMicros"]
                              || previousFields["timestampEpochMicros"] != next["timestampEpochMicros"]
                              || previousFields["playing"] != next["playing"]
                              || previousFields["playbackRate"] != next["playbackRate"];
            for (int i = 0; i < previousFields.size(); ++i)
            {
                const auto key = previousFields.getName (i);
                if (! next.contains (key)) fields.set (key, juce::var {});
                else if (newTime && (key == juce::Identifier ("elapsedTimeMicros")
                                  || key == juce::Identifier ("timestampEpochMicros"))) continue;
                else if (previousFields[key] == next[key]) fields.remove (key);
            }
        }
        previousFields = std::move (next);
    }

    static bool hasClock (const SystemPlayerUpdate& update)
    {
        return update.fields.contains ("elapsedTimeMicros") && (double) update.fields["durationMicros"] > 0;
    }

    void disconnect()
    {
        [connection invalidate];
        connection = nil;
        token = nil;
        cover = nil;
        previousFields.clear();
        retryAt = 0;
    }

    SystemPlayerUpdate readSession()
    {
        SystemPlayerUpdate update;
        auto& status = update.diagnostics.session;
        if (juce::Time::getMillisecondCounterHiRes() < retryAt)
        {
            status = lastFailure;
            return update;
        }

        if (! connection)
        {
            connection = endpoint ? [[NSXPCConnection alloc] initWithListenerEndpoint:endpoint]
                                  : [[NSXPCConnection alloc] initWithServiceName:MWSessionServiceName];
            connection.remoteObjectInterface = MWSessionInterface();
            connection.exportedInterface = [NSXPCInterface interfaceWithProtocol:@protocol(MWSessionObserver)];
            connection.exportedObject = receiver;
            [connection resume];
        }
        NSString* previous = token;
        token = nil;
        auto done = dispatch_semaphore_create (0);
        __block NSDictionary* fields = nil;
        __block MWReadState state = MWReadState::unsupported;
        [proxy (done) snapshot:^(MWReadState value, NSDictionary* snapshot)
        {
            state = value;
            fields = snapshot;
            dispatch_semaphore_signal (done);
        }];
        const bool replied = completed (done);
        if (replied)
        {
            update.diagnostics.pathBased = [fields[@"pathBased"] boolValue];
            update.diagnostics.stateReported = [fields[@"stateReported"] boolValue];
            update.diagnostics.hasSessionItem = [fields[@"hasItem"] boolValue];
            update.diagnostics.hasSessionInfo = [fields[@"hasInfo"] boolValue];
        }

        switch (replied ? state : MWReadState::timedOut)
        {
            case MWReadState::missing: status = Status::noSession; break;
            case MWReadState::empty:
                status = Status::noMedia;
                if (NSString* owner = fields[@"activeOwner"])
                    update.fields.set ("bundleIdentifier", juce::String::fromUTF8 (owner.UTF8String));
                break;
            case MWReadState::changed: status = Status::changed; break;
            case MWReadState::timedOut: status = Status::timedOut; break;
            case MWReadState::unsupported: status = Status::unavailable; break;
            case MWReadState::available:
            {
                token = fields[@"token"];
                if (! [token isEqualToString:previous])
                {
                    cover = nil;
                    previousFields.clear();
                }
                NSData* artwork = fields[@"artworkData"];
                if (artwork) cover = artwork.length ? artwork : nil;
                auto& values = update.fields;
                for (NSString* key in fields)
                {
                    if ([key isEqualToString:@"token"] || [key isEqualToString:@"pathBased"]
                        || [key isEqualToString:@"hasItem"] || [key isEqualToString:@"hasInfo"]
                        || [key isEqualToString:@"stateReported"]) continue;
                    id value = fields[key];
                    const juce::Identifier name (juce::String::fromUTF8 (key.UTF8String));
                    if ([value isKindOfClass:NSString.class])
                        values.set (name, juce::String::fromUTF8 ([(NSString*)value UTF8String]));
                    else if ([value isKindOfClass:NSNumber.class])
                        values.set (name, [value doubleValue]);
                }
                if (artwork)
                    values.set ("artworkData", cover ? juce::var (cover.bytes, cover.length) : juce::var {});
                status = (bool) values["playing"] ? Status::playing : Status::paused;
                break;
            }
        }
        if (status == Status::timedOut || status == Status::unavailable)
        {
            disconnect();
            lastFailure = status;
            retryAt = juce::Time::getMillisecondCounterHiRes() + 5000;
        }
        return update;
    }

    bool send (const SystemNowPlayingSnapshot& snapshot, SystemMediaCommand operation, double position) override
    {
        if (usingPlayer) return players->send (snapshot, operation, position);
        @autoreleasepool { return sendSession (snapshot, operation, position); }
    }

    bool sendSession (const SystemNowPlayingSnapshot& snapshot, SystemMediaCommand operation, double position)
    {
        if (! token || ! snapshot.supports (operation)) return false;
        MWTransport command;
        switch (operation)
        {
            case SystemMediaCommand::previous: command = MWTransport::previous; break;
            case SystemMediaCommand::next: command = MWTransport::next; break;
            case SystemMediaCommand::togglePlayback: command = MWTransport::playPause; break;
            case SystemMediaCommand::toggleShuffle: command = MWTransport::shuffle; break;
            case SystemMediaCommand::cycleRepeat: command = MWTransport::repeat; break;
            case SystemMediaCommand::seek: command = MWTransport::seek; break;
        }
        __block BOOL sent = NO;
        auto done = dispatch_semaphore_create (0);
        [proxy (done) transport:command seconds:position token:token reply:^(BOOL accepted)
        {
            sent = accepted;
            dispatch_semaphore_signal (done);
        }];
        if (! completed (done)) { reset(); return false; }
        return sent;
    }

    id<MWSessionProtocol> proxy (dispatch_semaphore_t done)
    {
        return [connection remoteObjectProxyWithErrorHandler:^(NSError*) { dispatch_semaphore_signal (done); }];
    }

    static bool completed (dispatch_semaphore_t done)
    {
        return dispatch_semaphore_wait (done, dispatch_time (DISPATCH_TIME_NOW, 600 * NSEC_PER_MSEC)) == 0;
    }

    NSXPCListenerEndpoint* endpoint;
    std::unique_ptr<SystemPlayerAdapter> players;
    MWSessionChangeReceiver* receiver = [MWSessionChangeReceiver new];
    juce::NamedValueSet previousFields;
    bool usingPlayer = false;
    NSXPCConnection* connection = nil;
    NSString* token = nil;
    NSData* cover = nil;
    double retryAt = 0;
    Status lastFailure = Status::unavailable;
};
}

std::unique_ptr<SystemPlayerAdapter> createPrivateSystemPlayer (NSXPCListenerEndpoint* endpoint,
                                                              std::unique_ptr<SystemPlayerAdapter> players)
{
    return std::make_unique<NativeSession> (endpoint, std::move (players));
}
