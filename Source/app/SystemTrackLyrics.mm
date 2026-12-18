#include "SystemTrackLyrics.h"

#if JUCE_MAC
#include "PlayerAppleEvents.h"
#include "platform/StrictUtf8.h"

namespace SystemTrackLyrics
{
namespace
{
Status statusForError (OSStatus error)
{
    switch (error)
    {
        case noErr: return Status::granted;
        case errAEEventNotPermitted: return Status::denied;
        case errAEEventWouldRequireUserConsent: return Status::permissionRequired;
        case procNotFound:
        case errAEEventNotHandled: return Status::unavailable;
        case errAENoSuchObject: return Status::noLyrics;
        case errAETimeout: return Status::timedOut;
        default: return Status::failed;
    }
}

class RunningPlayer final : public Player
{
public:
    juce::MemoryBlock open (const juce::String& bundleId) override
    {
       #if MOONWAKE_DISTRIBUTION_APPSTORE
        if (bundleId != "com.apple.Music" && bundleId != "com.spotify.client") return {};
       #endif
        auto* identifier = [NSString stringWithUTF8String:bundleId.toRawUTF8()];
        auto* processes = [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier];
        if (processes.count != 1) return {};
        process = processes.firstObject;
        const auto pid = process.processIdentifier;
        auto* location = process.bundleURL;
        if (pid <= 0 || process.terminated || location == nil || ! location.isFileURL) return {};
        NSNumber* local = nil;
        [location getResourceValue:&local forKey:NSURLVolumeIsLocalKey error:nil];
        if (! local.boolValue) return {};
        auto* bundle = [NSBundle bundleWithURL:location];
        NSString* name = [bundle objectForInfoDictionaryKey:@"OSAScriptingDefinition"];
        if (! [name isKindOfClass:NSString.class] || ! [name.lastPathComponent isEqualToString:name]
            || ! [name.pathExtension.lowercaseString isEqualToString:@"sdef"]) return {};
        auto* url = [bundle URLForResource:name withExtension:nil].URLByResolvingSymlinksInPath;
        auto* root = [bundle.bundleURL.URLByResolvingSymlinksInPath.path stringByAppendingString:@"/"];
        if (! [url.path hasPrefix:root]) return {};
        NSNumber* regular = nil;
        [url getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
        if (! regular.boolValue) return {};
        juce::FileInputStream input (juce::File (juce::String::fromUTF8 (url.path.UTF8String)));
        juce::MemoryBlock definition;
        if (input.failedToOpen()) return {};
        input.readIntoMemoryBlock (definition, maximumBytes + 1);
        target = [NSAppleEventDescriptor descriptorWithProcessIdentifier:pid];
        return definition;
    }

    Status permission (bool ask) override
    {
        if (process.terminated) return Status::unavailable;
        return statusForError (AEDeterminePermissionToAutomateTarget (target.aeDesc, kAECoreSuite, kAEGetData, ask));
    }

    Result get (const juce::String& trackCode, const juce::String& code, int timeoutMs) override
    {
        if (process.terminated) return {Status::unavailable};
        auto* track = PlayerAppleEvents::property ([NSAppleEventDescriptor nullDescriptor], juce::ByteOrder::bigEndianInt (trackCode.toRawUTF8()));
        auto* field = PlayerAppleEvents::property (track, juce::ByteOrder::bigEndianInt (code.toRawUTF8()));
        if (! field) return {Status::failed};
        auto* event = [NSAppleEventDescriptor appleEventWithEventClass:kAECoreSuite eventID:kAEGetData
            targetDescriptor:target returnID:kAutoGenerateReturnID transactionID:kAnyTransactionID];
        [event setParamDescriptor:field forKeyword:keyDirectObject];
        OSStatus status {};
        auto* value = PlayerAppleEvents::send (event, timeoutMs, status);
        if (status != noErr) return {statusForError (status)};
        if (! value || value.descriptorType == typeNull || value.descriptorType == typeType) return {Status::noLyrics};
        if (AEGetDescDataSize (value.aeDesc) > static_cast<Size> (maximumBytes * 2)) return {Status::tooLarge};
        auto* string = value.stringValue;
        const auto size = [string lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        if (size == 0) return {Status::noLyrics};
        if (size > maximumBytes) return {Status::tooLarge};
        const auto* bytes = string.UTF8String;
        if (! moonwake::isStrictUtf8 ({ bytes, size })) return {Status::failed};
        return {Status::found, juce::String::fromUTF8 (bytes, static_cast<int> (size))};
    }

private:
    NSRunningApplication* process = nil;
    NSAppleEventDescriptor* target = nil;
};
}

Result read (const juce::String& source, const TrackItem& track, const Cancelled& cancelled)
{
    @autoreleasepool
    {
        if ([NSThread isMainThread]) return {Status::failed};
        RunningPlayer player;
        return read (source, track, cancelled, player);
    }
}

void requestPermission (const juce::String& source, std::function<void(Status)> completion)
{
    const auto bundleId = source;
    dispatch_async (dispatch_get_global_queue (QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool
        {
            RunningPlayer player;
            const auto status = requestPermission (bundleId, player);
            dispatch_async (dispatch_get_main_queue(), ^{ completion (status); });
        }
    });
}
}
#endif
