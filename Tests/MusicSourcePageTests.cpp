#include <juce_core/juce_core.h>

#if JUCE_MAC
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/NativeTestWindow.h"
#include "fixtures/SkinTestControl.h"
#include "app/PlayerController.h"
#include "fixtures/WavServer.h"
#include "ui/OnlineMusicPanel.h"
#include "ui/MusicLibraryPanel.h"
#include "ui/settings/MusicSourcesPanel.h"
#include "ui/SkinLayoutHost.h"

namespace
{
template <typename T>
T* named (juce::Component& root, juce::String name)
{
    for (auto* child : root.getChildren())
    {
        if (auto* result = dynamic_cast<T*> (child))
            if (child->getTitle() == name || (dynamic_cast<juce::Button*> (child)
                && dynamic_cast<juce::Button*> (child)->getButtonText() == name)) return result;
        if (auto* nested = named<T> (*child, name)) return nested;
    }
    return nullptr;
}
const std::map<juce::String, juce::String> pageText {
    { "workspace.listening", workspaceDisplayName (WorkspaceMode::listening) }, { "workspace.studio", workspaceDisplayName (WorkspaceMode::studio) },
    { "app.deviceStatus", "Offline 16ch\n48.0 kHz" }, { "transport.volumeLabel", "Volume" },
    { "transport.volumeValue", "0.0 dB" }, { "transport.title", "No track loaded" }, { "nowPlaying.title", "No track loaded" },
    { "effects.title", "Effect chain" }, { "output.title", "Output" }, { "player.view.deck", "Deck" },
    { "player.view.lyrics", "Lyrics" }, { "player.view.artwork", "Artwork" }, { "player.view.visualizer", "Visualizer" },
    { "queue.title", "Play queue" },
    { "app.brand.title", "Moonwake" }, { "app.brand.eyebrow", "by Sam Kuler" },
    { "library.breadcrumb", "Online catalogue" }, { "settings.title", "Settings" },
    { "library.open", "Library" }, { "player.open", "Now playing" }, { "library.online", "Online" },
    { "library.browseFavourites", "Favourites" }, { "library.back", "Back" }, { "settings.open", "Settings" },
    { "settings.section.audio", "Audio" }, { "settings.section.calibration", "Calibration" },
    { "settings.section.music", "Music folders" }, { "settings.section.sources", "Music sources" },
    { "settings.section.loudness", "Loudness" }, { "settings.section.plugins", "Plug-ins" },
    { "settings.section.appearance", "Appearance" }
};
class PagePlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
};
class MusicSourcePageTests final : public juce::UnitTest
{
public:
    MusicSourcePageTests() : UnitTest ("Music source pages", "ui") {}
    void runTest() override
    {
        beginTest ("Empty catalogue, real WebDAV browse and saved-file import use the native source form");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* audio = backend.get();
        PagePlayer player (std::move (backend), {}, root.getChildFile ("art"), root.getChildFile ("audio"),
            MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        auto& service = player.musicSources();
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        SkinLayoutHost* activeLayout = nullptr;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget t, const juce::String& style)
        {
            const auto name = style == "default" && activeLayout ? activeLayout->ancillaryStyleFor (t) : style;
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (t, name),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        juce::Component host;
        host.setLookAndFeel (&adapter);
        OnlineMusicPanel online (player, adapter);
        MusicSourcesPanel sources (service, adapter);
        MusicLibraryPanel library (player, adapter);
        library.addTo (host);
        double progress = 0;
        SkinComponentBindings bindings;
        library.bind (bindings, report);
        std::vector<std::unique_ptr<juce::Component>> controls;
        for (const auto& desc : PlayerComponentCatalog::descriptors())
        {
            if (bindings.find (desc.id)) continue;
            juce::Component* c = nullptr;
            if (desc.kind == SkinComponentKind::onlineCatalog) c = &online;
            else if (desc.kind == SkinComponentKind::musicSources) c = &sources;
            else { controls.push_back (makeSkinTestControl (desc.kind, progress)); c = controls.back().get(); }
            if (const auto it = pageText.find (desc.id); it != pageText.end())
            {
                if (auto* b = dynamic_cast<juce::Button*> (c)) b->setButtonText (it->second);
                if (auto* l = dynamic_cast<juce::Label*> (c)) l->setText (it->second, juce::dontSendNotification);
            }
            host.addAndMakeVisible (c); expect (bindings.bind (desc.id, *c, report), report.toText());
        }
        SkinLayoutHost layout (manager, bindings);
        activeLayout = &layout;
        host.setSize (1040, 700);
        host.addToDesktop (0); host.setVisible (true);
        activateNativeTestWindow (host);
        auto page = [&] (bool settings, bool dark = false, SettingsSection section = SettingsSection::sources)
        {
            if (! settings && library.page() != MusicLibraryPanel::Page::online) library.showOnline();
            SkinLayoutState state;
            state.settingsSection = section; state.darkAppearance = dark;
            expect (layout.apply (settings ? SkinLayoutEntry::settings : SkinLayoutEntry::online,
                host.getLocalBounds(), 1, report, WorkspaceMode::listening, state, session), report.toText());
            bindings.find ("app.status")->setVisible (false);
            library.updateNavigation (true, ! settings);
            online.refresh(); sources.refresh();
        };
        page (false);
        const auto completed = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
            while (service.view().busy && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (! service.view().busy); online.refresh(); sources.refresh();
        };
        const auto button = [&] (juce::Component& owner, const char* title) -> juce::Button&
        {
            auto* result = named<juce::Button> (owner, title);
            expect (result != nullptr, title);
            if (! result) throw std::runtime_error ("Missing action " + std::string (title));
            return *result;
        };
        const auto click = [&] (juce::Component& owner, const char* title)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            auto& b = button (owner, title);
            expect (b.isShowing() && b.isEnabled(), title);
            if (b.isShowing() && b.isEnabled()) { b.triggerClick(); juce::MessageManager::getInstance()->runDispatchLoopUntil (110); }
            completed();
        };
        const auto capture = [&] (juce::String name)
        {
            const auto output = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_SOURCE_CAPTURES", {});
            if (output.isEmpty()) return;
            auto file = juce::File (output).getChildFile (name + ".png");
            auto out = file.createOutputStream();
            expect (out && out->setPosition (0) && out->truncate().wasOk()
                && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (host.getLocalBounds()), *out));
        };
        for (auto mode : { WorkspaceMode::listening, WorkspaceMode::studio })
        {
            SkinLayoutState state;
            state.darkAppearance = mode == WorkspaceMode::studio;
            const bool listening = mode == WorkspaceMode::listening;
            expect (layout.apply (listening ? SkinLayoutEntry::listening : SkinLayoutEntry::studio,
                host.getLocalBounds(), 1, report, mode, state, session), report.toText());
            bindings.find ("app.status")->setVisible (false);
            for (auto* id : { "workspace.listening", "workspace.studio" })
                dynamic_cast<juce::Button*> (bindings.find (id))->setToggleState ((juce::String (id) == "workspace.listening") == listening, juce::dontSendNotification);
            capture (listening ? "listening-a" : "studio-b");
        }
        page (false);
        online.onManageSources = [&] (bool) { page (true); };
        expect (button (online, "Import extension").isShowing() && ! button (online, "Search").isShowing());
        click (online, "Music sources");
        auto* password = named<juce::TextEditor> (sources, "Password");
        auto* server = named<juce::TextEditor> (sources, "Server URL");
        auto* name = named<juce::TextEditor> (sources, "Name");
        auto* area = named<juce::ComboBox> (sources, "Music sources");
        auto* entries = named<SourceItemTable> (sources, "WebDAV directory");
        expect (password && server && name && area && entries);
        if (! password || ! name || ! server || ! area || ! entries) return;
        for (bool dark : { true, false })
        {
            page (true, dark, SettingsSection::audio);
            SkinLayoutState selected;
            selected.settingsSection = SettingsSection::sources;
            selected.darkAppearance = dark;
            expect (layout.apply (SkinLayoutEntry::settings, host.getLocalBounds(), 1, report, WorkspaceMode::listening,
                                  selected, session), report.toText());
            const auto variant = dark ? juce::String ("studio") : juce::String ("listening");
            expectEquals (server->getProperties()[JuceSkinAdapter::styleProperty].toString(), "textEditor." + variant);
            expectEquals (button (sources, "Test").getProperties()[JuceSkinAdapter::styleProperty].toString(), "textButton." + variant + "Neutral");
        }
        expect (password->getPasswordCharacter() != 0);
        name->grabKeyboardFocus(); host.getPeer()->handleKeyPress (juce::KeyPress ('N', {}, 'N'));
        expectEquals (name->getText(), juce::String ("N"));
        WavServer dav; dav.davListings = true;
        const auto address = "http://127.0.0.1:" + juce::String (dav.listener.getBoundPort());
        server->setText (address); name->setText ("Recordings");
        click (sources, "Browse");
        capture ("sources-unsaved");
        expect (entries->rowCount() == 1 && ! button (sources, "Import current folder").isEnabled());
        if (button (sources, "Edit connection").isShowing()) click (sources, "Edit connection");
        click (sources, "Save");
        expect (service.view().error.isEmpty(), service.view().error);
        expect (service.view().browsedConnectionId.isNotEmpty());
        entries->selectRow (0); click (sources, "Open folder"); entries->selectRow (0);
        click (sources, "Import selection");
        expect (std::any_of (player.getLibrary().getTracks().begin(), player.getLibrary().getTracks().end(),
            [] (const auto& t) { return t.source.kind == TrackSource::Kind::webdav && t.source.path.endsWith ("music.wav"); }),
            "A selected audio file imports through its saved WebDAV binding: " + service.view().error);
        click (sources, "Up"); expect (service.view().directory.isEmpty(), "Up returns to the connection root");
        const auto normalBounds = sources.getBounds();
        sources.setSize (380, 240);
        click (sources, "Edit connection");
        dav.davFiles = 320;
        click (sources, "Browse");
        auto* viewport = dynamic_cast<juce::Viewport*> (sources.getChildComponent (0));
        auto* tableViewport = entries->getViewport();
        expect (viewport && viewport->getViewedComponent()->getHeight() == viewport->getHeight());
        expect (entries->rowCount() == 321, "The virtualized directory contains the complete listing");
        const auto nativeRows = tableViewport->getViewedComponent()->getNumChildComponents();
        expect (nativeRows > 0 && nativeRows <= tableViewport->getHeight() / entries->getRowHeight() + 4);
        button (sources, "Edit connection").grabKeyboardFocus();
        for (int i = 0; i < 8 && ! entries->hasKeyboardFocus (true); ++i)
        {
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
            dispatchNativeFocusTestEvents (host, 10);
        }
        expect (entries->hasKeyboardFocus (true), "Tab enters the directory list");
        for (int i = 0; i < 35; ++i)
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::downKey));
        expect (entries->getSelectedRow() >= 30 && tableViewport->getViewPositionY() > 0);
        expect (tableViewport->getViewArea().contains (1, entries->getSelectedRow() * entries->getRowHeight() + entries->getRowHeight() / 2));
        expect (viewport && viewport->getViewPositionY() == 0);
        sources.setBounds (normalBounds);
        entries->deselectAllRows();
        dav.davFiles = 1;
        dav.holdDav = true;
        button (sources, "Import current folder").onClick();
        expect (dav.davBlocked.wait (3000));
        area->setSelectedId (3, juce::sendNotificationSync);
        expect (service.view().busy && ! service.view().cacheUsage);
        dav.holdDav = false;
        completed();
        completed();
        expect (service.view().cacheUsage.has_value());
        expect (std::any_of (player.getLibrary().getTracks().begin(), player.getLibrary().getTracks().end(),
            [] (const auto& t) { return t.source.path.endsWith ("song-0.wav"); }), "Cache navigation preserves the delayed directory import");
        dav.davFiles = 0;
        area->setSelectedId (1, juce::sendNotificationSync);
        for (int w : { 1040, 1240 }) for (bool dark : { false, true })
        {
            host.setSize (w, w == 1040 ? 700 : 800); page (true, dark);
            auto* view = dynamic_cast<juce::Viewport*> (sources.getChildComponent (0));
            expect (view && sources.isShowing() && entries->getViewport()->isVerticalScrollBarShown()
                && ! view->getVerticalScrollBar().isVisible());
            capture ("sources-" + juce::String (w) + (dark ? "-dark" : "-light"));
        }
        if (button (sources, "Edit connection").isShowing()) click (sources, "Edit connection");
        server->setText ("not a server"); click (sources, "Test");
        expect (service.view().error.isNotEmpty()); capture ("sources-error");
        {
            struct PaintCounter final : juce::Component { void paint (juce::Graphics&) override { ++calls; } int calls = 0; } counter;
            password->addAndMakeVisible (counter);
            counter.setBounds (password->getLocalBounds());
            session->animations().setReduceMotionEnabled (false);
            page (false);
            expectEquals (counter.calls, 0, "Leaving the password editor must not capture the outgoing form");
            expect (online.isShowing());
            page (true);
            session->animations().setReduceMotionEnabled (true);
        }

        beginTest ("Extension enablement opens search, playlist preview, page history and queue occurrence actions");
        area->setSelectedId (2, juce::sendNotificationSync);
        auto script = root.getChildFile ("recordings.js");
        auto text = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/sources/managed-catalogue.js").loadFileAsString();
        expect (script.replaceWithText (text.replace ("AUDIO_URL", address + "/music.wav")));
        service.inspect (script); completed(); click (sources, "Install"); click (sources, "Enabled");
        expect (service.view().configuration.importedSources.size() == 1 && service.view().configuration.importedSources.front().enabled);
        auto* q = named<juce::ComboBox> (sources, "Audio quality");
        expect (q && q->getNumItems() == 2);
        if (q) q->setSelectedId (2, juce::sendNotificationSync);
        capture ("sources-extensions");
        page (false);
        auto* query = named<juce::TextEditor> (online, "Search terms or playlist link");
        auto* results = named<SourceItemTable> (online, "Catalogue results");
        if (! query || ! results) { expect (false); return; }
        query->setText ("field"); click (online, "Search");
        expect (results->rowCount() == 1);
        results->selectRow (0);
        button (online, "Next").onClick();
        expect (results->getSelectedRow() < 0 && ! button (online, "Add to queue").isEnabled());
        const auto waitForService = [&]
        {
            const auto end = juce::Time::getMillisecondCounterHiRes() + 5000;
            while (service.view().busy && juce::Time::getMillisecondCounterHiRes() < end)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (! service.view().busy);
        };
        waitForService();
        results->selectRow (0);
        button (online, "Add to queue").onClick(); results->activate();
        expect (player.getPlaylist().isEmpty(), "A new service page cannot consume a selection in the previous displayed snapshot");
        online.refresh();
        expect (results->getSelectedRow() < 0);
        expect (service.view().page && service.view().page->cursor.isNotEmpty());
        click (online, "Previous"); expect (service.view().page && service.view().page->cursor.isEmpty());
        results->selectRow (0); click (online, "Add to queue"); click (online, "Add to queue");
        const auto& queue = player.getPlaylist().getTracks();
        expect (queue.size() == 2 && queue[0].id != queue[1].id && queue[0].source.identity() == queue[1].source.identity());
        for (int w : { 1040, 1240 }) for (bool dark : { false, true })
        {
            host.setSize (w, w == 1040 ? 700 : 800); page (false, dark); query->grabKeyboardFocus();
            expect (query->hasKeyboardFocus (false) && results->getSelectedRow() == 0);
            expect (! button (online, "Open source link").isEnabled());
            capture ("online-" + juce::String (w) + (dark ? "-dark" : "-light"));
        }
        click (online, "Play");
        juce::AudioBuffer<float> output (2, 256);
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
        bool heard = false;
        do
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            audio->render (output);
            heard = output.getMagnitude (0, 0, 256) > 0.001f;
        } while (! heard && juce::Time::getMillisecondCounterHiRes() < deadline);
        expect (heard, player.getViewState().remotePlaybackError);
        click (online, "Music sources"); page (false);
        expect (query->getText() == "field" && results->getSelectedRow() == 0);
        query->setText ("share/field"); click (online, "Preview playlist"); click (online, "Save as new");
        expect (player.getLibrary().getPlaylists().size() == 1 && player.getLibrary().getPlaylists().front().entries.size() == 3);
        click (online, "Update playlist");
        expect (player.getLibrary().getPlaylists().size() == 1);
        beginTest ("Playlist updates select only saved copies from the previewed extension");
        const auto firstId = service.view().configuration.importedSources.front().id;
        const auto original = player.getLibrary().getPlaylists().front().id;
        expect (player.renameSavedPlaylist (original, "First source"));
        auto secondScript = root.getChildFile ("second.js");
        expect (secondScript.replaceWithText (script.loadFileAsString().replace ("Field notes", "Second catalogue")));
        service.inspect (secondScript); completed();
        expect (service.acceptInspected().wasOk());
        const auto secondId = service.view().configuration.importedSources.back().id;
        expect (service.setEnabled (secondId, true).wasOk()); online.refresh();
        auto* selector = named<juce::ComboBox> (online, "Catalogue provider and extension");
        if (! selector) { expect (false); return; }
        const auto selectProvider = [&] (const char* providerName)
        {
            for (int i = 0; i < selector->getNumItems(); ++i)
                if (selector->getItemText (i) == providerName)
                { selector->setSelectedItemIndex (i, juce::sendNotificationSync); return true; }
            return false;
        };
        expect (selectProvider ("Recordings / Second catalogue"));
        click (online, "Preview playlist");
        expect (service.view().page && service.view().page->sourceId == secondId);
        expect (! button (online, "Update playlist").isShowing());
        click (online, "Save as new");
        expect (player.renameSavedPlaylist (player.getLibrary().getPlaylists().back().id, "Second A"));
        click (online, "Update playlist");
        expect (service.view().error.isEmpty(), service.view().error);
        click (online, "Save as new");
        expect (player.renameSavedPlaylist (player.getLibrary().getPlaylists().back().id, "Second B"));
        online.refresh();
        button (online, "Update playlist").onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        auto* choices = juce::Component::getCurrentlyModalComponent();
        expect (choices != nullptr);
        if (choices)
        {
            juce::StringArray menuNames;
            for (auto* item : choices->getChildren())
                if (auto* a = item->getAccessibilityHandler()) menuNames.add (a->getTitle());
            expect (menuNames.contains ("Second A") && menuNames.contains ("Second B") && ! menuNames.contains ("First source"),
                    menuNames.joinIntoString (", "));
            choices->exitModalState (2);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (70);
            completed();
            expect (service.view().error.isEmpty(), service.view().error);
        }
        query->setText ("restricted"); click (online, "Preview playlist");
        expect (service.view().error.isNotEmpty()); capture ("online-error");
        page (true); area->setSelectedId (3, juce::sendNotificationSync); completed();
        expect (service.view().cacheUsage && service.view().cacheUsage->limit > 0);
        click (sources, "Clear unused audio");
        expect (service.view().error.isEmpty(), service.view().error);
        beginTest ("Library refresh reports an unavailable original source at its menu entry point");
        library.selectCollection ("playlist:" + original);
        expect (layout.apply (SkinLayoutEntry::collection, host.getLocalBounds(), 1, report, WorkspaceMode::listening, {}, session), report.toText());
        juce::String notice;
        bool error = false;
        library.onStatus = [&] (auto message, bool failed) { notice = message; error = failed; };
        const auto refreshFromMenu = [&]
        {
            dynamic_cast<juce::Button*> (bindings.find ("library.actions"))->onClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            auto* menu = juce::Component::getCurrentlyModalComponent();
            expect (menu != nullptr);
            if (! menu) return;
            menu->exitModalState (45);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            waitForService();
        };
        refreshFromMenu();
        expect (! error && notice.isNotEmpty() && notice == service.view().message
                && player.getLibrary().getPlaylist (original)->entries.size() == 3, notice);
        expect (service.setEnabled (firstId, false).wasOk());
        refreshFromMenu();
        expect (error && notice == service.view().error && notice.containsIgnoreCase ("original"), notice);

        beginTest ("A 0.12 Effects layout retains all six section states after visiting Sources");
        const auto legacy = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/LegacySettingsDomain");
        const auto modern = root.getChildFile ("new-domain");
        expect (legacy.copyDirectoryTo (modern));
        auto manifestFile = modern.getChildFile ("manifest.json");
        auto manifest = juce::JSON::parse (manifestFile);
        manifest.getDynamicObject()->setProperty ("minAppVersion", "0.13.0");
        expect (manifestFile.replaceWithText (juce::JSON::toString (manifest)));
        expect (manager.importSkin (modern).hasCode ("LAYOUT011"), "The seven-state contract still checks Sources reachability");
        const auto imported = manager.importSkin (legacy);
        expect (! imported.hasErrors(), imported.toText());
        expect (manager.activate ({ "com.example.compat-check", "1.1.0" }, false, report), report.toText());
        session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        SkinLayoutState legacyState;
        legacyState.settingsSection = SettingsSection::sources;
        page (true);
        expect (sources.isShowing());
        expect (layout.apply (SkinLayoutEntry::effects, host.getLocalBounds(), 1, report, WorkspaceMode::listening,
                              legacyState, session), report.toText());
        expect (bindings.find ("effects.chain")->isShowing() && ! bindings.find ("effects.chain")->getBounds().isEmpty());
        expect (! session->runtimeReport().hasErrors(), session->runtimeReport().toText());
        layout.clear(); host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
static MusicSourcePageTests musicSourcePageTests;
}
#endif
