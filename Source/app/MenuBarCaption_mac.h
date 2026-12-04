#pragma once

#import <AppKit/AppKit.h>

// A non-interactive text viewport layered over the native status button.
@interface MWMenuBarCaption : NSView
- (void)updateForButton:(NSButton*)button text:(NSString*)text reduceMotion:(BOOL)reduceMotion;
- (void)setMenuTracking:(BOOL)tracking;
@end
