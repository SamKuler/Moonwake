#pragma once

namespace MacUpdater
{
// Call on the main thread after loading desktop preferences and on preference changes.
void setWeeklyChecks (bool enabled);
bool canCheckForUpdates();
void checkForUpdates();
}
