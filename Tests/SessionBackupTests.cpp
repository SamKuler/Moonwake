#include "state/SessionBackup.h"
#include "state/ListeningPresetStore.h"
#include "fixtures/TemporaryDirectoryCleanup.h"

#if JUCE_MAC
namespace
{
class SessionBackupTests final : public juce::UnitTest
{
public:
    SessionBackupTests() : UnitTest ("SessionBackup", "state") {}

    void runTest() override
    {
        using namespace SessionBackup;
        beginTest ("A password-protected migration preserves references and remaps only home-relative local music");
        const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("MoonwakeBackupTest-" + juce::Uuid().toString());
        const juce::ScopeGuard cleanup { [&] { expect (deleteTestDirectory (folder)); } };
        const auto root = folder.getChildFile ("destination");
        const auto sourceHome = folder.getChildFile ("first user");
        const auto targetHome = folder.getChildFile ("second user");
        const auto archive = folder.getChildFile ("private.moonwake-backup");
        const auto stateFile = root.getChildFile ("state.xml");
        const auto stateBackup = AppStateStore::backupFileFor (stateFile);
        const auto presetFile = root.getChildFile ("presets.xml");
        const auto desktopFile = root.getChildFile ("DesktopPreferences.xml");
        const auto secret = juce::String::fromUTF8 ("long-密碼-phrase");
        Snapshot source;
        source.desktop.menuBar = false;
        source.desktop.language = I18n::Language::japanese;
        source.desktop.shortcuts[0] = { 12, 3 };
        source.state.songTransition = { SongTransitionMode::intelligent, 8.0, 3.0 };
        source.state.outputLayout = OutputLayout::sevenOneTwo;
        source.state.monitorMode = MonitorMode::binaural;
        source.state.customVst3Directories.add (sourceHome.getChildFile ("Plug-ins").getFullPathName());
        source.state.developerSkinDirectory = sourceHome.getChildFile ("Development").getFullPathName();
        source.state.musicDirectories.push_back ({ "music", sourceHome.getChildFile ("Music"), true });
        auto local = TrackItem (sourceHome.getChildFile ("Music/song.flac"), "Song", 125.0);
        local.fileIdentity = "path:" + local.file.getFullPathName();
        local.libraryId = source.state.library.upsertTrack (local);
        source.state.playlist.addTrack (local);
        source.state.library.setFavourite (local.libraryId, true);
        source.state.library.recordPlay (local.libraryId);
        TrackItem remote;
        remote.source.kind = TrackSource::Kind::webdav;
        remote.source.connectionId = "connection";
        remote.source.path = "Music/song.flac";
        remote.externalUrl = "https://example.org/private";
        remote.artworkUrl = "https://example.org/artwork";
        const auto remoteId = source.state.library.upsertTrack (remote);
        const auto list = source.state.library.createPlaylist ("Evening", { remoteId, local.libraryId, local.libraryId });
        EffectChainPreset effect;
        effect.name = "Studio";
        const auto slot = effect.chain.addSlot ("Example", "Example-ID", "VST3");
        auto& pluginData = effect.chain.getSlotById (slot)->serializedState;
        pluginData.setSize (1024 * 1024 + 1);
        juce::Random (43).fillBitsRandomly (pluginData.getData(), pluginData.getSize());
        expect (source.presets.put (effect).wasOk());
        ListeningPreset listening;
        listening.name = "Surround";
        listening.output.layout = OutputLayout::fiveOne;
        listening.output.monitorMode = MonitorMode::apple;
        listening.output.routing = { 3, 2 };
        expect (source.presets.put (listening).wasOk());

        juce::String error;
        expect (AppStateStore::writeAtomically ({}, stateFile, error), error);
        PlayerAppState before;
        before.volume = 0.35;
        expect (AppStateStore::writeAtomically (before, stateFile, error), error);
        const auto initialBackup = stateBackup.loadFileAsString();
        const auto initial = stateFile.loadFileAsString();
        const auto written = exportFile (source, archive, secret, sourceHome);
        expect (written.wasOk(), written.getErrorMessage());
        if (written.failed()) return;
        const auto staged = stageImport (archive, secret, root, targetHome);
        expect (staged.wasOk(), staged.getErrorMessage());
        if (staged.failed()) return;
        expect (stateFile.loadFileAsString() == initial && ! presetFile.exists() && ! desktopFile.exists());
        const auto installed = installPending (root);
        expect (! installed.failed, installed.message());
        expect (installed.status == StartupResult::Status::backup);
        const auto originalLanguage = I18n::currentLanguage();
        I18n::setLanguage (I18n::Language::japanese);
        const auto japanese = installed.message();
        I18n::setLanguage (I18n::Language::spanish);
        expect (installed.message() != japanese && installed.message().contains (installed.previousFolder));
        expect (japanese.contains (installed.previousFolder) && installed.previousFolder.isNotEmpty());
        I18n::setLanguage (originalLanguage);
        expect (stateBackup.hasIdenticalContentTo (stateFile));
        expect (installPending (root).message().isEmpty());
        Snapshot loaded;
        expect (AppStateStore::readFromFile (stateFile, loaded.state, error), error);
        const auto& state = loaded.state;
        expect (state.songTransition == source.state.songTransition);
        expect (state.outputLayout == source.state.outputLayout && state.monitorMode == source.state.monitorMode);
        expect (state.customVst3Directories.isEmpty() && state.developerSkinDirectory.isEmpty());
        expect (state.musicDirectories.size() == 1 && state.musicDirectories.front().folder == targetHome.getChildFile ("Music"));
        expect (state.library.isFavourite (local.libraryId));
        expect (state.library.getPlayHistory() == source.state.library.getPlayHistory());
        const auto* playlist = state.library.getPlaylist (list);
        expect (playlist && playlist->entries == source.state.library.getPlaylist (list)->entries);
        expect (state.playlist.size() == 1 && state.playlist.getTracks().front().file == targetHome.getChildFile ("Music/song.flac"));
        const auto* network = state.library.getTrack (remoteId);
        expect (network && network->source.identity() == remote.source.identity()
                && network->artworkUrl.isEmpty() && network->externalUrl.isEmpty());
        expect (ListeningPresetStore::readFromFile (presetFile, loaded.presets, error), error);
        const auto* chain = loaded.presets.findEffectChain (effect.id);
        const auto* output = loaded.presets.findListening (listening.id);
        expect (chain && chain->chain.getSlot (0)
                && chain->chain.getSlot (0)->serializedState == effect.chain.getSlot (0)->serializedState);
        expect (output && output->output.layout == listening.output.layout
                && output->output.monitorMode == listening.output.monitorMode && output->output.routing == listening.output.routing);
        const auto desktop = DesktopPreferences::read (desktopFile);
        expect (desktop && ! desktop->menuBar && desktop->shortcuts == source.desktop.shortcuts);
        expect (desktop && desktop->language == source.desktop.language);

        beginTest ("Authentication failures and damaged staging preserve the installed session");
        const auto current = stateFile.loadFileAsString();
        const auto presets = presetFile.loadFileAsString();
        const auto wrongPassword = stageImport (archive, "incorrect password", root, targetHome);
        expect (wrongPassword.failed());
        {
            const juce::ScopeGuard reset { [language = I18n::currentLanguage()] { I18n::setLanguage (language); } };
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            expectEquals (I18n::diagnostic (wrongPassword.getErrorMessage()), I18n::tr ("status.diag.libraryBackupVerify"));
            const auto wrongFile = stageImport (archive, secret, root, targetHome, Scope::workspace);
            expect (wrongFile.failed());
            expectEquals (I18n::diagnostic (wrongFile.getErrorMessage()), I18n::tr ("status.diag.libraryWorkspaceVerify"));
            expect (I18n::diagnostic (wrongFile.getErrorMessage()) != I18n::diagnostic (wrongPassword.getErrorMessage()));
        }
        expect (installPending (root).message().isEmpty());
        expect (stageImport (archive, secret, root, targetHome).wasOk());
        {
            const auto pending = root.getChildFile ("Pending Restore/presets.xml");
            const auto recovery = ListeningPresetStore::backupFileFor (pending);
            expect (ListeningPresetStore::validateLibraryFile (pending).wasOk());
            expect (recovery.hasIdenticalContentTo (pending));
            const auto xml = juce::parseXML (pending);
            expect (xml != nullptr);
            if (! xml) return;
            auto document = juce::ValueTree::fromXml (*xml);
            auto strip = document.getChildWithName ("ListeningPreset").getChildWithName ("Console").getChildWithName ("Strip");
            expect (strip.isValid());
            if (! strip.isValid()) return;
            const auto stripName = juce::String::fromUTF8 ("A. Smith : 東京 {reason} Backup recovery failed: X");
            strip.setProperty ("name", stripName, nullptr);
            strip.setProperty ("trimDb", 99, nullptr);
            expect (document.createXml()->writeTo (pending));
            const auto outOfRange = ListeningPresetStore::validateLibraryFile (pending);
            expect (outOfRange.failed());
            expectEquals (outOfRange.getErrorMessage(), "Trim or fader gain is outside its range on " + stripName + ".");
            expect (pending.replaceWithText ("<UnsupportedPresetLibrary/>"));
            const auto invalid = ListeningPresetStore::validateLibraryFile (pending);
            expect (invalid.failed());
            expectEquals (invalid.getErrorMessage(), juce::String ("Unsupported preset library format or version."));
            const juce::ScopeGuard reset { [language = I18n::currentLanguage()] { I18n::setLanguage (language); } };
            for (const auto& option : I18n::languageOptions)
            {
                if (option.id == I18n::Language::system) continue;
                I18n::setLanguage (option.id);
                const auto message = I18n::diagnostic (invalid.getErrorMessage());
                expectEquals (message, I18n::tr ("status.diag.collectionPresetLibraryVersion"));
                const auto stripError = I18n::diagnostic (outOfRange.getErrorMessage());
                expectEquals (stripError, I18n::format ("status.diag.backupGainRange", {{ "detail", stripName }}));
                expect (stripError.contains (stripName));
                if (option.id != I18n::Language::english)
                    expect (message != invalid.getErrorMessage() && stripError != outOfRange.getErrorMessage());
            }
            expect (installPending (root).failed);
            expect (stateFile.loadFileAsString() == current && presetFile.loadFileAsString() == presets);
        }
        juce::MemoryBlock damaged;
        expect (archive.loadFileAsData (damaged));
        damaged[damaged.getSize() / 2] ^= 1;
        expect (archive.replaceWithData (damaged.getData(), damaged.getSize()));
        expect (stageImport (archive, secret, root, targetHome).failed());
        expect (installPending (root).message().isEmpty());
        expect (stateFile.loadFileAsString() == current && presetFile.loadFileAsString() == presets);

        beginTest ("An interrupted replacement restores the entire previous set, including absent files");
        expect (root.getChildFile ("Before Restore").moveFileTo (root.getChildFile ("Restore In Progress")));
        expect (root.getChildFile ("Pending Restore").createDirectory().wasOk());
        const auto recovered = installPending (root);
        expect (recovered.failed && recovered.canOpenSession, recovered.message());
        expect (stateFile.loadFileAsString() == initial && ! presetFile.exists() && ! desktopFile.exists());
        expect (stateBackup.loadFileAsString() == initialBackup);
        expect (installPending (root).message().isEmpty());

        beginTest ("Workspace transfer applies mixer and visualiser settings to the last local session at shutdown");
        const auto workspaceFile = folder.getChildFile ("layout.moonwake-workspace");
        source.state.workspaceMode = WorkspaceMode::studio;
        source.state.pluginIsolationEnabled = true;
        auto& dashboard = source.state.visualiserWorkspace;
        dashboard.panels = { makeVisualiserPanel (VisualiserPlot::waveform) };
        dashboard.layout = VisualiserLayoutNode { dashboard.panels.front().id };
        for (int i = 0; i < 15; ++i)
        {
            dashboard.panels.push_back (makeVisualiserPanel (VisualiserPlot::spectrum));
            dashboard.layout = VisualiserLayoutNode::split (VisualiserSplitAxis::vertical,
                std::move (*dashboard.layout), { dashboard.panels.back().id }, 0.75);
        }
        source.state.visualiserWorkspace.windows = {
            { makeVisualiserPanel (VisualiserPlot::stereo), { "100 200 560 320", true } } };
        source.state.console = makeDefaultConsoleState();
        auto& master = *source.state.console.findChannel ("master");
        master.faderDb = -3.0f;
        const auto insertId = master.inserts.addSlot ("EQ", "test-eq", "VST3");
        const uint8_t program[] = { 0, 14, 0, 127 };
        master.inserts.getSlotById (insertId)->serializedState.append (program, sizeof program);
        source.state.audioDevice.outputDeviceName = "Studio device";
        const auto exported = exportFile (source, workspaceFile, secret, sourceHome, Scope::workspace);
        expect (exported.wasOk(), exported.getErrorMessage());
        if (exported.failed()) return;
        expect (stageImport (workspaceFile, secret, root, targetHome, Scope::session).failed());
        const auto planned = stageImport (workspaceFile, secret, root, targetHome, Scope::workspace);
        expect (planned.wasOk(), planned.getErrorMessage());
        if (planned.failed()) return;
        PlayerAppState stagedState;
        expect (AppStateStore::readFromFile (root.getChildFile ("Pending Restore/state.xml"), stagedState, error), error);
        expect (stagedState.library.getTracks().empty() && stagedState.playlist.size() == 0);
        expect (stagedState.musicDirectories.empty() && stagedState.audioDevice.outputDeviceName.isEmpty());
        expect (! root.getChildFile ("Pending Restore/presets.xml").exists());
        const auto stagedDesktop = DesktopPreferences::read (root.getChildFile ("Pending Restore/DesktopPreferences.xml"));
        expect (stagedDesktop && stagedDesktop->language == I18n::Language::system);

        auto late = TrackItem (targetHome.getChildFile ("Music/late.flac"), "Late edit", 90.0);
        late.libraryId = before.library.upsertTrack (late);
        before.playlist.addTrack (late);
        before.library.recordPlay (late.libraryId);
        before.library.setFavourite (late.libraryId, true);
        const auto localList = before.library.createPlaylist ("Local", { late.libraryId, late.libraryId });
        before.musicDirectories.push_back ({ "late", targetHome.getChildFile ("Music"), true });
        before.playbackPositionSeconds = 24.5;
        before.audioDevice.outputDeviceName = "Home device";
        before.outputCalibration.front().trimDb = -1.5f;
        before.customVst3Directories.add (targetHome.getChildFile ("Local plug-ins").getFullPathName());
        expect (AppStateStore::writeAtomically (before, stateFile, error), error);
        const auto localSave = stateFile.loadFileAsString();
        ListeningPresetLibrary savedPresets;
        ListeningPreset personal;
        personal.name = "Home";
        expect (savedPresets.put (personal).wasOk());
        expect (ListeningPresetStore::writeAtomically ({}, presetFile, error), error);
        expect (ListeningPresetStore::writeAtomically (savedPresets, presetFile, error), error);
        const auto localPresets = presetFile.loadFileAsString();
        const auto presetBackup = ListeningPresetStore::backupFileFor (presetFile);
        const auto localPresetBackup = presetBackup.loadFileAsString();
        DesktopPreferences localDesktop;
        localDesktop.language = I18n::Language::french;
        expect (localDesktop.toXml().writeTo (desktopFile));
        const auto localPreferences = desktopFile.loadFileAsString();
        const auto merged = installPending (root);
        expect (! merged.failed, merged.message());
        if (merged.failed) return;
        expect (stateFile.hasIdenticalContentTo (stateBackup));
        expect (presetFile.loadFileAsString() == localPresets && presetBackup.loadFileAsString() == localPresetBackup);
        expect (root.getChildFile ("Before Restore/state.xml").loadFileAsString() == localSave);
        PlayerAppState after;
        expect (AppStateStore::readFromFile (stateFile, after, error), error);
        expect (after.workspaceMode == WorkspaceMode::studio && after.visualiserWorkspace == source.state.visualiserWorkspace);
        expect (after.pluginIsolationEnabled);
        expect (after.outputLayout == source.state.outputLayout && after.songTransition == source.state.songTransition);
        const auto* restoredMaster = after.console.findChannel ("master");
        const auto* insert = restoredMaster ? restoredMaster->inserts.getSlotById (insertId) : nullptr;
        expect (insert && insert->serializedState == master.inserts.getSlotById (insertId)->serializedState);
        if (restoredMaster) expectWithinAbsoluteError (restoredMaster->faderDb, -3.0f, 0.0001f);
        const auto workspaceDesktop = DesktopPreferences::read (desktopFile);
        expect (workspaceDesktop && workspaceDesktop->shortcuts == source.desktop.shortcuts);
        expect (workspaceDesktop && workspaceDesktop->language == localDesktop.language);
        expect (root.getChildFile ("DesktopPreferences.xml.bak").hasIdenticalContentTo (desktopFile));
        expectEquals (root.getChildFile ("Before Restore/DesktopPreferences.xml").loadFileAsString(), localPreferences);
        expect (after.playlist.size() == 1 && after.playlist.getTracks().front().file == late.file);
        expect (after.library.isFavourite (late.libraryId));
        const auto* localEntries = after.library.getPlaylist (localList);
        expect (localEntries && localEntries->entries == before.library.getPlaylist (localList)->entries);
        expect (after.library.getPlayHistory() == before.library.getPlayHistory());
        expect (after.musicDirectories.size() == 1 && after.musicDirectories.front().id == "late");
        expectWithinAbsoluteError (after.playbackPositionSeconds, 24.5, 0.001);
        expectWithinAbsoluteError (after.volume, before.volume, 0.001);
        expect (after.customVst3Directories == before.customVst3Directories);
        expect (after.audioDevice.outputDeviceName == before.audioDevice.outputDeviceName
                && after.outputCalibration == before.outputCalibration);

        beginTest ("Workspace import recovers the local language from a valid desktop backup");
        expect (stageImport (workspaceFile, secret, root, targetHome, Scope::workspace).wasOk());
        expect (desktopFile.replaceWithText ("damaged"));
        const auto resumed = installPending (root);
        expect (! resumed.failed, resumed.message());
        const auto recoveredDesktop = DesktopPreferences::read (desktopFile);
        expect (recoveredDesktop && recoveredDesktop->language == localDesktop.language);

        beginTest ("A workspace cannot replace a newer local library or fall back across schema versions");
        expect (stageImport (workspaceFile, secret, root, targetHome, Scope::workspace).wasOk());
        auto future = AppStateStore::toValueTree (before);
        future.setProperty ("schemaVersion", 999, nullptr);
        expect (future.createXml()->writeTo (stateFile));
        const auto incompatible = stateFile.loadFileAsString();
        const auto protectedBackup = stateBackup.loadFileAsString();
        const auto rejected = installPending (root);
        expect (rejected.failed && rejected.canOpenSession);
        expect (stateFile.loadFileAsString() == incompatible && stateBackup.loadFileAsString() == protectedBackup);
        expect (installPending (root).message().isEmpty());

        beginTest ("Workspace cancellation translates both recovery errors after language selection and leaves damaged files intact");
        const auto damagedRoot = folder.getChildFile ("A. Smith {reason}");
        expect (stageImport (workspaceFile, secret, damagedRoot, targetHome, Scope::workspace).wasOk());
        const auto primary = damagedRoot.getChildFile ("state.xml");
        const auto secondary = AppStateStore::backupFileFor (primary);
        expect (primary.replaceWithText ("invalid primary"));
        expect (secondary.replaceWithText ("invalid backup"));
        const auto cancelled = installPending (damagedRoot);
        expect (cancelled.failed && cancelled.canOpenSession && cancelled.status == StartupResult::Status::cancelled);
        expectEquals (primary.loadFileAsString(), juce::String ("invalid primary"));
        expectEquals (secondary.loadFileAsString(), juce::String ("invalid backup"));
        const juce::ScopeGuard reset { [language = I18n::currentLanguage()] { I18n::setLanguage (language); } };
        I18n::setLanguage (I18n::Language::french);
        const auto failedFile = [] (const juce::File& file)
        {
            return I18n::format ("status.diag.collectionStateXml", {{ "detail", file.getFullPathName() }});
        };
        expect (cancelled.message().contains (I18n::tr ("status.restoreCancelled")));
        expect (cancelled.message().contains (failedFile (primary)));
        expect (cancelled.message().contains (I18n::format ("status.diag.collectionStateRecovery", {{ "reason", failedFile (secondary) }})));
    }
};

static SessionBackupTests sessionBackupTests;
}
#endif
