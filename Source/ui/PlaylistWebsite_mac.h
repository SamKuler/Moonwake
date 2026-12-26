#pragma once

class SkinTokenStore;
namespace juce { class Component; }

namespace PlaylistWebsite
{
void refreshSkin (const juce::Component& host, const SkinTokenStore*, bool dark);
}

#ifdef __OBJC__
#include "sources/MusicSourceStore.h"
#import <WebKit/WebKit.h>

@interface MWPlaylistWebsiteView : NSView
@property (nonatomic, readonly) NSButton* back;
@property (nonatomic, readonly) NSButton* add;
@property (nonatomic, readonly) NSButton* done;
@property (nonatomic, readonly) NSTextField* status;
- (instancetype)initWithFrame:(NSRect)frame page:(NSView*)page origin:(NSString*)origin
                   persistent:(BOOL)persistent target:(id)target;
- (void)applySkin:(const SkinTokenStore*)tokens dark:(bool)dark;
@end

namespace PlaylistWebsite
{
enum class Mode { signIn, refresh, browse };
struct Page
{
    WebsitePlaylists::Items entries;
    bool avatar = false;
    bool inLibrary = false;
    bool incomplete = false;
};

void open (NSWindow*, const MusicSourceAccount&, std::function<void (WebsitePlaylists::Items)>, Mode = Mode::signIn,
           const SkinTokenStore* = nullptr, bool dark = false);
void readPage (WKWebView*, const MusicSourceAccount&, std::function<void (WebsitePlaylists::Items)>);
void inspect (WKWebView*, const MusicSourceAccount&, const juce::String& expectedPath, std::function<void (Page)>);
}
#endif
