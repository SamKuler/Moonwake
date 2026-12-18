#pragma once
#import "MediaSessionProtocol.h"

@interface MWMediaSessionReader : NSObject <MWSessionProtocol>
- (instancetype)initWithRequestClass:(Class)request;
- (void)attachToConnection:(NSXPCConnection*)connection;
@end
