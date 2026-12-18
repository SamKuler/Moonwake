#pragma once
#import <Foundation/Foundation.h>

static NSString* const MWSessionServiceName = @"com.samkuler.moonwake.media-session";

enum class MWReadState : NSInteger { available, missing, empty, unsupported, changed, timedOut };
enum class MWTransport : NSInteger { previous, next, playPause, shuffle, repeat, seek };

@protocol MWSessionObserver
- (void)sessionDidChange;
@end

@protocol MWSessionProtocol
- (void)snapshot:(void (^)(MWReadState, NSDictionary*))reply;
- (void)transport:(MWTransport)command seconds:(double)seconds token:(NSString*)token reply:(void (^)(BOOL))reply;
@end

inline NSXPCInterface* MWSessionInterface()
{
    auto* api = [NSXPCInterface interfaceWithProtocol:@protocol(MWSessionProtocol)];
    [api setClasses:[NSSet setWithObjects:NSDictionary.class, NSString.class, NSNumber.class, NSData.class, nil]
        forSelector:@selector(snapshot:) argumentIndex:1 ofReply:YES];
    return api;
}
