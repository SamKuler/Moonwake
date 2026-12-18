#include "MacUpdater.h"
#import <Sparkle/Sparkle.h>

namespace
{
SPUStandardUpdaterController* controller;
}

void MacUpdater::setWeeklyChecks (bool enabled)
{
    const auto starting = controller == nil;
    if (starting)
        controller = [[SPUStandardUpdaterController alloc] initWithStartingUpdater:NO
                                                                   updaterDelegate:nil
                                                                userDriverDelegate:nil];

    auto* updater = controller.updater;
    if (updater.automaticallyChecksForUpdates != enabled)
        updater.automaticallyChecksForUpdates = enabled;

    // Restore the user's preference before Sparkle schedules its first check.
    if (starting)
        [controller startUpdater];
}

bool MacUpdater::canCheckForUpdates()
{
    return controller.updater.canCheckForUpdates;
}

void MacUpdater::checkForUpdates()
{
    if (canCheckForUpdates())
        [controller checkForUpdates:nil];
}
