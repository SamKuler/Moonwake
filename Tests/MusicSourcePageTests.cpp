#include <juce_core/juce_core.h>

#if JUCE_MAC
#include "fixtures/LibraryAudioBackend.h"
#include "i18n/TranslationManager.h"
#include "library/LibraryProjection.h"
#include "fixtures/NativeTestWindow.h"
#include "fixtures/SkinTestControl.h"
#include "app/PlayerController.h"
#include "library/MusicDirectoryScanService.h"
#include "fixtures/WavServer.h"
#include "ui/OnlineMusicPanel.h"
#include "ui/MusicLibraryPanel.h"
#include "ui/PresetControls.h"
#include "ui/settings/AudioSettingsPanel.h"
#include "ui/settings/MusicDirectoriesPanel.h"
#include "ui/settings/PluginSettingsPanel.h"
#include "ui/settings/SkinLibraryPanel.h"
#include "ui/LoudnessControls.h"
#include "ui/OutputCalibrationComponent.h"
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
    { "effects.title", "Effect Chain" }, { "output.title", "Output" }, { "player.view.deck", "Deck" },
    { "player.view.lyrics", "Lyrics" }, { "player.view.artwork", "Artwork" }, { "player.view.visualizer", "Visualizer" },
    { "queue.title", "Play Queue" }, { "settings.calibration.title", "Channel Strip" },
    { "output.reset", "Reset" }, { "settings.appearance.heading", "Appearance" }, { "settings.appearance.modeLabel", "Panel appearance" },
    { "settings.appearance.accentLabel", "Theme color" }, { "effects.add", "Add effect" },
    { "app.brand.title", "Moonwake" }, { "app.brand.eyebrow", "by Sam Kuler" },
    { "library.breadcrumb", "Online catalogue" }, { "settings.title", "Settings" },
    { "library.open", "Library" }, { "player.open", "Now Playing" }, { "library.online", "Online" },
    { "library.browseFavourites", "Favourites" }, { "library.back", "Back" }, { "library.forward", "Forward" }, { "settings.open", "Settings" },
    { "settings.section.audio", "Audio" }, { "settings.section.calibration", "Channel Strip" },
    { "settings.section.music", "Music Folders" }, { "settings.section.sources", "Music Sources" },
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
        PluginScannerConfiguration scanner;
        scanner.executable = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        scanner.resultDirectory = root;
        scanner.argumentsBeforeProtocol = { "--plugin-scan-fixture", "hang" };
        scanner.candidateProvider = [] (const juce::String& format, const juce::FileSearchPath&)
            { return format == "VST3" ? juce::StringArray { "Pending.vst3" } : juce::StringArray {}; };
        PagePlayer player (std::move (backend), scanner, root.getChildFile ("art"), root.getChildFile ("audio"),
            MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        auto& service = player.musicSources();
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        struct SourcePageHost final : juce::Component
        {
            SkinLayoutHost* layout = nullptr;
            std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
            { return layout ? layout->createKeyboardFocusTraverser() : juce::Component::createKeyboardFocusTraverser(); }
        } host;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget t, const juce::String& style)
        {
            const auto name = style == "default" && host.layout ? host.layout->ancillaryStyleFor (t) : style;
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (t, name),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        host.setLookAndFeel (&adapter);
        OnlineMusicPanel online (player, adapter);
        juce::StringArray openedLinks;
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel sources (service, adapter, folders, [&] (const juce::URL& url) { openedLinks.add (url.toString (true)); });
        AudioSettingsPanel audioSettings (player, &adapter);
        PluginSettingsPanel plugins (player, &adapter);
        SkinLibraryPanel skins (manager, &adapter);
        LoudnessControls loudness (player);
        OutputCalibrationComponent calibration;
        PresetControls presets ("Listening preset");
        audioSettings.addTo (host); presets.addTo (host);
        plugins.addTo (host); folders.addTo (host); skins.addTo (host); loudness.addTo (host);
        host.addAndMakeVisible (calibration);
        MusicLibraryPanel library (player, adapter);
        library.addTo (host);
        double progress = 0;
        SkinComponentBindings bindings;
        library.bind (bindings, report);
        audioSettings.bind (bindings, report);
        presets.bind (bindings, "listeningPreset", report);
        plugins.bind (bindings, report); folders.bind (bindings, report);
        skins.bind (bindings, report); loudness.bind (bindings, report);
        expect (bindings.bind ("output.calibration", calibration, report));
        std::vector<std::unique_ptr<juce::Component>> controls;
        for (const auto& desc : PlayerComponentCatalog::descriptors())
        {
            if (bindings.find (desc.id)) continue;
            juce::Component* c = nullptr;
            if (desc.id == "library.online.toolbar") c = &online.toolbarComponent();
            else if (desc.kind == SkinComponentKind::onlineCatalog) c = &online;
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
        host.layout = &layout;
        juce::ScopeGuard releaseLayout { [&] { host.layout = nullptr; host.setLookAndFeel (nullptr); } };
        host.setSize (1040, 700);
        host.addToDesktop (0); host.setVisible (true);
        activateNativeTestWindow (host);
        MusicDirectoryScanService directoryScan (root.getChildFile ("art"));
        auto page = [&] (bool settings, bool dark = false, SettingsSection section = SettingsSection::sources)
        {
            if (! settings && library.page() != MusicLibraryPanel::Page::online) library.showOnline();
            SkinLayoutState state;
            state.settingsSection = section; state.darkAppearance = dark;
            state.settingsTaskActive = section == SettingsSection::appearance ? manager.isPreviewing()
                : section == SettingsSection::plugins ? plugins.taskButtons.isActive()
                : section == SettingsSection::music ? folders.taskButtons.isActive()
                : section == SettingsSection::loudness && loudness.taskButtons.isActive();
            expect (layout.apply (settings ? SkinLayoutEntry::settings : SkinLayoutEntry::online,
                host.getLocalBounds(), 1, report, WorkspaceMode::listening, state, session), report.toText());
            hideTestNotification (bindings);
            online.syncToolbar (bindings.find ("library.forward")->isVisible());
            library.updateNavigation (true, ! settings);
            for (size_t i = 0; i < settingsSectionNames.size(); ++i)
                dynamic_cast<juce::Button*> (bindings.find ("settings.section." + juce::String (settingsSectionNames[i].data())))
                    ->setToggleState (settings && i == static_cast<size_t> (section), juce::dontSendNotification);
            online.refresh(); sources.refresh();
        };
        for (const auto& [id, value] : { std::pair { "settings.appearance.mode", "Follow System" },
                                         { "settings.appearance.accent", "Graphite" } })
            if (auto* box = dynamic_cast<juce::ComboBox*> (bindings.find (id)))
            {
                box->addItem (value, 1);
                box->setSelectedId (1, juce::dontSendNotification);
            }
        page (false);
        const auto checkTitleInset = [&] (SourceItemTable& table)
        {
            SkinRenderContext context;
            context.bounds = { 0, 0, 160, 28 };
            context.contentBounds = context.bounds;
            context.primaryText = "Title";
            const auto header = adapter.slotTextStyleFor (table, SkinRenderTarget::table, "header.text", context);
            const auto title = adapter.slotTextStyleFor (table, SkinRenderTarget::table, "cell.title", context);
            expect (header && title && juce::approximatelyEqual (header->bounds.getX(), title->bounds.getX()),
                    "Plain source rows share the column heading inset");
        };
        const auto completed = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
            while (service.view().busy && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (! service.view().busy, "The catalogue request did not finish before the next action");
            online.refresh();
            sources.refresh();
        };
        const auto button = [&] (juce::Component& owner, const char* title) -> juce::Button&
        {
            auto* result = named<juce::Button> (owner, title);
            if (! result && &owner == &online) result = named<juce::Button> (online.toolbarComponent(), title);
            expect (result != nullptr, title);
            if (! result) throw std::runtime_error ("Missing action " + std::string (title));
            return *result;
        };
        const auto waitForMenu = [] ()
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
            while (! juce::Component::getCurrentlyModalComponent() && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            return juce::Component::getCurrentlyModalComponent();
        };
        const auto openKeyboardMenu = [&] (juce::Component& anchor)
        {
            activateNativeTestWindow (host);
            anchor.grabKeyboardFocus();
            expect (dispatchNativeFocusTestEvents (host, 5) && anchor.hasKeyboardFocus (false), anchor.getTitle());
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey));
            auto* menu = waitForMenu();
            expect (menu != nullptr, "Return opens " + anchor.getTitle());
            return menu;
        };
        const auto click = [&] (juce::Component& owner, const char* title)
        {
            auto& b = button (owner, title);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
            while ((! b.isShowing() || ! b.isEnabled()) && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (b.isShowing() && b.isEnabled(), juce::String (title)
                + " showing=" + juce::String (static_cast<int> (b.isShowing()))
                + " enabled=" + juce::String (static_cast<int> (b.isEnabled())));
            if (b.isShowing() && b.isEnabled())
            {
                struct ClickProbe final : juce::Button::Listener
                {
                    void buttonClicked (juce::Button*) override { delivered = true; }
                    bool delivered = false;
                } probe;
                juce::Component::SafePointer<juce::Button> buttonRef (&b);
                b.addListener (&probe);
                const juce::ScopeGuard detach ([&] { if (buttonRef) buttonRef->removeListener (&probe); });
                b.triggerClick();
                const auto until = juce::Time::getMillisecondCounterHiRes() + 2000;
                while (! probe.delivered && juce::Time::getMillisecondCounterHiRes() < until)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                expect (probe.delivered, juce::String ("Click was not delivered to ") + title);
            }
            completed();
        };
        const auto capture = [&] (juce::String name, juce::Component* component = nullptr)
        {
            const auto output = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_SOURCE_CAPTURES", {});
            if (output.isEmpty()) return;
            const auto bounds = component ? host.getLocalArea (component, component->getLocalBounds()) : host.getLocalBounds();
            auto file = juce::File (output).getChildFile (name + ".png");
            auto out = file.createOutputStream();
            expect (out && out->setPosition (0) && out->truncate().wasOk()
                && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (bounds), *out));
        };
        const auto captureMatrix = [&] (const juce::String& name, bool settings)
        {
            if (juce::SystemStats::getEnvironmentVariable ("MOONWAKE_SOURCE_CAPTURES", {}).isEmpty()) return;
            for (int width : { 1240, 1040 })
                for (bool dark : { false, true })
                {
                    host.setSize (width, width == 1240 ? 800 : 700);
                    page (settings, dark);
                    capture (name + "-" + juce::String (width) + (dark ? "-dark" : "-light"));
                }
        };
        for (auto mode : { WorkspaceMode::listening, WorkspaceMode::studio })
        {
            SkinLayoutState state;
            state.darkAppearance = mode == WorkspaceMode::studio;
            const bool listening = mode == WorkspaceMode::listening;
            expect (layout.apply (listening ? SkinLayoutEntry::listening : SkinLayoutEntry::studio,
                host.getLocalBounds(), 1, report, mode, state, session), report.toText());
            hideTestNotification (bindings);
            for (auto* id : { "workspace.listening", "workspace.studio" })
                dynamic_cast<juce::Button*> (bindings.find (id))->setToggleState ((juce::String (id) == "workspace.listening") == listening, juce::dontSendNotification);
            capture (listening ? "listening-a" : "studio-b");
        }
        page (false);
        online.onManageSources = [&] (bool) { page (true); };
        expect (button (online, "Import extension").isShowing() && ! button (online, "Search").isShowing());
        captureMatrix ("online-empty", false);
        click (online, "Music Sources");
        captureMatrix ("webdav-empty", true);
        click (sources, "Extensions settings"); captureMatrix ("extensions-empty", true);
        click (sources, "WebDAV settings");
        auto* password = named<juce::TextEditor> (sources, "Password");
        auto* server = named<juce::TextEditor> (sources, "Server URL");
        auto* name = named<juce::TextEditor> (sources, "Name");
        auto* area = named<juce::ComboBox> (sources, "Music Sources");
        if (area) area->setSelectedId (1, juce::sendNotificationSync);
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
            const auto& submit = button (sources, "Save");
            expect (! submit.isEnabled() && ! button (sources, "Test").isEnabled());
            expectEquals (submit.getProperties()[JuceSkinAdapter::styleProperty].toString(), "textButton." + variant + "Primary");
        }
        expect (password->getPasswordCharacter() != 0);
        name->grabKeyboardFocus(); host.getPeer()->handleKeyPress (juce::KeyPress ('N', {}, 'N'));
        expectEquals (name->getText(), juce::String ("N"));
        WavServer dav; dav.davListings = true;
        const auto address = "http://127.0.0.1:" + juce::String (dav.listener.getBoundPort());
        name->setText ({}, false);
        server->setText (address, false);
        server->onTextChange();
        expect (button (sources, "Test").isEnabled() && button (sources, "Browse").isEnabled());
        expect (! button (sources, "Save").isEnabled());
        click (sources, "Browse");
        capture ("sources-unsaved");
        expect (entries->rowCount() == 1 && ! button (sources, "Import current folder").isEnabled());
        if (button (sources, "Edit connection").isShowing()) click (sources, "Edit connection");
        name->setText ("Recordings");
        click (sources, "Save");
        expect (service.view().error.isEmpty(), service.view().error);
        expect (service.view().browsedConnectionId.isNotEmpty());
        expect (button (sources, "Import current folder").isEnabled());
        entries->selectRow (0); click (sources, "Open folder"); entries->selectRow (0);
        click (sources, "Import selection");
        expect (std::any_of (player.getLibrary().getTracks().begin(), player.getLibrary().getTracks().end(),
            [] (const auto& t) { return t.source.kind == TrackSource::Kind::webdav && t.source.path.endsWith ("music.wav"); }),
            "A selected audio file imports through its saved WebDAV binding: " + service.view().error);
        beginTest ("The minimum directory fits a selectable row, completed status and cancellation at maximum skin spacing");
        {
            const auto originalSkin = manager.activeSelection();
            const auto largeSpacing = root.getChildFile ("large-spacing");
            expect (largeSpacing.getChildFile ("components").createDirectory().wasOk());
            expect (largeSpacing.getChildFile ("manifest.json").replaceWithText (R"({
                "skinApi":1,"id":"com.example.directory-spacing","name":"Directory spacing","version":"1.0.0",
                "author":{"name":"Tests"},"minAppVersion":"0.13.0","extends":"builtin.foundation",
                "capabilities":["renderers"],"entrypoints":{"components":"components/index.json"}})"));
            expect (largeSpacing.getChildFile ("components/index.json").replaceWithText (
                R"({"musicSources":{"default":"components/sources.json"},"onlineCatalog":{"default":"components/online.json"}})"));
            expect (largeSpacing.getChildFile ("components/sources.json").replaceWithText (
                R"({"apiVersion":1,"target":"musicSources","layers":[],"controlStyle":{"padding":24,"itemGap":12}})"));
            expect (largeSpacing.getChildFile ("components/online.json").replaceWithText (
                R"({"apiVersion":1,"target":"onlineCatalog","layers":[],"controlStyle":{"padding":24,"itemGap":12}})"));
            const auto tabbedSpacing = root.getChildFile ("tabbed-spacing");
            expect (largeSpacing.copyDirectoryTo (tabbedSpacing));
            auto tabManifest = tabbedSpacing.getChildFile ("manifest.json");
            expect (tabManifest.replaceWithText (tabManifest.loadFileAsString().replace ("com.example.directory-spacing", "com.example.tabbed-spacing")));
            expect (tabbedSpacing.getChildFile ("components/index.json").replaceWithText (
                R"({"musicSources":{"default":{"renderer":"components/sources.json","slots":{"navigation":"textButton.default"}}},"onlineCatalog":{"default":"components/online.json"}})"));
            const auto tabbedReport = manager.importSkin (tabbedSpacing);
            expect (! tabbedReport.hasErrors(), tabbedReport.toText());
            const auto imported = manager.importSkin (largeSpacing);
            expect (! imported.hasErrors(), imported.toText());
            expect (manager.activate ({ "com.example.directory-spacing", "1.0.0" }, false, report), report.toText());
            session = manager.activeSession();
            session->animations().setReduceMotionEnabled (true);
            page (true);
            sources.setSize (380, 240);
            const auto metrics = adapter.controlStyleFor (sources, SkinRenderTarget::musicSources);
            expect (metrics && metrics->padding == 24.0f && metrics->itemGap == 12.0f);
            auto* outer = entries->findParentComponentOfClass<juce::Viewport>();
            if (! outer || ! outer->getViewedComponent()) { expect (false); return; }
            auto& form = *outer->getViewedComponent();
            auto* operationStatus = named<juce::Label> (sources, "Source task status");
            auto* jobProgress = named<juce::ProgressBar> (sources, "Source task progress");
            expect (service.view().message.isNotEmpty() && operationStatus && jobProgress);
            if (! operationStatus || ! jobProgress) return;
            const auto checkDirectory = [&] (bool busy)
            {
                const auto padded = form.getLocalBounds().reduced (24);
                expect (outer->getViewedComponent()->getHeight() == outer->getHeight() && ! outer->getVerticalScrollBar().isVisible());
                for (auto* child : form.getChildren())
                    if (child->isVisible())
                        expect (! child->getBounds().isEmpty() && padded.contains (child->getBounds()),
                                "Control within padded form: " + child->getTitle());
                expect (entries->rowCount() > 0 && entries->getHeader().isShowing());
                expect (entries->getViewport()->getMaximumVisibleHeight() >= entries->getRowHeight(),
                        "The visible table body contains a whole row");
                const auto firstRow = entries->getRowPosition (0, true);
                const auto* tableView = entries->getViewport();
                expect (firstRow.getY() >= tableView->getY()
                    && firstRow.getBottom() <= tableView->getY() + tableView->getMaximumVisibleHeight());
                expectEquals (entries->getRowContainingPosition (entries->getWidth() / 2, firstRow.getCentreY()), 0);
                expect (operationStatus->isShowing() && operationStatus->getText().trim().isNotEmpty());
                expect (sources.getLocalArea (entries, entries->getLocalBounds()).getBottom() + 12
                        <= sources.getLocalArea (operationStatus, operationStatus->getLocalBounds()).getY());
                if (busy)
                {
                    auto& stop = button (sources, "Cancel source task");
                    expect (stop.isShowing() && stop.isEnabled() && jobProgress->isShowing());
                    expect (! stop.getBounds().intersects (operationStatus->getBounds())
                        && ! jobProgress->getBounds().intersects (operationStatus->getBounds())
                        && ! stop.getBounds().intersects (jobProgress->getBounds()));
                }
            };
            auto& webDavTab = button (sources, "WebDAV settings");
            auto& cancelTask = button (sources, "Cancel source task");
            const auto checkIntermediateSizes = [&] (bool busy)
            {
                for (const auto skinId : { "com.example.tabbed-spacing", "com.example.directory-spacing" })
                {
                    expect (manager.activate ({ skinId, "1.0.0" }, false, report), report.toText());
                    session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
                    page (true);
                    bool sawTabs = false, sawSelector = false;
                    for (int width : { 380, 510 })
                        for (int height = 240; height <= 404; height += 4)
                        {
                            sources.setSize (width, height);
                            sawTabs |= webDavTab.isShowing();
                            sawSelector |= area->isShowing();
                            const auto first = entries->getRowPosition (0, true);
                            const auto extent = entries->getViewport()->getBounds();
                            const bool reachable = ! busy || (cancelTask.isShowing() && cancelTask.isEnabled()
                                && sources.getLocalBounds().contains (sources.getLocalArea (&cancelTask, cancelTask.getLocalBounds())));
                            if (! extent.contains (first.withWidth (1)) || ! reachable)
                            {
                                expect (false, juce::String (skinId) + " at " + juce::String (width) + "x" + juce::String (height)
                                    + " must fit the first row and the active cancellation control");
                                break;
                            }
                        }
                    expect (sawSelector && sawTabs == (juce::String (skinId) == "com.example.tabbed-spacing"));
                }
                sources.setSize (380, 240);
            };
            checkIntermediateSizes (false);
            checkDirectory (false); capture ("minimum-directory-complete", &sources);
            entries->deselectAllRows();
            dav.holdDav = true;
            button (sources, "Import current folder").onClick();
            expect (dav.davBlocked.wait (3000)); sources.refresh();
            expect (service.view().busy); checkIntermediateSizes (true); checkDirectory (true); capture ("minimum-directory-busy", &sources);
            cancelTask.triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (120);
            expect (! service.view().busy);
            dav.holdDav = false;
            expect (manager.activate (originalSkin, false, report), report.toText());
            session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
            page (true);
            click (sources, "Browse");
            entries->selectRow (0); click (sources, "Open folder");
        }
        click (sources, "Up"); expect (service.view().directory.isEmpty(), "Up returns to the connection root");
        const auto normalBounds = sources.getBounds();
        sources.setSize (380, 240);
        click (sources, "Edit connection");
        dav.davFiles = 320;
        const auto selectorBeforeScroll = area->getBounds();
        click (sources, "Browse");
        expect (area->getBounds() == selectorBeforeScroll, "Switching scroll owners keeps the full-width area selector aligned");
        auto* viewport = entries->findParentComponentOfClass<juce::Viewport>();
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
        captureMatrix ("cache-usage", true);
        expect (std::any_of (player.getLibrary().getTracks().begin(), player.getLibrary().getTracks().end(),
            [] (const auto& t) { return t.source.path.endsWith ("song-0.wav"); }), "Cache navigation preserves the delayed directory import");
        dav.davFiles = 0;
        area->setSelectedId (1, juce::sendNotificationSync);
        for (int w : { 1040, 1240 }) for (bool dark : { false, true })
        {
            host.setSize (w, w == 1040 ? 700 : 800);
            page (true, dark, SettingsSection::audio);
            audioSettings.refresh();
            auto& heading = audioSettings.headingControl();
            const auto sectionOrigin = host.getLocalPoint (&heading, juce::Point<int>());
            const auto suffix = juce::String (w) + (dark ? "-dark" : "-light");
            capture ("audio-native-" + suffix);
            calibration.setState (w == 1040 ? OutputLayout::fiveOne : OutputLayout::sevenOneTwo, {}, {});
            folders.refresh ({ { "recordings", juce::File ("/Music/Session recordings"), true } });
            folders.setScanState (false, "1 managed folder");
            plugins.refreshInventory(); loudness.refresh();
            for (const auto section : { SettingsSection::calibration, SettingsSection::loudness,
                                        SettingsSection::plugins, SettingsSection::appearance })
            {
                page (true, dark, section);
                capture ("settings-" + juce::String (settingsSectionName (section).data()) + "-" + suffix);
                if (section == SettingsSection::appearance
                    && juce::SystemStats::getEnvironmentVariable ("MOONWAKE_SOURCE_CAPTURES", {}).isNotEmpty())
                    if (auto* list = dynamic_cast<juce::ListBox*> (&skins.libraryControl()))
                        logMessage ("Skin library " + suffix + " rows=" + juce::String (skins.skinCount())
                            + " rowPitch=" + juce::String (list->getRowHeight()) + " viewport="
                            + juce::String (list->getViewport()->getMaximumVisibleHeight()) + " scrollRange="
                            + juce::String (list->getViewport()->getVerticalScrollBar().getMaximumRangeLimit()));

            }
            auto* skinActions = dynamic_cast<juce::Button*> (bindings.find ("settings.skins.actions"));
            expect (skinActions && skinActions->isShowing(), suffix + " skin actions are visible");
            if (skinActions)
            {
                auto* popup = openKeyboardMenu (*skinActions);
                if (popup) popup->getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey));
                // Menu dismissal and focus restoration complete through separate native messages.
                const auto dismissalDeadline = juce::Time::getMillisecondCounterHiRes() + 1000;
                while ((juce::Component::getCurrentlyModalComponent() != nullptr || ! skinActions->hasKeyboardFocus (false))
                       && juce::Time::getMillisecondCounterHiRes() < dismissalDeadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
                expect (! juce::Component::getCurrentlyModalComponent() && skinActions->hasKeyboardFocus (false),
                        suffix + " closing skin actions restores focus; modal="
                        + juce::String (static_cast<int> (juce::Component::getCurrentlyModalComponent() != nullptr))
                        + " focused=" + juce::String (static_cast<int> (skinActions->hasKeyboardFocus (false))));
            }
            if (w == 1040 && ! dark)
            {
                expect (manager.preview (manager.activeSelection(), report), report.toText());
                session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
                skins.refresh(); page (true, dark, SettingsSection::appearance);
                expect (skins.applyControl().isShowing() && skins.cancelPreviewControl().isShowing() && ! skins.previewControl().isShowing());
                skins.cancelPreviewControl().grabKeyboardFocus(); capture ("settings-appearance-preview");
                host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey));
                dispatchNativeFocusTestEvents (host, 150);
                expect (! manager.isPreviewing());
                session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
                page (true, dark, SettingsSection::appearance);
                expect (skins.previewControl().isShowing() && ! skins.cancelPreviewControl().isShowing());
            }
            page (true, dark);
            expect (host.getLocalPoint (&sources, juce::Point<int>()) == sectionOrigin, suffix + " source and audio headings share an origin");
            expect (button (sources, "WebDAV settings").isShowing() && ! area->isShowing(), suffix + " full-size source tabs remain visible");
            auto* view = entries->findParentComponentOfClass<juce::Viewport>();
            expect (view && sources.isShowing() && entries->getViewport()->isVerticalScrollBarShown()
                && ! view->getVerticalScrollBar().isVisible(), suffix + " directory scroll belongs to the result list");
            checkTitleInset (*entries);
            capture ("sources-" + juce::String (w) + (dark ? "-dark" : "-light"));
        }
        if (button (sources, "Edit connection").isShowing()) click (sources, "Edit connection");
        server->setText ("not a server"); click (sources, "Test");
        expect (service.view().error.isNotEmpty()); capture ("sources-error");
        {
            const auto capturePassword = [&] (const juce::String& value)
            {
                password->setText (value, false);
                return password->createComponentSnapshot (password->getLocalBounds());
            };
            const auto first = capturePassword ("aaaaaa");
            const auto second = capturePassword ("WWWWWW");
            int differences = 0;
            for (int y = 0; y < first.getHeight(); ++y)
                for (int x = 0; x < first.getWidth(); ++x)
                    if (first.getPixelAt (x, y) != second.getPixelAt (x, y)) ++differences;
            expect (first.isValid() && first.getBounds() == second.getBounds());
            expectEquals (differences, 0, "Outgoing snapshots render only the password mask");
            password->setText ({}, false);
            session->animations().setReduceMotionEnabled (false);
            page (false);
            expect (online.isShowing());
            page (true);
            session->animations().setReduceMotionEnabled (true);
        }

        beginTest ("WebDAV drafts survive connection switches and failed saves without changing saved connections");
        {
            const auto& connections = service.view().configuration.webDavConnections;
            expect (connections.size() == 1);
            if (connections.size() != 1) return;
            const auto recordings = connections.front();
            const auto added = service.saveConnection ({ {}, "Archive", address, {}, {}, {} });
            expect (added.wasOk(), added.getErrorMessage());
            if (added.failed()) return;
            const auto archiveId = service.view().configuration.webDavConnections.back().id;
            sources.refresh();
            auto* connection = named<juce::ComboBox> (sources, "Saved WebDAV connection");
            auto* rootPath = named<juce::TextEditor> (sources, "Root path");
            auto* username = named<juce::TextEditor> (sources, "User");
            expect (connection && rootPath && username);
            if (! connection || ! rootPath || ! username) return;
            const auto choose = [&] (int index) { connection->setSelectedItemIndex (index, juce::sendNotificationSync); };
            const auto editDraft = [&] (const juce::String& draftName, const juce::String& url, const juce::String& path,
                                        const juce::String& user, const juce::String& secret)
            {
                name->setText (draftName, false);
                server->setText (url, false);
                rootPath->setText (path, false);
                username->setText (user, false);
                password->setText (secret, false);
                server->onTextChange();
            };
            editDraft ("Edited Recordings", "invalid server", "sessions", "recordist", "recordings draft");
            click (sources, "Save");
            expect (service.view().error.isNotEmpty());
            expectEquals (server->getText(), juce::String ("invalid server"));
            expect (password->getText() == "recordings draft");
            expectEquals (service.view().configuration.webDavConnections.front().name, recordings.name);
            choose (0);
            editDraft ("New music source", address, "new", "new user", "new draft");
            choose (2);
            expectEquals (name->getText(), juce::String ("Archive"));
            expect (password->getText().isEmpty());
            editDraft ("Edited Archive", address, "archive", "archivist", "archive draft");
            choose (0);
            expectEquals (name->getText(), juce::String ("New music source"));
            expectEquals (rootPath->getText(), juce::String ("new"));
            expectEquals (username->getText(), juce::String ("new user"));
            expect (password->getText() == "new draft");
            choose (1);
            expectEquals (name->getText(), juce::String ("Edited Recordings"));
            expectEquals (server->getText(), juce::String ("invalid server"));
            expectEquals (rootPath->getText(), juce::String ("sessions"));
            expect (password->getText() == "recordings draft");

            beginTest ("A delayed WebDAV test cannot replace another connection's form or import binding");
            editDraft ("Edited Recordings", address, {}, {}, {});
            dav.davBlocked.reset();
            dav.holdDav = true;
            button (sources, "Test").onClick();
            expect (dav.davBlocked.wait (3000));
            connection->setSelectedItemIndex (2, juce::sendNotificationAsync);
            sources.refresh();
            expect (! service.view().busy);
            dav.holdDav = false;
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            completed();
            expectEquals (name->getText(), juce::String ("Edited Archive"));
            expectEquals (rootPath->getText(), juce::String ("archive"));
            expect (password->getText() == "archive draft");
            expect (entries->rowCount() == 0 && service.view().browsedConnectionId.isEmpty());
            expect (button (sources, "Save").isEnabled());

            editDraft ("Edited Archive", address, {}, {}, {});
            click (sources, "Save");
            expectEquals (service.view().browsedConnectionId, archiveId);
            expect (button (sources, "Import current folder").isEnabled());
            expectEquals (service.view().configuration.webDavConnections.front().name, recordings.name);
            expectEquals (service.view().configuration.webDavConnections.back().name, juce::String ("Edited Archive"));
            if (button (sources, "Edit connection").isShowing()) click (sources, "Edit connection");
            choose (0);
            expectEquals (name->getText(), juce::String ("New music source"));
            expect (password->getText() == "new draft");
            choose (1);
            expectEquals (name->getText(), juce::String ("Edited Recordings"));
            choose (2);
            expectEquals (name->getText(), juce::String ("Edited Archive"));
            expect (password->getText().isEmpty());

            beginTest ("Editing a WebDAV draft cancels its pending test after an unrelated view update");
            const auto cacheCurrentTrack = service.view().configuration.cacheCurrentTrack;
            const auto preloadTracks = service.view().configuration.preloadTracks;
            dav.davBlocked.reset();
            dav.holdDav = true;
            button (sources, "Test").onClick();
            expect (dav.davBlocked.wait (3000));
            const auto testRevision = service.view().revision;
            expect (service.setAudioCachePolicy (! cacheCurrentTrack, preloadTracks).wasOk());
            expect (service.view().revision != testRevision && service.view().busy);
            sources.refresh();

            editDraft ("Edited Archive", address, "album", {}, {});
            expect (! service.view().busy && button (sources, "Browse").isEnabled());
            button (sources, "Browse").onClick();
            expect (service.view().busy);
            dav.holdDav = false;
            completed();
            expectEquals (rootPath->getText(), juce::String ("album"));
            expect (service.view().entries.size() == 1 && ! service.view().entries.front().directory);
            expect (service.view().browsedConnectionId.isEmpty());
            expect (! button (sources, "Import current folder").isEnabled());
            expect (service.setAudioCachePolicy (cacheCurrentTrack, preloadTracks).wasOk());
        }

        beginTest ("Extension enablement opens search, catalogue pages, page history and queue occurrence actions");
        area->setSelectedId (2, juce::sendNotificationSync);
        auto script = root.getChildFile ("recordings.js");
        auto text = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/sources/managed-catalogue.js").loadFileAsString();
        expect (script.replaceWithText (text.replace ("AUDIO_URL", address + "/music.wav")));
        expect (sources.isInterestedInFileDrag ({ script.getFullPathName() }));
        sources.filesDropped ({ script.getFullPathName() }, 0, 0);
        completed();
        expect (service.view().inspected.has_value());
        captureMatrix ("extension-candidate", true);
        click (sources, "Install");
        click (sources, "Enable extension");
        expect (service.view().configuration.importedSources.size() == 1 && service.view().configuration.importedSources.front().enabled);
        auto* q = named<juce::ComboBox> (sources, "Audio quality");
        expect (q && q->getNumItems() == 2);
        if (q) q->setSelectedId (2, juce::sendNotificationSync);
        auto* lyricSource = named<juce::ComboBox> (sources, "Lyrics source");
        expect (lyricSource && lyricSource->getNumItems() == 3);
        if (lyricSource)
        {
            lyricSource->setSelectedId (2, juce::sendNotificationSync);
            MusicSourceConfiguration reopened;
            expect (MusicSourceStore (root.getChildFile ("sources.xml")).load (reopened).wasOk());
            const auto& preference = reopened.preferences["performances"];
            expectEquals (preference.lyrics, juce::String (MusicSourcePreference::lrclib));
            expect (OnlineMusicCatalog::contentSource (reopened, "performances", "lyrics") == nullptr);
            expect (OnlineMusicCatalog::selected (reopened, "performances", true) != nullptr);
            lyricSource->setSelectedId (3, juce::sendNotificationSync);
            const auto& config = service.view().configuration;
            expect (OnlineMusicCatalog::contentSource (config, "performances", "lyrics") == &config.importedSources.front());
        }
        capture ("sources-extensions"); captureMatrix ("extension-installed", true);
        page (false);
        auto* query = named<juce::TextEditor> (online.toolbarComponent(), "Search terms");
        auto* results = named<SourceItemTable> (online, "Catalogue results");
        if (! query || ! results) { expect (false); return; }
        const auto openPlaylist = [&] (const char* id)
        {
            const auto* catalogue = OnlineMusicCatalog::selected (service.view().configuration, "performances", false);
            expect (catalogue != nullptr);
            if (catalogue) service.playlist (catalogue->id, "performances", id);
            completed();
        };
        query->setText ("field"); click (online, "Search");
        expect (results->rowCount() >= 1);
        results->selectRow (0);
        const auto waitForService = [&]
        {
            const auto end = juce::Time::getMillisecondCounterHiRes() + 5000;
            while ((service.view().busy || service.view().appending) && juce::Time::getMillisecondCounterHiRes() < end)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (! service.view().busy && ! service.view().appending);
        };
        waitForService();
        online.refresh();
        expect (results->getSelectedRow() == 0 && results->rowCount() == 2);
        results->selectRow (0); click (online, "Add to queue"); click (online, "Add to queue");
        const auto& queue = player.getPlaylist().getTracks();
        expect (queue.size() == 2 && queue[0].id != queue[1].id && queue[0].source.identity() == queue[1].source.identity());
        for (int w : { 1040, 1240 }) for (bool dark : { false, true })
        {
            host.setSize (w, w == 1040 ? 700 : 800);
            library.showLibrary();
            SkinLayoutState state; state.darkAppearance = dark;
            expect (layout.apply (SkinLayoutEntry::library, host.getLocalBounds(), 1, report,
                                  WorkspaceMode::listening, state, session), report.toText());
            hideTestNotification (bindings);
            dynamic_cast<juce::Button*> (bindings.find ("library.browseAlbums"))->onClick();
            library.updateNavigation (true, true);
            capture ("library-native-" + juce::String (w) + (dark ? "-dark" : "-light"));
            page (false, dark); query->grabKeyboardFocus();
            auto* provider = named<juce::ComboBox> (online.toolbarComponent(), "Catalogue provider and extension");
            const auto& search = button (online, "Search");
            const auto* forward = bindings.find ("library.forward");
            if (! provider) { expect (false, "Missing provider selector"); return; }
            expect (forward && forward->isShowing() && forward->getScreenBounds().getRight() < provider->getScreenX()
                    && provider->getRight() < query->getX());
            expect (online.toolbarComponent().getScreenBounds().getBottom() <= online.getScreenY(),
                    "The toolbar must finish above the catalogue in the shared window");
            expect (query->getBounds().contains (search.getBounds()));
            expect (query->getBounds().getCentreY() == provider->getBounds().getCentreY());
            expect (button (online, "Actions").isShowing() && ! button (online, "Music Sources").isShowing());
            expect (query->hasKeyboardFocus (false) && results->getSelectedRow() == 0);
            expect (! button (online, "Open source link").isEnabled());
            checkTitleInset (*results);
            capture ("online-" + juce::String (w) + (dark ? "-dark" : "-light"));
        }
        beginTest ("Compact catalogue actions retain the selected resource and the page that opened the menu");
        const auto menuAction = [&] (const juce::String& actionName)
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
            while (juce::Time::getMillisecondCounterHiRes() < deadline)
            {
                if (auto* menu = juce::Component::getCurrentlyModalComponent())
                    for (auto* entry : menu->getChildren())
                        if (auto* action = entry->getAccessibilityHandler(); action && action->getTitle() == actionName)
                            return juce::Component::SafePointer<juce::Component> (entry);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            }
            return juce::Component::SafePointer<juce::Component> {};
        };
        const auto invokeEntry = [] (juce::Component& entry)
        {
            auto* action = entry.getAccessibilityHandler();
            return action && action->getActions().invoke (juce::AccessibilityActionType::press);
        };
        const auto chooseAction = [&] (const juce::String& actionName)
        {
            auto entry = menuAction (actionName);
            const bool invoked = entry && invokeEntry (*entry);
            expect (invoked, actionName);
            if (! invoked) juce::PopupMenu::dismissAllActiveMenus();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
        };
        {
            const auto originalSkin = manager.activeSelection();
            expect (manager.activate ({ "com.example.directory-spacing", "1.0.0" }, false, report), report.toText());
            session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
            page (false); online.setSize (440, 248);
            const auto metrics = adapter.controlStyleFor (online, SkinRenderTarget::onlineCatalog);
            expect (metrics && metrics->padding == 24.0f && metrics->itemGap == 12.0f);
            auto& more = button (online, "Actions");
            expect (more.isShowing() && ! button (online, "Play").isShowing());
            const auto checkCompact = [&]
            {
                const auto padded = online.getLocalBounds().reduced (24);
                for (auto* child : online.getChildren())
                    if (child->isVisible()) expect (padded.contains (child->getBounds()) && ! child->getBounds().isEmpty(), child->getTitle());
                expect (results->getViewport()->getMaximumVisibleHeight() >= results->getRowHeight());
            };
            checkCompact(); capture ("minimum-catalogue-selection", &online);
            auto sizeBefore = player.getPlaylist().size();
            more.grabKeyboardFocus();
            expect (more.hasKeyboardFocus (false));
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey));
            chooseAction ("Add to queue");
            expectEquals (player.getPlaylist().size(), sizeBefore + 1);
            more.onClick();
            auto oldAction = menuAction ("Add to queue");
            expect (oldAction != nullptr, "The current selection offers Add to queue before changing page");
            const auto previousResult = service.view().page;
            if (! previousResult) return;
            service.search (previousResult->sourceId, previousResult->provider, "other");
            waitForService();
            if (oldAction) invokeEntry (*oldAction);
            juce::PopupMenu::dismissAllActiveMenus();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
            expectEquals (player.getPlaylist().size(), sizeBefore + 1, "A compact-menu result from the old page cannot enqueue its successor");
            online.refresh();
            service.navigateBack(); completed();
            openPlaylist ("restricted");
            expect (service.view().error.isNotEmpty()); checkCompact(); capture ("minimum-catalogue-error", &online);
            openPlaylist ("field");
            more.onClick(); chooseAction ("Save playlist"); completed();
            expect (service.view().error.isEmpty() && player.getLibrary().getPlaylists().size() == 1);
            if (! player.getLibrary().getPlaylists().empty())
            {
                const auto savedId = player.getLibrary().getPlaylists().front().id;
                expect (player.deleteSavedPlaylist (savedId));
            }
            expect (manager.activate (originalSkin, false, report), report.toText());
            session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
            page (false);
            query->setText ("field");
            click (online, "Search");
            waitForService();
            online.refresh();
            expect (service.view().page && service.view().page->action == "search" && results->rowCount() > 0,
                    "The search must replace the playlist before selecting a recording");
            results->selectRow (0);
            expect (results->getSelectedRow() == 0, "Select the first search result before starting playback");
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
        expect (heard, "Expected PCM after playing a catalogue result. " + player.getViewState().remotePlaybackError);
        button (online, "Actions").onClick();
        chooseAction ("Music Sources");
        expect (sources.isShowing());
        page (false);
        expect (query->getText() == "field", "Returning from Music Sources restores the search");
        expectEquals (results->getSelectedRow(), 0, "Returning from Music Sources restores the selected recording");
        openPlaylist ("field"); click (online, "Save playlist");
        expect (player.getLibrary().getPlaylists().size() == 1 && player.getLibrary().getPlaylists().front().entries.size() == 3);
        click (online, "Update playlist");
        chooseAction ("Replace tracks");
        completed();
        expect (player.getLibrary().getPlaylists().size() == 1);
        beginTest ("Playlist updates select only saved copies from the current extension");
        const auto firstId = service.view().configuration.importedSources.front().id;
        const auto original = player.getLibrary().getPlaylists().front().id;
        expect (player.renameSavedPlaylist (original, "First source"));
        auto secondScript = root.getChildFile ("second.js");
        expect (secondScript.replaceWithText (script.loadFileAsString().replace ("Field notes", "Second catalogue")));
        service.inspect (secondScript); completed();
        expect (service.acceptInspected().wasOk());
        const auto secondId = service.view().configuration.importedSources.back().id;
        expect (service.setEnabled (secondId, true).wasOk()); online.refresh();
        auto* selector = named<juce::ComboBox> (online.toolbarComponent(), "Catalogue provider and extension");
        if (! selector) { expect (false); return; }
        const auto selectProvider = [&] (const char* providerName)
        {
            for (int i = 0; i < selector->getNumItems(); ++i)
                if (selector->getItemText (i) == providerName)
                { selector->setSelectedItemIndex (i, juce::sendNotificationSync); return true; }
            return false;
        };
        expect (selectProvider ("Recordings / Second catalogue"));
        openPlaylist ("field");
        expect (service.view().page && service.view().page->sourceId == secondId);
        expect (! button (online, "Update playlist").isShowing());
        click (online, "Save playlist");
        expect (player.renameSavedPlaylist (player.getLibrary().getPlaylists().back().id, "Second A"));
        click (online, "Update playlist");
        chooseAction ("Replace tracks");
        completed();
        expect (service.view().error.isEmpty(), service.view().error);
        click (online, "Save a copy");
        expect (player.renameSavedPlaylist (player.getLibrary().getPlaylists().back().id, "Second B"));
        online.refresh();
        activateNativeTestWindow (host);
        button (online, "Update playlist").onClick();
        auto* choices = waitForMenu();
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
            chooseAction ("Replace tracks");
            completed();
            expect (service.view().error.isEmpty(), service.view().error);
        }
        openPlaylist ("restricted");
        expect (service.view().error.isNotEmpty()); capture ("online-error"); captureMatrix ("online-error", false);
        beginTest ("Search-only catalogues switch independently of an implicit LX resolver");
        expect (service.setEnabled (firstId, false).wasOk());
        expect (service.setEnabled (secondId, false).wasOk());
        expect (service.selectSources ("performances", {}).wasOk());
        const auto install = [&] (juce::String fileName, juce::String code)
        {
            auto file = root.getChildFile (fileName + ".js");
            expect (file.replaceWithText (code)); service.inspect (file); completed();
            expect (service.acceptInspected().wasOk());
            const auto id = service.view().configuration.importedSources.back().id;
            expect (service.setEnabled (id, true).wasOk());
            return id;
        };
        for (auto title : { "East", "West" })
            install (title, text.replace ("Field notes", title).replace ("'Field ' + id", juce::String ("'") + title + "'")
                .replace ("'search','details','playlist','resolve','lyrics','artwork'", "'search'"));
        install ("recording-lx", R"JS(/**
 * @name Playback only
 * @homepage https://example.test/home
 */
lx.on(lx.EVENT_NAMES.request, async () => '')
lx.send(lx.EVENT_NAMES.updateAlert, {log:'A recording source update is available.',updateUrl:'https://example.test/release'})
lx.send(lx.EVENT_NAMES.inited, {sources:{performances:{type:'music',name:'Recording',actions:['musicUrl'],qualitys:['320k']}}})
)JS");
        for (auto title : { "East", "West" })
        {
            online.refresh(); expect (selectProvider (juce::String (title) == "East" ? "Recordings / East" : "Recordings / West"));
            query->setText ("field"); click (online, "Search");
            if (const auto p = service.view().page; p && ! p->items.empty())
                expectEquals (p->items.front().track.title, juce::String (title));
            else expect (false, "The chosen catalogue returned no tracks");
            if (results->rowCount()) results->selectRow (0);
            expect (! button (online, "Play").isEnabled());
        }
        beginTest ("Source details expose the inspected revision's update notice and homepage");
        page (true); area->setSelectedId (2, juce::sendNotificationSync); completed();
        auto* installed = named<juce::ComboBox> (sources, "Installed extensions");
        expect (installed && installed->getNumItems() > 1);
        if (! installed || installed->getNumItems() < 2) return;
        installed->setSelectedItemIndex (installed->getNumItems() - 1, juce::sendNotificationAsync);
        const auto selectedExtension = installed->getText();
        I18n::setLanguage (I18n::Language::simplifiedChinese);
        expectEquals (installed->getText(), selectedExtension);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        I18n::setLanguage (I18n::Language::english);
        expectEquals (installed->getText(), selectedExtension);
        auto* updateLabel = named<juce::TextEditor> (sources, "Source update");
        expect (updateLabel && ! updateLabel->isShowing());
        click (sources, "Extension details");
        expect (updateLabel && updateLabel->isShowing() && updateLabel->getText().contains ("recording source update"));
        expect (named<juce::Button> (sources, "Homepage") && named<juce::Button> (sources, "Update link"));
        expect (openedLinks.isEmpty());
        click (sources, "Homepage"); click (sources, "Update link");
        expect (openedLinks == juce::StringArray { "https://example.test/home", "https://example.test/release" });
        capture ("sources-update", &sources); captureMatrix ("extension-assignments", true);
        const auto checkExtensionFocus = [&] (bool pending)
        {
            std::vector<juce::Component*> sequence;
            if (! pending)
                sequence = { &button (sources, "Import extension"), installed,
                             &button (sources, "Enable extension"), &button (sources, "Extension actions"),
                             &button (sources, "Extension details"), &button (sources, "Check for extension updates") };
            sequence.insert (sequence.end(), { updateLabel, &button (sources, "Homepage"), &button (sources, "Update link") });
            if (pending)
                sequence.insert (sequence.end(), { &button (sources, "Install"), &button (sources, "Cancel extension review") });
            else
                for (const auto title : { "Provider", "Catalogue source", "Playback source", "Audio quality", "Lyrics source" })
                    if (auto* field = named<juce::ComboBox> (sources, title); field && field->isShowing() && field->isEnabled())
                        sequence.push_back (field);
            sequence.front()->grabKeyboardFocus();
            for (bool forward : { true, false })
            {
                if (! forward) std::reverse (sequence.begin(), sequence.end());
                for (size_t i = 1; i < sequence.size(); ++i)
                {
                    host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey,
                        forward ? juce::ModifierKeys {} : juce::ModifierKeys (juce::ModifierKeys::shiftModifier), 0));
                    dispatchNativeFocusTestEvents (host, 8);
                    expect (sequence[i] && sequence[i]->hasKeyboardFocus (true), "Extension focus should reach "
                        + (sequence[i] ? sequence[i]->getTitle() : juce::String ("missing control")));
                }
            }
        };
        checkExtensionFocus (false);
        const auto candidateFile = root.getChildFile ("pending-extension.js");
        expect (candidateFile.replaceWithText (root.getChildFile ("recording-lx.js").loadFileAsString().replace ("Playback only", "Pending source")));
        service.inspect (candidateFile); completed();
        expect (service.view().inspected.has_value());
        checkExtensionFocus (true);
        click (sources, "Cancel extension review");
        {
            auto& actions = button (sources, "Extension actions");
            const int originalIndex = installed->getSelectedItemIndex();
            const int sourceCount = static_cast<int> (service.view().configuration.importedSources.size());
            auto* menu = openKeyboardMenu (actions);
            installed->setSelectedItemIndex (originalIndex == 0 ? 1 : 0, juce::sendNotificationSync);
            if (menu) menu->exitModalState (3);
            dispatchNativeFocusTestEvents (host, 100);
            expect (! juce::Component::getCurrentlyModalComponent()
                && static_cast<int> (service.view().configuration.importedSources.size()) == sourceCount,
                "An extension menu cannot open a removal confirmation for a new selection");
            installed->setSelectedItemIndex (originalIndex, juce::sendNotificationSync);
        }
        area->setSelectedId (3, juce::sendNotificationSync); completed();
        expect (service.view().cacheUsage && service.view().cacheUsage->limit > 0);
        auto* budget = named<juce::ComboBox> (sources, "Audio cache budget");
        expect (budget != nullptr);
        if (budget)
        {
            budget->setSelectedItemIndex (0, juce::sendNotificationSync); completed();
            expect (service.view().cacheUsage && service.view().cacheUsage->limit == 256LL * 1024 * 1024);
            capture ("sources-cache-budget", &sources); captureMatrix ("cache-budget", true);
        }
        click (sources, "Clear unused audio");
        expect (service.view().error.isEmpty(), service.view().error);
        expect (service.setEnabled (firstId, true).wasOk());
        beginTest ("Library refresh updates saved entries quietly and reports an unavailable source through its menu");
        const auto originalEntries = player.getLibrary().getPlaylist (original)->entries;
        expect (! originalEntries.empty());
        if (originalEntries.empty()) return;
        expect (player.removeCollectionEntries ("playlist:" + original, { originalEntries.front().id }));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylist (original)->entries.size()), 2);
        library.selectCollection ("playlist:" + original);
        expect (layout.apply (SkinLayoutEntry::collection, host.getLocalBounds(), 1, report, WorkspaceMode::listening, {}, session), report.toText());
        juce::String notice;
        bool error = false;
        int statusMessages = 0;
        library.onStatus = [&] (auto message, bool failed) { notice = message; error = failed; ++statusMessages; };
        const auto refreshFromMenu = [&] (const char* choice = "Replace tracks")
        {
            auto* anchor = bindings.find ("library.actions");
            auto* menu = openKeyboardMenu (*anchor);
            if (! menu) return;
            chooseAction ("Refresh from catalogue");
            chooseAction (choice);
            waitForService();
        };
        refreshFromMenu ("Cancel");
        expect (player.getLibrary().getPlaylist (original)->entries.size() == 2 && player.canUndoCollectionEdit ("playlist:" + original));
        refreshFromMenu();
        expect (! error && notice.isEmpty() && statusMessages == 0 && service.view().error.isEmpty()
                && player.getLibrary().getPlaylist (original)->entries.size() == 3, notice);
        expect (service.setEnabled (firstId, false).wasOk());
        refreshFromMenu();
        expect (error && statusMessages == 1 && notice == service.view().error && notice.containsIgnoreCase ("original"), notice);

        beginTest ("A 0.12 Effects layout retains its six-state contract after visiting every Settings page");
        const auto legacy = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/LegacySettingsDomain");
        const auto modern = root.getChildFile ("new-domain");
        expect (legacy.copyDirectoryTo (modern));
        auto manifestFile = modern.getChildFile ("manifest.json");
        auto manifest = juce::JSON::parse (manifestFile);
        manifest.getDynamicObject()->setProperty ("minAppVersion", "0.13.0");
        expect (manifestFile.replaceWithText (juce::JSON::toString (manifest)));
        expect (manager.importSkin (modern).hasCode ("LAYOUT011"), "The current Settings contract checks every section's reachability");
        const auto imported = manager.importSkin (legacy);
        expect (! imported.hasErrors(), imported.toText());
        expect (manager.activate ({ "com.example.compat-check", "1.1.0" }, false, report), report.toText());
        session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        for (size_t i = 0; i < settingsSectionNames.size(); ++i)
        {
            SkinLayoutState legacyState;
            legacyState.settingsSection = static_cast<SettingsSection> (i);
            page (true, false, legacyState.settingsSection);
            if (legacyState.settingsSection == SettingsSection::sources) expect (sources.isShowing());
            const auto& effects = session->compiledSkin()->layouts.at (SkinLayoutEntry::effects);
            const auto expectedSection = i < 6 ? legacyState.settingsSection : SettingsSection::audio;
            expect (effects.projectState (legacyState).settingsSection == expectedSection,
                    "Legacy Effects state after " + juce::String (settingsSectionNames[i].data()));
            expect (layout.apply (SkinLayoutEntry::effects, host.getLocalBounds(), 1, report, WorkspaceMode::listening,
                                  legacyState, session), report.toText());
            expect (bindings.find ("effects.chain")->isShowing() && ! bindings.find ("effects.chain")->getBounds().isEmpty(),
                    "Effects chain after " + juce::String (settingsSectionNames[i].data()));
        }
        expect (! session->runtimeReport().hasErrors(), session->runtimeReport().toText());
        beginTest ("Native task buttons transfer keyboard focus at scan boundaries in staged and continuous skins");
        const auto waitFor = [&] (const auto& condition)
        {
            const auto until = juce::Time::getMillisecondCounterHiRes() + 4000;
            while (! condition() && juce::Time::getMillisecondCounterHiRes() < until)
                if (! dispatchNativeFocusTestEvents (host, 5)) return false;
            return condition();
        };
        const auto key = [&] (int code)
        {
            host.getPeer()->handleKeyPress (juce::KeyPress (code));
            expect (dispatchNativeFocusTestEvents (host, 1), "Task input retains its foreground native peer");
        };
        const auto tabTo = [&] (juce::Component& control)
        {
            activateNativeTestWindow (host);
            auto* previous = layout.createKeyboardFocusTraverser()->getPreviousComponent (&control);
            expect (previous != nullptr, "Previous focus target for " + control.getTitle());
            if (! previous) return false;
            layout.revealComponent (*previous);
            previous->grabKeyboardFocus();
            expect (dispatchNativeFocusTestEvents (host, 5) && previous->hasKeyboardFocus (true), "Focus before " + control.getTitle());
            key (juce::KeyPress::tabKey);
            const auto reached = waitFor ([&] { return control.hasKeyboardFocus (true); });
            expect (reached, "Keyboard traversal reaches " + control.getTitle());
            return reached;
        };
        SettingsSection focusSection = SettingsSection::plugins;
        for (auto* task : { &plugins.taskButtons, &folders.taskButtons, &loudness.taskButtons })
            task->onPhaseChanged = [&] { page (true, false, focusSection); };
        const auto importedContinuous = manager.importSkin (juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/skins/continuous-settings"));
        expect (! importedContinuous.hasErrors(), importedContinuous.toText());
        for (const auto& skin : { SkinSelection { "builtin.default", "1.1.0" }, SkinSelection { "com.example.continuous-settings", "1.0.0" } })
        {
            expect (manager.activate (skin, false, report), report.toText());
            session = manager.activeSession();
            session->animations().setReduceMotionEnabled (true);
            page (true, false, focusSection); plugins.refreshScanState();
            auto& start = plugins.scanAllControl();
            auto& cancel = plugins.cancelControl();
            if (! tabTo (start)) continue;
            key (juce::KeyPress::returnKey);
            expect (waitFor ([&] { return player.getPluginScanStatus().currentItem.isNotEmpty(); }));
            plugins.refreshScanState();
            expect (waitFor ([&] { return cancel.isShowing() && cancel.hasKeyboardFocus (false); }), skin.id + " scan hands focus to Cancel");
            if (cancel.hasKeyboardFocus (false)) key (juce::KeyPress::returnKey);
            else player.cancelPluginScan();
            expect (waitFor ([&] { return ! player.getPluginScanStatus().scanning; }));
            plugins.refreshScanState();
            expect (waitFor ([&] { return start.isShowing() && start.hasKeyboardFocus (false); }), skin.id + " cancellation returns focus to Scan");
        }
        expect (manager.activate ({ "builtin.default", "1.1.0" }, false, report), report.toText());
        session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        focusSection = SettingsSection::sources;
        area->setSelectedId (4, juce::sendNotificationSync);
        page (true, false, focusSection);
        const auto music = root.getChildFile ("scan-folder");
        expect (music.createDirectory().wasOk());
        std::vector<MusicDirectory> watched { { "recordings", music, true } };
        folders.refresh (watched);
        auto* folderStart = bindings.find ("settings.music.scan");
        auto* folderCancel = bindings.find ("settings.music.cancel");
        bool finished = false;
        folders.onScan = [&]
        {
            expect (directoryScan.start (watched, {}, {}, [&] (MusicDirectoryScanResult result)
            {
                folders.setScanState (false, {});
                expect (! result.cancelled && folderStart->hasKeyboardFocus (false), "Folder scan completion returns focus to Scan now");
                finished = true;
            }));
            folders.setScanState (true, {});
            expect (folderCancel->hasKeyboardFocus (false), "Folder scan hands focus to Cancel");
        };
        if (tabTo (*folderStart)) key (juce::KeyPress::returnKey);
        expect (waitFor ([&] { return finished; }));

        focusSection = SettingsSection::loudness;
        const auto localTrack = music.getChildFile ("recording.wav");
        expect (localTrack.replaceWithData (dav.wav.getData(), dav.wav.getDataSize()));
        player.addFiles ({ localTrack });
        page (true, false, focusSection); loudness.refresh();
        if (tabTo (*bindings.find ("settings.loudness.analyze"))) key (juce::KeyPress::returnKey);
        auto* stopAnalysis = bindings.find ("settings.loudness.cancel");
        expect (waitFor ([&] { return player.getLoudnessScanStatus().running && stopAnalysis->hasKeyboardFocus (false); }),
                "A library analysis hands focus to Cancel");
        auto* other = bindings.find ("settings.section.sources");
        tabTo (*other);
        expect (waitFor ([&]
        {
            player.synchronizePlayback (false);
            return ! player.getLoudnessScanStatus().running;
        }));
        loudness.refresh();
        expect (other->hasKeyboardFocus (false), "Finishing analysis preserves a keyboard user's new focus");
        layout.clear(); host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
class MusicSourceCacheSettingsTests final : public juce::UnitTest
{
public:
    MusicSourceCacheSettingsTests() : UnitTest ("Music source cache settings", "ui") {}
    void runTest() override
    {
        beginTest ("Cache controls persist policy and budget independently of catalogue navigation");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        juce::ScopeGuard cleanup { [&] { root.deleteRecursively(); } };
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        WavServer server (4096);
        MusicSourceConfiguration config;
        config.webDavConnections.push_back ({ "fixture", "Fixture",
            server.resource().url.toString (true).upToLastOccurrenceOf ("/", false, false) });
        expect (store.save (config).wasOk());
        PagePlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("art"), root.getChildFile ("audio"), store);
        auto& service = player.musicSources();
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        juce::Component host;
        host.setLookAndFeel (&adapter);
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel panel (service, adapter, folders);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "musicSources.listening");
        host.addAndMakeVisible (panel);
        host.setSize (1040, 700); panel.setBounds (0, 0, 660, 440);
        juce::ScopeGuard detach { [&] { host.setLookAndFeel (nullptr); } };
        const auto settle = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 4000.0;
            while (service.view().busy && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            panel.refresh();
            expect (! service.view().busy && service.view().error.isEmpty(), service.view().error);
        };
        auto* area = named<juce::ComboBox> (panel, "Music Sources");
        auto* mode = named<juce::ComboBox> (panel, "Current track caching");
        auto* count = named<juce::ComboBox> (panel, "Upcoming tracks");
        auto* budget = named<juce::ComboBox> (panel, "Audio cache budget");
        auto* clear = named<juce::TextButton> (panel, "Clear unused audio");
        auto* covers = named<juce::ComboBox> (panel, "Online cover limit");
        auto* clean = named<juce::TextButton> (panel, "Clean unused covers");
        auto* online = named<juce::TextButton> (panel, "Clear cover cache");
        expect (area && mode && count && budget && clear && covers && clean && online);
        if (! area || ! mode || ! count || ! budget || ! clear || ! covers || ! clean || ! online) return;
        ArtworkStore artwork (root.getChildFile ("art"));
        juce::Image image (juce::Image::RGB, 8, 8, true);
        juce::MemoryOutputStream encoded;
        expect (juce::PNGImageFormat().writeImageToStream (image, encoded));
        juce::String error;
        const auto key = artwork.store ("source-" + juce::Uuid().toString() + juce::Uuid().toString(), encoded.getMemoryBlock(), error);
        expect (artwork.isValid (key), error);
        area->setSelectedId (3, juce::sendNotificationSync); settle();
        const auto readDeadline = juce::Time::getMillisecondCounterHiRes() + 4000.0;
        while (! covers->isEnabled() && juce::Time::getMillisecondCounterHiRes() < readDeadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expect (covers->isEnabled() && clean->isEnabled() && online->isEnabled());
        expectEquals (mode->getSelectedId(), 2);
        expectEquals (count->getSelectedId(), 3);
        if (auto* usage = named<juce::Label> (panel, "Cover storage"))
        {
            const auto original = usage->getText();
            const auto revision = service.view().revision;
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            expect (usage->getText().contains (juce::String::fromUTF8 ("张封面")));
            expect (mode->getSelectedId() == 2 && count->getSelectedId() == 3);
            I18n::setLanguage (I18n::Language::english);
            expectEquals (usage->getText(), original);
            expect (service.view().revision == revision && ! service.view().busy);
        }
        else expect (false, "The cover usage summary is available");
        const auto folder = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_CACHE_CAPTURES", {});
        for (const bool dark : { false, true })
        {
            panel.getProperties().set (JuceSkinAdapter::styleProperty, dark ? "musicSources.studio" : "musicSources.listening");
            for (const auto size : { juce::Point<int> { 340, 440 }, juce::Point<int> { 660, 440 }, juce::Point<int> { 860, 540 } })
            {
                panel.setSize (size.x, size.y);
                expect (mode->isVisible() && count->isVisible() && budget->isVisible());
                expect (! mode->getBounds().isEmpty() && ! count->getBounds().isEmpty());
                expect (! mode->getBounds().intersects (count->getBounds()));
                expect (covers->isVisible() && ! covers->getBounds().intersects (budget->getBounds()));
                expect (clean->isVisible() && online->isVisible() && ! clean->getBounds().intersects (online->getBounds()));
                expect (mode->getExplicitFocusOrder() < count->getExplicitFocusOrder()
                    && count->getExplicitFocusOrder() < budget->getExplicitFocusOrder());
                expect (clear->getY() >= budget->getBottom() && clean->getY() >= covers->getBottom());
                if (size.x >= 660)
                {
                    expectEquals (clear->getY(), clean->getY());
                    expectEquals (clear->getX(), budget->getX());
                    expectEquals (clean->getX(), covers->getX());
                }
                else expect (covers->getY() >= clear->getBottom());
                if (folder.isNotEmpty())
                {
                    const juce::File output (folder);
                    expect (output.createDirectory().wasOk());
                    juce::Image shot (juce::Image::RGB, size.x, size.y, true);
                    juce::Graphics graphics (shot);
                    if (auto* colour = session->compiledSkin()->tokens.find<juce::Colour> (
                            dark ? "colors.studio.background" : "colors.listening.background"))
                        graphics.fillAll (*colour);
                    graphics.drawImageAt (panel.createComponentSnapshot (panel.getLocalBounds()), 0, 0);
                    auto file = output.getChildFile (juce::String (size.x) + (dark ? "-dark.png" : "-light.png")).createOutputStream();
                    expect (file && file->setPosition (0) && file->truncate().wasOk() && juce::PNGImageFormat().writeImageToStream (shot, *file));
                }
            }
        }
        covers->setSelectedId (128, juce::sendNotificationSync);
        mode->setSelectedId (1, juce::sendNotificationAsync);
        count->setSelectedId (6, juce::sendNotificationAsync);
        I18n::setLanguage (I18n::Language::simplifiedChinese);
        expectEquals (count->getSelectedId(), 6);
        expectEquals (mode->getSelectedId(), 1);
        expect (service.view().configuration.cacheCurrentTrack && service.view().configuration.preloadTracks == 2);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        I18n::setLanguage (I18n::Language::english);
        budget->setSelectedId (512, juce::sendNotificationSync); settle();
        MusicSourceConfiguration saved;
        expect (store.load (saved).wasOk());
        expect (! saved.cacheCurrentTrack && saved.preloadTracks == 5);
        expectEquals (saved.audioCacheBudget, juce::int64 (512) * 1024 * 1024);
        expectEquals (saved.artworkCacheBudget, juce::int64 (128) * 1024 * 1024);
        clear->triggerClick(); juce::MessageManager::getInstance()->runDispatchLoopUntil (30); settle();
        expect (service.view().cacheUsage && service.view().cacheUsage->used == 0);
        expect (artwork.isValid (key));
        online->onClick();
        expect (! online->isEnabled() && ! covers->isEnabled());
        const auto clearDeadline = juce::Time::getMillisecondCounterHiRes() + 4000.0;
        while (! covers->isEnabled() && juce::Time::getMillisecondCounterHiRes() < clearDeadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expect (covers->isEnabled() && ! artwork.resolve (key).exists());
        count->setSelectedId (1, juce::sendNotificationSync); settle();
        expect (store.load (saved).wasOk());
        expectEquals (saved.preloadTracks, 0);

        beginTest ("Offline storage stays visible while cache maintenance updates its feedback");
        TrackMetadataResult metadata;
        metadata.ok = true;
        metadata.track.title = "Recording";
        metadata.track.source.kind = TrackSource::Kind::webdav;
        metadata.track.source.connectionId = "fixture";
        metadata.track.source.path = "music.wav";
        player.addPreparedTracks ({ metadata });
        const auto* imported = player.getLibrary().findTrackBySource (metadata.track.source);
        expect (imported != nullptr);
        if (! imported) return;
        auto recording = *imported;
        recording.libraryId = imported->id;
        PlayerMusicSources::OfflineMessage completionNotice;
        service.saveOffline ({ recording }, [&] (auto describe, bool failed)
        {
            expect (! failed);
            completionNotice = std::move (describe);
        });
        const auto settleOffline = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 4000.0;
            while ((service.view().offlineBusy || ! completionNotice) && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            panel.refresh();
            expect (! service.view().offlineBusy, service.view().offlineStatus);
        };
        settleOffline();
        expect (bool (completionNotice));
        auto* downloads = named<SourceItemTable> (panel, "WebDAV downloads and offline recordings");
        auto* playOffline = named<juce::TextButton> (panel, "Play offline");
        auto* removeOffline = named<juce::TextButton> (panel, "Remove offline copy");
        auto* feedback = named<juce::Label> (panel, "Source task status");
        expect (downloads && playOffline && removeOffline && feedback);
        if (! downloads || ! playOffline || ! removeOffline || ! feedback) return;
        expect (downloads->isVisible() && downloads->getTableListBoxModel()->getNumRows() == 1);
        downloads->selectRow (0);
        expect (playOffline->isEnabled() && removeOffline->isEnabled());
        const auto completed = feedback->getText();
        expect (completed.isNotEmpty() && completed.contains (service.view().offlineStatus));

        beginTest ("A finished WebDAV batch follows the display language without restarting work or moving selection");
        const auto expectOfflineStatus = [&] (const juce::String& expected)
        {
            expectEquals (service.view().offlineStatus, expected);
            expect (feedback->getText().startsWith (expected), feedback->getText());
            expectEquals (feedback->getTooltip(), feedback->getText());
        };
        {
            const auto originalLanguage = I18n::currentLanguage();
            juce::ScopeGuard restoreLanguage { [originalLanguage] { I18n::setLanguage (originalLanguage); } };
            const auto revision = service.view().revision;
            const auto requests = server.requests.load();
            for (const auto& option : I18n::languageOptions)
            {
                if (option.id == I18n::Language::system) continue;
                I18n::setLanguage (option.id);
                expectOfflineStatus (I18n::format ("library.offlineProgress", {{ "saved", "1" }, { "total", "1" }}));
                if (completionNotice) expectEquals (completionNotice(), service.view().offlineStatus);
                expect (downloads->getSelectedRow() == 0 && playOffline->isEnabled() && removeOffline->isEnabled());
                expect (service.view().revision == revision && ! service.view().offlineBusy);
            }
            expectEquals (server.requests.load(), requests);
        }

        clear->onClick();
        panel.refresh();
        expect (service.view().busy && service.view().offlineStatus.isEmpty());
        expect (feedback->getText().isNotEmpty() && feedback->getText() != completed);
        settle();
        I18n::setLanguage (I18n::Language::french);
        expect (service.view().offlineStatus.isEmpty());
        expect (! feedback->getText().contains (I18n::format ("library.offlineProgress", {{ "saved", "1" }, { "total", "1" }})));
        I18n::setLanguage (I18n::Language::english);
        expect (downloads->isVisible() && downloads->getTableListBoxModel()->getNumRows() == 1);

        beginTest ("The directory keeps its rows until a queued switch to offline recordings takes effect");
        panel.setSize (380, 620);
        area->setSelectedId (1, juce::sendNotificationSync);
        auto* connections = named<juce::ComboBox> (panel, "Saved WebDAV connection");
        auto* browse = named<juce::TextButton> (panel, "Browse");
        expect (connections && browse);
        if (! connections || ! browse) return;
        connections->setSelectedItemIndex (1, juce::sendNotificationSync);
        server.davListings = true;
        server.davFiles = 50;
        browse->onClick();
        settle();
        expect (area->isVisible() && downloads->isVisible() && downloads->rowCount() == 51);
        auto* viewport = downloads->getViewport();
        const int tail = downloads->getNumRowsOnScreen() + 3;
        viewport->setViewPosition (0, (tail - 2) * downloads->getRowHeight());
        juce::Component::SafePointer<juce::Component> row (downloads->getComponentForRowNumber (tail));
        expect (row != nullptr);
        area->setSelectedId (3, juce::sendNotificationAsync);
        downloads->selectRow (tail, true);
        expect (row && downloads->getComponentForRowNumber (tail) == row.getComponent());
        expectEquals (downloads->rowCount(), 51);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        settle();
        expect (downloads->rowCount() == 1 && downloads->getNumSelectedRows() == 0);
        downloads->selectRow (0);

        removeOffline->onClick();
        panel.refresh();
        expect (! playOffline->isEnabled());
        settleOffline();
        expectEquals (downloads->getTableListBoxModel()->getNumRows(), 0);
        expect (player.getLibrary().findTrackBySource (metadata.track.source) != nullptr);

        beginTest ("WebDAV progress, cancellations and the first failure are relabelled independently");
        const auto originalLanguage = I18n::currentLanguage();
        juce::ScopeGuard restoreLanguage { [originalLanguage] { I18n::setLanguage (originalLanguage); } };
        I18n::setLanguage (I18n::Language::french);
        expectOfflineStatus (I18n::tr ("library.offlineCopyRemovedMessage"));
        for (int cancelled : { 1, 2 })
        {
            I18n::setLanguage (I18n::Language::english);
            auto changed = recording;
            changed.source.etag = "\"v2\""; // The fixture returns v1, so the first recording will fail validation.
            changed.title = "Recording {count}";
            std::vector<TrackItem> batch { changed };
            for (int i = 0; i < cancelled; ++i)
            {
                auto waiting = recording;
                waiting.libraryId = "waiting-" + juce::String (i);
                waiting.source.path = waiting.libraryId + ".wav";
                batch.push_back (waiting);
            }
            service.saveOffline (batch);
            // Cancel only queued items, before dispatching the active download's completion.
            const auto queued = service.view().offlineDownloads;
            expect (queued.size() == batch.size());
            if (queued.size() != batch.size()) return;
            for (size_t i = 1; i < queued.size(); ++i) service.cancelOffline (queued[i].key);
            I18n::setLanguage (I18n::Language::french);
            expect (service.view().offlineStatus.startsWith (I18n::tr ("library.downloadingPrefix")));
            expect (service.view().offlineStatus.endsWith (changed.title));
            expect (feedback->getText().startsWith (service.view().offlineStatus));
            settleOffline();
            for (const auto language : { I18n::Language::french, I18n::Language::english, I18n::Language::spanish })
            {
                I18n::setLanguage (language);
                const auto summary = I18n::format ("library.offlineProgress", {{ "saved", "0" }, { "total", juce::String (cancelled + 1) }});
                const auto stopped = I18n::format (cancelled == 1 ? "library.downloadCancelledOne" : "library.downloadsCancelled",
                                                   {{ "count", juce::String (cancelled) }});
                expectOfflineStatus (summary + " " + stopped + " " + I18n::tr ("status.diag.remoteDavChanged"));
            }
        }

        beginTest ("Only disconnected WebDAV rows translate their placeholder names and tooltips");
        I18n::setLanguage (I18n::Language::english);
        auto namedRecording = recording;
        namedRecording.title = I18n::tr ("library.savedWebDAVRecording");
        service.saveOffline ({ namedRecording });
        settleOffline();
        const auto savedKey = service.savedOfflineKey (namedRecording);
        const auto savedRow = static_cast<int> (service.view().offlineDownloads.size());
        expect (savedKey.isNotEmpty() && savedRow > 0 && downloads->rowCount() == savedRow + 1);
        if (savedKey.isEmpty() || savedRow == 0 || downloads->rowCount() != savedRow + 1) return;
        downloads->selectRow (savedRow);
        I18n::setLanguage (I18n::Language::french);
        expectEquals (downloads->row (savedRow).title, namedRecording.title);
        expectEquals (downloads->row (savedRow).location, juce::String ("Fixture"));
        I18n::setLanguage (I18n::Language::english);
        expect (service.removeConnection ("fixture").wasOk());
        settle();
        const auto revision = service.view().revision;
        for (const auto language : { I18n::Language::french, I18n::Language::spanish, I18n::Language::english })
        {
            I18n::setLanguage (language);
            const auto& view = service.view();
            expect (view.revision == revision && ! view.offlineBusy);
            expect (feedback->getText().contains (I18n::tr ("library.webdavConnectionRemovedMessage")));
            expect (downloads->getSelectedRow() == savedRow && ! playOffline->isEnabled() && removeOffline->isEnabled());
            expect (view.offlineRecordings.size() == 1 && ! view.offlineDownloads.empty() && downloads->rowCount() == savedRow + 1);
            if (view.offlineRecordings.empty() || view.offlineDownloads.empty() || downloads->rowCount() != savedRow + 1) return;
            expectEquals (view.offlineRecordings.front().key, savedKey);
            const auto unavailable = I18n::tr ("library.connectionUnavailable");
            const auto checkRow = [&] (int index, const OfflineRecording& item, const juce::String& title)
            {
                expectEquals (item.title, title);
                expectEquals (item.connection, unavailable);
                const auto displayed = downloads->row (index);
                expectEquals (displayed.title, title);
                expectEquals (displayed.location, unavailable);
                expect (displayed.tooltip.startsWith (title + "\n" + unavailable + "\n"));
            };
            checkRow (savedRow, view.offlineRecordings.front(), I18n::tr ("library.savedWebDAVRecording"));
            checkRow (0, view.offlineDownloads.front(), I18n::tr ("library.webdavDownload"));
        }
    }
};
static MusicSourceCacheSettingsTests musicSourceCacheSettingsTests;
static MusicSourcePageTests musicSourcePageTests;
}

class BilingualMusicSourcesTests final : public juce::UnitTest
{
public:
    BilingualMusicSourcesTests() : UnitTest ("Bilingual music sources and library", "ui") {}

    void runTest() override
    {
        beginTest ("Existing controls change language in place and retain their selections and input");
        const auto initial = I18n::currentLanguage();
        juce::ScopeGuard restoreLanguage { [initial] { I18n::setLanguage (initial); } };
        I18n::setLanguage (I18n::Language::english);
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        juce::ScopeGuard cleanup { [root] { root.deleteRecursively(); } };
        expect (root.createDirectory().wasOk());
        auto backend = std::make_unique<LibraryAudioBackend>();
        const auto* audio = backend.get();
        PagePlayer player (std::move (backend), {}, root.getChildFile ("art"), root.getChildFile ("audio"),
                           MusicSourceStore (root.getChildFile ("sources.xml")));
        const auto saved = player.createSavedPlaylist ("Daily Mix");
        expect (saved.isNotEmpty());
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        const auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);

        // No desktop peer, network service, imported script or audio device is needed.
        juce::Component host;
        host.setLookAndFeel (&adapter);
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel panel (player.musicSources(), adapter, folders);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "musicSources.listening");
        host.addAndMakeVisible (panel);
        panel.setSize (660, 440);
        juce::ScopeGuard detach { [&] { host.setLookAndFeel (nullptr); } };
        auto* areas = named<juce::ComboBox> (panel, "Music Sources");
        auto* inspect = named<juce::TextButton> (panel, "Import extension");
        auto* playback = named<juce::ComboBox> (panel, "Playback source");
        auto* draft = named<juce::TextEditor> (panel, "Name");
        expect (areas && inspect && playback && draft);
        if (! areas || ! inspect || ! playback || ! draft) return;

        areas->setSelectedId (1, juce::sendNotificationSync);
        draft->setText ("Music Sources", false);
        const auto setups = audio->setupChanges;
        const auto attachments = audio->callbackAttachments;
        I18n::setLanguage (I18n::Language::simplifiedChinese);
        expectEquals (draft->getText(), juce::String ("Music Sources"));
        expectEquals (areas->getSelectedId(), 1);
        areas->setSelectedId (2, juce::sendNotificationSync);
        expectEquals (areas->getText(), juce::String::fromUTF8 ("扩展管理"));
        expectEquals (inspect->getButtonText(), juce::String::fromUTF8 ("导入扩展"));
        expectEquals (playback->getTitle(), juce::String::fromUTF8 ("播放音源"));
        expectEquals (playback->getTextWhenNothingSelected(), juce::String::fromUTF8 ("暂无播放扩展"));
        expectEquals (libraryCollectionSummary (player.getLibrary(), player.getPlaylist(), "daily").name,
                      juce::String::fromUTF8 ("每日歌单"));
        expectEquals (libraryCollectionSummary (player.getLibrary(), player.getPlaylist(), "playlist:" + saved).name,
                      juce::String ("Daily Mix"));

        I18n::setLanguage (I18n::Language::english);
        expectEquals (areas->getSelectedId(), 2);
        expectEquals (areas->getText(), juce::String ("Extensions"));
        expectEquals (inspect->getButtonText(), juce::String ("Import extension"));
        expectEquals (playback->getTitle(), juce::String ("Playback source"));
        expectEquals (playback->getTextWhenNothingSelected(), juce::String ("No playback extension"));
        expectEquals (draft->getText(), juce::String ("Music Sources"));

        beginTest ("A custom category matching a translated heading keeps its own identity, selection and query");
        OnlineMusicPanel online (player, adapter);
        auto directory = std::make_shared<CatalogCollectionPage>();
        const auto suppliedCategory = juce::String::fromUTF8 ("榜单");
        directory->items = { { "chart", "Weekly", "chart", {}, {}, {} },
                             { "mw.account.liked", "Daily Mix", "playlist", {}, {}, suppliedCategory } };
        online.displayedCollections = directory;
        online.updateCollectionChoices (false, 3);
        online.updateCollectionRows();
        online.selectCollectionRow ("mw.account.liked");
        online.query.setText ("type:unknown Daily Mix", false);
        online.search.onClick();
        const auto playlistId = "playlist:" + saved;
        player.setLibraryBrowseState (playlistId, "artist:Daily Mix");
        MusicLibraryPanel library (player, adapter);
        const auto selection = library.collectionsControl().getSelectedId();
        expect (selection > 0);
        const auto revision = player.getStateRevision();
        const auto sourceRevision = player.musicSources().view().revision;
        SmartPlaylistRules rules;
        rules.rules.emplace_back();
        for (const auto& option : I18n::languageOptions)
        {
            if (option.id == I18n::Language::system) continue;
            I18n::setLanguage (option.id);
            expectEquals (areas->getText(), I18n::tr ("library.extensions"));
            expectEquals (inspect->getButtonText(), I18n::tr ("library.importExtension"));
            expectEquals (playback->getTitle(), I18n::tr ("library.playbackSource"));
            expectEquals (playback->getTextWhenNothingSelected(), I18n::tr ("library.noPlaybackExtension"));
            expectEquals (draft->getText(), juce::String ("Music Sources"));
            expectEquals (libraryCollectionSummary (player.getLibrary(), player.getPlaylist(), "daily").name,
                          I18n::tr ("library.dailyMix"));
            expectEquals (online.collectionKind.getNumItems(), 3);
            expectEquals (online.collectionKind.getSelectedId(), 3);
            expectEquals (online.collectionKind.getText(), suppliedCategory);
            expect (online.collectionKind.getItemText (1) != suppliedCategory);
            expectEquals (online.collectionList.getNumRowsInTree(), 1);
            const auto* item = online.collectionList.getSelectedItem (0);
            expect (item != nullptr && online.collectionList.getItemOnRow (0) == item);
            if (auto* row = online.collectionList.getItemOnRow (0))
                expectEquals (row->getAccessibilityName(), juce::String ("Daily Mix"));
            expectEquals (online.query.getText(), juce::String ("type:unknown Daily Mix"));
            expectEquals (online.status.getText(), I18n::tr ("library.searchTypeError"));
            expectEquals (library.collectionsControl().getSelectedId(), selection);
            expectEquals (library.collectionsControl().getText(), juce::String ("Daily Mix"));
            expectEquals (player.getLibraryCollectionId(), playlistId);
            expectEquals (player.getLibrarySearchQuery(), juce::String ("artist:Daily Mix"));
            expect (player.getStateRevision() == revision && player.musicSources().view().revision == sourceRevision);
            expectEquals (validateSmartPlaylistRules (rules).getErrorMessage(), I18n::tr ("library.ruleTextRequired"));

            const auto all = I18n::tr ("library.allCollections");
            const auto mine = I18n::tr ("library.myPlaylists");
            const auto qualified = I18n::format ("library.sourceCategory", {{ "category", all }});
            auto collisions = std::make_shared<CatalogCollectionPage>();
            collisions->items = { { "a", "Group A", "playlist", {}, {}, all },
                                  { "b", "Group B", "playlist", {}, {}, mine },
                                  { "c", "Group C", "playlist", {}, {}, qualified } };
            online.displayedCollections = collisions;
            online.updateCollectionChoices (true, 2);
            expectEquals (online.collectionKind.getSelectedId(), 2);
            expect (online.collectionKind.getText().startsWith (qualified) && online.collectionKind.getText() != qualified);
            expectEquals (online.collectionKind.getItemText (3), I18n::format ("library.sourceCategory", {{ "category", mine }}));
            expectEquals (online.collectionKind.getItemText (4), qualified);
            online.updateCollectionRows();
            expectEquals (online.collectionList.getNumRowsInTree(), 1);
            if (auto* row = online.collectionList.getItemOnRow (0))
                expectEquals (row->getAccessibilityName(), juce::String ("Group A"));
            online.updateCollectionChoices (false, 3);
            expectEquals (online.collectionKind.getText(), mine);
            online.displayedCollections = directory;
            online.updateCollectionChoices (false, 3);
            online.updateCollectionRows();
        }
        expectEquals (audio->setupChanges, setups);
        expectEquals (audio->callbackAttachments, attachments);

        beginTest ("Extension link validation and third-party inspection errors update or preserve text across language switches");
        {
            I18n::setLanguage (I18n::Language::english);
            PagePlayer runtimePlayer (std::make_unique<LibraryAudioBackend>(), {},
                                      root.getChildFile ("runtime-art"), root.getChildFile ("runtime-audio"),
                                      MusicSourceStore (root.getChildFile ("runtime-sources.xml")),
                                      MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
            MusicDirectoriesPanel runtimeFolders (adapter);
            MusicSourcesPanel runtimePanel (runtimePlayer.musicSources(), adapter, runtimeFolders);
            runtimePanel.getProperties().set (JuceSkinAdapter::styleProperty, "musicSources.listening");
            host.addAndMakeVisible (runtimePanel);
            runtimePanel.setSize (660, 440);

            const auto waitIdle = [&]
            {
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
                while (runtimePlayer.musicSources().view().busy && juce::Time::getMillisecondCounterHiRes() < deadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                expect (! runtimePlayer.musicSources().view().busy);
                runtimePanel.refresh();
            };

            runtimePanel.area.setSelectedId (MusicSourcesPanel::extensions, juce::sendNotificationSync);
            runtimePanel.inspect.onClick();
            runtimePanel.scriptUrl.setText ("bad-link", true);
            runtimePanel.inspectLink.onClick();
            waitIdle();
            expectEquals (runtimePanel.scriptUrl.getText(), juce::String ("bad-link"));
            expectEquals (runtimePanel.status.getText(), I18n::tr ("library.enterDirectScript"));

            for (const auto& option : I18n::languageOptions)
            {
                if (option.id == I18n::Language::system) continue;
                I18n::setLanguage (option.id);
                expectEquals (runtimePanel.scriptUrl.getText(), juce::String ("bad-link"), option.code);
                expectEquals (runtimePanel.status.getText(), I18n::tr ("library.enterDirectScript"), option.code);
            }

            I18n::setLanguage (I18n::Language::english);
            runtimePlayer.musicSources().inspectUrl ("https://example.test/broken.js",
                [] (const SourceHttpRequest&, const std::atomic_bool&)
                {
                    SourceHttpResponse response;
                    response.status = 503;
                    return response;
                });
            waitIdle();
            expectEquals (runtimePanel.scriptUrl.getText(), juce::String ("bad-link"));
            expectEquals (runtimePanel.status.getText(), I18n::tr ("library.scriptHttp") + "503).");
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            expectEquals (runtimePanel.scriptUrl.getText(), juce::String ("bad-link"));
            expectEquals (runtimePanel.status.getText(), I18n::tr ("library.scriptHttp") + "503).");

            I18n::setLanguage (I18n::Language::english);
            const juce::String vendorFailure = "ThirdPartyInitError: custom token {count}";
            runtimePlayer.musicSources().inspectUrl ("https://example.test/third-party.js",
                [&] (const SourceHttpRequest&, const std::atomic_bool&)
                {
                    SourceHttpResponse response;
                    response.status = 200;
                    response.headers.set ("Content-Type", "application/javascript");
                    const auto script = "throw new Error(" + juce::JSON::toString (vendorFailure, true) + ");";
                    response.bytes.append (script.toRawUTF8(), script.getNumBytesAsUTF8());
                    return response;
                });
            waitIdle();
            expect (runtimePanel.status.getText().contains (vendorFailure), runtimePanel.status.getText());
            for (const auto& option : I18n::languageOptions)
            {
                if (option.id == I18n::Language::system) continue;
                I18n::setLanguage (option.id);
                expect (runtimePanel.status.getText().contains (vendorFailure), option.code);
                expectEquals (runtimePanel.scriptUrl.getText(), juce::String ("bad-link"), option.code);
            }
        }
    }
};
static BilingualMusicSourcesTests bilingualMusicSourcesTests;
#endif
