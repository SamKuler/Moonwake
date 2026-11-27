#include <juce_gui_basics/juce_gui_basics.h>
#import <AppKit/AppKit.h>

bool checkVisualiserWindowChrome (juce::DocumentWindow& host, const juce::File& capture)
{
    auto* peer = host.getPeer();
    if (! peer) return false;
    NSWindow* window = [(__bridge NSView*) peer->getNativeHandle() window];
    const auto flags = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable;
    if (! window || (window.styleMask & flags) != flags || ! window.movable
        || ! [window standardWindowButton:NSWindowCloseButton].enabled
        || ! [window.title containsString:@"Harmonic sweep"]
        || ! [window.appearance.name isEqualToString:NSAppearanceNameDarkAqua])
        return false;
    const NSRect client = window.contentView.bounds;
    if (NSWidth (client) != 864 || NSHeight (client) != 464
        || NSHeight (window.frame) <= NSHeight (client))
        return false;
    juce::Logger::writeToLog ("Detached window frame " + juce::String (NSWidth (window.frame), 0) + " x "
        + juce::String (NSHeight (window.frame), 0) + " pt; client 864 x 464 pt; plots 840 x 440 pt");
    if (capture == juce::File {}) return true;
    // Render only this fixture's NSThemeFrame, including its native title bar.
    NSView* frame = window.contentView.superview;
    [frame layoutSubtreeIfNeeded];
    [window displayIfNeeded];
    NSBitmapImageRep* bitmap = [frame bitmapImageRepForCachingDisplayInRect:frame.bounds];
    if (! bitmap) return false;
    [frame cacheDisplayInRect:frame.bounds toBitmapImageRep:bitmap];
    NSData* png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    return png && capture.replaceWithData (png.bytes, png.length);
}

bool changeVisualiserFixtureFullscreen (juce::DocumentWindow& host, bool enter)
{
    auto* peer = host.getPeer();
    if (! peer) return false;
    NSWindow* window = [(__bridge NSView*) peer->getNativeHandle() window];
    if (! window) return false;
    __block BOOL completed = NO;
    auto* center = [NSNotificationCenter defaultCenter];
    auto notification = enter ? NSWindowDidEnterFullScreenNotification : NSWindowDidExitFullScreenNotification;
    id token = [center addObserverForName:notification object:window queue:nil usingBlock:^(NSNotification*) { completed = YES; }];
    host.toFront (true);
    host.setFullScreen (enter);
    const auto end = juce::Time::getMillisecondCounterHiRes() + 7000;
    while (! completed && juce::Time::getMillisecondCounterHiRes() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (25);
    [center removeObserver:token];
    juce::Logger::writeToLog (host.getName() + " fullscreen " + juce::String (static_cast<int> (host.isFullScreen()))
                              + " / notification " + juce::String (static_cast<int> (completed)));
    return completed && host.isFullScreen() == enter;
}
