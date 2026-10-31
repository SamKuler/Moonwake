#include "PlayerWindow.h"

#import <AppKit/AppKit.h>

void PlayerWindow::installFullScreenObserver()
{
    auto* tokens = [NSMutableArray array];
    for (NSNotificationName name in @[ NSWindowWillEnterFullScreenNotification,
                                      NSWindowDidEnterFullScreenNotification,
                                      NSWindowWillExitFullScreenNotification,
                                      NSWindowDidExitFullScreenNotification ])
    {
        id token = [[NSNotificationCenter defaultCenter] addObserverForName:name object:nil queue:nil
            usingBlock:^(NSNotification* notification)
            {
                // JUCE may replace the native peer when the title-bar buttons change.
                auto* peer = getPeer();
                if (peer == nullptr || notification.object != [(__bridge NSView*) peer->getNativeHandle() window])
                    return;

                const auto starting = [notification.name isEqualToString:NSWindowWillEnterFullScreenNotification]
                                   || [notification.name isEqualToString:NSWindowWillExitFullScreenNotification];
                if (starting)
                {
                    miniResizeAnimation.cancel();
                    miniSnapshot.reset();
                    content->finishPresentationAnimations();
                    rememberNormalBounds();
                    if (! nativeFullScreenRequest)
                        requestedPresentation = [notification.name isEqualToString:NSWindowWillEnterFullScreenNotification]
                            ? PlayerPresentation::immersive : PlayerPresentation::normal;
                }
                fullScreenTransitioning = starting;
                if (! starting)
                {
                    nativeFullScreenRequest.reset();
                    startTimer (30);
                }
            }];
        [tokens addObject:token];
    }
    removeFullScreenObserver = [tokens]
    {
        for (id token in tokens) [[NSNotificationCenter defaultCenter] removeObserver:token];
    };
}

void PlayerWindow::applyAppearance (bool dark)
{
    if (auto* peer = getPeer())
    {
        auto* window = [(__bridge NSView*) peer->getNativeHandle() window];
        auto* appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        if ([window appearance] != appearance) [window setAppearance:appearance];
        const auto colour = getBackgroundColour();
        auto* background = [NSColor colorWithSRGBRed:colour.getFloatRed() green:colour.getFloatGreen()
                                              blue:colour.getFloatBlue() alpha:1.0];
        if (! [[window backgroundColor] isEqual:background]) [window setBackgroundColor:background];
    }
}
