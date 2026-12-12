#pragma once

#import <AppKit/AppKit.h>

// Leave the status button's view hierarchy and highlighted appearance to AppKit.
@interface MWMenuBarCaption : NSObject
- (instancetype)initWithButton:(NSButton*)button;
- (void)updateText:(NSString*)text reduceMotion:(BOOL)reduceMotion
     lyricProgress:(NSNumber*)progress atTime:(double)time;
- (void)advanceAtTime:(double)time lyricProgress:(NSNumber*)progress;
@end
