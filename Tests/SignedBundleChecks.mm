// Opt-in checks run under the player's own signature, before opening a session or audio device.
#include "app/SystemNowPlayingService.h"
#include <juce_gui_basics/juce_gui_basics.h>
#import <AppKit/AppKit.h>
#include <future>

#if MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
#include "app/PrivateSystemPlayer.h"
#endif

#if MOONWAKE_DISTRIBUTION_APPSTORE
#include "app/LibraryFileAccess.h"
#include "app/ProductPaths.h"
#include "plugins/PluginManager.h"
#include "sources/WebDavClient.h"
#include "state/AtomicTextFile.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <sys/stat.h>
#endif

namespace
{
template<class Ready>
bool waitUntil (double seconds, Ready ready)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000;
    while (! ready())
    {
        if (juce::Time::getMillisecondCounterHiRes() >= deadline) return false;
        @autoreleasepool
        {
            [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.025]];
        }
    }
    return true;
}

int checkMusic (bool request)
{
    const juce::String music = "com.apple.Music";
    SystemNowPlayingService reader;
    reader.selectPlayer (music);
    reader.setEnabled (true);
    const auto ready = [&] { return reader.snapshot()->availabilityResolved; };
    if (! waitUntil (5, ready)) return 2;
    const auto initial = reader.snapshot()->diagnostics.publicPlayer;
    std::printf ("music=%s\n", SystemPlayers::statusName (initial));
    std::fflush (stdout);
    if (request && initial == SystemPlayerStatus::permissionRequired)
    {
        reader.setEnabled (false);
        auto permission = std::make_shared<std::atomic<int>> (0);
        SystemPlayers::requestAccess (music, [permission] (juce::Result result)
            { permission->store (result.wasOk() ? 1 : -1); });
        if (! waitUntil (90, [&] { return permission->load() != 0; })) return 3;
        std::printf ("access=%s\n", permission->load() == 1 ? "granted" : "declined");
        reader.setEnabled (true);
        if (! waitUntil (5, ready)) return 2;
    }

    bool success = true;
    for (const bool automatic : { false, true })
    {
        if (automatic) reader.selectPlayer ({});
        if (! waitUntil (5, ready)) return 2;
        int samples = 0, advances = 0;
        std::shared_ptr<const SystemNowPlayingSnapshot> last;
        // Six distinct samples need five 850 ms polling intervals plus the
        // time spent waiting for Apple Events and any session fallback.
        const auto complete = waitUntil (9, [&]
        {
            const auto current = reader.snapshot();
            if (current->source != music || ! current->hasMedia()) return false;
            if (last && last->sampledAtSeconds >= current->sampledAtSeconds) return false;
            if (last && last->identity == current->identity && current->positionSeconds > last->positionSeconds)
                ++advances;
            last = current;
            return ++samples >= 6;
        });
        const auto state = reader.snapshot();
        std::printf ("mode=%s session=%s public=%s selectedReader=%s musicSamples=%d advanced=%d\n",
                     automatic ? "automatic" : "selected",
                     SystemPlayers::statusName (state->diagnostics.session),
                     SystemPlayers::statusName (state->diagnostics.publicPlayer),
                     ! state->hasMedia() ? "none" : state->diagnostics.sessionSelected ? "session" : "apple-events",
                     samples, advances);
        success &= complete && (! state->playing || advances > 0);
    }
    reader.setEnabled (false);
    return success ? 0 : 4;
}

#if MOONWAKE_DISTRIBUTION_APPSTORE
bool checkPluginHelpers (const juce::File& root)
{
    const auto fixture = juce::File::getSpecialLocation (juce::File::currentApplicationFile)
        .getChildFile ("Contents/PlugIns/Moonwake Hosting Fixture.vst3");
    if (! fixture.isDirectory()) return false;
    PluginScannerConfiguration config;
    config.resultDirectory = root;
    config.candidateProvider = [fixture] (const juce::String& format, const juce::FileSearchPath&)
    {
        if (format == "VST3") return juce::StringArray { fixture.getFullPathName() };
        if (format == "AudioUnit") return juce::StringArray { "AudioUnit:Effects/aufx,nbeq,appl" };
        return juce::StringArray {};
    };
    PluginManager manager (config);
    if (! manager.startScan() || ! waitUntil (35, [&] { return ! manager.getScanStatus().scanning; })) return false;
    manager.setPluginIsolationEnabled (true);
    bool vst = false, au = false;
    for (const auto& plugin : manager.getKnownPlugins())
    {
        const bool isFixture = plugin.pluginFormatName == "VST3" && plugin.fileOrIdentifier == fixture.getFullPathName();
        const bool isEqualiser = plugin.pluginFormatName == "AudioUnit"
                              && plugin.fileOrIdentifier == "AudioUnit:Effects/aufx,nbeq,appl";
        if (! isFixture && ! isEqualiser) continue;
        juce::String error;
        if (! manager.createPluginInstance (plugin, 48000.0, 256, error))
        {
            std::printf ("host error=%s\n", error.toRawUTF8());
            return false;
        }
        vst |= isFixture;
        au |= isEqualiser;
    }
    std::printf ("isolatedHost vst=%d au=%d scanFailed=%d\n", vst, au, manager.getScanStatus().failed);
    return vst && au;
}

int checkContainer (bool restore, const juce::String& runId, int port)
{
    if (runId.length() != 32 || ! runId.containsOnly ("0123456789abcdef")) return 1;
    const auto root = ProductPaths::defaultApplicationDataRoot ("MoonwakeCheck-" + runId);
    if (! root.getFullPathName().contains ("/Containers/com.samkuler.moonwake/Data/")) return 5;
    const auto directory = root.getChildFile ("Library");
    const auto fixture = directory.getChildFile ("probe.txt");
    LibraryFileAccess access (root.getChildFile ("Access.plist"));
    if (! restore)
    {
        if (root.exists() || directory.createDirectory().failed()) return 6;
        const auto written = Moonwake::writeTextAtomically (fixture, "initial")
            && Moonwake::writeTextAtomically (fixture, runId) && fixture.loadFileAsString() == runId;
        const auto granted = access.remember ({ directory }).wasOk();
        std::printf ("container=1 atomicWrite=%d bookmark=%d scopes=%zu\n", written, granted, access.activeScopeCount());
        return written && granted ? 0 : 7;
    }
    if (fixture.loadFileAsString() != runId) return 8;
    const auto restored = access.restore().wasOk() && access.activeScopeCount() > 0
        && access.resolvedPath (fixture).loadFileAsString() == runId;
    std::printf ("restore=%d scopes=%zu\n", restored, access.activeScopeCount());
    const auto hosted = checkPluginHelpers (root);
    bool listed = false;
    if (port >= 1024 && port <= 65535)
    {
        auto listing = std::async (std::launch::async, [port]
        {
            @autoreleasepool
            {
                WebDavConnection server { "check", "Check", "http://127.0.0.1:" + juce::String (port) + "/" };
                return WebDavClient::list (server, {}, SourceCredentials {});
            }
        });
        if (waitUntil (15, [&] { return listing.wait_for (std::chrono::seconds (0)) == std::future_status::ready; }))
        {
            const auto page = listing.get();
            listed = page.error.isEmpty() && page.entries.size() == 1 && page.entries.front().displayName == "probe.wav";
        }
    }
    const bool cleaned = root.deleteRecursively();
    std::printf ("webdav=%d cleaned=%d\n", listed, cleaned);
    return restored && hosted && listed && cleaned ? 0 : 9;
}

int checkExternalLibrary (bool restore, const juce::String& runId, const juce::File& folder,
                          juce::int64 volume, juce::int64 fileId)
{
    if (runId.length() != 32 || ! runId.containsOnly ("0123456789abcdef")) return 1;
    const auto root = ProductPaths::defaultApplicationDataRoot ("MoonwakeSelection-" + runId);
    if (! root.getFullPathName().contains ("/Containers/com.samkuler.moonwake/Data/")) return 5;
    if (folder.getFileName() != "Moonwake Test Library" || fileId <= 0) return 1;
    auto song = folder.getChildFile ("Moonwake.wav");
    const auto store = root.getChildFile ("Access.plist");
    LibraryFileAccess access (store);
    // Sandbox metadata lookup may succeed even when opening the file is denied.
    const auto readableBefore = juce::FileInputStream (song).openedOk();
    if (! restore)
    {
        if (root.exists()) return 6;
        auto* panel = NSOpenPanel.openPanel;
        panel.title = @"Moonwake";
        panel.message = @"Select Moonwake Test Library to check access after relaunch.";
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.canCreateDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.directoryURL = [NSURL fileURLWithFileSystemRepresentation:folder.getFullPathName().toRawUTF8()
                                                           isDirectory:YES relativeToURL:nil];
        [NSApp activate];
        if ([panel runModal] != NSModalResponseOK) return 10;
        auto* url = panel.URL;
        struct stat entry {};
        if (! url.isFileURL || ::stat (url.fileSystemRepresentation, &entry) != 0
            || entry.st_dev != volume || static_cast<juce::int64> (entry.st_ino) != fileId) return 11;
        const juce::File selected (juce::String::fromUTF8 (url.fileSystemRepresentation));
        song = selected.getChildFile ("Moonwake.wav");
        if (access.remember ({ selected }).failed()) return 12;
    }
    else if (! store.existsAsFile() || access.restore().failed()) return 13;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (access.resolvedPath (song)));
    juce::AudioBuffer<float> samples (2, 256);
    const bool decoded = reader && reader->numChannels == 2 && reader->lengthInSamples == 48000
        && reader->read (&samples, 0, samples.getNumSamples(), 0, true, true)
        && samples.getMagnitude (0, 0, samples.getNumSamples()) > 0.0f;
    std::printf ("external restore=%d readableBefore=%d scopes=%zu decoded=%d\n",
                 restore, readableBefore, access.activeScopeCount(), decoded);
    if (! decoded || access.activeScopeCount() == 0) return 14;
    if (restore && (! store.deleteFile() || ! root.deleteFile())) return 15;
    return 0;
}
#endif
}

int runSignedBundleChecks (int, char**);
int runSignedBundleChecks (int argc, char** argv)
{
    @autoreleasepool
    {
        if (argc < 3) return 1;
        const juce::String mode (argv[2]);
        [NSApplication.sharedApplication setActivationPolicy:mode == "select"
            ? NSApplicationActivationPolicyAccessory : NSApplicationActivationPolicyProhibited];
        juce::ScopedJuceInitialiser_GUI juceScope;
        int code = 1;
       #if MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
        if (argc == 3 && mode == "session")
        {
            SystemNowPlayingService reader (createPrivateSystemPlayer());
            reader.setEnabled (true);
            int samples = 0, media = 0, advances = 0;
            std::shared_ptr<const SystemNowPlayingSnapshot> last;
            const auto complete = waitUntil (8, [&]
            {
                auto current = reader.snapshot();
                if (! current->availabilityResolved || (last && current->sampledAtSeconds <= last->sampledAtSeconds))
                    return false;
                if (current->hasMedia() && current->diagnostics.sessionSelected)
                {
                    ++media;
                    if (last && current->identity == last->identity && current->hasPosition && last->hasPosition
                        && current->positionSeconds > last->positionSeconds) ++advances;
                }
                last = current;
                return ++samples >= 5;
            });
            reader.setEnabled (false);
            if (! last) return 2;
            const auto& result = last->diagnostics;
            std::printf ("session=%s pathBased=%d item=%d info=%d independentState=%d samples=%d media=%d advanced=%d\n",
                         SystemPlayers::statusName (result.session), result.pathBased, result.hasSessionItem,
                         result.hasSessionInfo, result.stateReported, samples, media, advances);
            code = complete && media && last->hasMedia() && result.sessionSelected ? 0 : 4;
        }
       #endif
        if (argc == 3 && (mode == "music" || mode == "music-authorise"))
            code = checkMusic (mode == "music-authorise");
       #if MOONWAKE_DISTRIBUTION_APPSTORE
        if (argc == 7 && (mode == "select" || mode == "reopen") && juce::File::isAbsolutePath (argv[4]))
            code = checkExternalLibrary (mode == "reopen", argv[3], juce::File (argv[4]),
                                         juce::String (argv[5]).getLargeIntValue(), juce::String (argv[6]).getLargeIntValue());
        if (argc == 4 && mode == "write") code = checkContainer (false, argv[3], 0);
        if (argc == 5 && mode == "restore") code = checkContainer (true, argv[3], juce::String (argv[4]).getIntValue());
       #endif
        std::printf ("checkResult=%d\n", code);
        return code;
    }
}
