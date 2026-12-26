#include "app/DesktopIntegration.h"
#import "app/MenuBarCaption_mac.h"
#include "skin/SkinTokenStore.h"
#include "ui/AssociatedVideoWindow.h"
#if ! MOONWAKE_DISTRIBUTION_APPSTORE
 #include "ui/PlaylistWebsite_mac.h"
#endif
#include <juce_gui_extra/juce_gui_extra.h>
#import <AVFoundation/AVFoundation.h>

namespace
{
class SkinNativeStyleTests final : public juce::UnitTest
{
public:
    SkinNativeStyleTests() : UnitTest ("Native skin surfaces", "skin") {}

    void runTest() override
    {
        @autoreleasepool
        {
            [NSApplication sharedApplication];
            beginTest ("Native surface overrides use compiled skin tokens");
            SkinValidationReport report;
            const auto data = juce::JSON::parse (R"({
                "colors":{
                    "website.toolbar":"#000000", "website.origin":"#00000000", "website.privacy":"#000000",
                    "website.footer":"#ffffff", "website.status":"#ffffff", "website.primary":"#bb0044",
                    "video.background":"#12345644", "video.dark.background":"#271053"
                },
                "metrics":{
                    "website.toolbarHeight":62, "website.footerHeight":82, "website.gap":18,
                    "website.padding":30, "website.textSize":14, "website.buttonSize":15, "video.inset":24,
                    "menuBar.tracking":2, "menuBar.scrollSpeed":65, "menuBar.lyricEnd":0.55
                },
                "strings":{"menuBar.symbol":"music.note"},
                "durations":{"menuBar.pause":250},
                "fonts":{"website.button":{"families":["system-ui"],"weight":700}}
            })");
            const auto doc = SkinSchemaValidator::validate (SkinSchemaDocument::tokens, data, "tokens.json", report);
            auto tokens = doc ? SkinTokenStore::compile (*doc, nullptr, report) : std::nullopt;
            expect (tokens.has_value(), report.toText());
            if (! tokens) return;
           #if ! MOONWAKE_DISTRIBUTION_APPSTORE
            checkWebsite (*tokens);
           #endif
            checkVideo (*tokens);
            checkCaption (*tokens);
        }
    }

private:
   #if ! MOONWAKE_DISTRIBUTION_APPSTORE
    void checkWebsite (const SkinTokenStore& tokens)
    {
        beginTest ("Skin updates resize the page around native actions and keep login notices legible");
        for (const auto width : { 1000.0, 1120.0 })
        {
            auto* page = [NSView new];
            auto* host = [[MWPlaylistWebsiteView alloc] initWithFrame:NSMakeRect (0, 0, width, 634)
                page:page origin:@"https://music.example" persistent:YES target:nil];
            [host applySkin:nullptr dark:false];
            [host layoutSubtreeIfNeeded];
            const auto original = page.frame;
            host.add.enabled = YES;
            host.done.hidden = YES;
            [host applySkin:&tokens dark:false];
            [host layoutSubtreeIfNeeded];
            expect (NSEqualRects (page.frame, NSMakeRect (0, 82, width, 634 - 62 - 82)));
            expect (page.superview == host && host.add.enabled && host.done.hidden);
            expect (juce::exactlyEqual (host.status.font.pointSize, 14.0));
            expect (juce::exactlyEqual (host.add.font.pointSize, 15.0));
            expect ([host.status.textColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace].redComponent < 0.47);
            NSStackView* toolbar = nil;
            for (NSView* row in host.subviews)
                if ([host.back isDescendantOf:row]) toolbar = (NSStackView*)row;
            expect (toolbar != nil && juce::exactlyEqual (toolbar.edgeInsets.left, 30.0));
            for (const auto gravity : { NSStackViewGravityCenter, NSStackViewGravityTrailing })
            {
                NSTextField* notice = [toolbar viewsInGravity:gravity].firstObject;
                auto* colour = [notice.textColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                expect (notice && ! notice.hidden && NSWidth (notice.frame) > 0);
                expect (colour.redComponent > 0.45 && juce::exactlyEqual (colour.alphaComponent, 1.0));
            }
            host.done.hidden = NO;
            [host layoutSubtreeIfNeeded];
            for (NSView* item in @[host.back, host.status, host.add, host.done])
            {
                const auto bounds = [item convertRect:item.bounds toView:host];
                expect (NSContainsRect (host.bounds, bounds) && ! NSIntersectsRect (bounds, page.frame));
            }
            [host applySkin:nullptr dark:false];
            [host layoutSubtreeIfNeeded];
            expect (NSEqualRects (page.frame, original) && host.add.enabled && ! host.done.hidden);
        }
    }
   #endif

    void checkVideo (const SkinTokenStore& tokens)
    {
        beginTest ("Video host insets and backdrop change without replacing the aspect-fit player layer");
        AssociatedVideoWindow window;
        auto* content = dynamic_cast<juce::NSViewComponent*> (window.getContentComponent());
        expect (content != nullptr);
        if (! content) return;
        auto* view = (__bridge NSView*)content->getView();
        auto* layer = (AVPlayerLayer*)view.layer.sublayers.firstObject;
        const auto outer = window.getBounds(), original = content->getBounds();
        window.applySkin (&tokens, false);
        expect (window.getBackgroundColour() == juce::Colour (0xff123456));
        expect (window.getBounds() == outer && content->getBounds() == original.reduced (24));
        window.applySkin (&tokens, true);
        expect (window.getBackgroundColour() == juce::Colour (0xff271053));
        expect (view.layer.sublayers.firstObject == layer && [layer.videoGravity isEqual:AVLayerVideoGravityResizeAspect]);
        window.applySkin (nullptr, false);
        expect (window.getBackgroundColour() == juce::Colours::black && content->getBounds() == original);
        window.setSize (100, 64);
        window.applySkin (&tokens, false);
        expect (content->getHeight() >= 32 && content->getWidth() >= 50);
    }

    void checkCaption (const SkinTokenStore& tokens)
    {
        beginTest ("Template, tracking and cue pacing follow the skin within the user's menu bar size");
        auto* button = [[NSStatusBarButton alloc] initWithFrame:NSMakeRect (0, 0, 140, 24)];
        button.font = [NSFont menuBarFontOfSize:0];
        auto* caption = [[MWMenuBarCaption alloc] initWithButton:button];
        NSString* text = @"Follow the lights on the water until they disappear from sight";
        [caption updateText:text reduceMotion:YES lyricProgress:@0 atTime:0];
        auto* original = button.image;
        [caption applyAppearance:resolveMenuBarAppearance (&tokens)];
        [caption updateText:text reduceMotion:YES lyricProgress:@0 atTime:0];
        auto* symbol = button.image;
        NSNumber* kerning = [button.attributedTitle attribute:NSKernAttributeName atIndex:0 effectiveRange:nullptr];
        expect (symbol != original && [symbol isTemplate] && [kerning isEqual:@2]);
        [caption advanceAtTime:1 lyricProgress:@0.55];
        expect (button.image == symbol && [button.accessibilityLabel isEqual:text]);
        [caption updateText:text reduceMotion:NO lyricProgress:@0 atTime:1];
        auto* start = button.image;
        [caption advanceAtTime:2 lyricProgress:@0.55];
        auto* end = button.image;
        expect (end != start && [end isTemplate] && end.size.width <= 140 && end.size.height <= 24);
        [caption advanceAtTime:3 lyricProgress:@0.8];
        expect (button.image == end);
        [caption advanceAtTime:4 lyricProgress:@0];
        expect ([button.image.TIFFRepresentation isEqual:start.TIFFRepresentation]);
        [caption updateText:text reduceMotion:NO lyricProgress:nil atTime:5];
        auto* title = button.image;
        [caption advanceAtTime:5.1 lyricProgress:nil];
        expect (button.image == title);
        [caption advanceAtTime:5.5 lyricProgress:nil];
        expect (button.image != title && juce::exactlyEqual (NSWidth (button.bounds), 140.0));
        [caption applyAppearance:resolveMenuBarAppearance (nullptr)];
        [caption updateText:text reduceMotion:NO lyricProgress:@0.55 atTime:6];
        auto* restored = button.image;
        [caption advanceAtTime:7 lyricProgress:@0.8];
        expect (button.image != restored);
    }
} skinNativeStyleTests;
}
