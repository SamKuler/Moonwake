#include "app/RemotePlaybackService.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinInstaller.h"
#include "skin/SkinPackage.h"
#include "fixtures/NativeTestWindow.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <cstdio>
#include <cstdlib>

#if JUCE_MAC
 #import <AppKit/AppKit.h>
#include "reconfiguration/quit/QuitTests.h"
#endif

namespace
{
#if JUCE_MAC
class ScopedNativeKeyboardIsolation
{
public:
    ScopedNativeKeyboardIsolation()
    {
        // Test input enters through ComponentPeer. Native key events can otherwise
        // reach the global JUCE focus held by a synthetic fixture.
        monitor = [[NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown | NSEventMaskKeyUp
            handler:^NSEvent* (NSEvent* event)
            {
                juce::ignoreUnused (event);
                return nil;
            }] retain];
    }
    ~ScopedNativeKeyboardIsolation()
    {
        [NSEvent removeMonitor:monitor];
        [monitor release];
    }
private:
    id monitor = nil;
};
#endif

class ConsoleTestRunner final : public juce::UnitTestRunner
{
    void logMessage (const juce::String& message) override
    {
        // JUCE's Windows logger uses OutputDebugString, which CTest cannot capture.
        std::fprintf (stderr, "%s\n", message.toRawUTF8());
    }
};

int runSkinInstallWorker (char* argv[])
{
    const juce::File source (argv[2]);
    const juce::File snapshots (argv[3]);
    const juce::File installs (argv[4]);
    const juce::File barrier (argv[5]);
    const juce::String workerId (argv[6]);

    SkinValidationReport report;
    const auto foundationPackage = SkinBuiltInPackages::create (
        SkinBuiltInPackages::Package::foundation, report);
    const auto foundation = foundationPackage
        ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
    const auto package = SkinPackage::captureSnapshot (
        source, snapshots.getChildFile (workerId), report);
    const auto compiled = package && foundation
        ? SkinCompiler::compile (*package, foundation, report) : nullptr;
    if (! package || ! compiled) return 3;

    const auto ready = barrier.getChildFile (workerId + ".ready");
    if (! ready.replaceWithText ("ready")) return 4;
    const auto start = barrier.getChildFile ("start");
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
    while (! start.existsAsFile()
           && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::Thread::sleep (1);
    if (! start.existsAsFile()) return 5;

    SkinInstaller installer (installs);
    return installer.install (*package, compiled->manifest, {}, report) ? 0 : 6;
}

int runPluginScanProbe (const juce::String& mode)
{
    if (mode == "success")
        return 0;

    if (mode == "failure")
        return 73;

    if (mode == "hang")
    {
        juce::Thread::sleep (10000);
        return 0;
    }

    return 74;
}

int runPluginScannerFixture (int argc, char* argv[])
{
    if (argc == 8 && juce::String (argv[2]) == "blocked-enumeration" && juce::String (argv[4]) == "--discover")
    {
        if (! juce::File (argv[3]).create()) return 82;
        juce::Thread::sleep (10000);
        return 83;
    }
    int protocolIndex = -1;
    for (int index = 3; index < argc; ++index)
        if (juce::String (argv[index]) == "--scan")
        {
            protocolIndex = index;
            break;
        }

    if (protocolIndex < 0 || protocolIndex + 3 >= argc)
        return 75;

    const juce::String mode (argv[2]);
    if (mode == "failure")
        return 76;

    if (mode == "hang"
        || (mode == "success-then-hang" && juce::String (argv[protocolIndex + 2]).contains ("Pending")))
    {
        juce::Thread::sleep (10000);
        return 0;
    }

    const auto writeResult = [&]
    {
        juce::KnownPluginList result;
        juce::PluginDescription description;
        description.name = "Fixture Effect";
        description.manufacturerName = "Moonwake Tests";
        description.pluginFormatName = argv[protocolIndex + 1];
        description.fileOrIdentifier = argv[protocolIndex + 2];
        description.uniqueId = description.fileOrIdentifier.hashCode();
        result.addType (description);
        const auto xml = result.createXml();
        return xml != nullptr
            && xml->writeTo (juce::File (argv[protocolIndex + 3]));
    };

    const auto waitForFile = [] (const juce::File& file)
    {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
        while (! file.existsAsFile()
               && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::Thread::sleep (1);
        return file.existsAsFile();
    };

    if (mode == "collision-first" || mode == "collision-second")
    {
        if (protocolIndex != 4)
            return 79;
        const juce::File barrier (argv[3]);
        const auto firstReady = barrier.getChildFile ("first.ready");
        const auto secondReady = barrier.getChildFile ("second.ready");
        const auto firstWritten = barrier.getChildFile ("first.written");
        const auto secondWritten = barrier.getChildFile ("second.written");

        if (mode == "collision-first")
        {
            if (! firstReady.replaceWithText ("ready")
                || ! waitForFile (secondReady)
                || ! writeResult()
                || ! firstWritten.replaceWithText ("written")
                || ! waitForFile (secondWritten))
                return 80;
            juce::Thread::sleep (100);
            return 0;
        }

        if (! secondReady.replaceWithText ("ready")
            || ! waitForFile (firstWritten)
            || ! writeResult()
            || ! secondWritten.replaceWithText ("written"))
            return 81;
        return 0;
    }

    if (mode != "success" && mode != "success-then-hang")
        return 77;

    return writeResult() ? 0 : 78;
}
#if JUCE_MAC
int runRemoteRetirementFixture()
{
    // A dropped std::thread owner is a process exit code, without a crash reporter in the test.
    std::set_terminate ([] { std::_Exit (91); });
    struct Gates
    {
        juce::WaitableEvent entered, release;
        std::function<void()> onReturn;
    };
    auto first = std::make_shared<Gates>(), second = std::make_shared<Gates>();
    const auto retiring = [] (std::shared_ptr<Gates> gate)
    {
        auto service = std::make_unique<RemotePlaybackService>();
        auto lifetime = std::make_shared<int> (1);
        std::weak_ptr<int> weak = lifetime;
        service->setResolver ([gate, owned = std::move (lifetime)] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
        {
            juce::ignoreUnused (owned);
            gate->entered.signal();
            gate->release.wait (-1);
            if (gate->onReturn) gate->onReturn();
            return juce::Result::fail ("Finished retiring.");
        });
        TrackSource source;
        source.kind = TrackSource::Kind::catalog; source.provider = "fixture"; source.itemId = "retire";
        auto lease = service->reference (source)(juce::AudioChannelSet::stereo());
        if (! gate->entered.wait (2000)) std::_Exit (92);
        lease.reset();
        service.reset();
        return weak;
    };
    const auto firstOwner = retiring (first);
    std::weak_ptr<int> secondOwner;
    bool secondQueued = false, complete = false;
    second->onReturn = [&first, &secondOwner, &secondQueued]
    {
        juce::MessageManager::callAsync ([&first, &secondOwner, &secondQueued]
        {
            // The second resolver has returned; its join is ordered behind the blocked first one.
            secondQueued = ! secondOwner.expired();
            first->release.signal();
        });
    };
    secondOwner = retiring (second);
    RemotePlaybackService::afterPendingCleanup ([&] { complete = true; });
    juce::MessageManager::callAsync ([second] { second->release.signal(); });
    while (! complete) juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return secondQueued && firstOwner.expired() && secondOwner.expired() ? 0 : 93;
}
#endif
} // namespace

int main (int argc, char* argv[])
{
   #if JUCE_MAC
    // Synthetic test windows live for one invocation, including abnormal-exit child fixtures.
    @autoreleasepool
    {
        auto* defaults = [NSUserDefaults standardUserDefaults];
        auto* arguments = [NSMutableDictionary dictionaryWithDictionary:[defaults volatileDomainForName:NSArgumentDomain]];
        arguments[@"ApplePersistenceIgnoreState"] = @YES;
        [defaults setVolatileDomain:arguments forName:NSArgumentDomain];
    }
   #endif
    juce::ScopedJuceInitialiser_GUI initialiser;

    #if JUCE_MAC
    if (argc == 2 && juce::String (argv[1]) == "--remote-retirement-fixture") return runRemoteRetirementFixture();
    if (argc == 4 && juce::String (argv[1]) == "--plugin-quit-fixture")
        return runPluginQuitFixture (argv[2], juce::File (argv[3]));
    #endif

    if (argc == 7 && juce::String (argv[1]) == "--skin-install-worker")
        return runSkinInstallWorker (argv);

    if (argc == 3 && juce::String (argv[1]) == "--plugin-scan-probe")
        return runPluginScanProbe (argv[2]);

    if (argc >= 2 && juce::String (argv[1]) == "--plugin-scan-fixture")
        return runPluginScannerFixture (argc, argv);

   #if JUCE_MAC
    if (argc == 2 && juce::String (argv[1]) == "--object-audio")
    {
        ConsoleTestRunner runner;
        runner.runTestsInCategory ("object-audio");
        if (runner.getNumResults() == 0) return 3;
        for (int i = 0; i < runner.getNumResults(); ++i)
            if (runner.getResult (i)->failures > 0) return 1;
        return 0;
    }
   #endif

    const bool background = argc >= 3 && juce::String (argv[1]) == "--background-filter";
    juce::Array<juce::UnitTest*> selected;
    if (argc != 1)
    {
        if (argc % 2 != 1) return 2;
        juce::StringArray filters;
        const juce::String option = background ? "--background-filter" : "--filter";
        for (int index = 1; index < argc; index += 2)
        {
            if (juce::String (argv[index]) != option || juce::String (argv[index + 1]).isEmpty()) return 2;
            filters.add (argv[index + 1]);
        }
        for (auto* test : juce::UnitTest::getAllTests())
            if (test != nullptr)
                for (const auto& filter : filters)
                    if (test->getName().containsIgnoreCase (filter))
                    {
                        selected.add (test);
                        break;
                    }
        if (selected.isEmpty()) return 3;
    }

   #if JUCE_MAC || JUCE_WINDOWS
    juce::Component nativeHost;
    if (! background)
    {
        // PopupMenu checks the native application's focus even for synthetic peers.
        #if JUCE_MAC
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];
        #endif
        nativeHost.setName ("Moonwake UI Tests");
        nativeHost.setBounds (80, 80, 240, 80);
        nativeHost.addToDesktop (juce::ComponentPeer::windowHasTitleBar
                                | juce::ComponentPeer::windowAppearsOnTaskbar);
        nativeHost.setVisible (true);
        #if JUCE_WINDOWS
        activateNativeTestWindow (nativeHost);
        #else
        nativeHost.toFront (true);
        juce::Process::makeForegroundProcess();
        #endif
        const auto activationDeadline = juce::Time::getMillisecondCounterHiRes() + 1500.0;
        while (! juce::Process::isForegroundProcess()
               && juce::Time::getMillisecondCounterHiRes() < activationDeadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        if (! juce::Process::isForegroundProcess())
        {
            std::fputs ("Moonwake UI tests require an unlocked, active desktop.\n", stderr);
            return 4;
        }
    }
   #endif

   #if JUCE_MAC
    const ScopedNativeKeyboardIsolation keyboardIsolation;
   #endif
    ConsoleTestRunner runner;

    if (argc == 1)
    {
        runner.runAllTests();
    }
    else
    {
        runner.runTests (selected);
    }

    for (int i = 0; i < runner.getNumResults(); ++i)
        if (const auto* result = runner.getResult (i); result != nullptr && result->failures > 0)
            return 1;

    return 0;
}
