#include <juce_gui_basics/juce_gui_basics.h>
#import <AppKit/AppKit.h>

bool checkVisualiserWindowChrome (juce::DocumentWindow& host, bool dark, const juce::File& capture)
{
    auto* peer = host.getPeer();
    if (! peer) return false;
    NSWindow* window = [(__bridge NSView*) peer->getNativeHandle() window];
    const auto flags = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView;
    auto* close = [window standardWindowButton:NSWindowCloseButton];
    auto* zoom = [window standardWindowButton:NSWindowZoomButton];
    if (! window || (window.styleMask & flags) != flags || ! window.movable || ! close.enabled || ! zoom.enabled
        || window.titleVisibility != NSWindowTitleHidden || ! window.titlebarAppearsTransparent
        || ! [window.appearance.name isEqualToString:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua])
        return false;
    const NSRect client = window.contentView.bounds;
    if (std::abs (NSWidth (client) - host.getWidth()) > 1 || std::abs (NSHeight (client) - host.getHeight()) > 1)
        return false;
    const auto controlsEnd = NSMaxX ([zoom convertRect:zoom.bounds toView:window.contentView]);
    juce::Logger::writeToLog (host.getName() + (dark ? " dark " : " light ") + juce::String (NSWidth (client), 0)
        + " x " + juce::String (NSHeight (client), 0) + " pt; native controls end at " + juce::String (controlsEnd, 0));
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
