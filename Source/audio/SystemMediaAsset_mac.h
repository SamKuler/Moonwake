#pragma once
#include "audio/SystemMediaSource.h"
#import <AVFoundation/AVFoundation.h>

// The owner retains this resource loader for the lifetime of the returned asset.
@interface MoonwakeSystemMediaLoader : NSObject <AVAssetResourceLoaderDelegate>
- (instancetype)initWithStream:(std::shared_ptr<SystemMediaStream>)stream;
- (AVURLAsset*)makeAsset;
- (void)cancel;
@end
