#include <juce_core/juce_core.h>
#import "app/MenuBarCaption_mac.h"
#import <QuartzCore/QuartzCore.h>

namespace
{
class MenuBarCaptionTests final : public juce::UnitTest
{
public:
    MenuBarCaptionTests() : UnitTest ("Menu bar caption", "app") {}
    void runTest() override
    {
        @autoreleasepool
        {
            auto* button = [[NSStatusBarButton alloc] initWithFrame:NSMakeRect (0, 0, 140, 24)];
            button.font = [NSFont menuBarFontOfSize:0];
            button.image = [NSImage imageWithSystemSymbolName:@"waveform" accessibilityDescription:@"Moonwake"];
            button.imagePosition = NSImageLeft;
            button.cell.lineBreakMode = NSLineBreakByTruncatingTail;
            auto* caption = [[MWMenuBarCaption alloc] initWithFrame:NSZeroRect];
            [button addSubview:caption];
            auto* label = static_cast<NSTextField*> (caption.subviews.firstObject);
            const auto animation = [&] { return static_cast<CAKeyframeAnimation*> ([label.layer animationForKey:@"captionScroll"]); };
            NSString* song = @"A long song title that needs to travel across the menu bar";

            beginTest ("Overflow scrolls the complete text inside the native title area");
            [caption updateForButton:button text:song reduceMotion:NO];
            expect (! caption.hidden && animation() != nil);
            expect ([label.stringValue isEqualToString:song]);
            expect ([button.accessibilityLabel isEqualToString:song]);
            expect ([caption hitTest:NSMakePoint (5, 5)] == nil);
            expect (caption.layer.masksToBounds);
            expect (NSContainsRect (button.bounds, caption.frame),
                juce::String::fromUTF8 (NSStringFromRect (caption.frame).UTF8String));
            auto* first = animation();
            if (first != nil)
            {
                const double distance = -[first.values[2] doubleValue];
                expect (distance > 0);
                expectWithinAbsoluteError (distance, label.frame.size.width - 4 - caption.bounds.size.width, 0.001);
                expectWithinAbsoluteError ([first.values.firstObject doubleValue], 0.0, 0.001);
                expectWithinAbsoluteError ([first.values.lastObject doubleValue], 0.0, 0.001);
                const double started = first.beginTime;
                [caption updateForButton:button text:song reduceMotion:NO];
                expectWithinAbsoluteError (animation().beginTime, started, 0.000001);
            }

            beginTest ("Lyric changes and width changes replace the scrolling content");
            NSString* lyric = @"远方的灯光映在河面上，我们沿着长长的街道继续向前走";
            [caption updateForButton:button text:lyric reduceMotion:NO];
            expect ([label.stringValue isEqualToString:lyric] && animation() != nil);
            button.frame = NSMakeRect (0, 0, 100, 24);
            [caption updateForButton:button text:lyric reduceMotion:NO];
            expectWithinAbsoluteError (-[animation().values[2] doubleValue],
                label.frame.size.width - 4 - caption.bounds.size.width, 0.001);

            beginTest ("Reduced motion, short captions and icon mode restore native static text");
            [caption updateForButton:button text:lyric reduceMotion:YES];
            expect (caption.hidden && animation() == nil);
            expect ([button.title isEqualToString:lyric]);
            NSColor* restoredColour = [button.attributedTitle attribute:NSForegroundColorAttributeName atIndex:0 effectiveRange:nil];
            expect (restoredColour == nil || ! [restoredColour isEqual:NSColor.clearColor]);
            [caption updateForButton:button text:lyric reduceMotion:NO];
            expect (! caption.hidden && animation() != nil);
            [caption updateForButton:button text:@"Moonwake" reduceMotion:NO];
            expect (caption.hidden && animation() == nil);
            [caption updateForButton:button text:@"" reduceMotion:NO];
            expect (caption.hidden && animation() == nil && button.title.length == 0);
            expect ([button.accessibilityLabel isEqualToString:@"Moonwake"]);
        }
    }
} menuBarCaptionTests;
}
