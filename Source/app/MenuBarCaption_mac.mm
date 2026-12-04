#import "MenuBarCaption_mac.h"
#import <QuartzCore/QuartzCore.h>
#include <cmath>

@implementation MWMenuBarCaption
{
    NSTextField* label;
    NSString* previousText;
    NSFont* previousFont;
    CGFloat previousWidth;
    BOOL previousReduceMotion;
}
- (instancetype)initWithFrame:(NSRect)frame
{
    if ((self = [super initWithFrame:frame]))
    {
        self.wantsLayer = YES;
        self.layer.masksToBounds = YES;
        self.accessibilityElement = NO;
        label = [NSTextField labelWithString:@""];
        label.lineBreakMode = NSLineBreakByClipping;
        label.cell.wraps = NO;
        label.cell.scrollable = YES;
        label.wantsLayer = YES;
        label.accessibilityElement = NO;
        [self addSubview:label];
    }
    return self;
}
- (NSView*)hitTest:(NSPoint)point { return nil; }
- (void)setMenuTracking:(BOOL)tracking
{
    label.textColor = tracking ? NSColor.selectedMenuItemTextColor : NSColor.labelColor;
}
- (void)updateForButton:(NSButton*)button text:(NSString*)text reduceMotion:(BOOL)reduceMotion
{
    NSFont* font = button.font;
    if (font == nil) font = [NSFont menuBarFontOfSize:0];
    button.title = text;
    button.accessibilityLabel = text.length ? text : @"Moonwake";
    auto frame = [button.cell titleRectForBounds:button.bounds];
    // Status cells can report a title baseline outside button-local coordinates.
    frame.origin.y = NSMidY (button.bounds) - frame.size.height * 0.5;
    const CGFloat textWidth = ceil ([text sizeWithAttributes:@{ NSFontAttributeName:font }].width);
    const BOOL overflow = text.length && textWidth > frame.size.width && frame.size.width > 0;
    self.hidden = ! overflow || reduceMotion;
    self.frame = frame;
    if (! self.hidden)
        button.attributedTitle = [[NSAttributedString alloc] initWithString:text attributes:@{
            NSFontAttributeName:font, NSForegroundColorAttributeName:NSColor.clearColor }];

    // Playback snapshots can refresh much faster than one scrolling cycle.
    if ([previousText isEqualToString:text] && [previousFont isEqual:font]
        && std::abs (previousWidth - frame.size.width) < 0.001 && previousReduceMotion == reduceMotion) return;
    previousText = [text copy];
    previousFont = font;
    previousWidth = frame.size.width;
    previousReduceMotion = reduceMotion;
    [label.layer removeAnimationForKey:@"captionScroll"];
    if (self.hidden) return;

    label.stringValue = text;
    label.font = font;
    // NSTextFieldCell reserves two points on each side of its text.
    label.frame = NSMakeRect (-2, 0, textWidth + 4, frame.size.height);
    const double distance = textWidth - frame.size.width;
    const double travel = distance / 30.0;
    const double pause = 1.5;
    const double duration = 2.0 * (pause + travel);
    auto* animation = [CAKeyframeAnimation animationWithKeyPath:@"transform.translation.x"];
    animation.values = @[@0, @0, @(-distance), @(-distance), @0];
    animation.keyTimes = @[@0, @(pause / duration), @((pause + travel) / duration),
                          @((2.0 * pause + travel) / duration), @1];
    animation.duration = duration;
    animation.beginTime = [label.layer convertTime:CACurrentMediaTime() fromLayer:nil];
    animation.repeatCount = HUGE_VALF;
    animation.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionLinear];
    [label.layer addAnimation:animation forKey:@"captionScroll"];
}
@end
