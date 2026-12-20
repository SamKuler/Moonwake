#include "app/SupportDiagnostics.h"
#include "app/PlayerViewState.h"
#include "app/ProductIdentity.h"
#include "fixtures/TemporaryDirectoryCleanup.h"

namespace
{
class SupportDiagnosticsTests final : public juce::UnitTest
{
public:
    SupportDiagnosticsTests() : UnitTest ("SupportDiagnostics", "app") {}

    void runTest() override
    {
        using namespace SupportDiagnostics;
        beginTest ("Audio settings and error flags survive export with no readable crash report");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("MoonwakeDiagnostics-" + juce::Uuid().toString());
        const auto cleanup = juce::ScopeGuard { [&] { expect (deleteTestDirectory (root)); } };
        const auto reports = root.getChildFile ("reports");
        const auto destination = root.getChildFile ("private-session.json");
        expect (root.createDirectory().wasOk());

        PlayerViewState state;
        state.workspaceMode = WorkspaceMode::studio;
        state.audioSampleRate = 96000;
        state.audioBufferSize = 256;
        state.outputLayout = OutputLayout::sevenOneTwo;
        state.monitorMode = MonitorMode::binaural;
        state.deviceOutputLayout = OutputLayout::stereo;
        state.availableOutputChannels = 2;
        state.remotePlaybackError = "https://private.example/music?token=secret";
        state.selectedTrackPath = "/Users/Seaside/Music/Demo.aiff";
        state.selectedTrackTitle = "Private song";
        state.audioDeviceName = "Seaside's headphones";
        state.statusMessage = "Cannot open " + state.selectedTrackPath;
        const auto writeReport = [&]
        {
            const auto result = exportFile (capture (state, false, true), destination, reports);
            expect (result.wasOk(), result.getErrorMessage());
            return juce::JSON::parse (destination);
        };
        const auto initial = writeReport();
        expect (initial["version"].toString() == MoonwakeIdentity::version);
        expect (initial["system"].toString() == juce::SystemStats::getOperatingSystemName());
        expect (initial.hasProperty ("latestCrash") && initial["latestCrash"].isVoid());
        const auto& audio = initial["audio"];
        expect (audio["mixLayout"].toString() == "7.1.2" && audio["deviceLayout"].toString() == "stereo"
                && audio["monitor"].toString() == "binaural");
        expect (int (audio["sampleRateHz"]) == 96000 && int (audio["bufferFrames"]) == 256);
        const auto& errors = initial["errors"];
        expect (bool (errors["remotePlayback"]) && ! bool (errors["audioInitialisation"])
                && bool (errors["activeNotification"]));

        beginTest ("The latest eligible crash contributes only the app frames of the faulting thread");
        expect (reports.createDirectory().wasOk());
        const juce::String incident = R"ips({"bug_type":"309","bundleID":"com.samkuler.moonwake","build_version":"0.12.3","incident_id":"PRIVATE"}
{"procName":"Moonwake","procPath":"/Users/PRIVATE/Apps/Moonwake","faultingThread":1,
 "exception":{"type":"EXC_BAD_ACCESS","signal":"SIGSEGV","subtype":"PRIVATE"},
 "usedImages":[{"name":"Moonwake","size":1024,"path":"PRIVATE"},{"name":"PRIVATE","size":400}],
 "threads":[{"frames":[{"imageIndex":0,"imageOffset":11}]},
            {"queue":"PRIVATE","frames":[{"imageIndex":1,"imageOffset":12},{"imageIndex":0,"imageOffset":50,"symbol":"PRIVATE"},
             {"imageIndex":0,"imageOffset":1024},{"imageIndex":-1,"imageOffset":3},
             {"imageIndex":0,"imageOffset":"PRIVATE"},{"imageIndex":0,"imageOffset":95}]}]})ips";
        const auto older = reports.getChildFile ("Moonwake-older.ips");
        const auto latest = reports.getChildFile ("Moonwake-latest.ips");
        expect (older.replaceWithText (incident.replace ("SIGSEGV", "SIGABRT")));
        expect (older.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::days (1)));
        expect (latest.replaceWithText (incident));
        const auto exported = writeReport();
        const auto& crash = exported["latestCrash"];
        expect (crash["exception"].toString() == "EXC_BAD_ACCESS" && crash["signal"].toString() == "SIGSEGV"
                && crash["buildVersion"].toString() == "0.12.3");
        const auto& offsets = crash["moonwakeFrameOffsets"];
        expect (offsets.isArray() && offsets.size() == 2 && int (offsets[0]) == 50 && int (offsets[1]) == 95);

        beginTest ("Different paths, device names, songs, secrets and stack symbols yield identical diagnostics");
        const auto before = destination.loadFileAsString();
        state.selectedTrackPath.clear();
        state.selectedTrackTitle.clear();
        state.audioDeviceName.clear();
        state.statusMessage.clear();
        state.remotePlaybackError = "A different remote error";
        expect (latest.replaceWithText (incident.replace ("PRIVATE", "https://private.example/new?token=changed")));
        writeReport();
        expect (destination.loadFileAsString() == before);

        beginTest ("Untrusted free text in structured crash fields cannot enter the export");
        const auto invalidLabels = incident.replace ("SIGSEGV", "SIGPRIVATE").replace ("EXC_BAD_ACCESS", "EXC_SECRET")
                                          .replace ("0.12.3", "0.12.3-private");
        expect (latest.replaceWithText (invalidLabels));
        const auto filtered = writeReport()["latestCrash"];
        expect (filtered["exception"].toString() == "unknown" && filtered["signal"].toString() == "unknown"
                && filtered["buildVersion"].toString() == "unknown");
        expect (latest.replaceWithText (incident.replace ("\"size\":1024", "\"size\":-1")));
        const auto invalidImage = writeReport()["latestCrash"];
        expect (invalidImage["moonwakeFrameOffsets"].isArray() && invalidImage["moonwakeFrameOffsets"].size() == 0);

        beginTest ("Unreadable, unrelated and nonfatal reports are skipped without hiding an older crash");
        expect (latest.replaceWithText (incident.substring (0, incident.length() / 2)));
        expect (reports.getChildFile ("Moonwake-unrelated.ips").replaceWithText (
            incident.replace ("com.samkuler.moonwake", "org.example.unrelated")));
        expect (reports.getChildFile ("Moonwake-snapshot.ips").replaceWithText (incident.replace ("309", "288")));
        expect (reports.getChildFile ("Moonwake-warning.ips").replaceWithText (
            incident.replace ("\"faultingThread\":1", "\"isNonFatal\":true")));
       #if JUCE_MAC
        const auto external = root.getChildFile ("other.ips");
        expect (external.replaceWithText (incident));
        expect (external.createSymbolicLink (reports.getChildFile ("Moonwake-link.ips"), false));
       #endif
        expect (writeReport()["latestCrash"]["signal"].toString() == "SIGABRT");
        expect (older.deleteFile());
        expect (writeReport()["latestCrash"].isVoid());

        beginTest ("Destination failure is reported and preserves existing contents");
        const auto previous = destination.loadFileAsString();
        const auto snapshot = capture (state, true, false);
        expect (exportFile (snapshot, root, reports).failed());
        expect (exportFile (snapshot, destination.getChildFile ("nested.json"), reports).failed());
        expect (destination.loadFileAsString() == previous);
    }
};

SupportDiagnosticsTests supportDiagnosticsTests;
}
