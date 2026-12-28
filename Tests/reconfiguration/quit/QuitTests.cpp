#include "app/DesktopIntegration.h"
#include "QuitTests.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include "app/ProductIdentity.h"
#include "app/RemotePlaybackService.h"
#include "plugins/PluginControlScope.h"
#include "ui/PlayerWindow.h"
#include "state/SessionBackup.h"
#include "ui/PluginEditorHost.h"
#include "../../fixtures/LibraryAudioBackend.h"
#include "../dependency/NativeFixture.h"
#include <cstdio>
#include <cstdlib>

namespace
{
void require (bool ok, const char* message)
{
    if (ok) return;
    std::fprintf (stderr, "FAIL: %s\n", message);
    std::_Exit (1);
}

struct QuitProbe
{
    juce::File root = juce::File::createTempFile ("-moonwake-quit");
    PlayerController* controller = nullptr;
    bool callerActive = false, dispatched = false;
    int destructions = 0, nativeCalls = 0, quitRequests = 0;
    std::function<void()> verifyRestoredOwner;
    juce::WaitableEvent releaseCleanup;
    std::atomic_bool cleanupReturned { false };
};
QuitProbe* probe = nullptr;

class HeadlessPlayerWindow final : public juce::Component
{
public:
    explicit HeadlessPlayerWindow (const juce::String&)
        : controller (std::make_unique<LibraryAudioBackend>(), PluginScannerConfiguration {},
                      probe->root.getChildFile ("Artwork"), probe->root.getChildFile ("Audio"),
                      MusicSourceStore (probe->root.getChildFile ("sources.xml")))
    {
        probe->controller = &controller;
    }

    ~HeadlessPlayerWindow() override
    {
        // Stop before member destruction if the owner was released on a live call stack.
        require (! probe->callerActive, "window destroyed before the control caller returned");
        if (probe->verifyRestoredOwner) probe->verifyRestoredOwner();
        ++probe->destructions;
        probe->controller = nullptr;
        RemotePlaybackService::retireBackgroundWork ([]
        {
            require (probe->releaseCleanup.wait (5000), "cleanup release timed out");
            probe->cleanupReturned = true;
        });
    }

    void importCommandLine (const juce::String&) {}
    void setVisible (bool) override {}
    void toFront (bool) {}
    I18n::Language interfaceLanguage() const { return I18n::Language::english; }
    void setInterfaceLanguage (I18n::Language) {}
    void showVisualizerWindow (VisualiserPlot) {}
    void showVisualizer() {}
    void showOnlineCatalogue() {}
    void showQuickSearch() {}
    void showMusicSources() {}
    void toggleDesktopLyrics() {}
    void unlockDesktopLyrics() {}
    void showLyricsSettings() {}
    void showSettings (SettingsSection = SettingsSection::audio) {}
    void chooseSessionBackup (bool, SessionBackup::Scope = SessionBackup::Scope::session) {}
    void showHelp (std::optional<HelpTopics::Id> = {}, bool = false) {}
    void checkSignalPath() {}
    juce::String selectedSystemPlayer() const { return {}; }
    void chooseSystemPlayer (const juce::String&) {}
    void exportDiagnostics() {}
    void showStatus (const juce::String&, bool) {}
    void performPlaybackAction (DesktopAction) {}
    bool isPlaybackActionEnabled (DesktopAction) const { return false; }
    void checkForUpdates() {}
    void copyAudioDiagnostics() {}
    void showVideoOptions() {}
    void showTransitionOptions() {}

private:
    PlayerController controller;
};
}

namespace juce
{
struct HeadlessQuitEndpoint
{
    static void quit()
    {
        require (probe->destructions == 1 && probe->cleanupReturned.load(), "quit ran before owner cleanup");
        ++probe->quitRequests;
    }
};

class HeadlessMenuBarModel : public MenuBarModel
{
public:
    static void setMacMainMenu (MenuBarModel*, const juce::PopupMenu* = nullptr) {}
};
}

// Compile the application's real quit, timer and remote cleanup path with an offscreen owner.
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#define MenuBarModel HeadlessMenuBarModel
#define PlayerWindow HeadlessPlayerWindow
#define JUCEApplicationBase HeadlessQuitEndpoint
#include "../../../Source/Main.cpp"
#undef JUCEApplicationBase
#undef PlayerWindow
#undef MenuBarModel

namespace
{
auto& messages() { return *juce::MessageManager::getInstance(); }

template <typename Predicate>
void dispatchUntil (Predicate done, const char* message)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
    while (! done() && probe->quitRequests == 0
           && juce::Time::getMillisecondCounterHiRes() < deadline)
        messages().runDispatchLoopUntil (5);
    require (done(), message);
}

void dispatchInsideControlCall()
{
    dispatchUntil ([] { return probe->dispatched; }, "queued work did not run inside the caller");
    messages().runDispatchLoopUntil (80);
    require (probe->controller != nullptr && probe->quitRequests == 0,
             "window and message loop must survive nested dispatch");
}

void queueQuit (MoonwakeApplication& application, bool ordinary = false)
{
    application.systemRequestedQuit();
    application.systemRequestedQuit();
    juce::MessageManager::callAsync ([ordinary]
    {
        if (ordinary) require (probe->destructions == 1, "ordinary quit must release its owner on the first dispatch");
        probe->dispatched = true;
    });
}

juce::File insertNativeFixture (PlayerController& controller, const juce::File& descriptions)
{
    StateRestoreResult restore;
    restore.pluginCache = juce::XmlDocument::parse (descriptions);
    require (restore.pluginCache && controller.applyPreparedState (std::move (restore)), "load scanner cache");
    const auto plugins = controller.getKnownPlugins();
    require (plugins.size() == 1, "expected the single lifecycle fixture");
    bool added = false;
    controller.addPluginByIdentifierAsync (plugins[0].createIdentifierString(),
        [&] (bool ok, const juce::String&) { require (ok, "insert native fixture"); added = true; });
    dispatchUntil ([&] { return added; }, "native insertion timed out");

    return juce::File (plugins[0].fileOrIdentifier).getChildFile ("Contents/MacOS/MoonwakeRestartFixture");
}

void captureWithNativeFixture (MoonwakeApplication& application, const juce::File& descriptions)
{
    auto& controller = *probe->controller;
    juce::DynamicLibrary library (insertNativeFixture (controller, descriptions).getFullPathName());
    auto* instance = controller.getEffectPluginForEditor (0);
    require (instance != nullptr, "controller owns fixture");
    const auto* client = instance->getVST3Client();
    auto* component = client != nullptr ? client->getIComponentPtr() : nullptr;
    const auto install = reinterpret_cast<decltype (&fixtureSetCallback)> (library.getFunction ("fixtureSetCallback"));
    require (component && install, "native fixture exports state callback");
    install (component, moonwakeFixture::stateOperation, [] (void*)
    {
        ++probe->nativeCalls;
        dispatchInsideControlCall();
    }, nullptr);

    const juce::Colour accent (0xff325184);
    controller.setThemeAccentColour (accent);
    queueQuit (application);
    PlayerAppState snapshot;
    juce::String error;
    probe->callerActive = true;
    const auto captured = controller.captureStateSnapshot (snapshot, error);
    probe->callerActive = false;
    require (captured && probe->nativeCalls == 1, "native state capture must return");
    require (snapshot.themeAccent == accent && snapshot.effectChain.size() == 1,
             "controller must finish the session snapshot after native getState");
    const auto* saved = snapshot.effectChain.getSlot (0);
    const auto* cached = controller.getEffectChain().getSlot (0);
    require (saved && cached && saved->id == cached->id && saved->serializedState.getSize() > 0
             && saved->serializedState == cached->serializedState, "controller caches native state");
}

void captureDuringEdit (MoonwakeApplication& application, const juce::File& descriptions)
{
    auto& controller = *probe->controller;
    juce::DynamicLibrary library (insertNativeFixture (controller, descriptions).getFullPathName());
    const auto* client = controller.getEffectPluginForEditor (0)->getVST3Client();
    auto* component = client != nullptr ? client->getIComponentPtr() : nullptr;
    const auto install = reinterpret_cast<decltype (&fixtureSetCallback)> (library.getFunction ("fixtureSetCallback"));
    require (component && install, "fixture supplies a single native state callback");
    install (component, moonwakeFixture::stateOperation, [] (void*)
    {
        ++probe->nativeCalls;
        require (probe->controller->setEffectBypassedAtIndex (0, true), "edit bypass during capture");
    }, nullptr);
    PlayerAppState snapshot;
    juce::String error;
    const auto captured = controller.captureStateSnapshot (snapshot, error);
    require (! captured && error.isNotEmpty() && probe->nativeCalls == 1, "superseded capture must fail");
    const auto* slot = controller.getEffectChain().getSlot (0);
    require (slot && slot->bypassed && slot->serializedState.getSize() == 0, "capture must preserve the edited chain and its cache");
    require (controller.captureStateSnapshot (snapshot, error), "next capture succeeds");
    require (snapshot.effectChain.getSlot (0)->bypassed, "retry keeps the current bypass");

    const auto destroyed = reinterpret_cast<decltype (&fixtureDestroyed)> (library.getFunction ("fixtureDestroyed"));
    require (destroyed != nullptr, "fixture supplies destruction count");
    const auto kind = PlayerController::PresetKind::effectChain;
    StateRestoreResult setup;
    setup.presetFile = probe->root.getChildFile ("presets.xml");
    EffectChainPreset replacement;
    replacement.name = "Fresh instance";
    replacement.chain = snapshot.effectChain;
    auto& newSlot = *replacement.chain.getSlotById (slot->id);
    newSlot.serializedState.reset();
    newSlot.bypassed = false;
    const auto sameId = newSlot.id;
    const auto presetId = replacement.id;
    setup.presets.emplace();
    require (setup.presets->put (std::move (replacement)).wasOk()
             && controller.applyPreparedState (std::move (setup)), "load replacement preset");

    const auto captureAcross = [&] (std::function<void()> edit)
    {
        install (component, moonwakeFixture::stateOperation, [] (void* raw)
        {
            ++probe->nativeCalls;
            auto& operation = *static_cast<std::function<void()>*> (raw);
            operation();
        }, &edit);
        require (controller.savePreset (kind, "Superseded capture").failed(), "superseded preset must not be committed");
        require (controller.getPresetLibrary().getEffectChainPresets().size() == 1, "preset library retains only the replacement");
        require (! PluginControlScope::isActive(), "capture releases its control scope");
    };

    bool inserted = false;
    controller.addPluginByIdentifierAsync (controller.getKnownPlugins()[0].createIdentifierString(),
        [&] (bool ok, const juce::String&) { require (ok, "insert second slot"); inserted = true; });
    dispatchUntil ([&] { return inserted; }, "second slot insertion");
    const auto destructionBefore = destroyed();
    captureAcross ([&] { require (controller.removeEffectAtIndex (1), "remove second slot"); });
    require (controller.getEffectChain().size() == 1 && controller.getEffectChain().getSlot (0)->id == sameId,
             "the remaining slot keeps its identity");
    dispatchUntil ([&] { return destroyed() == destructionBefore + 1; }, "removed instance is collected once");

    bool applied = false;
    captureAcross ([&]
    {
        require (controller.applyPreset (kind, presetId, [&] (bool ok, const juce::String&)
            { require (ok, "same-ID preset commits"); applied = true; }).wasOk(), "apply replacement preset");
        dispatchUntil ([&] { return applied; }, "replacement preset completion");
        require (destroyed() == destructionBefore + 1, "original capture keeps its instance alive");
    });
    const auto* current = controller.getEffectChain().getSlot (0);
    require (controller.getActiveEffectPresetId() == presetId && current && current->id == sameId
             && ! current->bypassed && current->serializedState.getSize() == 0, "the new chain retains its own opaque state and bypass");
    dispatchUntil ([&] { return destroyed() == destructionBefore + 2; }, "old capture instance is collected once");
    require (controller.savePreset (kind, "Current instance").wasOk(), "save the replacement normally");
    require (controller.getPresetLibrary().getEffectChainPresets().size() == 2
             && controller.getEffectChain().getSlot (0)->serializedState.getSize() > 0
             && probe->nativeCalls == 3, "subsequent save captures the installed instance");
    queueQuit (application);
}

void quitDuringEditor (MoonwakeApplication& application, bool closing)
{
    const auto nativeCall = [&]
    {
        require (PluginControlScope::isActive(), "editor operation needs a live host scope");
        ++probe->nativeCalls;
        queueQuit (application);
        dispatchInsideControlCall();
    };
    struct Editor final : juce::AudioProcessorEditor
    {
        Editor (juce::AudioProcessor& owner, std::function<void()> close)
            : AudioProcessorEditor (owner), onClose (std::move (close)) { setSize (40, 40); }
        ~Editor() override { if (onClose) onClose(); }
        std::function<void()> onClose;
    };
    struct Processor final : juce::AudioProcessorGraph
    {
        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override
        {
            if (onOpen) onOpen();
            return new Editor (*this, onClose);
        }
        std::function<void()> onOpen, onClose;
    } processor;
    (closing ? processor.onClose : processor.onOpen) = nativeCall;
    probe->callerActive = true;
    auto host = std::make_unique<PluginEditorHost> (processor);
    require (processor.getActiveEditor() != nullptr && ! PluginControlScope::isActive(), "open editor releases its synchronous scope");
    host.reset();
    require (processor.getActiveEditor() == nullptr && probe->nativeCalls == 1, "editor closes once and returns to its caller");
    probe->callerActive = false;
}

void restoreWithNativeFixture (MoonwakeApplication& application, const juce::File& descriptions, bool preset)
{
    auto& controller = *probe->controller;
    juce::DynamicLibrary library (insertNativeFixture (controller, descriptions).getFullPathName());

    PlayerAppState snapshot;
    juce::String error;
    require (controller.captureStateSnapshot (snapshot, error), "capture state for restore");
    const auto* captured = snapshot.effectChain.getSlot (0);
    require (captured && captured->serializedState.getSize() > 0, "captured fixture state");
    const auto expected = *captured;
    require (controller.removeEffectAtIndex (0), "remove the captured instance before restore");

    const auto install = reinterpret_cast<decltype (&fixtureSetNextStateRestoreCallback)>
        (library.getFunction ("fixtureSetNextStateRestoreCallback"));
    require (install != nullptr, "native fixture exports the restore hook");
    install ([] (void* context)
    {
        require (probe->controller->getEffectPluginForEditor (0) == nullptr, "restoring instance already in graph");
        require (PluginControlScope::isActive(), "unprotected owner at native setState");
        ++probe->nativeCalls;
        probe->callerActive = true;
        queueQuit (*static_cast<MoonwakeApplication*> (context));
        dispatchInsideControlCall();
        probe->callerActive = false;
    }, &application);

    juce::String presetId;
    bool presetCompleted = false;
    probe->verifyRestoredOwner = [&]
    {
        const auto* restored = controller.getEffectChain().getSlotById (expected.id);
        require (probe->nativeCalls == 1 && ! controller.isPresetApplyRunning(), "restore must finish before destruction");
        require (restored && restored->available && restored->serializedState == expected.serializedState
                 && controller.getEffectPluginForEditor (0) != nullptr, "restored effect must be installed");
        if (preset)
            require (presetCompleted && controller.getActiveEffectPresetId() == presetId, "preset must commit before quit");
    };

    StateRestoreResult restore;
    if (preset)
    {
        EffectChainPreset saved;
        saved.name = "Quit during restore";
        saved.chain = snapshot.effectChain;
        presetId = saved.id;
        restore.presets.emplace();
        require (restore.presets->put (std::move (saved)).wasOk(), "prepare saved fixture preset");
        require (controller.applyPreparedState (std::move (restore)), "load fixture preset library");
        require (controller.applyPreset (PlayerController::PresetKind::effectChain, presetId,
            [&] (bool success, const juce::String&) { presetCompleted = success; }).wasOk(), "start preset restore");
    }
    else
    {
        restore.state = std::move (snapshot);
        require (controller.applyPreparedState (std::move (restore)), "start session restore");
    }
    dispatchUntil ([] { return probe->destructions == 1; }, "restore or deferred quit timed out");
    probe->verifyRestoredOwner = {};
}
}

int runPluginQuitFixture (const juce::String& scenario, const juce::File& descriptions)
{
    QuitProbe run;
    probe = &run;
    juce::JUCEApplicationBase::createInstance = [] () -> juce::JUCEApplicationBase* { return new MoonwakeApplication; };
    MoonwakeApplication application;
    application.initialise ({});
    if (scenario == "capture")
        captureWithNativeFixture (application, descriptions);
    else if (scenario == "capture-edit")
        captureDuringEdit (application, descriptions);
    else if (scenario == "editor-open" || scenario == "editor-close")
        quitDuringEditor (application, scenario == "editor-close");
    else if (scenario == "session-restore" || scenario == "preset-restore")
        restoreWithNativeFixture (application, descriptions, scenario == "preset-restore");
    else if (scenario == "nested")
    {
        run.callerActive = true;
        {
            const PluginControlScope outer;
            {
                const PluginControlScope inner;
                queueQuit (application);
                dispatchInsideControlCall();
            }
            dispatchInsideControlCall();
        }
        run.callerActive = false;
    }
    else if (scenario == "plain")
    {
        queueQuit (application, true);
        dispatchUntil ([&] { return run.dispatched; }, "ordinary quit dispatch timed out");
    }
    else return 2;

    dispatchUntil ([&] { return run.destructions == 1; }, "window still alive after return");
    messages().runDispatchLoopUntil (40);
    require (run.quitRequests == 0, "message loop must run while cleanup is pending");
    run.releaseCleanup.signal();
    dispatchUntil ([&] { return run.quitRequests == 1; }, "quit must follow cleanup");
    messages().runDispatchLoopUntil (40);
    application.shutdown();
    require (run.destructions == 1 && run.quitRequests == 1, "single destruction followed by a single quit");
    std::printf ("%s native_state_calls=%d destructions=%d cleanup_returned=1 quit=1\n",
                 scenario.toRawUTF8(), run.nativeCalls, run.destructions);
    run.root.deleteRecursively();
    probe = nullptr;
    return 0;
}
