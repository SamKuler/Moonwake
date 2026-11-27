#include "NativeWindowAppearance.h"
#import <AppKit/AppKit.h>

void applyNativeWindowAppearance (juce::ResizableWindow& host, bool dark)
{
    if (auto* peer = host.getPeer())
    {
        auto* window = [(__bridge NSView*) peer->getNativeHandle() window];
        auto* appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        if ([window appearance] != appearance) [window setAppearance:appearance];
        const auto colour = host.getBackgroundColour();
        auto* background = [NSColor colorWithSRGBRed:colour.getFloatRed() green:colour.getFloatGreen()
                                              blue:colour.getFloatBlue() alpha:1.0];
        if (! [[window backgroundColor] isEqual:background]) [window setBackgroundColor:background];
    }
}

bool applyIntegratedWindowTitle (juce::ResizableWindow& host, bool integrated)
{
    if (auto* peer = host.getPeer())
    {
        auto* window = [(__bridge NSView*) peer->getNativeHandle() window];
        if (window == nil) return false;
        const auto currentMask = [window styleMask];
        const auto mask = integrated ? currentMask | NSWindowStyleMaskFullSizeContentView
                                     : currentMask & ~NSWindowStyleMaskFullSizeContentView;
        const bool changed = (currentMask & NSWindowStyleMaskFullScreen) == 0 && currentMask != mask;
        if (changed)
        {
            const auto frame = [window frame];
            [window setStyleMask:mask];
            [window setFrame:frame display:NO];
        }
        [window setTitleVisibility:integrated ? NSWindowTitleHidden : NSWindowTitleVisible];
        [window setTitlebarAppearsTransparent:integrated];
        [window setMovableByWindowBackground:integrated];
        return changed;
    }
    return false;
}

void dragNativeWindow (juce::ResizableWindow& host)
{
    if (auto* peer = host.getPeer())
    {
        auto* window = [(__bridge NSView*) peer->getNativeHandle() window];
        auto* event = [NSApp currentEvent];
        if ([event type] == NSEventTypeLeftMouseDown && [event window] == window)
            [window performWindowDragWithEvent:event];
    }
}

int nativeWindowControlsRight (juce::ResizableWindow& host)
{
    auto* peer = host.getPeer();
    if (! peer) return 0;
    auto* window = [(__bridge NSView*) peer->getNativeHandle() window];
    auto* button = [window standardWindowButton:NSWindowZoomButton];
    if (! button || button.hidden || host.isFullScreen()) return 0;
    return static_cast<int> (std::ceil (NSMaxX ([button convertRect:button.bounds toView:window.contentView]))) + 10;
}
