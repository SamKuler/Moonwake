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
