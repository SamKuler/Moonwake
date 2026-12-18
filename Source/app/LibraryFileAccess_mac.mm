#include "LibraryFileAccess.h"

#import <Foundation/Foundation.h>

#include <map>
#include <mutex>
#include <set>

namespace
{
NSURL* fileUrl (const juce::File& file)
{
    auto* path = [NSString stringWithUTF8String:file.getFullPathName().toRawUTF8()];
    return path ? [NSURL fileURLWithPath:path] : nil;
}

NSData* bookmark (NSURL* url)
{
    return [url bookmarkDataWithOptions:NSURLBookmarkCreationWithSecurityScope
                                      | NSURLBookmarkCreationSecurityScopeAllowOnlyReadAccess
          includingResourceValuesForKeys:nil relativeToURL:nil error:nil];
}

using Grants = NSMutableDictionary<NSString*, NSData*>;
Grants* readGrants (const juce::File& file)
{
    auto* data = [NSData dataWithContentsOfURL:fileUrl (file)];
    if (! data) return nil;
    id values = [NSPropertyListSerialization propertyListWithData:data options:NSPropertyListMutableContainers
                                                           format:nil error:nil];
    if (! [values isKindOfClass:NSMutableDictionary.class]) return nil;
    for (id path in values)
        if (! [path isKindOfClass:NSString.class] || ! [path isAbsolutePath] || ! [values[path] isKindOfClass:NSData.class])
            return nil;
    return values;
}
}

struct LibraryFileAccess::Impl
{
    explicit Impl (juce::File file) : store (std::move (file)), backup (store.getSiblingFile (store.getFileName() + ".bak")) {}
    ~Impl()
    {
        for (const auto& entry : active) [entry.second stopAccessingSecurityScopedResource];
    }

    juce::Result save()
    {
        if (! dirty) return juce::Result::ok();
        if (auto made = store.getParentDirectory().createDirectory(); made.failed()) return made;
        auto* bytes = [NSPropertyListSerialization dataWithPropertyList:grants format:NSPropertyListBinaryFormat_v1_0
                                                              options:0 error:nil];
        if (validPrimary)
        {
            auto* previous = [NSData dataWithContentsOfURL:fileUrl (store)];
            if (! [previous writeToURL:fileUrl (backup) options:NSDataWritingAtomic error:nil])
                return juce::Result::fail ("Could not back up saved file permissions.");
        }
        if (! [bytes writeToURL:fileUrl (store) options:NSDataWritingAtomic error:nil])
            return juce::Result::fail ("Could not save file permissions. Select the files or folders again after reopening Moonwake.");
        validPrimary = true;
        dirty = false;
        return juce::Result::ok();
    }

    bool covered (juce::File file) const
    {
        while (file != juce::File {})
        {
            if (active.contains (file) || moved.contains (file)) return true;
            auto parent = file.getParentDirectory();
            if (parent == file) break;
            file = std::move (parent);
        }
        return false;
    }

    bool activate (NSString* original, NSData* data)
    {
        BOOL stale = NO;
        auto* url = [NSURL URLByResolvingBookmarkData:data options:NSURLBookmarkResolutionWithSecurityScope
                                               | NSURLBookmarkResolutionWithoutUI | NSURLBookmarkResolutionWithoutMounting
                                          relativeToURL:nil bookmarkDataIsStale:&stale error:nil];
        if (! url.isFileURL || ! [url startAccessingSecurityScopedResource]) return false;
        const juce::File file (juce::String::fromUTF8 (url.path.UTF8String));
        if (! active.emplace (file, url).second) [url stopAccessingSecurityScopedResource];
        const juce::File previous (juce::String::fromUTF8 (original.UTF8String));
        if (file != previous) moved[previous] = file;
        if (stale)
        {
            auto* refreshed = bookmark (url);
            if (! refreshed) return false;
            grants[original] = refreshed;
            dirty = true;
        }
        return true;
    }

    juce::Result load (const std::atomic_bool* cancelled)
    {
        if (grants) return juce::Result::ok();
        grants = readGrants (store);
        validPrimary = grants != nil;
        if (! grants) grants = readGrants (backup);
        if (! grants)
        {
            grants = [Grants dictionary];
            if (store.exists() || backup.exists())
                return juce::Result::fail ("Saved file permissions are unreadable. Re-select your files or folders.");
            return juce::Result::ok();
        }
        dirty = ! validPrimary;
        int failed = 0;
        juce::String first;
        for (NSString* path in grants.allKeys)
        {
            if (cancelled && cancelled->load()) return juce::Result::ok();
            if (! activate (path, grants[path]) && failed++ == 0)
                first = juce::String::fromUTF8 (path.lastPathComponent.UTF8String);
        }
        if (auto saved = save(); saved.failed()) return saved;
        if (failed > 0)
            return juce::Result::fail ("Could not restore access to " + first
                + (failed > 1 ? " and " + juce::String (failed - 1) + " more" : "")
                + ". Reconnect the drive or select the files or folders again.");
        return juce::Result::ok();
    }

    juce::File store, backup;
    Grants* grants = nil;
    bool validPrimary = false, dirty = false;
    std::map<juce::File, NSURL*> active;
    std::map<juce::File, juce::File> moved;
    std::mutex mutex;
};

LibraryFileAccess::LibraryFileAccess (juce::File storageFile)
    : impl (std::make_unique<Impl> (std::move (storageFile))) {}
LibraryFileAccess::~LibraryFileAccess() = default;

juce::Result LibraryFileAccess::restore (const std::atomic_bool* cancelled)
{
    @autoreleasepool
    {
        std::lock_guard lock (impl->mutex);
        return impl->load (cancelled);
    }
}

juce::Result LibraryFileAccess::remember (const juce::Array<juce::File>& selection)
{
    @autoreleasepool
    {
        std::lock_guard lock (impl->mutex);
        auto status = impl->load (nullptr);
        // A selected parent grants access to all of its selected descendants.
        const std::set<juce::File> roots (selection.begin(), selection.end());
        for (const auto& file : roots)
        {
            if (file == juce::File {} || impl->covered (file)) continue;
            auto* url = fileUrl (file);
            auto* data = bookmark (url);
            auto* path = url.path;
            if (data && path && impl->activate (path, data))
            {
                impl->grants[path] = data;
                impl->dirty = true;
            }
            else if (status.wasOk())
                status = juce::Result::fail ("Could not save access to " + file.getFileName()
                                            + ". Select it again after reopening Moonwake.");
        }
        if (auto saved = impl->save(); saved.failed()) return saved;
        return status;
    }
}

juce::File LibraryFileAccess::resolvedPath (const juce::File& original) const
{
    std::lock_guard lock (impl->mutex);
    if (! impl->moved.empty())
        for (auto file = original; file != juce::File {};)
        {
            if (const auto found = impl->moved.find (file); found != impl->moved.end())
                return file == original ? found->second : found->second.getChildFile (
                    original.getFullPathName().substring (file.getFullPathName().length() + 1));
            const auto parent = file.getParentDirectory();
            if (parent == file) break;
            file = parent;
        }
    return original;
}

size_t LibraryFileAccess::activeScopeCount() const
{
    std::lock_guard lock (impl->mutex);
    return impl->active.size();
}
