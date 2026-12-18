#import "MediaSessionReader.h"

@interface MWMediaListener : NSObject <NSXPCListenerDelegate>
@end
@implementation MWMediaListener
- (BOOL)listener:(NSXPCListener*)listener shouldAcceptNewConnection:(NSXPCConnection*)connection
{
    [[MWMediaSessionReader new] attachToConnection:connection];
    [connection resume];
    return YES;
}
@end

int main()
{
    @autoreleasepool
    {
        __attribute__((objc_precise_lifetime)) MWMediaListener* delegate = [MWMediaListener new];
        auto* listener = NSXPCListener.serviceListener;
        listener.delegate = delegate;
        [listener resume];
    }
    return 0;
}
