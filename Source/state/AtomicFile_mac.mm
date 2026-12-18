#include "AtomicTextFile.h"

#if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
#import <Foundation/Foundation.h>

#include <cerrno>
#include <cstdio>

namespace Moonwake
{
juce::Result writeFileAtomically (const juce::File& target, const StagedFileWriter& write, int)
{
    @autoreleasepool
    {
        // The save panel grants the file. Foundation provides a private staging
        // directory on its volume so the final rename remains atomic.
        auto* destination = [NSURL fileURLWithFileSystemRepresentation:target.getFullPathName().toRawUTF8()
                                                          isDirectory:NO relativeToURL:nil];
        auto* manager = NSFileManager.defaultManager;
        NSError* error = nil;
        auto* directory = [manager URLForDirectory:NSItemReplacementDirectory inDomain:NSUserDomainMask
                                  appropriateForURL:destination create:YES error:&error];
        if (! directory) return juce::Result::fail (juce::String::fromUTF8 (error.localizedDescription.UTF8String));
        const juce::ScopeGuard cleanup ([&] { [manager removeItemAtURL:directory error:nullptr]; });

        auto* staged = [directory URLByAppendingPathComponent:@"contents" isDirectory:NO];
        if (auto result = write (juce::File (juce::String::fromUTF8 (staged.fileSystemRepresentation))); result.failed())
            return result;
        if (std::rename (staged.fileSystemRepresentation, destination.fileSystemRepresentation) != 0)
        {
            error = [NSError errorWithDomain:NSPOSIXErrorDomain code:errno userInfo:nil];
            return juce::Result::fail (juce::String::fromUTF8 (error.localizedDescription.UTF8String));
        }
        return juce::Result::ok();
    }
}
}
#endif
