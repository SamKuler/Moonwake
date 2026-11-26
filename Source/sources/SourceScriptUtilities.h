#pragma once
#import <JavaScriptCore/JavaScriptCore.h>

namespace sourceScript
{
NSString* boundedString (JSValue*, NSUInteger maximum);
NSData* readBytes (JSValue*, size_t maximum);
JSValue* makeBytes (JSContext*, NSData*);
JSValue* raise (NSString*);
NSDictionary* utilityFunctions();
}
