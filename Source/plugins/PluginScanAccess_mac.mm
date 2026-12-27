#include "PluginScanAccess_mac.h"

#import <Foundation/Foundation.h>

#include <csignal>
#include <fcntl.h>
#include <unistd.h>

namespace PluginScanAccess
{
namespace
{
NSURL* fileURL (const juce::String& path)
{
    return [NSURL fileURLWithFileSystemRepresentation:path.toRawUTF8() isDirectory:NO relativeToURL:nil];
}

NSData* bookmarkData (const juce::String& path)
{
    return [fileURL (path) bookmarkDataWithOptions:NSURLBookmarkCreationMinimalBookmark
                       includingResourceValuesForKeys:nil relativeToURL:nil error:nil];
}

bool resolveCandidate (const juce::String& path, NSData* data)
{
    if (data.length == 0) return false;
    BOOL stale = NO;
    auto* url = [NSURL URLByResolvingBookmarkData:data
                                         options:NSURLBookmarkResolutionWithoutUI | NSURLBookmarkResolutionWithoutMounting
                                   relativeToURL:nil bookmarkDataIsStale:&stale error:nil];
    if (stale || ! url.isFileURL) return false;
    auto* resolved = url.URLByResolvingSymlinksInPath.path;
    auto* requested = fileURL (path).URLByResolvingSymlinksInPath.path;
    return resolved && requested && [resolved isEqualToString:requested]
        && [NSFileManager.defaultManager isReadableFileAtPath:resolved];
}

// Discovery receives one folder. Each subsequent scanner receives just its candidate.
NSFileHandle* bookmarkInput (const juce::String& path)
{
    auto* data = bookmarkData (path);
    if (data.length == 0) return nil;

    // Finish the one-shot write before launching the scanner. A scanner which
    // crashes at startup can never block the parent or send it SIGPIPE.
    auto* pipe = [NSPipe pipe];
    const int fd = pipe.fileHandleForWriting.fileDescriptor;
    if (! pipe || fcntl (fd, F_SETFL, O_NONBLOCK) == -1
        || write (fd, data.bytes, data.length) != static_cast<ssize_t> (data.length))
        return nil;
    [pipe.fileHandleForWriting closeFile];
    return pipe.fileHandleForReading;
}
}

juce::File userVst3Directory()
{
    @autoreleasepool
    {
        // NSHomeDirectory() refers to the app container for sandboxed hosts.
        auto* home = [NSFileManager.defaultManager homeDirectoryForUser:NSUserName()];
        if (! home) return {};
        return juce::File (juce::String::fromUTF8 (home.fileSystemRepresentation))
            .getChildFile ("Library/Audio/Plug-Ins/VST3");
    }
}

bool openCandidate (const juce::String& path)
{
    @autoreleasepool
    {
        return resolveCandidate (path, [NSFileHandle.fileHandleWithStandardInput readDataToEndOfFileAndReturnError:nil]);
    }
}

juce::String createBookmark (const juce::String& path)
{
    @autoreleasepool
    {
        auto* encoded = [bookmarkData (path) base64EncodedStringWithOptions:0];
        return encoded ? juce::String::fromUTF8 (encoded.UTF8String) : juce::String {};
    }
}

bool openCandidate (const juce::String& path, const juce::String& bookmark)
{
    @autoreleasepool
    {
        auto* encoded = [NSString stringWithUTF8String:bookmark.toRawUTF8()];
        return resolveCandidate (path, [[NSData alloc] initWithBase64EncodedString:encoded options:0]);
    }
}

PluginScanProcessResult run (const juce::StringArray& command, int timeoutMilliseconds,
                             const PluginScanProcess::CancellationPredicate& shouldCancel)
{
    @autoreleasepool
    {
        using Outcome = PluginScanProcessOutcome;
        auto* task = [[NSTask alloc] init];
        task.executableURL = fileURL (command[0]);
        task.standardInput = task.standardOutput = task.standardError = NSFileHandle.fileHandleWithNullDevice;
        auto args = command;
        if (args.size() == 5 && (args[1] == "--scan" || args[1] == "--discover") && args[2] == "VST3")
        {
            auto* input = bookmarkInput (args[3]);
            if (! input)
                return { Outcome::launchFailed, 0, "Unable to share VST3 access. Select the plug-in folder again in Settings." };
            task.standardInput = input;
            args.set (1, args[1] == "--discover" ? scopedDiscovery : scopedScan);
        }
        auto* arguments = [NSMutableArray<NSString*> array];
        for (int i = 1; i < args.size(); ++i)
        {
            auto* value = [NSString stringWithUTF8String:args[i].toRawUTF8()];
            if (! value) return { Outcome::launchFailed, 0, "Invalid plug-in scanner argument." };
            [arguments addObject:value];
        }
        task.arguments = arguments;
        NSError* error = nil;
        if (! [task launchAndReturnError:&error])
            return { Outcome::launchFailed, 0, "Could not launch plug-in scanner: "
                + juce::String::fromUTF8 (error.localizedDescription.UTF8String) };

        const auto deadline = juce::Time::getMillisecondCounterHiRes() + juce::jmax (1, timeoutMilliseconds);
        while (task.running)
        {
            const auto cancelled = shouldCancel && shouldCancel();
            if (cancelled || juce::Time::getMillisecondCounterHiRes() >= deadline)
            {
                kill (task.processIdentifier, SIGKILL);
                [task waitUntilExit];
                if (cancelled) return { Outcome::cancelled, 0, "Plug-in scanner was cancelled." };
                return { Outcome::timedOut, 0, "Plug-in scanner exceeded its time limit." };
            }
            juce::Thread::sleep (5);
        }
        const auto code = static_cast<juce::uint32> (task.terminationStatus);
        if (task.terminationReason == NSTaskTerminationReasonUncaughtSignal)
            return { Outcome::failed, code, "Plug-in scanner stopped on signal " + juce::String (code) + "." };
        if (code == accessDenied)
            return { Outcome::failed, code, "VST3 access expired. Select the plug-in folder again in Settings." };
        if (code != 0)
            return { Outcome::failed, code, "Plug-in scanner exited with code " + juce::String (code) + "." };
        return { Outcome::completed, 0, {} };
    }
}
}
