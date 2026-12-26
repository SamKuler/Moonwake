#import "MenuBarCaption_mac.h"
#include "DesktopIntegration.h"
#include "skin/SkinTokenStore.h"
#include <algorithm>
#include <cmath>

MenuBarAppearance resolveMenuBarAppearance (const SkinTokenStore* tokens)
{
    MenuBarAppearance result;
    if (! tokens) return result;
    if (const auto* symbol = tokens->find<juce::String> ("strings.menuBar.symbol"); symbol && symbol->isNotEmpty())
        result.symbol = *symbol;
    if (const auto* value = tokens->find<double> ("metrics.menuBar.tracking"))
        result.tracking = std::clamp (*value, -0.5, 3.0);
    if (const auto* value = tokens->find<double> ("metrics.menuBar.scrollSpeed"))
        result.scrollSpeed = std::clamp (*value, 6.0, 90.0);
    if (const auto* value = tokens->find<double> ("metrics.menuBar.lyricEnd"))
        result.lyricEnd = std::clamp (*value, 0.5, 1.0);
    if (const auto* value = tokens->find<int64_t> ("durations.menuBar.pause"))
        result.pauseSeconds = static_cast<double> (std::min<int64_t> (*value, 5000)) / 1000.0;
    return result;
}

@implementation MWMenuBarCaption
{
    NSButton* button;
    MenuBarAppearance appearance;
    NSImage* symbol;
    NSSize previousSize;
    NSFont* previousFont;
    NSString* previousText;
    BOOL previousReduceMotion, timed;
    NSAttributedString* line;
    NSRect iconRect, viewport;
    CGFloat overflowDistance, displayedOffset;
    double elapsed, lastTime;
}

- (instancetype)initWithButton:(NSButton*)owner
{
    if ((self = [super init]))
    {
        button = owner;
        symbol = button.image;
        if (! symbol) symbol = [NSImage imageWithSystemSymbolName:@"waveform" accessibilityDescription:@"Moonwake"];
        button.imageScaling = NSImageScaleProportionallyDown;
        button.cell.lineBreakMode = NSLineBreakByTruncatingTail;
    }
    return self;
}

- (void)applyAppearance:(const MenuBarAppearance&)style
{
    if (appearance == style) return;
    if (appearance.symbol != style.symbol)
    {
        NSString* name = [NSString stringWithUTF8String:style.symbol.toRawUTF8()];
        symbol = [NSImage imageWithSystemSymbolName:name accessibilityDescription:@"Moonwake"];
        if (! symbol) symbol = [NSImage imageWithSystemSymbolName:@"waveform" accessibilityDescription:@"Moonwake"];
        [symbol setTemplate:YES];
    }
    appearance = style;
    previousText = nil;
}

- (void)updateText:(NSString*)text reduceMotion:(BOOL)reduceMotion
     lyricProgress:(NSNumber*)progress atTime:(double)time
{
    NSFont* font = button.font;
    if (! font) font = [NSFont menuBarFontOfSize:0];
    const auto size = button.bounds.size;
    lastTime = time;
    if ([previousText isEqualToString:text] && [previousFont isEqual:font]
        && NSEqualSizes (size, previousSize) && previousReduceMotion == reduceMotion
        && timed == (progress != nil))
    {
        if (timed) [self advanceAtTime:time lyricProgress:progress];
        return;
    }

    previousText = [text copy];
    previousFont = font;
    previousSize = size;
    previousReduceMotion = reduceMotion;
    timed = progress != nil;
    line = nil;
    NSString* description = text.length ? text : @"Moonwake";
    button.accessibilityLabel = description;
    button.toolTip = description;
    button.image = symbol;
    button.title = text;
    button.imagePosition = text.length ? NSImageLeft : NSImageOnly;
    if (text.length && ! juce::exactlyEqual (appearance.tracking, 0.0))
        button.attributedTitle = [[NSAttributedString alloc] initWithString:text attributes:@{
            NSFontAttributeName:font, NSKernAttributeName:@(appearance.tracking) }];
    if (reduceMotion || ! text.length) return;

    const auto title = [button.cell titleRectForBounds:button.bounds];
    NSMutableAttributedString* attributed = [button.attributedTitle mutableCopy];
    [attributed addAttribute:NSForegroundColorAttributeName value:NSColor.blackColor range:NSMakeRange (0, text.length)];
    const auto width = std::ceil (attributed.size.width);
    if (NSWidth (title) <= 0 || width <= NSWidth (title)) return;

    // A live NSTextField inside a status item can invalidate AppKit's own snapshot
    // as it switches appearance to draw menu bars on different displays.
    const auto icon = [button.cell imageRectForBounds:button.bounds];
    const auto height = std::min (size.height, std::ceil (std::max (NSHeight (icon), attributed.size.height)));
    iconRect = NSMakeRect (0, (height - NSHeight (icon)) / 2, NSWidth (icon), NSHeight (icon));
    viewport = NSMakeRect (NSMinX (title) - NSMinX (icon), 0, NSWidth (title), height);
    line = attributed;
    overflowDistance = width - NSWidth (title);
    displayedOffset = -1;
    elapsed = 0;
    button.title = @"";
    button.imagePosition = NSImageOnly;
    [self advanceAtTime:time lyricProgress:progress];
}

- (void)advanceAtTime:(double)time lyricProgress:(NSNumber*)progress
{
    if (! line) return;
    double distance;
    if (timed)
    {
        // Leave the tail visible before playback advances to the next cue.
        distance = std::clamp (progress.doubleValue / appearance.lyricEnd, 0.0, 1.0) * overflowDistance;
    }
    else
    {
        elapsed += time - lastTime;
        lastTime = time;
        const auto speed = appearance.scrollSpeed, pause = appearance.pauseSeconds;
        const auto halfCycle = pause + overflowDistance / speed;
        const auto phase = std::fmod (elapsed, 2 * halfCycle);
        const auto travel = std::max (0.0, std::fmod (phase, halfCycle) - pause) * speed;
        distance = phase < halfCycle ? travel : overflowDistance - travel;
    }

    const auto scale = std::max (1.0, button.window.backingScaleFactor);
    const auto offset = std::round (distance * scale) / scale;
    if (std::abs (offset - displayedOffset) < 0.001) return;
    displayedOffset = offset;

    // Capture only immutable frame contents. NSImage may draw after the next cue.
    NSImage* glyph = symbol;
    NSAttributedString* text = line;
    const auto imageArea = iconRect, clip = viewport;
    const auto size = NSMakeSize (NSMaxX (clip), NSHeight (clip));
    auto* image = [NSImage imageWithSize:size flipped:NO drawingHandler:^BOOL(NSRect) {
        [glyph drawInRect:imageArea];
        [NSGraphicsContext saveGraphicsState];
        NSRectClip (clip);
        [text drawAtPoint:NSMakePoint (NSMinX (clip) - offset, (NSHeight (clip) - text.size.height) / 2)];
        [NSGraphicsContext restoreGraphicsState];
        return YES;
    }];
    [image setTemplate:YES];
    button.image = image;
}
@end
