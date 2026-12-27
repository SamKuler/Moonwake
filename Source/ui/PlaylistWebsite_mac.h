#pragma once

class SkinTokenStore;
namespace juce { class Component; }

namespace PlaylistWebsite
{
void refreshSkin (const juce::Component& host, const SkinTokenStore*, bool dark);
}

#ifdef __OBJC__
#include "sources/MusicSourceStore.h"
#include <map>
#import <WebKit/WebKit.h>

@interface MWWebsiteLoginView : NSView
@property (nonatomic, readonly) WKWebView* browser;
@property (nonatomic, readonly) BOOL compact;
- (instancetype)initWithBrowser:(WKWebView*)view;
- (void)showCode:(NSRect)rect;
- (void)showPanel:(NSRect)rect;
- (void)showWebsite;
@end

@interface MWPlaylistWebsiteView : NSView
@property (nonatomic, readonly) NSButton* back;
@property (nonatomic, readonly) NSButton* add;
@property (nonatomic, readonly) NSButton* done;
@property (nonatomic, readonly) NSTextField* status;
@property (nonatomic, readonly) NSButton* startPage;
- (instancetype)initWithFrame:(NSRect)frame page:(NSView*)page origin:(NSString*)origin
                   persistent:(BOOL)persistent target:(id)target;
- (void)applySkin:(const SkinTokenStore*)tokens dark:(bool)dark;
@end

namespace PlaylistWebsite
{
enum class Mode { signIn, refresh, browse };
enum class Step { read, presentLogin, advance };
struct Page
{
    WebsitePlaylists::Items entries;
    NSRect signInCode = NSZeroRect;
    bool loginPanel = false;
    bool hasNext = false;
    bool hasPrevious = false;
    bool advanced = false;
    juce::String pageNumber;
    juce::String libraryLink;
    bool avatar = false;
    bool inLibrary = false;
    bool incomplete = false;
};

// Keep the page boundaries for the lifetime of the sheet only. Two different
// pages can legitimately contain the very same track IDs in the same order.
struct Selection
{
    WebsitePlaylists::Items items;
    bool partial = false;
    void merge (Page, Mode);
    bool needsReview (const WebsitePlaylists::Items& saved) const;

private:
    struct Batch
    {
        int number;
        bool hasPrevious, hasNext;
        juce::StringArray tracks;
    };
    struct Feed
    {
        std::vector<Batch> batches;
        bool manual = false;
    };
    std::map<juce::String, Feed> feeds;
};

void open (NSWindow*, const MusicSourceAccount&, std::function<void (WebsitePlaylists::Items)>, Mode = Mode::signIn,
           const SkinTokenStore* = nullptr, bool dark = false, bool freshProfile = false);
bool needsSaveConfirmation (const WebsitePlaylists::Items& saved, const WebsitePlaylists::Items& incoming,
                            bool freshProfile);
void inspect (WKWebView*, const MusicSourceAccount&, const juce::String& expectedPath, std::function<void (Page)>,
              Step = Step::read);
}
#endif
