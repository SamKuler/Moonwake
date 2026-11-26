#pragma once
#import <Foundation/Foundation.h>

// Input JSON is supplied by the parent. The returned UTF-8 envelope fits the IPC limit.
NSData* runSourceScript (NSString* source, NSString* job);
