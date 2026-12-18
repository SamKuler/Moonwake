#pragma once

#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>

namespace PlayerAppleEvents
{
inline NSAppleEventDescriptor* property (NSAppleEventDescriptor* container, OSType code)
{
    if (! container) return nil;
    auto* key = [NSAppleEventDescriptor descriptorWithTypeCode:code];
    AEDesc owner = *container.aeDesc, data = *key.aeDesc, spec {};
    if (CreateObjSpecifier (cProperty, &owner, formPropertyID, &data, false, &spec) != noErr) return nil;
    return [[NSAppleEventDescriptor alloc] initWithAEDescNoCopy:&spec];
}

inline NSAppleEventDescriptor* send (NSAppleEventDescriptor* event, int timeoutMs, OSStatus& status)
{
    constexpr AESendMode mode = kAEWaitReply | kAENeverInteract | kAEDontReconnect | kAEDontRecord
                              | kAEDoNotPromptForUserConsent;
    AppleEvent reply {};
    status = AESendMessage (event.aeDesc, &reply, mode, juce::jmax (1L, timeoutMs * 60L / 1000));
    if (status != noErr)
    {
        AEDisposeDesc (&reply);
        return nil;
    }
    auto* response = [[NSAppleEventDescriptor alloc] initWithAEDescNoCopy:&reply];
    status = [response paramDescriptorForKeyword:keyErrorNumber].int32Value;
    return status == noErr ? [response paramDescriptorForKeyword:keyDirectObject] : nil;
}
}
