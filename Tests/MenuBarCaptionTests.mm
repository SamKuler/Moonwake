#include <juce_core/juce_core.h>
#include <cmath>
#import "app/MenuBarCaption_mac.h"
#include "app/MenuBarIcons_mac.h"

namespace
{
class MenuBarIconsTests final : public juce::UnitTest
{
public:
    MenuBarIconsTests() : UnitTest ("Native menu command icons", "app") {}
    void runTest() override
    {
        if (@available(macOS 11.0, *))
        {
            beginTest ("Menu rebuilds preserve command images and leave identically named user items alone");
            NSMenu* bar = [NSMenu new];
            [bar addItemWithTitle:@"Application" action:nil keyEquivalent:@""];
            NSMenu* playback = [NSMenu new];
            [bar addItemWithTitle:@"Playback" action:nil keyEquivalent:@""].submenu = playback;
            auto* first = [playback addItemWithTitle:@"Play" action:nil keyEquivalent:@"p"];
            MenuBarIcons::Groups symbols;
            symbols[0].set ("Play", "play.fill");
            auto detach = observeMenuBarIcons (bar, symbols);
            expect (first.image != nil && [first.keyEquivalent isEqualToString:@"p"]);
            [playback removeAllItems];
            [playback addItemWithTitle:@"Pause" action:nil keyEquivalent:@""];
            auto* rebuilt = [playback addItemWithTitle:@"Play" action:nil keyEquivalent:@"p"];
            expect (rebuilt.image != nil);
            NSMenu* children = [NSMenu new];
            [playback addItemWithTitle:@"Playlists" action:nil keyEquivalent:@""].submenu = children;
            expect ([children addItemWithTitle:@"Play" action:nil keyEquivalent:@""].image == nil);
            detach();
            expect ([playback addItemWithTitle:@"Play" action:nil keyEquivalent:@""].image == nil);
        }
    }
} menuBarIconsTests;

class MenuBarCaptionTests final : public juce::UnitTest
{
public:
    MenuBarCaptionTests() : UnitTest ("Menu bar caption", "app") {}
    void runTest() override
    {
        @autoreleasepool
        {
            [NSApplication sharedApplication];
            auto* button = [[NSStatusBarButton alloc] initWithFrame:NSMakeRect (0, 0, 140, 24)];
            NSFont* font = [NSFont menuBarFontOfSize:0];
            button.font = font;
            button.image = [NSImage imageWithSystemSymbolName:@"waveform" accessibilityDescription:@"Moonwake"];
            auto* symbol = button.image;
            auto* caption = [[MWMenuBarCaption alloc] initWithButton:button];
            NSString* song = @"A long song title that needs to travel across the menu bar";
            NSArray<NSView*>* children = [button.subviews copy];
            const auto sameFrame = [this] (NSImage* a, NSImage* b)
            {
                NSData* first = a.TIFFRepresentation;
                NSData* second = b.TIFFRepresentation;
                expect (first.length > 0 && second.length > 0);
                return [first isEqualToData:second];
            };

            beginTest ("An overflowing title scrolls on the native button and holds each endpoint");
            button.imagePosition = NSImageLeft;
            button.title = song;
            const auto title = [button.cell titleRectForBounds:button.bounds];
            const auto width = [song sizeWithAttributes:@{NSFontAttributeName:font}].width;
            const auto halfCycle = 1.5 + (std::ceil (width) - NSWidth (title)) / 30.0;
            [caption updateText:song reduceMotion:NO lyricProgress:nil atTime:0];
            auto* head = button.image;
            expect (head != symbol && [head isTemplate]);
            expect ([button.subviews isEqualToArray:children]);
            expect (head.size.width <= NSWidth (button.bounds) && head.size.width > NSWidth (title));
            expect ([button.accessibilityLabel isEqualToString:song]);
            [caption advanceAtTime:1.25 lyricProgress:nil];
            expect (button.image == head);
            [caption updateText:song reduceMotion:NO lyricProgress:nil atTime:1.25];
            expect (button.image == head);
            [caption advanceAtTime:halfCycle lyricProgress:nil];
            auto* tail = button.image;
            expect (! sameFrame (tail, head));
            [caption advanceAtTime:halfCycle + 1.25 lyricProgress:nil];
            expect (button.image == tail);
            [caption advanceAtTime:2 * halfCycle lyricProgress:nil];
            expect (sameFrame (button.image, head));

            beginTest ("Lyric frames follow seeks and skip subpixel changes and the trailing hold");
            NSString* lyric = @"远方的灯光映在河面上，我们沿着长长的街道继续向前走，等清晨的第一束光穿过山谷";
            [caption updateText:lyric reduceMotion:NO lyricProgress:@0 atTime:0];
            auto* first = button.image;
            [caption advanceAtTime:1 lyricProgress:@0.00001];
            expect (button.image == first);
            [caption advanceAtTime:2 lyricProgress:@0.425];
            auto* middle = button.image;
            expect (! sameFrame (middle, first));
            [caption advanceAtTime:3 lyricProgress:@0.85];
            auto* last = button.image;
            expect (! sameFrame (last, middle));
            [caption advanceAtTime:4 lyricProgress:@0.99];
            expect (button.image == last);
            [caption advanceAtTime:5 lyricProgress:@0];
            expect (sameFrame (button.image, first));
            button.frame = NSMakeRect (0, 0, 100, 24);
            [caption updateText:lyric reduceMotion:NO lyricProgress:@0.9 atTime:6];
            expect (button.image.size.width < last.size.width);

            beginTest ("Reduced motion, short captions and icon mode use a static system button");
            [caption updateText:lyric reduceMotion:YES lyricProgress:@0.9 atTime:7];
            expect (button.image == symbol && [button.title isEqualToString:lyric]);
            [caption advanceAtTime:8 lyricProgress:@0.5];
            expect (button.image == symbol);
            [caption updateText:lyric reduceMotion:NO lyricProgress:@0.9 atTime:9];
            expect (button.image != symbol);
            [caption updateText:@"Hi" reduceMotion:NO lyricProgress:nil atTime:10];
            [caption advanceAtTime:20 lyricProgress:nil];
            expect (button.image == symbol && [button.title isEqualToString:@"Hi"]);
            [caption updateText:@"" reduceMotion:NO lyricProgress:nil atTime:21];
            expect (button.image == symbol && button.title.length == 0 && button.imagePosition == NSImageOnly);
            expect ([button.accessibilityLabel isEqualToString:@"Moonwake"]);
        }
    }
} menuBarCaptionTests;
}
