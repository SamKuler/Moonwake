#include "OnlineMusicPanel.h"
#include "PlaylistWebsite_mac.h"
#include "app/PlayerController.h"
#include "skin/SkinSession.h"
#include "ui/JuceSkinAdapter.h"
#include "sources/WebsiteSession.h"
#include <algorithm>

void WebsiteSession::remove (const juce::String& profileID, std::function<void (juce::Result)> completion)
{
    if (@available (macOS 14.0, *))
    {
        // Removal can be the first WebKit operation after relaunch. Initialise its
        // main run loop before the website-store I/O queue dispatches completion.
        static dispatch_once_t ready;
        dispatch_once (&ready, ^{ (void) [WKWebsiteDataStore nonPersistentDataStore]; });
        NSUUID* identifier = [[NSUUID alloc] initWithUUIDBytes:juce::Uuid (profileID).getRawData()];
        [WKWebsiteDataStore removeDataStoreForIdentifier:identifier completionHandler:^(NSError* error)
        {
            completion (error ? juce::Result::fail ("WebKit could not remove the saved website data.") : juce::Result::ok());
        }];
        return;
    }
    completion (juce::Result::ok());
}

namespace
{
NSString* native (const juce::String& value) { return [NSString stringWithUTF8String:value.toRawUTF8()]; }

// Only inspect rendered playlist links after a user action. The extension supplies
// literal path prefixes and an optional list class, never executable code.
constexpr auto reader = R"JS(
if (location.origin !== new URL(origin).origin) return {}
const found = new Map()
const visible = el => !!el && el.getClientRects().length > 0
    && el.ownerDocument.defaultView.getComputedStyle(el).visibility === 'visible'
function cover(row) {
    const img = row?.querySelector('img')
    if (!visible(img)) return ''
    try {
        const url = new URL(img.currentSrc || img.src)
        if (url.protocol !== 'https:' || url.username || url.password || url.port) return ''
        const path = url.origin + url.pathname
        return path.length <= 2048 ? path : ''
    } catch { return '' }
}
function add(id, name, category = '', tracks = [], artwork = '') {
    if (!id || !name) return
    const title = name.replace(/\s+/g, ' ').trim().slice(0,256)
    const previous = found.get(id)
    if (previous) {
        if (tracks.length) previous.tracks = tracks
        if (!previous.artwork) previous.artwork = artwork
    } else if (title && found.size < 1000) found.set(id, {id, name:title, category, tracks, artwork})
}
const valid = wordIDs ? /^[0-9A-Za-z_-]{1,128}$/ : /^[0-9]{1,32}$/
const pathOf = url => url.hash.startsWith('#/') ? url.hash.slice(1) : url.pathname + url.search
function onPage(url, path) {
    if (!path) return false
    const here = pathOf(url)
    const there = path.startsWith('/#/') ? path.slice(2) : path
    return here === there || here.startsWith(there + (there.includes('?') ? '&' : '?')) ||
        (there !== '/' && there.endsWith('/') && here.startsWith(there))
}
function match(url, prefixes, isTrack = false) {
    if (url.origin !== location.origin) return ''
    const path = pathOf(url)
    const route = prefixes.find(r => path.startsWith(r))
    if (!route) return ''
    const id = path.slice(route.length).split(/[/?&#]/, 1)[0]
    return (isTrack ? /^[A-Za-z0-9_-]{1,128}$/ : valid).test(id) && id !== 'undefined' && id !== 'null' && !/^0+$/.test(id) ? id : ''
}
const docs = []
for (const f of document.querySelectorAll('iframe')) {
    if (!visible(f)) continue
    const d = f.contentDocument
    if (d && d.location.origin === location.origin) docs.push(d)
}
docs.push(document)
const avatar = !!loginClass && docs.some(d => Array.from(d.getElementsByClassName(loginClass)).some(el =>
    visible(el) && (el.tagName === 'IMG' || Array.from(el.querySelectorAll('img')).some(visible)
        || d.defaultView.getComputedStyle(el).backgroundImage !== 'none')))
let inLibrary = false
let incomplete = false
for (const doc of docs) {
    const url = new URL(doc.location.href)
    const current = match(url, routes)
    const liked = onPage(url, likedPage)
    const daily = onPage(url, dailyPage)
    const saved = onPage(url, savedPage)
    const library = onPage(url, libraryPage)
    const groups = listClass ? Array.from(doc.getElementsByClassName(listClass)).filter(visible) : []
    const hasList = groups.length > 0
    // A hash navigation can precede the matching iframe by several frames.
    if (expected && !onPage(url, expected) && !(hasList && expected === libraryPage)) continue
    if (expected && doc === document && url.hash.startsWith('#/') && docs.length > 1 && !hasList) continue
    if (hasList || library || saved || liked || daily) inLibrary = true
    const category = saved ? 'Saved' : (library ? 'Created' : '')
    const rowName = row => {
        const name = Array.from(row.querySelectorAll('[itemprop="name"],[role="heading"],h2,h3,h4')).find(visible)
            || Array.from(row.querySelectorAll('[title]')).find(visible)
        return name?.innerText?.trim() || name?.title || row.title || row.innerText.trim().split('\n')[0]
    }
    if (hasList && !liked && !daily && !saved) {
        const rows = []
        for (const list of groups) {
            if (list.matches('li,[role="listitem"]')) rows.push(list)
            else for (const row of list.querySelectorAll('li,[role="listitem"]')) if (visible(row)) rows.push(row)
        }
        const selected = current || match(new URL(location.href),routes)
        const active = selected && rows.find(row => row.id.match(/[0-9]+/g)?.includes(selected))
        const parts = active && active.id.split(selected)
        for (const row of rows) {
            const matcher = row.dataset.matcher || ''
            const numbers = matcher.match(/[0-9]+/g) || []
            const idField = Object.keys(row.dataset).find(key => /^(global)?(collection|playlist)id$/i.test(key))
            let id = (idField && row.dataset[idField]) || row.dataset.id
                || matcher.match(/[?&]id=([0-9]{1,32})(?![0-9])/i)?.[1]
                || (numbers.length === 1 ? numbers[0] : null)
            if (!id && parts?.length === 2 && row.id.startsWith(parts[0]) && row.id.endsWith(parts[1]))
                id = row.id.slice(parts[0].length, row.id.length - parts[1].length)
            if (!id || !valid.test(id) || /^0+$/.test(id)) continue
            const name = rowName(row)
            const group = row.closest('.' + CSS.escape(listClass))?.querySelector('h2,h3')?.innerText || ''
            const kind = /^(我喜欢(的音乐)?|喜欢的歌曲|Liked Songs)$/i.test(name) ? 'Liked'
                : /收藏|saved/i.test(group) ? 'Saved' : /创建|created/i.test(group) ? 'Created' : ''
            add(prefix + id, name, kind, [], cover(row))
        }
    }
    const tracks = []
    const seenRows = new Set()
    const songPage = daily || liked
    for (const a of doc.querySelectorAll('a[href]')) {
        if (!visible(a) || !a.href || typeof a.href !== 'string') continue
        let target
        try { target = new URL(a.href) } catch { continue }
        if (songPage && trackRoutes.length) {
            const track = match(target, trackRoutes, true)
            if (track && !a.closest('aside,footer,nav')) {
                const row = a.closest('tr,li,[role="row"]') || a
                if (!seenRows.has(row)) { seenRows.add(row); tracks.push(track) }
            }
        }
        if (songPage || current || (expected && hasList)) continue
        const id = match(target, routes)
        if (id) add(prefix + id, a.title || a.innerText || a.querySelector('img')?.alt, category, [], cover(a))
    }
    if (tracks.length > 10000) { incomplete = true; continue }
    if (daily || liked) {
        if (tracks.length) add(daily ? 'web.daily' : 'web.liked', daily ? 'Daily picks' : 'Liked songs', daily ? 'Daily picks' : 'Liked', tracks)
    } else if (current && !expected) {
        const main = doc.querySelector('main,[role="main"]') || doc
        const heading = Array.from(main.querySelectorAll('h1,[role="heading"][aria-level="1"]')).find(visible)
            || Array.from(main.querySelectorAll('h2,[role="heading"]')).find(visible)
        add(prefix + current, heading?.innerText || doc.title)
    }
    const pagination = '[rel~="next"],[aria-label="Next page" i],.next,:is(nav,[role="navigation"],[class*="pagin"]) :is([class$="_next"],[class$="-next"])'
    if (found.size >= 1000 || (expected && Array.from(doc.querySelectorAll(pagination)).some(el =>
        visible(el) && !el.matches(':disabled,[aria-disabled=true],.disabled')))) incomplete = true
}
return {entries:Array.from(found.values()), avatar, inLibrary, incomplete}
)JS";

NSArray<NSString*>* strings (const juce::StringArray& values)
{
    NSMutableArray* array = [NSMutableArray array];
    for (const auto& value : values) [array addObject:native (value)];
    return array;
}
}

void PlaylistWebsite::inspect (WKWebView* view, const MusicSourceAccount& account, const juce::String& expectedPath,
                               std::function<void (Page)> completion)
{
    const auto& web = account.website;
    NSDictionary* args = @{ @"routes":strings (web.routes), @"trackRoutes":strings (web.trackRoutes),
        @"prefix":native (web.idPrefix), @"wordIDs":@(web.idFormat == "alphanumeric"), @"origin":native (account.serviceUrl),
        @"listClass":native (web.listClass), @"loginClass":native (web.loginClass), @"libraryPage":native (web.libraryPage),
        @"dailyPage":native (web.dailyPage), @"savedPage":native (web.savedPage), @"likedPage":native (web.likedPage),
        @"expected":native (expectedPath) };
    [view callAsyncJavaScript:native (juce::String::fromUTF8 (reader)) arguments:args
                      inFrame:nil inContentWorld:WKContentWorld.defaultClientWorld
            completionHandler:^(id result, NSError* error)
    {
        Page page;
        if (! error && [result isKindOfClass:NSDictionary.class])
        {
            page.avatar = [result[@"avatar"] boolValue];
            page.inLibrary = [result[@"inLibrary"] boolValue];
            page.incomplete = [result[@"incomplete"] boolValue];
            for (NSDictionary* entry in result[@"entries"])
            {
                WebsitePlaylists::Item item;
                item.id = juce::String::fromUTF8 ([entry[@"id"] UTF8String]);
                item.name = juce::String::fromUTF8 ([entry[@"name"] UTF8String]);
                item.category = juce::String::fromUTF8 ([entry[@"category"] UTF8String]);
                item.previewArtworkUrl = juce::String::fromUTF8 ([entry[@"artwork"] UTF8String]);
                for (NSString* track in entry[@"tracks"]) item.tracks.add (juce::String::fromUTF8 (track.UTF8String));
                page.entries.push_back (std::move (item));
            }
        }
        completion (std::move (page));
    }];
}

void PlaylistWebsite::readPage (WKWebView* view, const MusicSourceAccount& account,
                                std::function<void (WebsitePlaylists::Items)> completion)
{
    inspect (view, account, {}, [receive = std::move (completion)] (Page page) { receive (std::move (page.entries)); });
}

@interface MWPlaylistWebsite : NSObject <WKNavigationDelegate, WKUIDelegate>
{
    MusicSourceAccount account;
    WebsitePlaylists::Items selection, previous;
    PlaylistWebsite::Mode mode;
    juce::StringArray pages;
    int generation, step, waiting;
    bool partial, retried;
    NSPanel* sheet;
    WKWebView* browser;
    NSTextField* status;
    NSButton* add;
    NSButton* done;
    NSButton* back;
}
- (void)open:(NSWindow*)window account:(const MusicSourceAccount&)settings
  mode:(PlaylistWebsite::Mode)operation tokens:(const SkinTokenStore*)tokens dark:(bool)dark
  completion:(std::function<void (WebsitePlaylists::Items)>)completion;
@end

@implementation MWPlaylistWebsite

- (void)open:(NSWindow*)window account:(const MusicSourceAccount&)settings
  mode:(PlaylistWebsite::Mode)operation tokens:(const SkinTokenStore*)tokens dark:(bool)dark
  completion:(std::function<void (WebsitePlaylists::Items)>)completion
{
    account = settings;
    mode = operation;
    const auto& web = account.website;
    if (web.libraryPage.isEmpty()) mode = PlaylistWebsite::Mode::browse;
    else for (const auto& page : { web.libraryPage, web.savedPage, web.likedPage, web.dailyPage })
        if (page.isNotEmpty()) pages.addIfNotAlreadyThere (page);
    auto size = window.contentView.bounds.size;
    const auto width = std::min (1120.0, size.width - 40);
    const auto height = std::min (760.0, size.height - 66);
    sheet = [[NSPanel alloc] initWithContentRect:NSMakeRect (0, 0, width, height)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    sheet.title = native (juce::String::fromUTF8 ("My playlists   ·   ") + settings.serviceUrl);
    auto* config = [WKWebViewConfiguration new];
    config.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    if (@available (macOS 14.0, *))
        if (web.profileID.isNotEmpty())
        {
            NSUUID* identifier = [[NSUUID alloc] initWithUUIDBytes:juce::Uuid (web.profileID).getRawData()];
            config.websiteDataStore = [WKWebsiteDataStore dataStoreForIdentifier:identifier];
        }
    config.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeAll;
    browser = [[WKWebView alloc] initWithFrame:NSZeroRect configuration:config];
    browser.navigationDelegate = self;
    browser.UIDelegate = self;
    browser.pageZoom = std::min (1.0, width / 1140.0);
    auto* content = [[MWPlaylistWebsiteView alloc] initWithFrame:sheet.contentView.bounds page:browser
        origin:native (settings.serviceUrl) persistent:config.websiteDataStore.isPersistent target:self];
    sheet.contentView = content;
    [content applySkin:tokens dark:dark];
    back = content.back;
    add = content.add;
    done = content.done;
    status = content.status;
    if (mode != PlaylistWebsite::Mode::browse)
    {
        add.title = @"Browse manually";
        add.toolTip = @"Open the library and select pages yourself";
        done.hidden = YES;
        status.stringValue = @"Sign in on the website. Your playlists will load automatically.";
    }
    [content layoutSubtreeIfNeeded];
    [window beginSheet:sheet completionHandler:^(NSModalResponse response)
    {
        ++self->generation;
        [self->browser stopLoading];
        [self->browser removeFromSuperview];
        self->browser.navigationDelegate = nil;
        self->browser.UIDelegate = nil;
        self->browser = nil;
        self->sheet = nil;
        completion (response == NSModalResponseOK ? std::move (self->selection) : WebsitePlaylists::Items {});
    }];
    if (mode == PlaylistWebsite::Mode::refresh) [self nextPage];
    else [self loadPath:web.page];
}

- (void)loadPath:(const juce::String&)path
{
    ++generation;
    NSURL* url = [NSURL URLWithString:native (account.serviceUrl + path)];
    [browser loadRequest:[NSURLRequest requestWithURL:url]];
    // Navigating a single-page app by fragment need not start a new document.
    [self checkLibrary];
}

- (void)goBack:(id)sender
{
    [self browseManually];
    [browser goBack];
}

- (void)loadLibrary:(id)sender
{
    [self browseManually];
    [self loadPath:account.website.page];
}

- (void)browseManually
{
    ++generation;
    mode = PlaylistWebsite::Mode::browse;
    add.title = @"Add playlists from page";
    add.toolTip = @"Add visible playlists. Visit other pages to include more.";
    done.hidden = NO;
    done.enabled = ! selection.empty();
    status.stringValue = @"Open your playlists on the website, then add this page.";
}

- (void)cancel:(id)sender { [sheet.sheetParent endSheet:sheet returnCode:NSModalResponseCancel]; }
- (void)save:(id)sender
{
    if (! selection.empty()) [sheet.sheetParent endSheet:sheet returnCode:NSModalResponseOK];
}

- (void)merge:(WebsitePlaylists::Items)received
{
    for (auto& item : received)
    {
        auto it = std::find_if (selection.begin(), selection.end(), [&] (const auto& other) { return item.id == other.id; });
        if (it == selection.end()) { selection.push_back (std::move (item)); continue; }
        if (item.previewArtworkUrl.isNotEmpty()) it->previewArtworkUrl = std::move (item.previewArtworkUrl);
        if (! item.tracks.isEmpty() && it->tracks != item.tracks)
        {
            // When paging a list, append only new visible rows. Preserve duplicates within a single page.
            for (const auto& track : item.tracks) it->tracks.addIfNotAlreadyThere (track);
        }
    }
    done.enabled = ! selection.empty();
    done.title = [NSString stringWithFormat:@"Done (%lu)", static_cast<unsigned long> (selection.size())];
}

- (void)addPage:(id)sender
{
    if (mode != PlaylistWebsite::Mode::browse)
    {
        [self browseManually];
        if (account.website.libraryPage.isNotEmpty()) [self loadPath:account.website.libraryPage];
        return;
    }
    add.enabled = NO;
    const auto ticket = generation;
    PlaylistWebsite::readPage (browser, account, [self, ticket] (WebsitePlaylists::Items received)
    {
        if (! self->sheet || self->generation != ticket) return;
        self->add.enabled = YES;
        if (received.empty())
        {
            self->status.stringValue = @"No playlists here. Open your profile or a playlist and try again.";
            return;
        }
        [self merge:std::move (received)];
        self->status.stringValue = @"Add another page, or choose Done to save these playlists.";
    });
}

- (void)nextPage
{
    previous.clear();
    waiting = 0;
    if (step >= pages.size())
    {
        if (selection.empty() || partial)
        {
            [self browseManually];
            status.stringValue = selection.empty() ? @"No playlists found yet. Open your library and add a page."
                : @"Some pages are incomplete. Add more playlists or save the ones found.";
        }
        else [self save:nil];
        return;
    }
    if (pages[step] == account.website.dailyPage) status.stringValue = @"Loading daily picks…";
    else if (pages[step] == account.website.likedPage) status.stringValue = @"Loading liked songs…";
    else status.stringValue = @"Loading playlists…";
    [self loadPath:pages[step]];
}

- (void)checkLibrary
{
    if (! sheet || mode == PlaylistWebsite::Mode::browse) return;
    const auto ticket = generation;
    __weak MWPlaylistWebsite* weakSelf = self;
    dispatch_after (dispatch_time (DISPATCH_TIME_NOW, 550 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^
    {
        MWPlaylistWebsite* owner = weakSelf;
        if (! owner || ! owner->sheet || owner->generation != ticket || ! owner->browser) return;
        const auto target = owner->pages[owner->step];
        PlaylistWebsite::inspect (owner->browser, owner->account, target, [owner, ticket] (PlaylistWebsite::Page page)
        {
            if (! owner->sheet || owner->generation != ticket) return;
            [owner acceptPage:std::move (page)];
        });
    });
}

- (void)acceptPage:(PlaylistWebsite::Page)page
{
    if (mode == PlaylistWebsite::Mode::signIn)
    {
        if (! page.avatar && (! page.inLibrary || page.entries.empty()))
        {
            [self checkLibrary];
            return;
        }
        mode = PlaylistWebsite::Mode::refresh;
        if (! page.inLibrary)
        {
            [self nextPage];
            return;
        }
    }
    ++waiting;
    if (! page.entries.empty() && page.inLibrary)
    {
        if (page.entries == previous)
        {
            [self merge:std::move (page.entries)];
            // Pagination in one section must not suppress the later sections.
            partial = partial || page.incomplete;
            ++step;
            [self nextPage];
            return;
        }
        previous = std::move (page.entries);
    }
    else previous.clear();

    if (waiting >= 12)
    {
        if (! page.avatar && selection.empty() && ! retried
            && (! page.inLibrary || account.website.loginClass.isNotEmpty()))
        {
            retried = true;
            mode = PlaylistWebsite::Mode::signIn;
            step = 0;
            waiting = 0;
            status.stringValue = @"Sign in to update your playlists.";
            [self loadPath:account.website.page];
            return;
        }
        if (! page.inLibrary || ! previous.empty()) partial = true;
        ++step;
        [self nextPage];
        return;
    }
    [self checkLibrary];
}

- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decision
{
    NSURL* url = action.request.URL;
    const bool secure = [url.scheme.lowercaseString isEqualToString:@"https"] && ! url.user && ! url.password;
    const bool frame = action.targetFrame && ! action.targetFrame.mainFrame;
    if (frame)
    {
        decision (secure || [url.scheme isEqualToString:@"about"] || [url.scheme isEqualToString:@"data"]
                      ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
        return;
    }
    const bool trusted = secure && SourceHttp::sameOrigin (juce::URL::createWithoutParsing (account.serviceUrl),
        juce::URL::createWithoutParsing (juce::String::fromUTF8 (url.absoluteString.UTF8String).upToFirstOccurrenceOf ("#", false, false)));
    if (! trusted)
    {
        decision (WKNavigationActionPolicyCancel);
        status.stringValue = @"Stay on the music website and use its QR sign-in.";
        return;
    }
    if (! action.targetFrame)
    {
        decision (WKNavigationActionPolicyCancel);
        [view loadRequest:action.request];
        return;
    }
    decision (WKNavigationActionPolicyAllow);
}

- (void)webView:(WKWebView*)view didStartProvisionalNavigation:(WKNavigation*)navigation { ++generation; add.enabled = NO; }
- (void)webView:(WKWebView*)view didFinishNavigation:(WKNavigation*)navigation
{
    ++generation;
    add.enabled = YES;
    back.enabled = view.canGoBack;
    [self checkLibrary];
}
- (void)webView:(WKWebView*)view didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error
{
    if (error.code == NSURLErrorCancelled) return;
    [self browseManually];
    status.stringValue = @"Could not load the website. Choose Start page to retry.";
    back.enabled = view.canGoBack;
}
- (void)webView:(WKWebView*)view didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error
{
    [self webView:view didFailProvisionalNavigation:navigation withError:error];
}
- (void)webView:(WKWebView*)view requestMediaCapturePermissionForOrigin:(WKSecurityOrigin*)origin
    initiatedByFrame:(WKFrameInfo*)frame type:(WKMediaCaptureType)type decisionHandler:(void (^)(WKPermissionDecision))decision
{
    decision (WKPermissionDecisionDeny);
}
@end

namespace
{
NSColor* nativeColour (juce::Colour colour)
{
    return [NSColor colorWithSRGBRed:colour.getFloatRed() green:colour.getFloatGreen()
                                blue:colour.getFloatBlue() alpha:1.0];
}

NSFont* websiteFont (const SkinFontValue* font, CGFloat size)
{
    // Login instructions and buttons share the system typeface with the site origin.
    const NSFontWeight weights[] { NSFontWeightRegular, NSFontWeightMedium, NSFontWeightSemibold, NSFontWeightBold };
    const auto weight = font ? std::clamp (font->weight, 400, 700) : 400;
    return [NSFont systemFontOfSize:size weight:weights[(weight - 400) / 100]];
}
}

@implementation MWPlaylistWebsiteView
{
    NSStackView* toolbar;
    NSStackView* footer;
    NSTextField* address;
    NSTextField* privacy;
    NSButton* library;
    NSButton* cancel;
    NSLayoutConstraint* toolbarHeight;
    NSLayoutConstraint* footerHeight;
}

- (instancetype)initWithFrame:(NSRect)frame page:(NSView*)page origin:(NSString*)origin
                   persistent:(BOOL)persistent target:(id)target
{
    self = [super initWithFrame:frame];
    if (! self) return nil;
    _back = [NSButton buttonWithTitle:@"Back" target:target action:@selector(goBack:)];
    _back.enabled = NO;
    _back.toolTip = @"Back";
    library = [NSButton buttonWithTitle:@"Start page" target:target action:@selector(loadLibrary:)];
    library.toolTip = @"Return to the website’s sign-in page";
    address = [NSTextField labelWithString:origin];
    address.toolTip = origin;
    address.alignment = NSTextAlignmentCenter;
    address.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [address setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    privacy = [NSTextField labelWithString:persistent ? @"Remembered on this Mac" : @"Temporary session"];
    privacy.toolTip = persistent ? @"Use Sign out to remove this account’s local website data."
                                 : @"Website data is discarded when this sheet closes.";
    toolbar = [NSStackView stackViewWithViews:@[_back, library]];
    [toolbar addView:address inGravity:NSStackViewGravityCenter];
    [toolbar addView:privacy inGravity:NSStackViewGravityTrailing];

    _status = [NSTextField wrappingLabelWithString:@"After signing in, open My music on the website and add the page showing your playlists."];
    _status.maximumNumberOfLines = 2;
    _status.lineBreakMode = NSLineBreakByWordWrapping;
    [_status setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [_status setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    cancel = [NSButton buttonWithTitle:@"Cancel" target:target action:@selector(cancel:)];
    cancel.keyEquivalent = @"\033";
    _add = [NSButton buttonWithTitle:@"Add playlists from page" target:target action:@selector(addPage:)];
    _add.toolTip = @"Collect the playlist links displayed on this page";
    _add.enabled = NO;
    _done = [NSButton buttonWithTitle:@"Done" target:target action:@selector(save:)];
    _done.enabled = NO;
    footer = [NSStackView stackViewWithViews:@[_status, cancel, _add, _done]];
    footer.distribution = NSStackViewDistributionFill;
    toolbar.wantsLayer = YES;
    footer.wantsLayer = YES;
    for (NSView* item in @[toolbar, page, footer])
    {
        item.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:item];
    }
    toolbarHeight = [toolbar.heightAnchor constraintEqualToConstant:42];
    footerHeight = [footer.heightAnchor constraintEqualToConstant:58];
    [NSLayoutConstraint activateConstraints:@[
        toolbarHeight, footerHeight,
        [toolbar.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [toolbar.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [toolbar.topAnchor constraintEqualToAnchor:self.topAnchor],
        [footer.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [footer.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [footer.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
        [page.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [page.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [page.topAnchor constraintEqualToAnchor:toolbar.bottomAnchor],
        [page.bottomAnchor constraintEqualToAnchor:footer.topAnchor]
    ]];
    return self;
}

- (void)applySkin:(const SkinTokenStore*)tokens dark:(bool)dark
{
    const auto metric = [tokens] (const char* key, double fallback, double low, double high)
    {
        const auto* value = tokens ? tokens->find<double> (key) : nullptr;
        return value ? std::clamp (*value, low, high) : fallback;
    };
    const auto colour = [tokens, dark] (const char* name) -> const juce::Colour*
    {
        if (! tokens) return nullptr;
        const juce::String prefix = dark ? "colors.website.dark." : "colors.website.light.";
        if (const auto* value = tokens->find<juce::Colour> (prefix + name)) return value;
        return tokens->find<juce::Colour> ("colors.website." + juce::String (name));
    };
    const auto padding = metric ("metrics.website.padding", 14, 8, 32);
    const auto gap = metric ("metrics.website.gap", 8, 4, 20);
    auto* appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    for (NSStackView* row in @[toolbar, footer])
    {
        row.appearance = appearance;
        row.edgeInsets = NSEdgeInsetsMake (0, padding, 0, padding);
        row.spacing = gap;
    }
    const auto* top = colour ("toolbar");
    const auto* bottom = colour ("footer");
    __block NSColor* fill;
    [appearance performAsCurrentDrawingAppearance:^{
        fill = [NSColor.windowBackgroundColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    }];
    const auto windowBackground = fill
        ? juce::Colour::fromFloatRGBA (static_cast<float> (fill.redComponent), static_cast<float> (fill.greenComponent),
                                      static_cast<float> (fill.blueComponent), 1.0f)
        : (dark ? juce::Colours::black : juce::Colours::white);
    toolbar.layer.backgroundColor = nativeColour (top ? *top : windowBackground).CGColor;
    footer.layer.backgroundColor = nativeColour (bottom ? *bottom : windowBackground).CGColor;
    const auto textColour = [&] (const char* key, const juce::Colour* background, NSColor* fallback)
    {
        const auto* value = colour (key);
        if (! value && ! background) return fallback;
        const auto surface = background ? background->withAlpha (1.0f) : windowBackground;
        return nativeColour (SkinSession::readableTextColour (value ? *value : surface.contrasting(), surface));
    };
    address.textColor = textColour ("origin", top, NSColor.labelColor);
    privacy.textColor = textColour ("privacy", top, NSColor.secondaryLabelColor);
    _status.textColor = textColour ("status", bottom, NSColor.secondaryLabelColor);

    const auto textSize = metric ("metrics.website.textSize", NSFont.smallSystemFontSize, 11, 15);
    address.font = [NSFont systemFontOfSize:std::max (13.0, textSize) weight:NSFontWeightMedium];
    privacy.font = [NSFont systemFontOfSize:textSize];
    _status.font = websiteFont (tokens ? tokens->find<SkinFontValue> ("fonts.website.status") : nullptr, textSize);
    const auto buttonSize = metric ("metrics.website.buttonSize", NSFont.systemFontSize, 12, 15);
    auto* buttonFont = websiteFont (tokens ? tokens->find<SkinFontValue> ("fonts.website.button") : nullptr, buttonSize);
    const auto* button = colour ("button");
    const auto* primary = colour ("primary");
    for (NSButton* action in @[_back, library, cancel, _add, _done])
    {
        action.font = buttonFont;
        action.bezelColor = button ? nativeColour (*button) : nil;
    }
    _done.bezelColor = primary ? nativeColour (*primary) : NSColor.controlAccentColor;
    toolbarHeight.constant = metric ("metrics.website.toolbarHeight", 42, 38, 72);
    footerHeight.constant = metric ("metrics.website.footerHeight", 58, 48, 96);
}
@end

void PlaylistWebsite::open (NSWindow* window, const MusicSourceAccount& account,
                            std::function<void (WebsitePlaylists::Items)> completion, Mode mode,
                            const SkinTokenStore* tokens, bool dark)
{
    auto* picker = [MWPlaylistWebsite new];
    [picker open:window account:account mode:mode tokens:tokens dark:dark completion:std::move (completion)];
}

void PlaylistWebsite::refreshSkin (const juce::Component& host, const SkinTokenStore* tokens, bool dark)
{
    if (auto* peer = host.getPeer())
    {
        auto* view = [(__bridge NSView*) peer->getNativeHandle() window].attachedSheet.contentView;
        if ([view isKindOfClass:MWPlaylistWebsiteView.class])
            [(MWPlaylistWebsiteView*)view applySkin:tokens dark:dark];
    }
}

void OnlineMusicPanel::openPlaylistWebsite (bool switchAccount, bool manual)
{
    auto* peer = getPeer();
    auto* window = peer ? [(__bridge NSView*) peer->getNativeHandle() window] : nil;
    if (! window || window.attachedSheet) return;
    const auto* source = OnlineMusicCatalog::selected (sources.view().configuration, providerId, false);
    if (! source || source->id != sourceId || ! personalCollections || ! websiteMode) return;
    auto account = source->providers.at (providerId).account;
    if (! account.usesWebsite() || ! account.isValid()) return;
    const auto oldID = account.website.profileID;
    const bool fresh = switchAccount || oldID.isEmpty();
    if (fresh) account.website.profileID = juce::Uuid().toString();
    const auto mode = manual ? PlaylistWebsite::Mode::browse : fresh ? PlaylistWebsite::Mode::signIn : PlaylistWebsite::Mode::refresh;
    PlaylistWebsite::open (window, account,
        [safe = juce::Component::SafePointer<OnlineMusicPanel> (this), id = sourceId, key = providerId, digest = source->digest,
         profile = account.website.profileID, oldID, fresh] (WebsitePlaylists::Items entries)
        {
            if (! entries.empty() && safe && safe->sourceId == id && safe->providerId == key && safe->personalCollections)
            {
                const auto* current = OnlineMusicCatalog::selected (safe->sources.view().configuration, key, false);
                if (current && current->id == id && current->digest == digest && current->providers.at (key).account.website.profileID == oldID)
                {
                    auto result = safe->sources.saveWebsitePlaylists (id, key, digest, std::move (entries), profile);
                    safe->refresh();
                    if (result.wasOk()) return;
                }
            }
            if (fresh) WebsiteSession::remove (profile, [] (juce::Result result)
            {
                if (result.failed()) juce::Logger::writeToLog (result.getErrorMessage());
            });
        }, mode, adapter.tokensFor (*this, SkinRenderTarget::onlineCatalog), controller.isDarkAppearance());
}
