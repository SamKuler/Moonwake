#pragma once

namespace moonwakeFixture
{
using Callback = void (*) (void*);
inline constexpr int setupOperation = 1, processingOffOperation = 2, activeOffOperation = 3, arrangementOperation = 4, stateOperation = 5;
// The state modes are consumed once, including when the host requests both component and controller state.
inline constexpr int restartDuringState = 16;
inline constexpr int blockDuringState = 17;
inline constexpr int stageCounter = 10;
inline constexpr int stateCallsCounter = 14;
inline constexpr int stateRestartsCounter = 15;
inline constexpr int stateRestartResultCounter = 16;
}

extern "C"
{
int fixtureRequest (void* component, int flags);
void fixtureMode (void* component, int mode);
int fixtureRead (void* component, int counter);
void fixtureRelease (void* component);
int fixtureDestroyed();
// Applies to the next native instance; unavailableInputBus=-1 keeps every query available.
void fixtureSetNextBusConfiguration (int inputBuses, int unavailableInputBus, bool auxiliaryEnabled);
int fixtureInitialisations();
int fixtureInitialiseHostReferences();
void fixtureLatency (void* component, int value);
int fixtureCleanupResult();
int fixtureDirtyCalls();
int fixtureDirtyResult();
void fixtureSetCallback (void* component, int operation, moonwakeFixture::Callback callback, void* context);
// Message thread: the next actual setState consumes this process-local slot before invoking it.
void fixtureSetNextStateRestoreCallback (moonwakeFixture::Callback callback, void* context);
}
