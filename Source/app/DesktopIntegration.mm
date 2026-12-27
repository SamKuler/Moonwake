#import <Cocoa/Cocoa.h>
#include "i18n/TranslationManager.h"
#import <Carbon/Carbon.h>
#import <QuartzCore/QuartzCore.h>
#include "DesktopIntegration.h"
#include "MenuBarIcons_mac.h"
#import "MenuBarCaption_mac.h"

@interface MWDesktopTarget : NSObject
@property (copy) void (^action)(NSInteger);
@property (nonatomic, readonly) NSStatusItem* item;
@property (nonatomic, readonly) NSMenu* menu;
- (instancetype)initWithItem:(NSStatusItem*)item;
- (void)invoke:(id)sender;
@end
@implementation MWDesktopTarget
- (instancetype)initWithItem:(NSStatusItem*)item
{
    if ((self = [super init]))
    {
        _item = item;
        _menu = [NSMenu new];
        [self listenForPress];
    }
    return self;
}

- (void)listenForPress
{
    NSStatusBarButton* button = _item.button;
    button.target = self;
    button.action = @selector(press:);
    [button sendActionOn:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown];
}

- (void)press:(NSStatusBarButton*)sender
{
    // AppKit can deliver the press before moving the status item to the clicked display.
    // Let that event finish, then use native menu tracking with the updated anchor.
    __weak MWDesktopTarget* target = self;
    dispatch_async (dispatch_get_main_queue(), ^{ [target openMenu]; });
}

- (void)openMenu
{
    NSStatusBarButton* button = _item.button;
    button.action = nil;
    button.target = nil;
    _item.menu = _menu;
    [button performClick:nil];
    _item.menu = nil;
    [self listenForPress];
}

- (void)invoke:(id)sender { if (_action) _action ([sender tag]); }
@end

namespace
{
NSString* ns (const juce::String& s) { return [NSString stringWithUTF8String:s.toRawUTF8()]; }
NSString* keyName (int key)
{
    switch (key)
    {
        case 49: return ns (I18n::tr ("help.menubar.space"));
        case 123: return @"←";
        case 124: return @"→";
        case 125: return @"↓";
        case 126: return @"↑";
    }
    TISInputSourceRef source = TISCopyCurrentASCIICapableKeyboardLayoutInputSource();
    if (source == nullptr) return ns (I18n::format ("help.menubar.key", {{"key", juce::String (key)}}));
    auto data = static_cast<CFDataRef> (TISGetInputSourceProperty (source, kTISPropertyUnicodeKeyLayoutData));
    UniChar chars[8]{};
    UniCharCount count = 0;
    UInt32 dead = 0;
    if (data)
        UCKeyTranslate (reinterpret_cast<const UCKeyboardLayout*> (CFDataGetBytePtr (data)),
                        static_cast<UInt16> (key), kUCKeyActionDisplay, 0, LMGetKbdType(),
                        kUCKeyTranslateNoDeadKeysMask, &dead, 8, &count, chars);
    CFRelease (source);
    if (count && chars[0] >= 32 && chars[0] < 0xf700)
        return [[NSString stringWithCharacters:chars length:count] uppercaseString];
    return ns (I18n::format ("help.menubar.key", {{"key", juce::String (key)}}));
}
NSString* shortcutName (DesktopShortcut k)
{
    return [NSString stringWithFormat:@"%@%@%@%@%@", (k.mods & 4) ? @"⌃" : @"", (k.mods & 2) ? @"⌥" : @"",
            (k.mods & 8) ? @"⇧" : @"", (k.mods & 1) ? @"⌘" : @"", keyName (k.key)];
}
bool systemUsesKey (int key, int modifiers)
{
    CFArrayRef array = nullptr;
    if (CopySymbolicHotKeys (&array) != noErr || ! array) return false;
    NSArray* shortcuts = CFBridgingRelease (array);
    for (NSDictionary* shortcut in shortcuts)
        if ([shortcut[(__bridge NSString*) kHISymbolicHotKeyEnabled] boolValue]
            && [shortcut[(__bridge NSString*) kHISymbolicHotKeyCode] intValue] == key
            && [shortcut[(__bridge NSString*) kHISymbolicHotKeyModifiers] intValue] == modifiers) return true;
    return false;
}
bool menuUsesKey (NSMenu* menu, NSString* key, NSEventModifierFlags modifiers)
{
    for (NSMenuItem* entry in menu.itemArray)
    {
        if (entry.keyEquivalent.length > 0 && entry.keyEquivalentModifierMask == modifiers
            && [entry.keyEquivalent caseInsensitiveCompare:key] == NSOrderedSame) return true;
        if (entry.submenu && menuUsesKey (entry.submenu, key, modifiers)) return true;
    }
    return false;
}
NSString* menuKeyName (int key)
{
    if (key == 49) return @" ";
    constexpr unichar arrows[] {NSLeftArrowFunctionKey, NSRightArrowFunctionKey, NSDownArrowFunctionKey, NSUpArrowFunctionKey};
    if (key >= 123 && key <= 126) return [NSString stringWithCharacters:&arrows[key - 123] length:1];
    return keyName (key);
}
class MacDesktop final : public DesktopBackend
{
public:
    explicit MacDesktop (DesktopIntegration& d) : service (d)
    {
        motionObserver = [NSWorkspace.sharedWorkspace.notificationCenter
            addObserverForName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
            object:nil queue:nil usingBlock:^(NSNotification*) { refresh(); }];
        EventTypeSpec type {kEventClassKeyboard, kEventHotKeyPressed};
        InstallEventHandler (GetApplicationEventTarget(), handle, 1, &type, this, &handler);
    }
    ~MacDesktop() override
    {
        endCapture();
        [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:motionObserver];
        removeItem();
        if (handler) RemoveEventHandler (handler);
    }
    bool install (int i, DesktopShortcut k) override
    {
        if (! handler || k.key < 0 || k.key > 127 || !(k.mods & 7) || (k.mods & ~15)) return false;
        auto mods = ((k.mods & 1) ? cmdKey : 0) | ((k.mods & 2) ? optionKey : 0)
            | ((k.mods & 4) ? controlKey : 0) | ((k.mods & 8) ? shiftKey : 0);
        const auto flags = ((k.mods & 1) ? NSEventModifierFlagCommand : 0)
            | ((k.mods & 2) ? NSEventModifierFlagOption : 0) | ((k.mods & 4) ? NSEventModifierFlagControl : 0)
            | ((k.mods & 8) ? NSEventModifierFlagShift : 0);
        if (systemUsesKey (k.key, mods) || menuUsesKey (NSApp.mainMenu, menuKeyName (k.key), flags)) return false;
        EventHotKeyID id {signature, static_cast<UInt32> (i)};
        return RegisterEventHotKey (static_cast<UInt32> (k.key), static_cast<UInt32> (mods), id,
                                    GetApplicationEventTarget(), kEventHotKeyExclusive, &keys[i]) == noErr;
    }
    void remove (int i) override
    {
        if (keys[i]) UnregisterEventHotKey (keys[i]);
        keys[i] = nullptr;
    }
    void refresh() override
    {
        const auto& prefs = service.preferences();
        if (prefs.menuBar && ! target) createItem();
        if (! prefs.menuBar) removeItem();
        if (auto* item = target.item)
        {
            const auto& s = service.snapshot();
            const auto showLyric = prefs.caption == DesktopPreferences::Caption::lyric && s.lyric.isNotEmpty();
            auto captionText = showLyric ? s.lyric : s.song;
            if (prefs.caption == DesktopPreferences::Caption::icon) captionText.clear();
            auto text = ns (captionText.replaceCharacters ("\r\n", "  ").trim());
            const auto length = prefs.caption == DesktopPreferences::Caption::icon
                ? NSSquareStatusItemLength : prefs.captionWidth;
            if (! juce::exactlyEqual (item.length, length)) item.length = length;
            const auto progress = showLyric ? service.lyricProgress() : std::nullopt;
            [caption applyAppearance:service.menuBarAppearance()];
            [caption updateText:text reduceMotion:NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion
                  lyricProgress:progress ? @(*progress) : nil atTime:CACurrentMediaTime()];
            auto menu = target.menu;
            auto playback = [menu itemWithTag:0];
            NSString* title = s.playing ? ns (I18n::tr ("help.menubar.pause")) : ns (I18n::tr ("help.menubar.play"));
            if (! [playback.title isEqualToString:title])
            {
                playback.title = title;
                if (@available(macOS 11.0, *))
                    playback.image = [NSImage imageWithSystemSymbolName:s.playing ? @"pause.fill" : @"play.fill"
                                                accessibilityDescription:nil];
            }
            playback.enabled = s.canPlayPause;
            [menu itemWithTag:1].title = ns (I18n::tr ("help.menubar.previous"));
            [menu itemWithTag:2].title = ns (I18n::tr ("help.menubar.next"));
            [menu itemWithTag:3].title = ns (I18n::tr ("help.menubar.show"));
            [menu itemWithTag:5].title = ns (I18n::tr ("help.menubar.unlock"));
            [menu itemWithTag:6].title = ns (I18n::tr ("help.menubar.settings"));
            [menu itemWithTag:1].enabled = s.canPrevious;
            [menu itemWithTag:2].enabled = s.canNext;
            [menu itemWithTag:4].title = s.lyricsVisible ? ns (I18n::tr ("help.menubar.hideLyrics")) : ns (I18n::tr ("help.menubar.showLyrics"));
            [menu itemWithTag:5].enabled = s.lyricsLocked;
            const auto& release = service.release();
            auto notice = [menu itemWithTag:7];
            notice.hidden = release.status != UpdateService::Status::update;
            if (! notice.hidden) notice.title = ns (release.description());
        }
    }
    void advanceCaption (std::optional<double> progress) override
    {
        [caption advanceAtTime:CACurrentMediaTime() lyricProgress:progress ? @(*progress) : nil];
    }
    bool supportsRecording() const override { return true; }
    juce::String describe (DesktopShortcut k) const override
    {
        return juce::String::fromUTF8 ([shortcutName (k) UTF8String]);
    }
    bool beginCapture (std::function<void(std::optional<DesktopShortcut>)> callback) override
    {
        NSWindow* window = NSApp.keyWindow;
        if (! NSApp.active || ! window) return false;
        monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent*(NSEvent* event) {
            if (event.window != window) return event;
            if (event.keyCode == kVK_Escape) { callback (std::nullopt); return nil; }
            const int mods = ((event.modifierFlags & NSEventModifierFlagCommand) ? 1 : 0)
                | ((event.modifierFlags & NSEventModifierFlagOption) ? 2 : 0)
                | ((event.modifierFlags & NSEventModifierFlagControl) ? 4 : 0)
                | ((event.modifierFlags & NSEventModifierFlagShift) ? 8 : 0);
            callback (DesktopShortcut {event.keyCode, mods});
            return nil;
        }];
        if (! monitor) return false;
        resignObserver = [NSNotificationCenter.defaultCenter addObserverForName:NSWindowDidResignKeyNotification
            object:window queue:nil usingBlock:^(NSNotification*) { callback (std::nullopt); }];
        return true;
    }
    void endCapture() override
    {
        if (monitor) [NSEvent removeMonitor:monitor];
        if (resignObserver) [NSNotificationCenter.defaultCenter removeObserver:resignObserver];
        monitor = nil;
        resignObserver = nil;
    }
private:
    static constexpr UInt32 signature = 0x4d57484b;
    static OSStatus handle (EventHandlerCallRef, EventRef event, void* context)
    {
        EventHotKeyID id{};
        if (GetEventParameter (event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(id), nullptr, &id) != noErr
            || id.signature != signature || id.id >= 5) return eventNotHandledErr;
        auto& owner = *static_cast<MacDesktop*> (context);
        if (owner.service.recordingIndex() < 0)
            owner.service.perform (static_cast<DesktopAction> (id.id));
        else
        {
            auto next = owner.service.preferences();
            next.shortcuts[static_cast<size_t> (owner.service.recordingIndex())] = next.shortcuts[id.id];
            owner.service.cancelShortcutRecording();
            owner.service.change (next);
        }
        return noErr;
    }
    void removeItem()
    {
        if (! target) return;
        target.action = nil;
        [[NSStatusBar systemStatusBar] removeStatusItem:target.item];
        target = nil;
        caption = nil;
    }
    void createItem()
    {
        auto* item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
        target = [[MWDesktopTarget alloc] initWithItem:item];
        target.action = ^(NSInteger tag) { invoke (tag); };
        caption = [[MWMenuBarCaption alloc] initWithButton:item.button];
        NSMenu* menu = target.menu;
        menu.autoenablesItems = NO;
        NSArray<NSString*>* symbols = @[@"playpause.fill", @"backward.end.fill", @"forward.end.fill", @"macwindow",
                                         @"text.quote", @"lock.open", @"gearshape", @"arrow.triangle.2.circlepath"];
        for (NSInteger i = 0; i < 8; ++i)
        {
            if (i == 3 || i == 6) [menu addItem:[NSMenuItem separatorItem]];
            NSMenuItem* entry = [menu addItemWithTitle:@"" action:@selector(invoke:) keyEquivalent:@""];
            entry.target = target;
            entry.tag = i;
            if (@available(macOS 11.0, *))
                entry.image = [NSImage imageWithSystemSymbolName:symbols[static_cast<NSUInteger> (i)] accessibilityDescription:nil];
        }
    }
    void invoke (NSInteger tag)
    {
        service.perform (tag == 7 ? DesktopAction::about : static_cast<DesktopAction> (tag));
    }
    DesktopIntegration& service;
    EventHandlerRef handler{};
    EventHotKeyRef keys[5]{};
    MWDesktopTarget* target = nil;
    MWMenuBarCaption* caption = nil;
    id monitor = nil, resignObserver = nil, motionObserver = nil;
};
}
std::unique_ptr<DesktopBackend> makeDesktopBackend (DesktopIntegration& d) { return std::make_unique<MacDesktop> (d); }

void MenuBarIcons::set (int group, const juce::String& title, const juce::String& symbol)
{
    groups[group].set (title, symbol);
}

void MenuBarIcons::attach()
{
    if (detach) detach();
    detach = observeMenuBarIcons (NSApp.mainMenu, groups);
}

std::function<void()> observeMenuBarIcons (NSMenu* bar, const MenuBarIcons::Groups& groups)
{
    if (@available(macOS 11.0, *))
    {
        const auto apply = ^(NSMenuItem* entry)
        {
            NSMenu* parent = entry.menu.supermenu;
            if (parent != bar || entry.isSeparatorItem || entry.image) return;
            const auto group = groups.find (static_cast<int> ([parent indexOfItemWithSubmenu:entry.menu]) - 1);
            if (group == groups.end()) return;
            const auto symbol = group->second[juce::String::fromUTF8 (entry.title.UTF8String)];
            if (symbol.isNotEmpty())
                entry.image = [NSImage imageWithSystemSymbolName:ns (symbol) accessibilityDescription:nil];
        };
        for (NSMenuItem* group in bar.itemArray)
            for (NSMenuItem* entry in group.submenu.itemArray) apply (entry);

        // JUCE recreates the immediate items each time a menu opens.
        id token = [NSNotificationCenter.defaultCenter addObserverForName:NSMenuDidAddItemNotification
            object:nil queue:nil usingBlock:^(NSNotification* notice)
            {
                NSMenu* menu = notice.object;
                if (menu.supermenu == bar)
                    apply ([menu itemAtIndex:[notice.userInfo[@"NSMenuItemIndex"] integerValue]]);
            }];
        return [token] { [NSNotificationCenter.defaultCenter removeObserver:token]; };
    }
    return {};
}

MenuBarIcons::~MenuBarIcons()
{
    if (detach) detach();
}
