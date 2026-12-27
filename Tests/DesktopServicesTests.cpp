#include "app/DesktopIntegration.h"
#include "i18n/TranslationManager.h"
#include <set>
#include <filesystem>

namespace
{
template<typename Predicate>
bool waitForCompletion (Predicate done)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2500;
    while (! done() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return done();
}

struct RegistrationState
{
    std::set<int> installed;
    int removals{}, refreshes{};
    std::function<void(std::optional<DesktopShortcut>)> capture;
    std::vector<std::optional<double>> frames;
};
class FakeDesktop final : public DesktopBackend
{
public:
    explicit FakeDesktop (RegistrationState& s) : state (s) {}
    bool install (int index, DesktopShortcut k) override
    {
        if (k.key == 99) return false;
        return state.installed.insert (index).second;
    }
    void remove (int index) override { state.installed.erase (index); ++state.removals; }
    void refresh() override { ++state.refreshes; }
    void advanceCaption (std::optional<double> progress) override { state.frames.push_back (progress); }
    bool supportsRecording() const override { return true; }
    bool beginCapture (std::function<void(std::optional<DesktopShortcut>)> callback) override
    {
        state.capture = std::move (callback);
        return true;
    }
    void endCapture() override { state.capture = {}; }
    RegistrationState& state;
};
class DesktopServicesTests final : public juce::UnitTest
{
public:
    DesktopServicesTests() : UnitTest ("Desktop services", "app") {}
    void runTest() override
    {
        beginTest ("JUCE menu titles use the full localized phrase, including verbs after the app name");
        const auto initialLanguage = I18n::currentLanguage();
        for (const auto& locale : I18n::languageOptions)
        {
            if (locale.id == I18n::Language::system) continue;
            I18n::setLanguage (locale.id);
            expectEquals (juce::translate (juce::translate ("Hide") + " Moonwake"), I18n::tr ("native.hideApplication"));
            expectEquals (juce::translate (juce::translate ("Quit") + " Moonwake"), I18n::tr ("native.quitApplication"));
            expectEquals (juce::translate ("Auto-size this column"), I18n::tr ("native.autoSizeColumn"));
            expectEquals (juce::translate ("Auto-size all columns"), I18n::tr ("native.autoSizeAllColumns"));
            const auto error = I18n::diagnostic ("Windows media controls unavailable: Device (0x1234)");
            expect (error.endsWith ("Device (0x1234)"));
            if (locale.id != I18n::Language::english) expect (! error.contains ("controls unavailable"));
        }
        I18n::setLanguage (initialLanguage);
        beginTest ("Semantic prerelease precedence, development builds and build metadata");
        expect (UpdateService::compareVersions ("v0.13.0", "0.13.0-dev") == 1);
        expect (UpdateService::compareVersions ("1.0.0-rc.10", "1.0.0-rc.2") == 1);
        expect (UpdateService::compareVersions ("1.0.0-a.3", "1.0.0-a.x") == -1);
        expect (UpdateService::compareVersions ("1.0.0+x", "1.0.0+y") == 0);
        expect (! UpdateService::compareVersions ("1.0.0-01", "1.0.0"));
        beginTest ("Published assets and release channels");
        using Status = UpdateService::Status;
        auto evaluate = [] (const char* data, const char* local = "1.0.0") { return UpdateService::evaluate (local, {200, data}); };
        expect (evaluate ("[]").status == Status::unpublished);
        expect (evaluate ("not JSON").status == Status::network);
        expect (UpdateService::evaluate ("1.0.0", {403,"[]"}).status == Status::network);
        constexpr auto prerelease = R"([{"tag_name":"v2.0.0-rc.1","prerelease":true}])";
        expect (evaluate (prerelease).status == Status::unpublished);
       #if JUCE_MAC
        constexpr auto noInstaller = Status::missingAsset;
       #else
        constexpr auto noInstaller = Status::update;
       #endif
        expect (evaluate (prerelease,"1.0.0-dev").status == noInstaller);
        constexpr auto release = R"([{"tag_name":"v2.0.0","draft":true},{"tag_name":"v1.1.0","body":"Notes","html_url":"https://github.com/SamKuler/Moonwake/releases/tag/v1.1.0","assets":[{"name":"Moonwake-1.1.0-macOS.dmg","browser_download_url":"https://github.com/SamKuler/Moonwake/releases/download/v1.1.0/Moonwake-1.1.0-macOS.dmg"}]}])";
        auto update = evaluate (release);
        expect (update.status == Status::update && update.version == "v1.1.0" && update.notes == "Notes");
        expect (update.releaseUrl.isNotEmpty());
       #if JUCE_MAC
        expect (update.assetUrl.isNotEmpty());
       #else
        expect (update.assetUrl.isEmpty() && ! update.description().contains ("macOS"));
       #endif
        expect (evaluate (release,"1.1.0").status == Status::current);
        expect (evaluate (R"([{"tag_name":"1.1.0","assets":[{"name":"x.dmg","browser_download_url":"https://example.com/x.dmg"}]}])").status == noInstaller);
        beginTest ("Release links and installer paths must match the chosen tag and packaged version");
        const auto changed = [&] (const juce::String& from, const juce::String& to)
        {
            return UpdateService::evaluate ("1.0.0", {200, juce::String (release).replace (from, to)});
        };
        expect (changed ("tag/v1.1.0", "tag/../../other").releaseUrl.isEmpty());
        for (const auto& result : { changed ("download/v1.1.0", "download/v1.0.0"),
                                    changed ("download/v1.1.0", "download/v1.1.0/%2e%2e"),
                                    changed ("Moonwake-1.1.0-", "Moonwake-2.0.0-"),
                                    changed ("/Moonwake-1.1.0-macOS.dmg", "/Moonwake-1.1.0-macOS.dmg?next=elsewhere"),
                                    changed (R"("name":)", R"("state":"open","name":)") })
            expect (result.status == noInstaller && result.assetUrl.isEmpty());
        const auto uploading = changed (R"("draft":true)", R"("draft":false)");
       #if JUCE_MAC
        expect (uploading.status == Status::update && uploading.version == update.version && uploading.assetUrl == update.assetUrl);
       #else
        expect (uploading.status == Status::update && uploading.version == "v2.0.0" && uploading.assetUrl.isEmpty());
       #endif
        const auto preview = juce::String (release).replace ("v1.1.0", "v1.1.0-rc.2%2Bmac")
                                                   .replace (R"("tag_name":"v1.1.0-rc.2%2Bmac")", R"("tag_name":"v1.1.0-rc.2+mac")");
        expect (UpdateService::evaluate ("1.0.0", {200, preview}).status == Status::unpublished);
        expect (UpdateService::evaluate ("1.0.0-dev", {200, preview}).status == Status::update);

        beginTest ("Check requests follow the distribution channel and coalesce on the message thread");
        std::atomic<int> requests{0};
        UpdateService checker ("1.0.0", [&] (const auto&) { ++requests; return UpdateService::Response {200, "[]"}; });
        std::vector<Status> statuses;
        auto callback = [&] (UpdateService::Result r)
        {
            expect (juce::MessageManager::getInstance()->isThisTheMessageThread());
            statuses.push_back (r.status);
        };
        checker.check (callback);
        if (UpdateService::managedByStore)
        {
            expectEquals (requests.load(), 0);
            expect (statuses == std::vector<Status> {Status::appStore});
        }
        else
        {
            checker.check (callback);
            expect (waitForCompletion ([&] { return statuses.size() == 2; }));
            expectEquals (requests.load(), 1);
            expect (statuses == std::vector<Status> {Status::checking, Status::unpublished});

            beginTest ("Teardown cancels an active check and suppresses late completion");
            juce::WaitableEvent started;
            std::atomic_bool stopped {false};
            statuses.clear();
            {
                UpdateService closing ("1.0.0", [&] (const std::atomic_bool& cancelled)
                {
                    started.signal();
                    for (int i = 0; i < 1000 && ! cancelled; ++i) juce::Thread::sleep (1);
                    stopped = cancelled.load();
                    return UpdateService::Response {200, "[]"};
                });
                closing.check (callback);
                expect (started.wait (1000));
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (stopped && statuses == std::vector<Status> {Status::checking});
        }
        auto directory = juce::File (juce::String (std::filesystem::temp_directory_path().string()));
        juce::TemporaryFile file (directory.getChildFile ("desktop-preferences.xml"));
        RegistrationState registrations;
        auto factory = [&] (DesktopIntegration&) { return std::make_unique<FakeDesktop> (registrations); };
        beginTest ("Only completed checks advance the persisted schedule, with one next-day retry");
        {
            juce::TemporaryFile settings (directory.getChildFile ("update-preferences.xml"));
            juce::ScopeGuard removeBackup { [&] { settings.getFile().getSiblingFile (settings.getFile().getFileName() + ".bak").deleteFile(); } };
            RegistrationState events;
            requests = 0;
            DesktopIntegration desktop (settings.getFile(), "1.0.0", {},
                [&] (DesktopIntegration&) { return std::make_unique<FakeDesktop> (events); },
                [&] (const auto&) { return UpdateService::Response { ++requests <= 2 ? 503 : 200, "[]" }; });
            auto prefs = desktop.preferences();
            prefs.weekly = true;
            desktop.change (prefs);
            desktop.checkForUpdates();
            expectEquals (desktop.preferences().lastCheck, juce::int64 (0));
            if (UpdateService::managedByStore)
            {
                expectEquals (requests.load(), 0);
                expect (desktop.release().status == Status::appStore && ! desktop.preferences().weekly);
                expect (! desktop.preferences().updateDue (juce::Time::currentTimeMillis()));
            }
            else
            {
                constexpr juce::int64 day = 86400000;
                for (int i = 0; i < 3; ++i)
                {
                    if (i > 0) desktop.checkForUpdates();
                    expect (waitForCompletion ([&] { return desktop.release().status != Status::checking; }));
                    expect (desktop.release().status == (i < 2 ? Status::network : Status::unpublished));
                    const auto stored = DesktopPreferences::read (settings.getFile());
                    expect (stored && stored->lastCheck > 0);
                    if (! stored) break;
                    const auto due = stored->lastCheck + (i == 0 ? day : 7 * day);
                    expect (! stored->updateDue (due - 1) && stored->updateDue (due));
                    expect (stored->updateDue (stored->lastCheck - day));
                }
                prefs = desktop.preferences();
                prefs.weekly = false;
                desktop.change (prefs);
                expect (! desktop.preferences().updateDue (prefs.lastCheck + 8 * day));
            }
        }
        beginTest ("Menu bar progress follows paused seeks without rebuilding the menu or starting a timer");
        {
            juce::TemporaryFile settings (directory.getChildFile ("caption-preferences.xml"));
            juce::ScopeGuard removeBackup { [&] { settings.getFile().getSiblingFile (settings.getFile().getFileName() + ".bak").deleteFile(); } };
            RegistrationState events;
            DesktopIntegration desktop (settings.getFile(), "1.0.0", {},
                [&] (DesktopIntegration&) { return std::make_unique<FakeDesktop> (events); });
            auto prefs = desktop.preferences();
            prefs.weekly = false;
            prefs.caption = DesktopPreferences::Caption::lyric;
            desktop.change (prefs);
            DesktopSnapshot snapshot;
            snapshot.song = "Long title";
            snapshot.lyric = "Current cue";
            desktop.update (snapshot, 0.2);
            const auto before = events.refreshes;
            desktop.update (snapshot, 0.2);
            desktop.update (snapshot, 0.7);
            desktop.update (snapshot, 0.7);
            desktop.update (snapshot, 0.1);
            expectEquals (events.refreshes, before);
            expect (events.frames == std::vector<std::optional<double>> { 0.7, 0.1 });
            snapshot.lyric.clear();
            desktop.update (snapshot);
            desktop.update (snapshot);
            expectEquals (events.frames.size(), size_t (2));
            snapshot.playing = true;
            desktop.update (snapshot);
            desktop.update (snapshot);
            expect (events.frames.size() == 3 && ! events.frames.back());
            prefs.menuBar = false;
            desktop.change (prefs);
            const auto hidden = events.refreshes;
            snapshot.lyric = "Another cue";
            desktop.update (snapshot, 0.0);
            desktop.update (snapshot, 0.5);
            expectEquals (events.refreshes, hidden);
            expectEquals (events.frames.size(), size_t (3));
        }
        beginTest ("Clearing, conflicts, capability routing, restore, persistence and teardown");
        int calls = 0;
        {
            DesktopIntegration desktop (file.getFile(), "1.0.0", [&] (DesktopAction) { ++calls; }, factory);
            expectEquals (static_cast<int> (registrations.installed.size()),5);
            desktop.perform (DesktopAction::next);
            expectEquals (calls,0);
            DesktopSnapshot state;
            state.canNext = true;
            desktop.update (state);
            desktop.perform (DesktopAction::next);
            expectEquals (calls,1);
            auto p = desktop.preferences();
            p.shortcuts[0] = {};
            p.shortcuts[1] = {99,3};
            desktop.change (p);
            expect (! desktop.shortcutsActive()[0] && ! desktop.shortcutsActive()[1]);
            expectEquals (registrations.removals,2);
            p.shortcuts = DesktopPreferences::defaults;
            p.captionWidth = 145;
            p.weekly = false;
            desktop.change (p);
            expect (desktop.shortcutsActive()[0] && desktop.shortcutsActive()[1]);
        }
        expect (registrations.installed.empty());
        {
            DesktopIntegration reopened (file.getFile(), "1.0.0", {}, factory);
            expectEquals (reopened.preferences().captionWidth,145);
            expect (! reopened.preferences().weekly);
        }
        beginTest ("Embedded recording validates modifiers, cancels on focus loss and routes settings");
        {
            std::optional<DesktopAction> navigated;
            DesktopIntegration embedded (file.getFile(), "1.0.0", [&] (DesktopAction a) { navigated = a; }, factory);
            embedded.showSettings();
            expect (navigated == DesktopAction::settings);
            embedded.startShortcutRecording (0);
            expectEquals (embedded.recordingIndex(), 0);
            auto deliver = registrations.capture;
            expect (static_cast<bool> (deliver));
            if (deliver)
            {
                deliver (DesktopShortcut {0,0});
                expect (embedded.recordingError().isNotEmpty() && embedded.recordingIndex() == 0);
                deliver (std::nullopt);
                expect (embedded.recordingIndex() == -1 && ! registrations.capture);
                expect (embedded.preferences().shortcuts == DesktopPreferences::defaults);
            }
            embedded.startShortcutRecording (1);
            deliver = registrations.capture;
            if (deliver) deliver (DesktopShortcut {9,7});
            expect (embedded.recordingIndex() == -1 && ! registrations.capture);
            expect (embedded.preferences().shortcuts[1] == DesktopShortcut {9,7} && embedded.shortcutsActive()[1]);
        }
        const auto primary = file.getFile();
        const auto backup = primary.getSiblingFile (primary.getFileName() + ".bak");
        beginTest ("A damaged primary preserves the last explicit preferences and can be repaired");
        const juce::String broken = "<DesktopPreferences";
        expect (primary.replaceWithText (broken));
        {
            DesktopIntegration recovered (primary, "1.0.0", {}, factory);
            auto p = recovered.preferences();
            expect (! p.weekly && p.captionWidth == 145);
            expect (recovered.error().isNotEmpty());
            expectEquals (primary.loadFileAsString(), broken);
            p.shortcuts.fill (DesktopShortcut{});
            recovered.change (p);
            expect (recovered.error().isEmpty());
        }
        auto archives = directory.findChildFiles (juce::File::findFiles, false, primary.getFileName() + "*.corrupt");
        expectEquals (archives.size(), 1);
        for (const auto& archive : archives)
        {
            expectEquals (archive.loadFileAsString(), broken);
            archive.deleteFile();
        }
        {
            DesktopIntegration restored (primary, "1.0.0", {}, factory);
            expect (! restored.preferences().weekly && restored.preferences().shortcuts[0].key == -1);
        }
        beginTest ("Invalid fields and a missing backup require explicit shortcut or update opt-in");
        expect (backup.deleteFile());
        auto malformed = juce::XmlDocument::parse (primary);
        expect (malformed != nullptr);
        if (malformed)
        {
            malformed->setAttribute ("mods3", "nonsense");
            expect (malformed->writeTo (primary));
            DesktopIntegration damaged (primary, "1.0.0", {}, factory);
            expect (! damaged.preferences().weekly);
            for (auto active : damaged.shortcutsActive()) expect (! active);
            auto p = damaged.preferences();
            p.shortcuts = DesktopPreferences::defaults;
            damaged.change (p);
            expect (damaged.error().isEmpty());
            expect (backup.existsAsFile());
        }
        for (const auto& archive : directory.findChildFiles (juce::File::findFiles, false, primary.getFileName() + "*.corrupt"))
            archive.deleteFile();
        backup.deleteFile();
    }
};
DesktopServicesTests desktopServicesTests;
}
