#import "MediaChangeObserver.h"

@implementation MWMediaChangeObserver
{
    NSNotificationCenter* _center;
    void (^_changed)();
    BOOL _pending;
}

- (instancetype)initWithCenter:(NSNotificationCenter*)center
                         names:(NSArray<NSString*>*)names
                       changed:(void (^)(void))changed
{
    if ((self = [super init]))
    {
        _center = center;
        _changed = [changed copy];
        for (NSString* name in names)
            [_center addObserver:self selector:@selector(receive:) name:name object:nil];
    }
    return self;
}

- (void)dealloc
{
    [_center removeObserver:self];
}

- (void)receive:(NSNotification*)notification
{
    @synchronized (self)
    {
        if (_pending) return;
        _pending = YES;
    }
    // Notifications are only wake-ups. Read metadata from the selected
    // provider after its title, playback state and clock have settled.
    __weak MWMediaChangeObserver* weak = self;
    dispatch_after (dispatch_time (DISPATCH_TIME_NOW, 70 * NSEC_PER_MSEC),
                    dispatch_get_global_queue (QOS_CLASS_USER_INITIATED, 0), ^{
        MWMediaChangeObserver* observer = weak;
        if (! observer) return;
        @synchronized (observer) { observer->_pending = NO; }
        observer->_changed();
    });
}
@end
