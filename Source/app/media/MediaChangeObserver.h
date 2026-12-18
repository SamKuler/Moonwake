#pragma once
#import <Foundation/Foundation.h>

@interface MWMediaChangeObserver : NSObject
- (instancetype)initWithCenter:(NSNotificationCenter*)center
                         names:(NSArray<NSString*>*)names
                       changed:(void (^)(void))changed;
@end
