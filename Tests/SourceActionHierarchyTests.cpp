#include "app/PlayerController.h"
#include "skin/SkinManager.h"
#include "ui/OnlineMusicPanel.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestComponentPeer.h"

namespace
{
juce::TextButton* actionButton (juce::Component& panel, const juce::String& text)
{
    for (auto* child : panel.getChildren())
        if (auto* button = dynamic_cast<juce::TextButton*> (child); button && button->getButtonText() == text)
            return button;
    return nullptr;
}

bool sameActionPixels (const juce::Image& first, const juce::Image& second)
{
    if (first.getBounds() != second.getBounds()) return false;
    for (int y = 0; y < first.getHeight(); ++y)
        for (int x = 0; x < first.getWidth(); ++x)
            if (first.getPixelAt (x, y) != second.getPixelAt (x, y)) return false;
    return true;
}

class SourceActionHierarchyTests final : public juce::UnitTest
{
public:
    SourceActionHierarchyTests() : UnitTest ("Source action hierarchy", "ui") {}
    void runTest() override
    {
        beginTest ("Prepare offscreen source action fixtures");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-action-roles-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        const auto ready = manager.initialise (root.getChildFile ("skins"), report);
        expect (ready, report.toText());
        if (! ready) return;
        auto active = manager.activeSession();
        const auto normal = active;
        active->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { active->compiledSkin()->resolveStyle (target, style),
                &active->animations(), active.get(), false, active.get() };
        }, renderer);
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        PlayerController player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"),
            root.getChildFile ("audio"), MusicSourceStore (root.getChildFile ("sources.xml")));
        TestUiRoot host;
        host.setLookAndFeel (&adapter);
        host.setSize (720, 300);
        host.addToDesktop (0);
        host.setVisible (true);
        OnlineMusicPanel online (player, adapter);
        host.addAndMakeVisible (online);
        online.setBounds (host.getLocalBounds());
        auto* import = actionButton (online, "Import extension");
        auto* manage = actionButton (online, "Music Sources");
        expect (import != nullptr && manage != nullptr);
        if (! import || ! manage) return;
        const auto captureRoot = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_ACTION_CAPTURE_DIR", {});
        for (const auto& theme : { juce::String ("listening"), juce::String ("studio") })
        {
            beginTest ("Empty catalogue actions render distinct icons: " + theme);
            active = normal;
            online.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog." + theme);
            online.resized();
            expect (import->isShowing() && manage->isShowing());
            const auto primary = import->createComponentSnapshot (import->getLocalBounds());
            const auto secondary = manage->createComponentSnapshot (manage->getLocalBounds());
            expectEquals (import->getWidth(), import->getHeight());
            expectEquals (manage->getWidth(), manage->getHeight());
            expect (! sameActionPixels (primary, secondary));
            expect (import->getTooltip().isNotEmpty() && manage->getTooltip().isNotEmpty());
            if (captureRoot.isNotEmpty())
            {
                juce::Image image (juce::Image::ARGB, host.getWidth(), host.getHeight(), true);
                juce::Graphics g (image);
                g.fillAll (theme == "studio" ? juce::Colour (0xff242424) : juce::Colour (0xfff4f4f4));
                g.drawImageAt (host.createComponentSnapshot (host.getLocalBounds()), 0, 0);
                const auto file = juce::File (captureRoot).getChildFile ("online-empty-" + theme + ".png");
                file.getParentDirectory().createDirectory();
                file.deleteFile();
                auto stream = file.createOutputStream();
                expect (stream != nullptr && juce::PNGImageFormat().writeImageToStream (image, *stream));
            }

            beginTest ("Shared secondary actions have boundaries while navigation keeps its quiet normal state: " + theme);
            const auto render = [&] (const juce::String& style)
            {
                juce::TextButton button ("Action");
                button.setLookAndFeel (&adapter);
                button.getProperties().set (JuceSkinAdapter::styleProperty, style);
                button.setSize (140, 32);
                auto image = button.createComponentSnapshot (button.getLocalBounds());
                button.setLookAndFeel (nullptr);
                return image;
            };
            expect (render ("textButton." + theme + "Neutral").getPixelAt (4, 16).getAlpha() > 200);
            expectEquals (static_cast<int> (render ("textButton." + theme + "Page").getPixelAt (4, 16).getAlpha()), 0);

            beginTest ("Older online skins without role slots render both actions through their existing action style: " + theme);
            auto legacySkin = std::make_shared<CompiledSkin> (*normal->compiledSkin());
            auto& slots = legacySkin->renderers.at ("onlineCatalog." + theme).slotStyles;
            slots.erase ("action.icon");
            slots.erase ("action.primary");
            slots.erase ("action.secondary");
            const auto fallback = slots.at ("action");
            active = std::make_shared<SkinSession> (legacySkin, false);
            active->animations().setReduceMotionEnabled (true);
            online.resized();
            for (auto* button : { import, manage })
            {
                const auto actual = button->createComponentSnapshot (button->getLocalBounds());
                juce::TextButton reference (button->getButtonText());
                reference.setLookAndFeel (&adapter);
                reference.getProperties().set (JuceSkinAdapter::styleProperty, fallback);
                reference.setSize (button->getWidth(), button->getHeight());
                expect (sameActionPixels (actual, reference.createComponentSnapshot (reference.getLocalBounds())));
                reference.setLookAndFeel (nullptr);
            }
        }
        beginTest ("Both empty-state actions preserve their intended source-management destination");
        int imports = 0, management = 0;
        online.onManageSources = [&] (bool importing) { importing ? ++imports : ++management; };
        import->onClick();
        manage->onClick();
        expectEquals (imports, 1);
        expectEquals (management, 1);

        active = normal;
        const auto source = [&] (juce::String id, juce::StringArray actions, bool enabled)
        {
            ImportedMusicSource entry;
            entry.id = id; entry.name = id; entry.enabled = enabled;
            entry.scriptFile = root.getChildFile (id + ".js"); entry.digest = id;
            entry.providers.emplace ("test", MusicSourceProvider { "Test provider", actions, {} });
            return entry;
        };
        const auto inspect = [&] (MusicSourceConfiguration config, const auto& verify)
        {
            MusicSourceStore store (root.getChildFile (juce::Uuid().toString() + ".xml"));
            expect (store.save (config).wasOk());
            PlayerController fixture (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("fixture-art"),
                root.getChildFile ("fixture-audio"), store);
            OnlineMusicPanel panel (fixture, adapter);
            host.addAndMakeVisible (panel);
            panel.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog.listening");
            panel.setBounds (0, 0, 480, 240);
            verify (panel, fixture.musicSources());
        };
        const auto childWithTitle = []<typename T> (juce::Component& panel, const char* title) -> T*
        {
            for (auto* child : panel.getChildren())
                if (auto* result = dynamic_cast<T*> (child); result && result->getTitle() == title) return result;
            return nullptr;
        };
        const auto emptyState = [&] (OnlineMusicPanel& panel, const char* heading)
        {
            auto* status = childWithTitle.operator()<juce::Label> (panel, "Online catalogue status");
            auto* guidance = childWithTitle.operator()<juce::Label> (panel, "Online catalogue guidance");
            auto* provider = childWithTitle.operator()<juce::ComboBox> (panel, "Catalogue provider and extension");
            auto* results = childWithTitle.operator()<SourceItemTable> (panel, "Catalogue results");
            auto* importAction = actionButton (panel, "Import extension");
            auto* manageAction = actionButton (panel, "Music Sources");
            expect (status && guidance && provider && results && importAction && manageAction);
            if (! status || ! guidance || ! provider || ! results || ! importAction || ! manageAction) return;
            expectEquals (status->getText(), juce::String (heading));
            expect (guidance->isVisible() && guidance->getText().isNotEmpty());
            expect (! provider->isVisible() && provider->getNumItems() == 0 && ! results->isVisible());
            expect (importAction->isVisible() && manageAction->isVisible());
            expect (guidance->getY() >= status->getBottom() && importAction->getY() >= guidance->getBottom());
            expect (panel.getLocalBounds().contains (guidance->getBounds())
                && panel.getLocalBounds().contains (importAction->getBounds())
                && panel.getLocalBounds().contains (manageAction->getBounds()));
        };
        beginTest ("First-use Online explains the catalogue requirement and keeps both source actions available");
        inspect ({}, [&] (auto& panel, auto&) { emptyState (panel, "Add an online catalogue"); });

        beginTest ("Playback-only capabilities remain outside the catalogue selector and explain the missing catalogue");
        MusicSourceConfiguration playbackOnly;
        playbackOnly.importedSources.push_back (source ("playback", { "resolve" }, true));
        inspect (playbackOnly, [&] (auto& panel, auto& api)
        {
            emptyState (panel, "Playback sources are enabled");
            expect (OnlineMusicCatalog::selected (api.view().configuration, "test", true) != nullptr);
            expect (OnlineMusicCatalog::selected (api.view().configuration, "test", false) == nullptr);
        });

        beginTest ("An installed catalogue offers management first and appears immediately after it is enabled");
        auto disabledCatalogue = playbackOnly;
        disabledCatalogue.importedSources.push_back (source ("catalogue", { "search", "playlist" }, false));
        inspect (disabledCatalogue, [&] (auto& panel, auto& api)
        {
            emptyState (panel, "Enable a catalogue extension");
            auto* importAction = actionButton (panel, "Import extension");
            auto* manageAction = actionButton (panel, "Music Sources");
            expect (importAction && manageAction && manageAction->getX() < importAction->getX());
            int openedManagement = 0;
            panel.onManageSources = [&] (bool importing) { if (! importing) ++openedManagement; };
            if (manageAction) manageAction->onClick();
            expectEquals (openedManagement, 1);
            expect (api.setEnabled ("catalogue", true).wasOk());
            panel.refresh();
            auto* provider = childWithTitle.operator()<juce::ComboBox> (panel, "Catalogue provider and extension");
            auto* query = childWithTitle.operator()<juce::TextEditor> (panel, "Search terms");
            auto* guidance = childWithTitle.operator()<juce::Label> (panel, "Online catalogue guidance");
            expect (provider && provider->isVisible() && provider->getNumItems() == 1 && provider->getSelectedId() == 1);
            expect (query && query->isVisible() && guidance && ! guidance->isVisible());
            if (query) { query->setText ("Fixture search", false); query->onTextChange(); }
            expect (actionButton (panel, "Search")->isEnabled());
            expect (api.setEnabled ("catalogue", false).wasOk());
            panel.refresh();
            emptyState (panel, "Enable a catalogue extension");
        });

        beginTest ("Multiple enabled catalogues remain selectable and refresh preserves the chosen source");
        MusicSourceConfiguration multiple;
        multiple.importedSources = { source ("first", { "search" }, true), source ("second", { "playlist", "collections" }, true),
                                     source ("links", { "playlist" }, true) };
        inspect (multiple, [&] (auto& panel, auto& api)
        {
            auto* provider = childWithTitle.operator()<juce::ComboBox> (panel, "Catalogue provider and extension");
            auto* query = childWithTitle.operator()<juce::TextEditor> (panel, "Search terms");
            expect (provider && query);
            if (! provider || ! query) return;
            expect (provider->isVisible() && provider->getNumItems() == 2 && provider->getSelectedId() == 0);
            provider->setSelectedId (2, juce::dontSendNotification);
            provider->onChange();
            panel.refresh();
            const auto* selected = OnlineMusicCatalog::selected (api.view().configuration, "test", false);
            expect (selected && selected->id == "second");
            expectEquals (provider->getSelectedId(), 2);
            query->setText ("Fixture playlist", false);
            query->onTextChange();
            expect (! actionButton (panel, "Search")->isEnabled());
        });
        host.setLookAndFeel (nullptr);
    }
};
SourceActionHierarchyTests sourceActionHierarchyTests;
#if JUCE_MAC
class OnlineLayoutTests final : public juce::UnitTest
{
public:
    OnlineLayoutTests() : UnitTest ("Online catalogue layout", "ui") {}
    void runTest() override
    {
        beginTest ("A synthetic catalogue supplies real collections and a titled playlist offscreen");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-online-layout-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto script = root.getChildFile ("catalogue.js");
        expect (script.replaceWithText (R"JS(
moonwake.register({name:'Session archive',version:'1',providers:[
 {id:'archive',name:'Recordings',actions:['search','playlist','collections','resolve']}]},
 async ({action,params}) => {
  if(action==='collections') return {nextCursor:null,items:[
   {id:'evening',name:'Evening sessions',kind:'playlist'},
   {id:'weekly',name:'Weekly selections',kind:'chart'}]};
  return {id:'evening',name:'Evening sessions',total:6,nextCursor:params.cursor?null:'page-2',items:[
   {id:'1',title:'A room by the water',artists:['Northbound'],album:'Evening sessions',durationSeconds:217},
   {id:'2',title:'Last light',artists:['Northbound'],album:'Evening sessions',durationSeconds:184},
   {id:'3',title:'The walk home',artists:['Northbound'],album:'Evening sessions',durationSeconds:246}]};
});
)JS"));
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        PlayerController player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"),
            root.getChildFile ("audio"), MusicSourceStore (root.getChildFile ("sources.xml")),
            MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        auto& service = player.musicSources();
        const auto complete = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
            while (service.view().busy && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (! service.view().busy && service.view().error.isEmpty(), service.view().error);
        };
        service.inspect (script); complete();
        expect (service.acceptInspected().wasOk());
        if (service.view().configuration.importedSources.empty()) return;
        const auto id = service.view().configuration.importedSources.front().id;
        expect (service.setEnabled (id, true).wasOk());
        service.collections (id, "archive"); complete();
        service.playlist (id, "archive", "evening"); complete();
        expect (service.view().page && service.view().collections);
        if (! service.view().page || ! service.view().collections) return;

        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        TestUiRoot host;
        host.setLookAndFeel (&adapter);
        host.addToDesktop (0); host.setVisible (true);
        OnlineMusicPanel panel (player, adapter);
        host.addAndMakeVisible (panel);
        const auto titled = [&]<class T> (const char* title) -> T*
        {
            for (auto* child : panel.getChildren())
                if (auto* control = dynamic_cast<T*> (child); control && child->getTitle() == title) return control;
            return nullptr;
        };
        auto* table = titled.operator()<SourceItemTable> ("Catalogue results");
        auto* collections = titled.operator()<juce::TreeView> ("Charts and playlists");
        auto* heading = titled.operator()<juce::Label> ("Catalogue page title");
        auto* status = titled.operator()<juce::Label> ("Online catalogue status");
        auto* query = titled.operator()<juce::TextEditor> ("Search terms");
        auto* more = titled.operator()<juce::TextButton> ("Catalogue actions");
        auto* back = titled.operator()<juce::Button> ("Previous view");
        auto* forward = titled.operator()<juce::Button> ("Next view");
        auto* provider = titled.operator()<juce::ComboBox> ("Catalogue provider and extension");
        expect (table && collections && heading && status && query && more && back && forward && provider);
        if (! table || ! collections || ! heading || ! status || ! query || ! more || ! back || ! forward || ! provider) return;
        const auto checkNavigation = [&]
        {
            expect (back->isShowing() && forward->isShowing());
            expect (back->getWidth() == forward->getWidth() && back->getHeight() == forward->getHeight());
            expect (back->getWidth() >= 32 && back->getHeight() == 32);
            expectEquals (back->getBounds().getCentreY(), provider->getBounds().getCentreY());
            expect (provider->getRight() < back->getX() && back->getRight() < forward->getX());
            expectEquals (provider->getX(), collections->getX());
            if (query->getY() == back->getY())
            {
                expectEquals (provider->getWidth(), collections->getWidth());
                expectEquals (back->getX(), table->getX());
                expect (forward->getRight() < query->getX());
            }
        };
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_ONLINE_LAYOUT_CAPTURES", {});
        for (const bool foundation : { false, true })
        {
            if (foundation) manager.restoreFoundation();
            session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
            for (const bool dark : { false, true })
                for (const auto size : { juce::Point<int> (850, 480), juce::Point<int> (1050, 580), juce::Point<int> (440, 248),
                                        juce::Point<int> (1040, 700), juce::Point<int> (1240, 800), juce::Point<int> (1600, 900) })
            {
                beginTest ((foundation ? "Foundation " : "Default ") + juce::String (size.x) + (dark ? " dark" : " light"));
                host.setSize (size.x, size.y);
                panel.getProperties().set (JuceSkinAdapter::styleProperty, foundation ? "onlineCatalog.default"
                    : dark ? "onlineCatalog.studio" : "onlineCatalog.listening");
                panel.setBounds (host.getLocalBounds()); panel.refresh();
                checkNavigation();
                expect (heading->isShowing() && heading->getText() == service.view().page->name);
                if (status->isShowing()) expect (heading->getBounds().getBottom() <= status->getY());
                expect (! collections->getBounds().intersects (table->getBounds())
                    && table->getY() >= heading->getBottom(), "Collection navigation and results occupy separate regions");
                expect (table->getHeight() >= table->getHeaderHeight() + table->getRowHeight());
                for (auto* child : panel.getChildren())
                    if (child->isVisible()) expect (panel.getLocalBounds().contains (child->getBounds()), child->getTitle());
                expect (! more->getBounds().intersects (table->getBounds()));
                table->selectRow (1);
                expect (actionButton (panel, "Play")->isEnabled());
                query->grabKeyboardFocus();
                if (captures.isNotEmpty() && size.x != 440)
                {
                    juce::Image image (juce::Image::ARGB, size.x, size.y, true);
                    juce::Graphics g (image);
                    const auto* background = session->compiledSkin()->tokens.find<juce::Colour> (
                        foundation ? "colors.background" : dark ? "colors.studio.background" : "colors.listening.background");
                    expect (background != nullptr);
                    if (background) g.fillAll (*background);
                    g.drawImageAt (host.createComponentSnapshot (host.getLocalBounds()), 0, 0);
                    auto file = juce::File (captures).getChildFile ((foundation ? "foundation" : "default")
                        + juce::String (size.x) + (dark ? "-dark" : "-light") + ".png");
                    expect (file.getParentDirectory().createDirectory().wasOk());
                    auto out = file.createOutputStream();
                    expect (out && out->setPosition (0) && out->truncate().wasOk()
                        && juce::PNGImageFormat().writeImageToStream (image, *out));
                }
                table->deselectAllRows();
            }
        }
        beginTest ("A compact Online page fits paging and a complete row at maximum skin spacing");
        const auto spacingSkin = root.getChildFile ("spacing-skin");
        expect (spacingSkin.getChildFile ("components").createDirectory().wasOk());
        expect (spacingSkin.getChildFile ("manifest.json").replaceWithText (R"({
            "skinApi":1,"id":"com.example.online-spacing","name":"Online spacing","version":"1.0.0",
            "author":{"name":"Tests"},"minAppVersion":"0.13.0","extends":"builtin.foundation",
            "capabilities":["renderers"],"entrypoints":{"components":"components/index.json"}})"));
        expect (spacingSkin.getChildFile ("components/index.json").replaceWithText (
            R"({"onlineCatalog":{"default":"components/online.json"}})"));
        expect (spacingSkin.getChildFile ("components/online.json").replaceWithText (
            R"({"apiVersion":1,"target":"onlineCatalog","layers":[],"controlStyle":{"padding":24,"itemGap":12}})"));
        const auto imported = manager.importSkin (spacingSkin);
        expect (! imported.hasErrors(), imported.toText());
        expect (manager.activate ({ "com.example.online-spacing", "1.0.0" }, false, report), report.toText());
        session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        service.search (id, "archive", "evening");
        complete();
        host.setSize (440, 248);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog.default");
        panel.setBounds (host.getLocalBounds());
        panel.refresh();
        checkNavigation();
        const auto padded = panel.getLocalBounds().reduced (24);
        for (auto* child : panel.getChildren())
            if (child->isVisible())
                expect (padded.contains (child->getBounds()) && ! child->getBounds().isEmpty(), child->getTitle());
        expect (table->getViewport()->getMaximumVisibleHeight() >= table->getRowHeight());
        expect (heading->getWidth() >= 64, "The compact page retains a readable title");
        auto* pageNumber = titled.operator()<juce::Label> ("Results page");
        expect (pageNumber && ! pageNumber->isShowing(), "Continuous results do not reserve a paging bar");
        if (captures.isNotEmpty())
        {
            auto out = juce::File (captures).getChildFile ("compact-maximum-spacing.png").createOutputStream();
            expect (out && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (host.getLocalBounds()), *out));
        }
        table->selectRow (1);
        table->scrollToEnsureRowIsOnscreen (2);
        const auto until = juce::Time::getMillisecondCounterHiRes() + 6000;
        while (service.view().appending && juce::Time::getMillisecondCounterHiRes() < until)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        panel.refresh();
        expectEquals (table->rowCount(), 6);
        expectEquals (table->getSelectedRow(), 1);
        expect (service.view().page && service.view().page->nextCursor.isEmpty());
        host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
OnlineLayoutTests onlineLayoutTests;
#endif

}


#if JUCE_MAC
#include "ui/settings/MusicSourcesPanel.h"

class MusicSourcesPanelTestAccess
{
public:
    static juce::StringArray replacementWarnings (const ImportedMusicSource& source)
    {
        return MusicSourcesPanel::replacementWarnings (source);
    }
    static juce::PopupMenu extensionActions (MusicSourcesPanel& panel) { return panel.createExtensionActionsMenu(); }
    static auto extensionRemoval (MusicSourcesPanel& panel)
    { return panel.makeRemovalPrompt (MusicSourcesPanel::RemovalTarget::extension); }
    static auto connectionRemoval (MusicSourcesPanel& panel)
    { return panel.makeRemovalPrompt (MusicSourcesPanel::RemovalTarget::webDavConnection); }
    static int detailRows (MusicSourcesPanel& panel) { return panel.metadata.size(); }
    static auto providerHeadings (const MusicSourcesPanel& panel)
    {
        std::vector<juce::Rectangle<int>> headings;
        for (auto* row : panel.metadata)
            if (row->heading) headings.push_back (row->getBounds());
        return headings;
    }
};

namespace {
template<class T> T* extensionFlowControl (juce::Component& root, const juce::String& title)
{
    for (auto* child : root.getChildren())
    {
        if (auto* typed = dynamic_cast<T*> (child); typed && (typed->getTitle() == title || typed->getName() == title)) return typed;
        if (auto* nested = extensionFlowControl<T> (*child, title)) return nested;
    }
    return nullptr;
}
class SourceRemovalTests final : public juce::UnitTest
{
public:
    SourceRemovalTests() : UnitTest ("Source removal confirmation", "ui") {}
    void runTest() override
    {
        beginTest ("Cancelling or changing the selected extension preserves both installed sources");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-source-removal-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceConfiguration config;
        for (const auto* id : { "first", "second" })
        {
            auto& source = config.importedSources.emplace_back();
            source.id = source.name = source.digest = id;
            source.scriptFile = root.getChildFile (source.id + ".js");
            source.providers.emplace ("test", MusicSourceProvider { "Provider", { "resolve" }, { "128k" } });
        }
        config.webDavConnections.push_back ({ "server", "Archive", "https://example.invalid" });
        expect (store.save (config).wasOk());
        PlayerController player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("art"), root.getChildFile ("audio"),
            store, MusicSourceRuntime { juce::File (MOONWAKE_RUNNER_PATH) });
        auto& api = player.musicSources();
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([] (const juce::Component&, SkinRenderTarget, const juce::String&)
            { return JuceSkinAdapter::RuntimeBinding {}; }, renderer);
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel panel (api, adapter, folders);
        TestUiRoot host;
        host.setSize (700, 700);
        host.addToDesktop (0);
        host.setVisible (true);
        host.addAndMakeVisible (panel);
        panel.setBounds (0, 0, 640, 600);
        auto* area = extensionFlowControl<juce::ComboBox> (panel, "Music Sources");
        auto* installed = extensionFlowControl<juce::ComboBox> (panel, "Installed extensions");
        auto* connections = extensionFlowControl<juce::ComboBox> (panel, "Saved WebDAV connection");
        if (! area || ! installed || ! connections) { expect (false); return; }
        area->setSelectedId (2, juce::sendNotificationSync);
        panel.refresh();
        const auto& saved = api.view().configuration;
        const auto cancelled = MusicSourcesPanelTestAccess::extensionRemoval (panel);
        expect (cancelled.options.getAssociatedComponent() == &panel);
        int cancelCode = -1, removeCode = -1;
        for (const auto& button : cancelled.options.getButtons())
        {
            if (button.getRole() == juce::MessageBoxButtonRole::destroy)
                removeCode = button.getCode();
            if (button.getRole() == juce::MessageBoxButtonRole::cancel && button.isPreferredAction())
                cancelCode = button.getCode();
        }
        expect (cancelCode >= 0 && removeCode >= 0 && cancelCode != removeCode, "Cancel is the default action");
        cancelled.onResult (cancelCode);
        expect (saved.importedSources.size() == 2);
        auto stale = MusicSourcesPanelTestAccess::extensionRemoval (panel);
        installed->setSelectedItemIndex (1, juce::sendNotificationSync);
        stale.onResult (removeCode);
        expect (saved.importedSources.size() == 2);
        MusicSourcesPanelTestAccess::extensionRemoval (panel).onResult (removeCode);
        expect (saved.importedSources.size() == 1 && saved.importedSources.front().id == "first");

        beginTest ("WebDAV confirmation only removes the selected connection");
        area->setSelectedId (1, juce::sendNotificationSync);
        connections->setSelectedItemIndex (1, juce::sendNotificationSync);
        MusicSourcesPanelTestAccess::connectionRemoval (panel).onResult (removeCode);
        MusicSourceConfiguration persisted;
        expect (store.load (persisted).wasOk());
        expect (persisted.webDavConnections.empty() && persisted.importedSources.size() == 1);
        host.removeFromDesktop();
    }
};
SourceRemovalTests sourceRemovalTests;

class ExtensionActionLayoutTests final : public juce::UnitTest
{
public:
    ExtensionActionLayoutTests() : UnitTest ("Extension action layout", "ui") {}
    void runTest() override
    {
        beginTest ("Detail and update actions share a row across source and update states");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-extension-layout-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceConfiguration config;
        for (const auto* id : { "local", "linked", "available" })
        {
            auto& source = config.importedSources.emplace_back();
            source.id = source.digest = id;
            source.name = "Music Archive";
            source.enabled = true;
            source.version = "2.1.0";
            source.scriptFile = root.getChildFile (source.id + ".js");
            source.providers.emplace ("songs", MusicSourceProvider {
                "Catalogue", { "search", "playlist", "resolve", "lyrics" }, { "128k", "320k", "flac" } });
            source.providers.emplace ("radio", MusicSourceProvider { "Radio", { "search", "resolve" }, { "128k", "320k" } });
            source.updateLog = "Added lossless playback and improved playlist search.";
            if (source.id != "local")
            {
                source.scriptUrl = "https://example.invalid/" + source.id + ".js";
                source.automaticUpdates = false;
                source.lastUpdateCheckMs = juce::Time::currentTimeMillis();
                source.updateAvailable = source.id == "available";
            }
        }
        expect (store.save (config).wasOk());
        PlayerController player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("art"), root.getChildFile ("audio"),
            store, MusicSourceRuntime { juce::File (MOONWAKE_RUNNER_PATH) });
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding {session->compiledSkin()->resolveStyle (target, style), &session->animations(), session.get(), false, session.get()};
        }, renderer);
        juce::Component host;
        host.setLookAndFeel (&adapter);
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel panel (player.musicSources(), adapter, folders);
        host.addAndMakeVisible (panel);
        auto* area = extensionFlowControl<juce::ComboBox> (panel, "Music Sources");
        auto* installed = extensionFlowControl<juce::ComboBox> (panel, "Installed extensions");
        auto* details = extensionFlowControl<juce::TextButton> (panel, "Extension details");
        auto* update = extensionFlowControl<juce::TextButton> (panel, "Check for extension updates");
        auto* notice = extensionFlowControl<juce::TextEditor> (panel, "Source update");
        auto* provider = extensionFlowControl<juce::ComboBox> (panel, "Provider");
        if (! area || ! installed || ! details || ! update || ! notice || ! provider) { expect (false); return; }
        area->setSelectedId (2, juce::sendNotificationSync);
        expectEquals (installed->getNumItems(), 3);
        for (const auto& theme : { juce::String ("listening"), juce::String ("studio") })
        {
            panel.getProperties().set (JuceSkinAdapter::styleProperty, "musicSources." + theme);
            for (int width : { 300, 380, 640 })
            {
                panel.setSize (width, 660);
                int restingY = 0;
                for (int i = 0; i < installed->getNumItems(); ++i)
                {
                    installed->setSelectedItemIndex (i, juce::sendNotificationSync);
                    expect (details->isVisible() && update->isVisible() && update->isEnabled() && provider->isVisible());
                    expect (details->getRight() < update->getX() && details->getY() == update->getY());
                    expect (update->getRight() <= update->getParentWidth() && installed->getBottom() < details->getY());
                    if (i == 0) restingY = provider->getY();
                    else expectEquals (provider->getY(), restingY);
                    const auto commands = update->getBounds();
                    details->setToggleState (true, juce::sendNotificationSync);
                    expect (notice->isVisible() && notice->getY() > update->getBottom()
                            && provider->getY() > notice->getBottom());
                    expect (update->getBounds() == commands);
                    expect (notice->getBorder().getLeft() > 0 && notice->getBorder().getTop() > 0);
                    const auto headings = MusicSourcesPanelTestAccess::providerHeadings (panel);
                    expect (headings.size() == 2);
                    if (headings.size() == 2)
                    {
                        expect (! headings[0].intersects (headings[1]));
                        expect ((headings[0].getY() == headings[1].getY()) == (width == 640),
                                "Provider groups stack in a narrow panel and share a row in a wide panel");
                    }
                    details->setToggleState (false, juce::sendNotificationSync);
                    expect (! notice->isVisible() && provider->getY() == restingY);
                }
            }
        }
        beginTest ("An in-flight check prevents reviewing a stale revision without moving the provider selector");
        const int before = provider->getY();
        player.musicSources().checkSourceUpdate ("available", [] (const auto&, const auto&) { return SourceHttpResponse {}; });
        panel.refresh();
        expect (! update->isEnabled() && provider->getY() == before);
    }
};
ExtensionActionLayoutTests extensionActionLayoutTests;

class ExtensionManagementFlowTests final : public juce::UnitTest
{
public:
    ExtensionManagementFlowTests() : UnitTest ("Extension management flow", "ui") {}
    void runTest() override
    {
        beginTest ("Global import and selected extension actions have distinct rows and stable assignments");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-extension-flow-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceConfiguration config;
        ImportedMusicSource original;
        original.id = "original"; original.name = "Installed source"; original.version = "1"; original.enabled = true;
        original.scriptFile = root.getChildFile ("original.js"); original.digest = "fixture";
        original.providers.emplace ("test", MusicSourceProvider {"Test provider", {"search", "resolve"}, {"128k"}});
        original.providers.emplace ("test2", MusicSourceProvider {"Archive", {"resolve"}, {"128k", "320k", "flac", "hires"}});
        original.providers.emplace ("test3", MusicSourceProvider {"Field recordings", {"lyrics", "artwork"}, {}});
       #if ! MOONWAKE_DISTRIBUTION_APPSTORE
        beginTest ("Extension replacement and rollback both warn about sign-in and local website links");
        {
            auto extension = original;
            expect (MusicSourcesPanelTestAccess::replacementWarnings (extension).isEmpty());
            auto& device = extension.providers.at ("test");
            device.actions = { "playlist", "collections" };
            device.account.serviceUrl = "https://music.example";
            device.account.clientId = "client";
            expectEquals (MusicSourcesPanelTestAccess::replacementWarnings (extension).size(), 1);
            auto& web = extension.providers.at ("test2").account.website;
            web.page = "/login";
            web.profileID = juce::Uuid().toString();
            web.saved.push_back ({ "set-7", "Jazz" });
            expectEquals (MusicSourcesPanelTestAccess::replacementWarnings (extension).size(), 2);
            extension.providers.erase ("test");
            expectEquals (MusicSourcesPanelTestAccess::replacementWarnings (extension).size(), 2);
        }
       #endif
        config.importedSources.push_back (original);
        config.preferences["test"] = { original.id, original.id, "128k" };
        expect (store.save (config).wasOk());
        PlayerController player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("art"), root.getChildFile ("audio"),
            store, MusicSourceRuntime { juce::File (MOONWAKE_RUNNER_PATH) });
        auto& api = player.musicSources();
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding {session->compiledSkin()->resolveStyle (target, style), &session->animations(), session.get(), false, session.get()};
        }, renderer);
        TestUiRoot host;
        host.setLookAndFeel (&adapter); host.setSize (700, 700); host.addToDesktop (0); host.setVisible (true);
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel panel (api, adapter, folders);
        host.addAndMakeVisible (panel);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "musicSources.listening");
        panel.setBounds (0, 0, 640, 600);
        auto* area = extensionFlowControl<juce::ComboBox> (panel, "Music Sources");
        auto* imported = extensionFlowControl<juce::ComboBox> (panel, "Installed extensions");
        auto* details = extensionFlowControl<juce::TextButton> (panel, "Extension details");
        expect (details != nullptr);
        if (! details) return;
        auto* provider = extensionFlowControl<juce::ComboBox> (panel, "Provider");
        auto* import = extensionFlowControl<juce::TextButton> (panel, "Import extension");
        auto* enabled = extensionFlowControl<juce::ToggleButton> (panel, "Enable extension");
        auto* more = extensionFlowControl<juce::TextButton> (panel, "Extension actions");
        auto* cancel = extensionFlowControl<juce::TextButton> (panel, "Cancel extension review");
        auto* install = extensionFlowControl<juce::TextButton> (panel, "Install");
        expect (area && imported && provider && import && enabled && more && cancel && install);
        if (! (area && imported && provider && import && enabled && more && cancel && install)) return;

        const auto normalSession = session;
        for (const auto& theme : { juce::String ("listening"), juce::String ("studio") })
            for (const int retainedSlots : { 2, 1, 0, 2 })
            {
                beginTest ("Sources actions preserve icon, role and base-style precedence: " + theme
                           + " with " + juce::String (retainedSlots) + " optional levels");
                auto skin = std::make_shared<CompiledSkin> (*normalSession->compiledSkin());
                auto& slots = skin->renderers.at ("musicSources." + theme).slotStyles;
                const auto iconStyle = slots.at ("action.icon");
                const auto primaryStyle = slots.at ("action.primary");
                const auto secondaryStyle = slots.at ("action.secondary");
                const auto actionStyle = slots.at ("action");
                if (retainedSlots < 2) slots.erase ("action.icon");
                if (retainedSlots == 0)
                {
                    slots.erase ("action.primary");
                    slots.erase ("action.secondary");
                }
                session = std::make_shared<SkinSession> (skin, false);
                session->animations().setReduceMotionEnabled (true);
                panel.getProperties().set (JuceSkinAdapter::styleProperty, "musicSources." + theme);
                panel.resized();
                for (const auto* title : { "Add folder", "Scan now", "Cancel scan", "Stop managing", "Cancel source task" })
                {
                    auto* button = extensionFlowControl<juce::TextButton> (panel, title);
                    expect (button != nullptr, title);
                    if (! button) continue;
                    const auto expectedStyle = retainedSlots == 2 ? iconStyle : retainedSlots == 0 ? actionStyle
                        : juce::String (title) == "Add folder" ? primaryStyle : secondaryStyle;
                    const auto actualStyle = button->getProperties()[JuceSkinAdapter::styleProperty].toString();
                    expect (skin->resolveStyle (SkinRenderTarget::textButton, actualStyle)
                            == skin->resolveStyle (SkinRenderTarget::textButton, expectedStyle), title);
                    expectEquals (button->getProperties()[SkinComponentBindings::iconPresentationProperty].toString(),
                                  juce::String (retainedSlots == 2 ? "only" : "text"), title);
                    if (retainedSlots == 0)
                        expect (skin->resolveStyle (SkinRenderTarget::textButton, actualStyle)
                                != skin->resolveStyle (SkinRenderTarget::textButton, "default"), title);
                }
            }
        session = normalSession;
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "musicSources.listening");
        panel.resized();
        beginTest ("Global import and selected extension actions have distinct rows and stable assignments");
        area->setSelectedId (2, juce::sendNotificationSync);
        const auto capture = [&] (const juce::String& name)
        {
            const auto directory = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_EXTENSION_FLOW_CAPTURES", {});
            if (directory.isEmpty()) return;
            auto file = juce::File (directory).getChildFile (name + ".png");
            expect (file.getParentDirectory().createDirectory().wasOk());
            juce::Image image (juce::Image::ARGB, panel.getWidth(), panel.getHeight(), true);
            juce::Graphics g (image); g.fillAll (juce::Colour (0xfff4f4f4));
            g.drawImageAt (panel.createComponentSnapshot (panel.getLocalBounds()), 0, 0);
            auto output = file.createOutputStream();
            expect (output && juce::PNGImageFormat().writeImageToStream (image, *output));
        };
        for (int width : {640, 360, 300})
        {
            panel.setSize (width, 600);
            expect (import->isShowing() && imported->isShowing() && enabled->isShowing() && more->isShowing());
            expect (import->getBottom() < imported->getY(), "Import belongs above the selected extension row");
            expectEquals (imported->getHeight(), 32);
            expectEquals (enabled->getHeight(), imported->getHeight());
            expectEquals (import->getHeight(), imported->getHeight());
            expect (! imported->getBounds().intersects (enabled->getBounds()));
            expect (! imported->getBounds().intersects (more->getBounds()));
            expect (provider->isVisible());
            capture ("installed-" + juce::String (width));
            const auto compact = provider->getBounds();
            expect (details->isShowing() && ! details->getToggleState() && MusicSourcesPanelTestAccess::detailRows (panel) == 0);
            details->setToggleState (true, juce::sendNotificationSync);
            panel.refresh();
            expect (details->getToggleState() && provider->getY() > compact.getY());
            expect (MusicSourcesPanelTestAccess::detailRows (panel) >= static_cast<int> (original.providers.size()));
            capture ("expanded-" + juce::String (width));
            details->setToggleState (false, juce::sendNotificationSync);
            expect (provider->getBounds() == compact && MusicSourcesPanelTestAccess::detailRows (panel) == 0);
        }
        const auto httpItem = [&]
        {
            auto menu = MusicSourcesPanelTestAccess::extensionActions (panel);
            juce::PopupMenu::MenuItemIterator item (menu);
            juce::PopupMenu::Item permission;
            while (item.next())
            {
                if (item.getItem().itemID == 4) permission = item.getItem();
                else expect (! item.getItem().isTicked, "Only the permission action can be checked");
            }
            expect (permission.itemID == 4, "Allow HTTP menu action is available for the installed extension");
            return permission;
        };
        const auto toggleHttp = [&]
        {
            auto item = httpItem();
            expect (item.isEnabled && static_cast<bool> (item.action));
            if (item.isEnabled && item.action) item.action();
        };
        const auto captureMenu = [&] (const juce::String& name)
        {
            const auto directory = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_EXTENSION_FLOW_CAPTURES", {});
            if (directory.isEmpty()) return;
            const auto menu = MusicSourcesPanelTestAccess::extensionActions (panel);
            for (const auto* theme : { "listening", "studio" })
            {
                JuceSkinAdapter menuSkin ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
                {
                    const auto resolved = target == SkinRenderTarget::popupMenu ? "popupMenu." + juce::String (theme) : style;
                    return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, resolved),
                        &session->animations(), session.get(), false, session.get() };
                }, renderer);
                const int border = menuSkin.getPopupMenuBorderSize();
                int width = 1, height = 2 * border;
                std::vector<std::pair<juce::PopupMenu::Item, int>> rows;
                juce::PopupMenu::MenuItemIterator item (menu);
                while (item.next())
                {
                    int rowWidth = 0, rowHeight = 0;
                    menuSkin.getIdealPopupMenuItemSize (item.getItem().text, item.getItem().isSeparator, 0, rowWidth, rowHeight);
                    width = juce::jmax (width, rowWidth); height += rowHeight;
                    rows.emplace_back (item.getItem(), rowHeight);
                }
                juce::Image image (juce::Image::ARGB, width + 2 * border, height, true);
                juce::Graphics g (image);
                menuSkin.drawPopupMenuBackground (g, image.getWidth(), height);
                int y = border;
                for (const auto& [row, rowHeight] : rows)
                {
                    juce::Graphics::ScopedSaveState rowState (g);
                    g.setOrigin (border, y);
                    g.reduceClipRegion (0, 0, width, rowHeight);
                    menuSkin.drawPopupMenuItemWithOptions (g, { 0, 0, width, rowHeight }, false, row, {});
                    y += rowHeight;
                }
                auto file = juce::File (directory).getChildFile (name + "-" + theme + ".png");
                auto output = file.createOutputStream();
                expect (output && output->setPosition (0) && output->truncate().wasOk()
                    && juce::PNGImageFormat().writeImageToStream (image, *output));
            }
        };
        beginTest ("Allow HTTP menu action persists per extension and refresh reads the saved value");
        expect (! httpItem().isTicked);
        captureMenu ("http-off");
        toggleHttp();
        MusicSourceConfiguration reopened;
        expect (store.load (reopened).wasOk());
        expect (reopened.importedSources.front().allowInsecureHttp);
        panel.refresh();
        expect (httpItem().isTicked);
        captureMenu ("http-on");
        toggleHttp();
        expect (store.load (reopened).wasOk());
        expect (! reopened.importedSources.front().allowInsecureHttp);
        toggleHttp();

        beginTest ("A failed permission save preserves the menu checkmark and exposes the error");
        const auto configurationFile = root.getChildFile ("sources.xml");
        const auto savedConfiguration = root.getChildFile ("saved-sources.xml");
        expect (configurationFile.moveFileTo (savedConfiguration));
        expect (configurationFile.createDirectory().wasOk());
        expect (configurationFile.getChildFile ("occupied").replaceWithText ("fixture"));
        toggleHttp();
        expect (httpItem().isTicked && api.view().configuration.importedSources.front().allowInsecureHttp);
        auto* status = extensionFlowControl<juce::Label> (panel, "Source task status");
        expect (status && status->isShowing() && status->getText().isNotEmpty());
        expect (api.view().error.isNotEmpty());
        expect (configurationFile.deleteRecursively());
        expect (savedConfiguration.moveFileTo (configurationFile));
        const auto candidate = root.getChildFile ("candidate.js");
        expect (candidate.replaceWithText (R"JS(moonwake.register({name:'New extension',version:'2',providers:[{id:'test',name:'Test provider',actions:['details']}]},async()=>({items:[]}));)JS"));
        const auto inspect = [&]
        {
            const auto pendingAction = httpItem().action;
            api.inspect (candidate);
            panel.refresh();
            expect (! more->isEnabled());
            expectEquals (MusicSourcesPanelTestAccess::extensionActions (panel).getNumItems(), 0);
            if (pendingAction) pendingAction();
            expect (api.view().configuration.importedSources.front().allowInsecureHttp);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
            while (api.view().busy && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (! api.view().busy && api.view().error.isEmpty(), api.view().error);
            expect (api.view().inspected.has_value());
            panel.refresh();
        };
        beginTest ("Review isolates staged package actions and cancel preserves installed sources and choices");
        panel.setSize (640, 600);
        const auto openedBeforeReview = httpItem().action;
        inspect();
        if (! api.view().inspected) return;
        auto staged = api.view().inspected->scriptFile;
        expect (staged.existsAsFile());
        expect (! imported->isVisible() && ! enabled->isVisible() && ! more->isVisible() && ! provider->isVisible());
        expect (! more->isEnabled());
        expectEquals (MusicSourcesPanelTestAccess::extensionActions (panel).getNumItems(), 0);
        if (openedBeforeReview) openedBeforeReview();
        expect (api.view().configuration.importedSources.front().allowInsecureHttp);
        expect (! import->isVisible() && install->isShowing() && cancel->isShowing());
        expect (! details->isVisible() && MusicSourcesPanelTestAccess::detailRows (panel) > 0);
        expect (! install->getBounds().intersects (cancel->getBounds()));
        capture ("review");
        cancel->onClick();
        expect (! api.view().inspected && ! staged.existsAsFile());
        expectEquals (static_cast<int> (api.view().configuration.importedSources.size()), 1);
        expect (api.view().configuration.importedSources.front().enabled);
        expect (api.view().configuration.importedSources.front().allowInsecureHttp);
        expect (httpItem().isTicked && more->isShowing() && more->isEnabled());
        const auto preserved = api.view().configuration.preferences.at ("test");
        expect (preserved.catalog == original.id && preserved.playback == original.id && preserved.quality == "128k");
        expect (imported->isShowing() && enabled->isShowing() && provider->isVisible() && import->isShowing());
        expect (! cancel->isVisible() && ! install->isVisible());
        expectEquals (imported->getText(), original.name);

        beginTest ("Install selects the new extension without changing activation or source assignments");
        inspect();
        if (! api.view().inspected) return;
        install->onClick();
        expect (! api.view().inspected);
        expectEquals (static_cast<int> (api.view().configuration.importedSources.size()), 2);
        const auto& added = api.view().configuration.importedSources.back();
        expectEquals (imported->getText(), added.name);
        expect (! added.enabled && ! enabled->getToggleState());
        expect (! added.allowInsecureHttp && ! httpItem().isTicked && httpItem().isEnabled);
        imported->setSelectedItemIndex (0, juce::sendNotificationSync);
        expect (httpItem().isTicked);
        const auto originalMenuAction = httpItem().action;
        imported->setSelectedItemIndex (1, juce::sendNotificationSync);
        if (originalMenuAction) originalMenuAction();
        expect (! httpItem().isTicked);
        expect (api.view().configuration.importedSources.front().allowInsecureHttp);
        expect (added.scriptFile.existsAsFile());
        expectEquals (api.view().configuration.preferences.at ("test").playback, original.id);
        expect (player.getPlaybackQueue().empty());
        beginTest ("An extension menu action expires with its panel");
        std::function<void()> expiredAction;
        MusicDirectoriesPanel temporaryFolders (adapter);
        {
            MusicSourcesPanel temporary (api, adapter, temporaryFolders);
            const auto menu = MusicSourcesPanelTestAccess::extensionActions (temporary);
            juce::PopupMenu::MenuItemIterator item (menu);
            while (item.next())
                if (item.getItem().itemID == 4) expiredAction = item.getItem().action;
        }
        expect (static_cast<bool> (expiredAction));
        if (expiredAction) expiredAction();
        expect (api.view().configuration.importedSources.front().allowInsecureHttp);
        expect (! api.view().configuration.importedSources.back().allowInsecureHttp);

        beginTest ("Import and update show an inline link field and retain local file selection");
        auto* url = extensionFlowControl<juce::TextEditor> (panel, "Extension URL");
        auto* submit = extensionFlowControl<juce::TextButton> (panel, "Inspect extension link");
        auto* pick = extensionFlowControl<juce::TextButton> (panel, "Choose local extension file");
        auto* dismissImport = extensionFlowControl<juce::TextButton> (panel, "Cancel extension import");
        auto* check = extensionFlowControl<juce::TextButton> (panel, "Check for extension updates");
        expect (url && submit && pick && dismissImport && check);
        if (! (url && submit && pick && dismissImport && check)) return;
        panel.importExtension();
        for (const auto width : { 300, 640 })
        {
            panel.setSize (width, 480);
            expect (url->isShowing() && pick->isShowing() && submit->isShowing() && ! submit->isEnabled());
            expect (! imported->isShowing() && ! install->isShowing());
            expect (url->getBottom() < submit->getY() && ! pick->getBounds().intersects (submit->getBounds()));
            capture ("import-url-" + juce::String (width));
        }
        url->setText ("http://example.test/source.js", false);
        url->onReturnKey();
        const auto waitForReview = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
            while ((api.view().busy || api.view().checkingUpdateId.isNotEmpty())
                && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            panel.refresh();
        };
        waitForReview();
        expect (api.view().error.isNotEmpty() && ! api.view().inspected && url->isShowing());
        url->onEscapeKey();
        expect (url->isEmpty() && ! url->isShowing() && check->isShowing() && imported->isShowing());

        beginTest ("An existing local extension can link the same version and control scheduled checks");
        const auto sourceId = api.view().configuration.importedSources.back().id;
        check->onClick();
        expect (url->isShowing());
        const auto responseFor = [&] (const juce::String& text)
        {
            SourceHttpResponse response;
            response.status = 200;
            response.bytes.append (text.toRawUTF8(), text.getNumBytesAsUTF8());
            return response;
        };
        const auto body = candidate.loadFileAsString();
        api.inspectUrl ("https://extension.example/source.js", [&] (const auto&, const auto&) { return responseFor (body); });
        waitForReview();
        expect (install->isShowing() && ! url->isShowing() && url->isEmpty(), api.view().error);
        if (! install->isShowing()) return;
        capture ("link-review");
        install->onClick();
        expect (api.view().configuration.importedSources.size() == 2
            && api.view().configuration.importedSources.back().automaticUpdates);
        auto menu = MusicSourcesPanelTestAccess::extensionActions (panel);
        for (juce::PopupMenu::MenuItemIterator item (menu); item.next();)
            if (item.getItem().itemID == 5 && item.getItem().action) item.getItem().action();
        expect (! api.view().configuration.importedSources.back().automaticUpdates);
        api.checkSourceUpdate (sourceId, [&] (const auto&, const auto&) { return responseFor (body + "\n// revision"); });
        waitForReview();
        expect (api.view().configuration.importedSources.back().updateAvailable && check->isShowing()
            && check->isEnabled() && ! install->isShowing() && ! api.view().inspected);
        capture ("update-available");

        beginTest ("Removing every extension clears assignments and leaves import available");
        const auto lastId = api.view().configuration.importedSources.back().id;
        expect (api.removeSource (original.id).wasOk());
        panel.refresh();
        expect (imported->isShowing() && ! provider->isShowing() && more->isEnabled());
        expect (api.removeSource (lastId).wasOk());
        panel.refresh();
        expect (api.view().configuration.importedSources.empty() && import->isShowing() && import->isEnabled());
        expect (! imported->isShowing() && ! more->isShowing() && ! provider->isShowing());
        MusicSourceConfiguration empty;
        expect (store.load (empty).wasOk() && empty.importedSources.empty()
                && OnlineMusicCatalog::selected (empty, "test", false) == nullptr
                && OnlineMusicCatalog::selected (empty, "test", true) == nullptr);
        host.setLookAndFeel (nullptr);
    }
};
static ExtensionManagementFlowTests extensionManagementFlowTests;
}
#endif
