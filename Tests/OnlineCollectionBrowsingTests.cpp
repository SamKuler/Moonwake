#include "ui/OnlineMusicPanel.h"
#include "ui/MusicLibraryPanel.h"
#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/LoopbackHttp.h"
#include "fixtures/SkinTestControl.h"
#include "fixtures/TestComponentPeer.h"
#include "fixtures/WavServer.h"
#include "ui/SkinLayoutHost.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"

#if JUCE_MAC
namespace
{
bool awaitCollections (const std::function<bool()>& finished)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
    while (! finished() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return finished();
}

template<class T> T* collectionControl (juce::Component& root, const juce::String& title)
{
    for (auto* child : root.getChildren())
    {
        if (auto* result = dynamic_cast<T*> (child); result && (child->getTitle() == title
            || (dynamic_cast<juce::Button*> (child) && dynamic_cast<juce::Button*> (child)->getButtonText() == title))) return result;
        if (auto* result = collectionControl<T> (*child, title)) return result;
    }
    return nullptr;
}

bool chooseOnlineMenuItem (const juce::String& title, const juce::String& submenu = {}, juce::StringArray* names = nullptr)
{
    const auto awaitMenu = [] (juce::Component* previous) -> juce::Component*
    {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
        while (juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            if (auto* menu = juce::Component::getCurrentlyModalComponent(); menu && menu != previous) return menu;
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        }
        return nullptr;
    };
    const auto press = [] (juce::Component* menu, const juce::String& label)
    {
        if (menu)
            for (auto* item : menu->getChildren())
                if (auto* accessible = item->getAccessibilityHandler(); accessible && accessible->getTitle() == label)
                    return accessible->getActions().invoke (juce::AccessibilityActionType::press);
        return false;
    };
    auto* menu = awaitMenu (nullptr);
    if (submenu.isNotEmpty())
        menu = press (menu, submenu) ? awaitMenu (menu) : nullptr;
    if (menu && names)
        for (auto* item : menu->getChildren())
            if (auto* accessible = item->getAccessibilityHandler()) names->add (accessible->getTitle());
    const auto pressed = press (menu, title);
    if (! pressed) juce::PopupMenu::dismissAllActiveMenus();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
    return pressed;
}

class CollectionPlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
};

class OnlineCollectionBrowsingTests final : public juce::UnitTest
{
public:
    OnlineCollectionBrowsingTests() : UnitTest ("Online collection browsing", "ui") {}
    void runTest() override
    {
        beginTest ("A declared collection catalogue returns charts and playlists with independent pagination");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        WavServer audio;
        juce::WaitableEvent entered, release;
        LoopbackHttp gate ([&] (juce::StreamingSocket& socket)
        {
            entered.signal(); release.wait (3000);
            LoopbackHttp::reply ("200 OK", "ready") (socket);
        });
        auto script = root.getChildFile ("collections.js");
        const auto code = juce::String (R"JS(
moonwake.register({name:'Collection fixture',version:'1',providers:[
  {id:'archive',name:'Field archive',actions:['collections','playlist','search','resolve'],qualities:['original']},
  {id:'cycle',name:'Cursor fixture',actions:['collections','playlist']},
  {id:'duplicates',name:'Identity fixture',actions:['collections','playlist']},
  {id:'legacy',name:'Search archive',actions:['search','playlist']},
  {id:'slow',name:'Delayed fixture',actions:['collections','playlist']}
]},async ({provider,action,params})=>{
  const track=id=>({id,title:id==='one'?'Night crossing':id==='two'?'Harbour lights':'Quiet morning',
    artists:['Field Ensemble'],album:'Harbour sessions',durationSeconds:183});
  if(action==='resolve')return {url:'AUDIO_URL',version:'fixture'};
  if(action==='collections'){
    if(params.limit!==50)throw Error('Missing bounded page size');
    if(provider==='slow')await new Promise((resolve,reject)=>moonwake.request('GATE_URL',{},error=>error?reject(error):resolve()));
    if(provider==='cycle')return {items:[{id:params.cursor?'second':'first',name:'Cursor page',kind:'chart'}],nextCursor:'again'};
    if(provider==='duplicates')return {items:[{id:'repeated',name:'Repeated set',kind:'playlist'}],nextCursor:params.cursor?null:'next'};
    return {items:params.cursor?[{id:'archive-set',name:'Archive sessions',kind:'playlist'}]:[
      {id:'weekly',name:'Weekly recordings',kind:'chart',description:'Recordings ordered by the archive'},
      {id:'evening',name:'Evening sessions',kind:'playlist'}],nextCursor:params.cursor?null:'more',total:3};
  }
  if(action==='playlist'){
    if(!['weekly','evening','archive-set'].includes(params.input))throw Error('Unknown stable collection ID');
    return {id:params.input,name:params.input==='weekly'?'Weekly recordings':'Evening sessions',
      items:params.cursor?[track('three')]:[track('one'),track('two')],nextCursor:params.cursor?null:'end',total:3};
  }
  return {items:[track('one')],nextCursor:null,total:1};
})
)JS").replace ("AUDIO_URL", "http://127.0.0.1:" + juce::String (audio.listener.getBoundPort()) + "/music.wav")
             .replace ("GATE_URL", gate.address());
        expect (script.replaceWithText (code));
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        CollectionPlayer player (std::move (backend), scanner, root.getChildFile ("art"), root.getChildFile ("audio"),
            MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        const auto initialSetupChanges = device->setupChanges;
        auto& api = player.musicSources();
        const auto completed = [&]
        {
            const auto done = awaitCollections ([&] { return ! api.view().busy; });
            expect (done && api.view().error.isEmpty(), api.view().error);
            return done && api.view().error.isEmpty();
        };
        api.inspect (script);
        if (! completed() || ! api.view().inspected) return;
        expect (api.acceptInspected().wasOk());
        const auto id = api.view().configuration.importedSources.back().id;
        expect (api.setEnabled (id, true).wasOk());
        api.collections (id, "archive");
        if (! completed() || ! api.view().collections) return;
        expectEquals (static_cast<int> (api.view().collections->items.size()), 2);
        expect (! api.view().page);
        api.collections (id, "archive", true);
        if (! completed()) return;
        expectEquals (static_cast<int> (api.view().collections->items.size()), 3);
        expect (api.view().collections->nextCursor.isEmpty());
        const auto listing = api.view().collections;
        api.playlist (id, "archive", listing->items.front().id);
        if (! completed() || ! api.view().page) return;
        expectEquals (api.view().page->playlistId, juce::String ("weekly"));
        api.nextPage();
        if (! completed()) return;
        expect (api.view().collections == listing && api.view().page->items.size() == 1);
        api.previousPage();
        if (! completed()) return;

        beginTest ("Invalid collection continuations retain the last valid list");
        for (const auto* provider : { "cycle", "duplicates" })
        {
            api.collections (id, provider);
            if (! completed()) return;
            const auto valid = api.view().collections;
            api.collections (id, provider, true);
            expect (awaitCollections ([&] { return ! api.view().busy; }));
            expect (api.view().error.isNotEmpty() && api.view().collections == valid);
        }
        beginTest ("Superseded requests and disabled sources cannot publish collection data");
        api.collections (id, "slow");
        expect (entered.wait (3000));
        api.collections (id, "archive");
        release.signal();
        if (! completed()) return;
        expect (api.view().collections && api.view().collections->provider == "archive");
        api.collections (id, "slow");
        expect (api.setEnabled (id, false).wasOk());
        expect (! api.view().busy && ! api.view().collections);
        expect (api.setEnabled (id, true).wasOk());
        api.collections (id, "archive");
        if (! completed()) return;
        beginTest ("Installing another extension revision invalidates its collection list");
        expect (script.replaceWithText (code.replace ("version:'1'", "version:'2'")));
        api.inspect (script);
        if (! completed()) return;
        expect (api.acceptInspected (id).wasOk());
        expect (! api.view().collections && ! api.view().page);

        beginTest ("The Online page loads a selected category and exposes five actual table columns");
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        SkinLayoutHost* activeLayout = nullptr;
        bool dark = false;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            const auto name = style == "default" && activeLayout ? activeLayout->ancillaryStyleFor (target) : style;
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, name),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        TestUiRoot host;
        host.setLookAndFeel (&adapter);
        // TestUiRoot creates TestComponentPeer with no native handle or window operations.
        host.addToDesktop (0);
        host.setVisible (true);
        OnlineMusicPanel panel (player, adapter);
        expect (! api.view().busy && ! api.view().collections);
        panel.refresh();
        expect (! api.view().busy && ! api.view().collections);
        SkinComponentBindings bindings;
        std::vector<std::unique_ptr<juce::Component>> controls;
        double progress = 0;
        const std::map<juce::String, juce::String> navigationText {
            { "player.open", "Now Playing" }, { "library.open", "Library" }, { "library.online", "Online" },
            { "library.browseFavourites", "Favourites" }, { "library.back", "Back" },
            { "settings.open", "Settings" }, { "effects.open", "Effects" },
            { "player.fullscreen", "Full screen" }, { "player.mini", "Mini player" },
            { "player.appearance", "Dark appearance" }
        };
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            juce::Component* component;
            if (descriptor.kind == SkinComponentKind::onlineCatalog) component = &panel;
            else { controls.push_back (makeSkinTestControl (descriptor.kind, progress)); component = controls.back().get(); }
            if (auto* button = dynamic_cast<juce::Button*> (component))
            {
                if (const auto text = navigationText.find (descriptor.id); text != navigationText.end())
                    button->setButtonText (text->second);
                button->setToggleState (descriptor.id == "library.online", juce::dontSendNotification);
                if (descriptor.id == "library.back")
                {
                    button->setTitle ("Back to library");
                    button->setTooltip ("Back to library");
                }
            }
            if (auto* label = dynamic_cast<juce::Label*> (component))
                label->setText (descriptor.id == "app.brand.title" ? "Moonwake" : descriptor.id == "app.brand.eyebrow" ? "by Sam Kuler"
                    : descriptor.id == "library.breadcrumb" ? "Online catalogue" : juce::String {}, juce::dontSendNotification);
            if (component == &panel) host.addChildComponent (component);
            else host.addAndMakeVisible (component);
            expect (bindings.bind (descriptor.id, *component, report), report.toText());
        }
        SkinLayoutHost layout (manager, bindings);
        activeLayout = &layout;
        const auto apply = [&] (int width, bool useDark)
        {
            dark = useDark;
            host.setSize (width, width == 1240 ? 800 : 700);
            SkinLayoutState state; state.darkAppearance = dark;
            expect (layout.apply (SkinLayoutEntry::online, host.getLocalBounds(), 1, report,
                                  WorkspaceMode::listening, state, session), report.toText());
            bindings.find ("app.status")->setVisible (false);
            panel.refresh();
        };
        beginTest ("Hidden Online refreshes leave source work idle and showing loads collections once");
        panel.refresh();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
        expect (! api.view().busy && ! api.view().collections);
        host.removeChildComponent (&panel);
        host.addAndMakeVisible (panel);
        expect (awaitCollections ([&] { return api.view().collections && ! api.view().busy; }));
        if (! completed() || ! api.view().collections) return;
        const auto shownList = api.view().collections;
        const auto shownRevision = api.view().revision;
        panel.refresh(); panel.refresh();
        panel.setVisible (false); panel.refresh(); panel.setVisible (true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        expect (! api.view().busy && api.view().collections == shownList && api.view().revision == shownRevision);
        apply (1240, false);
        panel.refresh();
        auto* list = collectionControl<juce::ListBox> (panel, "Charts and playlists");
        auto* type = collectionControl<juce::ComboBox> (panel, "Collection type");
        auto* table = collectionControl<SourceItemTable> (panel, "Catalogue results");
        auto* providers = collectionControl<juce::ComboBox> (panel, "Catalogue provider and extension");
        expect (list && type && table && providers);
        if (! list || ! type || ! table || ! providers) return;
        expect (list->isVisible() && list->getListBoxModel()->getNumRows() == 2);
        type->setSelectedId (2, juce::sendNotificationSync);
        expectEquals (list->getListBoxModel()->getNumRows(), 1);
        list->selectRow (0);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->playlistId == "weekly");
        expectEquals (table->getHeader().getNumColumns (true), 5);
        for (int column = 0; column < 5; ++column)
            expectEquals (table->getHeader().getColumnIdOfIndex (column, true), std::array<int, 5> { 5, 1, 2, 4, 3 }[static_cast<size_t> (column)]);
        table->selectRow (0);
        const auto invoke = [&] (const char* title)
        {
            auto* button = collectionControl<juce::Button> (panel, title);
            expect (button && button->isVisible() && button->isEnabled(), title);
            if (button && button->isVisible() && button->isEnabled()) button->onClick();
        };
        MusicLibraryPanel browser (player, adapter);
        browser.showOnline();
        const auto catalogPage = api.view().page;
        invoke ("Add to queue");
        expectEquals (player.getPlaylist().size(), 1);
        expect (libraryTracks (player.getLibrary(), player.getPlaylist(), "all").empty());
        invoke ("Play selected track");
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        expect (player.getLoadedTrackId().isNotEmpty());
        browser.refresh();
        expect (browser.page() == MusicLibraryPanel::Page::online && api.view().page == catalogPage);
        expect (libraryTracks (player.getLibrary(), player.getPlaylist(), "all").empty());
        const auto recentlyPlayed = libraryTracks (player.getLibrary(), player.getPlaylist(), "history");
        expectEquals (static_cast<int> (recentlyPlayed.size()), 1);
        if (! recentlyPlayed.empty()) expectEquals (recentlyPlayed.front().source.identity(), catalogPage->items.front().track.source.identity());
        PlayerAppState playbackOnly;
        juce::String stateError;
        expect (player.captureStateSnapshot (playbackOnly, stateError), stateError);
        playbackOnly.playlist = {};
        const auto restored = AppStateStore::fromValueTree (AppStateStore::toValueTree (playbackOnly));
        expectEquals (static_cast<int> (restored.library.getTracks().size()), 1);
        expect (libraryTracks (restored.library, restored.playlist, "all").empty());
        expect (restored.library.getPlayHistory() == playbackOnly.library.getPlayHistory());
        invoke ("Save as new");
        if (! completed()) return;
        panel.refresh();
        expectEquals (static_cast<int> (player.getLibrary().getPlaylists().size()), 1);
        if (! player.getLibrary().getPlaylists().empty())
        {
            const auto& saved = player.getLibrary().getPlaylists().front();
            expect (saved.catalogSourceId == id && saved.catalogPlaylistId == "weekly" && saved.entries.size() == 3);
            expectEquals (static_cast<int> (libraryTracks (player.getLibrary(), player.getPlaylist(), "all").size()), 3);
        }
        expectEquals (device->setupChanges, initialSetupChanges);

        beginTest ("The collection sidebar and selected track fit supported window sizes and appearances");
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_COLLECTION_CAPTURES", {});
        if (captures.isNotEmpty()) expect (juce::File (captures).createDirectory().wasOk());
        for (const auto width : { 1040, 1240 })
            for (const auto useDark : { false, true })
            {
                apply (width, useDark);
                expect (list->getRight() < table->getX());
                expect (table->getWidth() >= 348 && table->getHeight() > table->getRowHeight() + table->getHeaderHeight());
                std::vector<juce::Button*> visibleButtons;
                for (auto* control : panel.getChildren())
                {
                    if (! control->isVisible() || dynamic_cast<UiContentTransition*> (control)) continue;
                    expect (panel.getLocalBounds().contains (control->getBounds()), control->getTitle());
                    if (auto* button = dynamic_cast<juce::Button*> (control)) visibleButtons.push_back (button);
                }
                for (size_t a = 0; a < visibleButtons.size(); ++a)
                {
                    expect (! visibleButtons[a]->getBounds().intersects (table->getBounds()), visibleButtons[a]->getTitle());
                    for (size_t b = a + 1; b < visibleButtons.size(); ++b)
                        expect (! visibleButtons[a]->getBounds().intersects (visibleButtons[b]->getBounds()),
                                visibleButtons[a]->getTitle() + " vs " + visibleButtons[b]->getTitle());
                }
                if (captures.isNotEmpty())
                {
                    auto file = juce::File (captures).getChildFile ("online-collections-" + juce::String (width) + (useDark ? "-dark.png" : "-light.png"));
                    auto stream = file.createOutputStream();
                    expect (stream && stream->setPosition (0) && stream->truncate().wasOk()
                        && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (host.getLocalBounds()), *stream),
                        "Write catalogue preview " + file.getFileName());
                }
            }
        beginTest ("Search-only catalogues retain search while releasing the collection sidebar width");
        for (int i = 0; i < providers->getNumItems(); ++i)
            if (providers->getItemText (i).startsWith ("Search archive")) providers->setSelectedItemIndex (i, juce::sendNotificationSync);
        panel.refresh();
        expect (! list->isVisible() && ! type->isVisible());
        auto* query = collectionControl<juce::TextEditor> (panel, "Search terms");
        expect (query != nullptr);
        if (query)
        {
            query->setText ("harbour");
            expect (awaitCollections ([&]
            {
                const auto* search = collectionControl<juce::Button> (panel, "Search catalogue");
                return search && search->isEnabled();
            }));
            invoke ("Search catalogue");
            if (! completed()) return;
            panel.refresh();
            expect (api.view().page && api.view().page->provider == "legacy" && api.view().page->items.size() == 1);
            expect (! api.searchHistory().entries().empty());
            if (api.searchHistory().entries().empty()) return;
            const auto saved = api.searchHistory().entries().front();
            for (int i = 0; i < providers->getNumItems(); ++i)
                if (providers->getItemText (i).startsWith ("Cursor fixture"))
                    providers->setSelectedItemIndex (i, juce::sendNotificationSync);
            if (! completed()) return;
            panel.refresh();
            auto* historyEditor = dynamic_cast<SearchHistoryEditor*> (query);
            expect (historyEditor && historyEditor->isEnabled() && historyEditor->isReadOnly());
            if (! historyEditor) return;
            expect (historyEditor->keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
            expect (chooseOnlineMenuItem (saved.query + "  (" + historyEditor->describe (saved) + ")"));
            if (! completed()) return;
            panel.refresh();
            expect (api.view().page && api.view().page->provider == "legacy" && api.view().page->input == saved.query);
        }
        host.setLookAndFeel (nullptr);
        verifyCellContexts();
    }

    void verifyCellContexts()
    {
        beginTest ("Third-party index, artist, album and duration renderers receive their actual cell and row contexts");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        expect (foundation != nullptr, report.toText());
        if (! foundation) return;
        const auto bytes = [] (const juce::String& text) { return juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8()); };
        const auto rendererFor = [] (bool rowContext)
        {
            auto document = juce::JSON::parse (R"({"apiVersion":1,"target":"label","layers":[]})");
            const juce::String common = rowContext
                ? "row.index == 0 and row.selected and row.available and not row.playing and not row.animating and "
                  "row.playbackSeconds == 0 and not row.favourite and row.dropEdge == 0 and value.normalized == 0 and "
                  "row.title == 'Title' and row.location == 'Artist' and row.artist == 'Artist' and row.album == 'Album' and "
                  "row.duration == '3:03' and not state.focused and " : juce::String {};
            const std::array<std::tuple<const char*, const char*, const char*>, 4> cells {{
                { "index", "1", "#11AA22FF" }, { "artist", "Artist", "#11AACCFF" },
                { "album", "Album", "#2244EEFF" }, { "duration", "3:03", "#EE8822FF" }
            }};
            for (const auto& [column, text, colour] : cells)
            {
                auto layer = juce::JSON::parse (R"({"id":"cell","type":"rect","frame":{"anchor":"bounds"},"fill":"#FFFFFFFF","visible":{"$expr":"true"}})");
                layer.getDynamicObject()->setProperty ("id", column);
                layer.getDynamicObject()->setProperty ("fill", colour);
                layer["visible"].getDynamicObject()->setProperty ("$expr", common
                    + (rowContext ? "column.id == '" + juce::String (column) + "' and " : juce::String {})
                    + "text.primary == '" + juce::String (text) + "'");
                document["layers"].getArray()->add (layer);
            }
            return juce::JSON::toString (document);
        };
        for (const bool legacy : { false, true })
        {
            auto index = juce::JSON::parse (R"({"table":{"fixture":{"renderer":"components/table.json","slots":{"row.surface":"surface.blank","cell.duration":"label.context"}}},"label":{"default":"components/generic.json","context":"components/context.json"},"surface":{"blank":"components/surface.json"}})");
            if (! legacy)
                for (const auto* slot : { "cell.index", "cell.artist", "cell.album" })
                    index["table"]["fixture"]["slots"].getDynamicObject()->setProperty (slot, "label.context");
            std::vector<SkinPackage::EmbeddedFile> files {
                { "manifest.json", bytes (R"({"skinApi":1,"id":"com.example.collection-cells","name":"Collection cells","version":"1.0.0","author":{"name":"Tests"},"minAppVersion":"0.13.0","extends":"builtin.foundation","capabilities":["renderers"],"entrypoints":{"components":"components/index.json"}})") },
                { "components/index.json", bytes (juce::JSON::toString (index)) },
                { "components/table.json", bytes (R"({"apiVersion":1,"target":"table","layers":[{"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#00000000"}]})") },
                { "components/surface.json", bytes (R"({"apiVersion":1,"target":"surface","layers":[{"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#00000000"}]})") },
                { "components/context.json", bytes (rendererFor (true)) },
                { "components/generic.json", bytes (rendererFor (false)) }
            };
            const auto package = SkinPackage::fromEmbedded ("com.example.collection-cells", std::move (files), report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect (skin != nullptr, report.toText());
            if (! skin) return;
            struct Faults final : SkinRuntimeFaultSink
            {
                juce::StringArray errors;
                void reportRenderFault (const SkinDiagnostic& diagnostic, SkinRenderStatus status) override
                { if (status != SkinRenderStatus::ok) errors.add (diagnostic.message); }
            } faults;
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
            {
                return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target,
                    target == SkinRenderTarget::table && style == "default" ? "table.fixture" : style), nullptr, &faults, true };
            }, renderer);
            TestUiRoot host;
            host.setLookAndFeel (&adapter);
            host.setSize (720, 180);
            // The fixture peer has no native window, activation or keyboard focus operations.
            host.addToDesktop (0);
            host.setVisible (true);
            SourceItemTable table (adapter, "Title", "Artist", "Time");
            table.getHeader().addColumn ("Album", 4, 150, 70, -1);
            table.showPageRowNumbers();
            table.rowCount = [] { return 1; };
            table.row = [] (int) { return SourceItemTable::Row { "Title", "Artist", "3:03", "Album", {} }; };
            host.addAndMakeVisible (table);
            table.setBounds (10, 10, 700, 150);
            table.updateContent();
            table.selectRow (0);
            table.getProperties().set (JuceSkinAdapter::focusVisibleProperty, false);
            table.grabKeyboardFocus();
            expect (table.hasKeyboardFocus (true));
            expect (! JuceSkinAdapter::hasVisibleKeyboardFocus (table, true));
            const auto image = table.createComponentSnapshot (table.getLocalBounds());
            const std::array<std::pair<int, juce::Colour>, 4> expected {{
                { 5, juce::Colour (0xff11aa22) }, { 2, juce::Colour (0xff11aacc) },
                { 4, juce::Colour (0xff2244ee) }, { 3, juce::Colour (0xffee8822) }
            }};
            for (const auto& [column, colour] : expected)
            {
                const auto centre = table.getCellPosition (column, 0, true).getCentre();
                expect (image.getPixelAt (centre.x, centre.y) == colour,
                        juce::String (legacy ? "Legacy fallback column " : "Explicit renderer column ") + juce::String (column));
            }
            expect (faults.errors.isEmpty(), faults.errors.joinIntoString ("\n"));
            host.setLookAndFeel (nullptr);
        }
    }
};
static OnlineCollectionBrowsingTests onlineCollectionBrowsingTests;
class OnlineCataloguePlaybackTests final : public juce::UnitTest
{
public:
    OnlineCataloguePlaybackTests() : UnitTest ("Online catalogue playback", "ui") {}
    void runTest() override
    {
        beginTest ("A real double click plays the current page from the clicked occurrence once");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-online-queue-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        WavServer first (144000), second (4800, 48000, 3000), last (4800, 48000, 6000);
        first.hold = true;
        const juce::ScopeGuard release ([&] { first.hold = false; });
        const auto script = root.getChildFile ("catalogue.js");
        const auto source = juce::String (R"JS(
moonwake.register({name:'Queue fixture',version:'1',providers:[
 {id:'archive',name:'Recordings',actions:['search','playlist','resolve']}]},async ({action,params})=>{
 if(action==='resolve')return {url:params.id==='two'?'SECOND':params.id==='last'?'LAST':'FIRST',version:'1'};
 const track=id=>({id,title:id,artists:['Fixture'],album:'Fixture recordings',durationSeconds:id==='one'?3:0.1});
 return {id:'ordered',name:'Ordered recordings',items:params.cursor?[track('later')]:
  [track('before'),track('one'),track('two'),track('one'),track('last')],nextCursor:params.cursor?null:'next',total:6};
});
)JS").replace ("FIRST", first.resource().url.toString (true))
      .replace ("SECOND", second.resource().url.toString (true))
      .replace ("LAST", last.resource().url.toString (true));
        expect (script.replaceWithText (source));
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        CollectionPlayer player (std::move (backend), scanner, root.getChildFile ("art"), root.getChildFile ("audio"),
            MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        auto& api = player.musicSources();
        const auto completed = [&]
        {
            const auto done = awaitCollections ([&] { return ! api.view().busy; });
            expect (done && api.view().error.isEmpty(), api.view().error);
            return done && api.view().error.isEmpty();
        };
        api.inspect (script);
        if (! completed() || ! api.view().inspected) return;
        expect (api.acceptInspected().wasOk());
        const auto id = api.view().configuration.importedSources.front().id;
        expect (api.setEnabled (id, true).wasOk());
        api.playlist (id, "archive", "ordered");
        if (! completed() || ! api.view().page) return;
        const auto page = api.view().page;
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
        TestUiRoot host;
        host.setLookAndFeel (&adapter); host.setSize (1000, 600); host.addToDesktop (0); host.setVisible (true);
        const juce::ScopeGuard clearLookAndFeel ([&] { host.setLookAndFeel (nullptr); });
        OnlineMusicPanel panel (player, adapter);
        host.addAndMakeVisible (panel); panel.setBounds (host.getLocalBounds()); panel.refresh();
        auto* table = collectionControl<SourceItemTable> (panel, "Catalogue results");
        expect (table != nullptr);
        if (! table) return;
        int activations = 0;
        auto activate = table->activate;
        table->activate = [&] (int row) { ++activations; activate (row); };
        auto time = juce::Time::currentTimeMillis();
        const auto point = host.getLocalPoint (table, table->getCellPosition (1, 1, true).getCentre()).toFloat();
        auto* peer = host.getPeer();
        const auto click = [&] (juce::int64 at)
        {
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, at);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point,
                juce::ModifierKeys::leftButtonModifier, 0, 0, at + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, at + 2);
        };
        click (time);
        expectEquals (player.getPlaylist().size(), 0, "Selecting a row leaves playback unchanged");
        click (time + 40);
        expectEquals (activations, 1);
        expectEquals (table->getSelectedRow(), 1);
        expectEquals (player.getPlaylist().size(), 5);
        expectEquals (player.getPlaylist().getSelectedIndex(), 1);
        expect (player.getViewState().loading);
        expectEquals (static_cast<int> (player.getPlaybackQueue().size()), 4);
        expect (api.view().page == page && ! api.view().busy, "Playback retains the current bounded catalogue page");
        expectEquals (second.requests.load(), 0);
        expectEquals (last.requests.load(), 0);
        if (player.getPlaylist().size() != 5) return;
        const auto queue = player.getPlaylist().getTracks();
        for (size_t i = 0; i < queue.size(); ++i)
            expectEquals (queue[i].source.itemId, page->items[i].track.source.itemId);
        expect (queue[1].id != queue[3].id && queue[1].libraryId == queue[3].libraryId,
                "Repeated playlist recordings retain distinct queue occurrences");

        beginTest ("Return during remote preparation keeps one page and one current occurrence");
        expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (activations, 2);
        expectEquals (player.getPlaylist().size(), 5);
        expectEquals (static_cast<int> (player.getPlaybackQueue().size()), 4);
        first.hold = false;
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        expect (player.isPlaying());
        const auto playbackQueue = player.getPlaylist().getTracks();
        expectEquals (player.getLoadedTrackId(), playbackQueue[1].id);
        expectEquals (static_cast<int> (player.getPlaybackQueue().size()), 4);
        expectEquals (last.requests.load(), 0, "Distant page entries are not resolved eagerly");

        beginTest ("Natural completion reads the next remote recording and retains repeated playlist positions");
        juce::AudioBuffer<float> pcm (2, 256);
        for (const auto index : { 2, 3, 4 })
        {
            bool heard = false;
            expect (awaitCollections ([&]
            {
                device->render (pcm);
                player.synchronizePlayback();
                if (player.getLoadedTrackId() == playbackQueue[static_cast<size_t> (index)].id && pcm.getMagnitude (0, 256) > 0)
                    heard = true;
                return heard;
            }), "Expected audio from queue position " + juce::String (index));
            expectEquals (player.getPlaylist().getSelectedIndex(), index);
        }
        expect (second.requests.load() > 0 && last.requests.load() > 0);
        expect (awaitCollections ([&]
        {
            device->render (pcm); player.synchronizePlayback();
            return ! player.isPlaying();
        }));
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        expect (api.view().page == page && ! api.view().busy);

        beginTest ("Repeat all shows each queue occurrence once while retaining a repeated recording");
        player.setRepeatMode (RepeatMode::all);
        table->selectRow (1);
        expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        const auto checkCycle = [&]
        {
            const auto visible = player.getPlaybackQueue();
            expectEquals (static_cast<int> (visible.size()), 5);
            std::unordered_set<std::string> occurrenceIds;
            for (const auto& item : visible) occurrenceIds.insert (item.track.id.toStdString());
            expectEquals (static_cast<int> (occurrenceIds.size()), 5);
            expectEquals (static_cast<int> (std::count_if (visible.begin(), visible.end(), [] (const auto& item)
                { return item.track.source.itemId == "one"; })), 2);
        };
        checkCycle();
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        checkCycle();
        table->selectRow (4);
        expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        const auto wrappedId = player.getPlaylist().getTrack (0)->id;
        expect (awaitCollections ([&]
        {
            device->render (pcm); player.synchronizePlayback();
            return player.getLoadedTrackId() == wrappedId && pcm.getMagnitude (0, 256) > 0;
        }), "The last remote recording continues into the next repeat cycle");
        expect (player.isPlaying());
        checkCycle();
        expect (player.setPlaying (false));

        beginTest ("A later page starts from its own first row and explicit enqueue remains additive");
        api.nextPage();
        if (! completed()) return;
        panel.refresh();
        table->selectRow (0);
        expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (player.getPlaylist().size(), 1);
        expectEquals (player.getPlaylist().getTrack (0)->source.itemId, juce::String ("later"));
        expectEquals (static_cast<int> (player.getPlaybackQueue().size()), 1);
        auto* enqueue = collectionControl<juce::Button> (panel, "Add to queue");
        expect (enqueue && enqueue->isEnabled());
        if (enqueue && enqueue->isEnabled()) enqueue->onClick();
        expectEquals (player.getPlaylist().size(), 2);
        expect (player.getPlaylist().getTrack (0)->id != player.getPlaylist().getTrack (1)->id);
        expectEquals (static_cast<int> (player.getPlaybackQueue().size()), 2);
        beginTest ("Online modifier selection and select all feed ordered bulk queue actions");
        api.previousPage();
        if (! completed()) return;
        panel.refresh();
        const auto selectionPage = api.view().page;
        player.clearPlaylist();
        const auto clickRow = [&] (juce::TableListBox& list, int row, int modifiers = 0, int interval = 1000)
        {
            const juce::ScopedValueSetter<juce::ModifierKeys> heldModifiers (
                juce::ModifierKeys::currentModifiers, juce::ModifierKeys (modifiers));
            time += interval;
            const auto position = host.getLocalPoint (&list, list.getCellPosition (1, row, true).getCentre()).toFloat();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, modifiers, 0, 0, time);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position,
                modifiers | juce::ModifierKeys::leftButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, modifiers, 0, 0, time + 2);
        };
        clickRow (*table, 1);
        clickRow (*table, 3, juce::ModifierKeys::shiftModifier);
        expectEquals (table->getNumSelectedRows(), 3);
        expect (table->isRowSelected (1) && table->isRowSelected (2) && table->isRowSelected (3));
        clickRow (*table, 4, juce::ModifierKeys::commandModifier);
        clickRow (*table, 2, juce::ModifierKeys::commandModifier);
        expectEquals (table->getNumSelectedRows(), 3);
        expect (table->isRowSelected (1) && table->isRowSelected (3) && table->isRowSelected (4));
        auto* playButton = collectionControl<juce::Button> (panel, "Play");
        auto* linkButton = collectionControl<juce::Button> (panel, "Open source link");
        expect (enqueue && enqueue->isEnabled() && playButton && playButton->isEnabled());
        expect (linkButton && ! linkButton->isEnabled());
        if (! enqueue || ! playButton) return;
        enqueue->onClick();
        expectEquals (player.getPlaylist().size(), 3);
        if (player.getPlaylist().size() == 3)
        {
            expectEquals (player.getPlaylist().getTrack (0)->source.itemId, juce::String ("one"));
            expectEquals (player.getPlaylist().getTrack (1)->source.itemId, juce::String ("one"));
            expectEquals (player.getPlaylist().getTrack (2)->source.itemId, juce::String ("last"));
            expect (player.getPlaylist().getTrack (0)->id != player.getPlaylist().getTrack (1)->id);
        }
        playButton->onClick();
        expectEquals (player.getPlaylist().size(), 3, "Play selection uses every selected occurrence in visible order");
        expectEquals (player.getPlaylist().getSelectedIndex(), 0);
        table->grabKeyboardFocus();
        expect (peer->handleKeyPress (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0)));
        expectEquals (table->getNumSelectedRows(), 5, "Select all remains within the loaded page");
        player.clearPlaylist();
        enqueue->onClick();
        expectEquals (player.getPlaylist().size(), 5);
        expect (api.view().page == selectionPage && ! api.view().busy);

        beginTest ("Return starts from the last selected row while text select all stays in the search field");
        clickRow (*table, 1);
        clickRow (*table, 3, juce::ModifierKeys::shiftModifier);
        expect (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (player.getPlaylist().size(), 5);
        expectEquals (player.getPlaylist().getSelectedIndex(), 3);
        auto* searchText = collectionControl<juce::TextEditor> (panel, "Search terms");
        expect (searchText != nullptr);
        if (searchText)
        {
            searchText->setText ("selected search text", false);
            searchText->grabKeyboardFocus();
            expect (peer->handleKeyPress (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0)));
            expectEquals (searchText->getHighlightedRegion().getLength(), searchText->getText().length());
            expectEquals (table->getNumSelectedRows(), 3);
        }
        player.clearPlaylist();

        beginTest ("Saved playlists retain modifier selection and apply Delete to visible selected occurrences");
        panel.setVisible (false);
        MusicLibraryPanel libraryPanel (player, adapter);
        libraryPanel.addTo (host);
        const auto saved = player.createSavedPlaylist ("Selection fixture");
        expect (player.addTracksToSavedPlaylist (saved, { queue[0].libraryId, queue[1].libraryId,
                                                        queue[1].libraryId, queue[4].libraryId }));
        libraryPanel.selectCollection ("playlist:" + saved);
        auto& libraryTable = dynamic_cast<juce::TableListBox&> (libraryPanel.tableControl());
        libraryTable.setBounds (0, 80, 900, 400);
        clickRow (libraryTable, 0);
        clickRow (libraryTable, 2, juce::ModifierKeys::shiftModifier);
        expectEquals (libraryTable.getNumSelectedRows(), 3);
        clickRow (libraryTable, 3, juce::ModifierKeys::commandModifier);
        clickRow (libraryTable, 1, juce::ModifierKeys::commandModifier);
        expectEquals (libraryTable.getNumSelectedRows(), 3);
        expect (libraryTable.isRowSelected (0) && libraryTable.isRowSelected (2) && libraryTable.isRowSelected (3));
        clickRow (libraryTable, 1);
        clickRow (libraryTable, 2, juce::ModifierKeys::shiftModifier);
        expect (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (player.getPlaylist().size(), 4);
        expectEquals (player.getPlaylist().getSelectedIndex(), 2, "Return keeps the selected duplicate's own occurrence");
        const auto originalEntries = player.getLibrary().getPlaylist (saved)->entries;
        expect (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::deleteKey)));
        const auto retained = player.getLibrary().getPlaylist (saved)->entries;
        expect (retained == std::vector<PlaylistEntry> { originalEntries[0], originalEntries[3] });
        libraryPanel.setQuery ("last");
        libraryTable.grabKeyboardFocus();
        expect (peer->handleKeyPress (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0)));
        expectEquals (libraryTable.getNumSelectedRows(), 1);
        expect (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::deleteKey)));
        expect (player.getLibrary().getPlaylist (saved)->entries == std::vector<PlaylistEntry> { originalEntries[0] });
        player.clearPlaylist();

    }
};
static OnlineCataloguePlaybackTests onlineCataloguePlaybackTests;

class OnlineTrackActionsAndContextMenuTests final : public juce::UnitTest
{
public:
    OnlineTrackActionsAndContextMenuTests() : UnitTest ("Online track actions and context menu", "ui") {}
    void runTest() override
    {
        beginTest ("Online single/multi-select Add to playlist, New playlist, Play next, Library and Favourites actions");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-online-actions-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        WavServer audio (4800, 48000, 2000);
        const auto script = root.getChildFile ("actions.js");
        const auto source = juce::String (R"JS(
moonwake.register({name:'Actions fixture',version:'1',providers:[
 {id:'archive',name:'Recordings',actions:['search','playlist','collections','resolve']}]},async ({action,params})=>{
 if(action==='resolve')return {url:'AUDIO_URL',version:'1'};
 if(action==='collections')return {items:[{id:'ordered',name:'Ordered recordings',kind:'playlist'}],nextCursor:null,total:1};
 const track=id=>({id,title:'Track ' + id,artists:['Fixture'],album:'Fixture recordings',durationSeconds:120});
 return {id:'ordered',name:'Ordered recordings',items:params.cursor?[track('later')]:
  [track('before'),track('one'),track('two'),track('one'),track('last')],nextCursor:params.cursor?null:'next',total:6};
});
)JS").replace ("AUDIO_URL", audio.resource().url.toString (true));
        expect (script.replaceWithText (source));
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        CollectionPlayer player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"), root.getChildFile ("audio"),
            MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        auto& api = player.musicSources();
        const auto completed = [&]
        {
            const auto done = awaitCollections ([&] { return ! api.view().busy; });
            expect (done && api.view().error.isEmpty(), api.view().error);
            return done && api.view().error.isEmpty();
        };
        api.inspect (script);
        if (! completed() || ! api.view().inspected) return;
        expect (api.acceptInspected().wasOk());
        const auto sourceId = api.view().configuration.importedSources.front().id;
        expect (api.setEnabled (sourceId, true).wasOk());
        api.collections (sourceId, "archive");
        if (! completed()) return;
        api.playlist (sourceId, "archive", "ordered");
        if (! completed() || ! api.view().page) return;

        const auto roadTripId = player.createSavedPlaylist ("Road trip");
        expect (roadTripId.isNotEmpty());
        SmartPlaylistRules smartRules;
        smartRules.rules.push_back ({ SmartPlaylistField::favourite, SmartPlaylistOperator::equals, {}, 0.0, true });
        const auto smartId = player.createSmartPlaylist ("Smart favourites", smartRules);
        expect (smartId.isNotEmpty());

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
        TestUiRoot host;
        host.setLookAndFeel (&adapter);
        host.setSize (1050, 580);
        host.addToDesktop (0);
        host.setVisible (true);
        const juce::ScopeGuard clearLookAndFeel ([&] { host.removeFromDesktop(); host.setLookAndFeel (nullptr); });
        OnlineMusicPanel panel (player, adapter);
        host.addAndMakeVisible (panel);
        panel.setBounds (host.getLocalBounds());
        panel.refresh();

        auto* table = collectionControl<SourceItemTable> (panel, "Catalogue results");
        auto* enqueue = collectionControl<juce::Button> (panel, "Add to queue");
        auto* addToPlaylist = collectionControl<juce::Button> (panel, "Add to playlist");
        auto* save = collectionControl<juce::Button> (panel, "Save as new");
        auto* more = collectionControl<juce::Button> (panel, "Actions");
        auto* status = collectionControl<juce::Label> (panel, "Online catalogue status");
        expect (table && enqueue && addToPlaylist && save && more && status);
        if (! table || ! enqueue || ! addToPlaylist || ! save || ! more || ! status) return;
        expect (addToPlaylist->isVisible() && ! addToPlaylist->isEnabled());

        auto time = juce::Time::currentTimeMillis();
        auto* peer = host.getPeer();
        const auto clickRow = [&] (int row, int modifiers = 0)
        {
            const juce::ScopedValueSetter<juce::ModifierKeys> heldModifiers (
                juce::ModifierKeys::currentModifiers, juce::ModifierKeys (modifiers));
            time += 1000;
            const auto position = host.getLocalPoint (table, table->getCellPosition (1, row, true).getCentre()).toFloat();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, modifiers, 0, 0, time);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position,
                modifiers | juce::ModifierKeys::leftButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, modifiers, 0, 0, time + 2);
        };
        const auto rightClickRow = [&] (int row)
        {
            time += 1000;
            const auto position = host.getLocalPoint (table, table->getCellPosition (1, row, true).getCentre()).toFloat();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, {}, 0, 0, time);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position,
                juce::ModifierKeys::rightButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, {}, 0, 0, time + 2);
        };

        // 1. Single selection -> Add to playlist menu excludes smart playlists and adds track in order
        table->selectRow (0);
        expect (addToPlaylist->isEnabled());
        addToPlaylist->onClick();
        juce::StringArray playlistMenuNames;
        expect (chooseOnlineMenuItem ("Road trip", {}, &playlistMenuNames));
        expect (playlistMenuNames.contains ("Road trip"), playlistMenuNames.joinIntoString (", "));
        expect (! playlistMenuNames.contains ("Smart favourites"), "Smart playlists must not be listed in Add to playlist");
        expect (playlistMenuNames.contains (juce::String::fromUTF8 ("New playlist…")), playlistMenuNames.joinIntoString (", "));
        const auto playlistItemIds = [&] (const juce::String& playlistId)
        {
            juce::StringArray ids;
            if (const auto* saved = player.getLibrary().getPlaylist (playlistId))
                for (const auto& entry : saved->entries)
                    if (const auto* track = player.getLibrary().getTrack (entry.trackId)) ids.add (track->source.itemId);
            return ids;
        };
        expect (playlistItemIds (roadTripId) == juce::StringArray { "before" });
        expect (status->getText().contains ("Added 1 track to Road trip"), status->getText());

        // 2. Multi-selection with duplicate track -> Add to playlist preserves order and duplicates
        clickRow (1);
        clickRow (3, juce::ModifierKeys::commandModifier);
        clickRow (4, juce::ModifierKeys::commandModifier);
        expectEquals (table->getNumSelectedRows(), 3);
        addToPlaylist->onClick();
        expect (chooseOnlineMenuItem ("Road trip"));
        expect (playlistItemIds (roadTripId) == juce::StringArray { "before", "one", "one", "last" });
        if (const auto* saved = player.getLibrary().getPlaylist (roadTripId); saved && saved->entries.size() == 4)
        {
            expect (saved->entries[1].id != saved->entries[2].id && saved->entries[1].trackId == saved->entries[2].trackId,
                    "Duplicate selected catalogue occurrences remain distinct playlist entries");
        }
        expect (status->getText().contains ("Added 3 tracks to Road trip"), status->getText());

        // 3. Actions menu -> Add to existing playlist
        table->selectRow (2);
        more->onClick();
        expect (chooseOnlineMenuItem ("Road trip", "Add to playlist"));
        expect (playlistItemIds (roadTripId) == juce::StringArray { "before", "one", "one", "last", "two" });

        // 4. New playlist… creates a new regular playlist with selected tracks in order
        clickRow (0);
        clickRow (2, juce::ModifierKeys::commandModifier);
        expectEquals (table->getNumSelectedRows(), 2);
        const auto playlistsBeforeNew = static_cast<int> (player.getLibrary().getPlaylists().size());
        addToPlaylist->onClick();
        expect (chooseOnlineMenuItem (juce::String::fromUTF8 ("New playlist…")));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylists().size()), playlistsBeforeNew + 1);
        if (static_cast<int> (player.getLibrary().getPlaylists().size()) == playlistsBeforeNew + 1)
        {
            const auto& created = player.getLibrary().getPlaylists().back();
            expect (! created.smartRules.has_value());
            expect (created.name.startsWith ("New playlist"), created.name);
            expect (playlistItemIds (created.id) == juce::StringArray { "before", "two" });
        }
        expect (status->getText().contains ("Added 2 tracks to New playlist"), status->getText());

        // 5. Play next, Add to library, Add to favourites
        player.clearPlaylist();
        table->selectRow (0);
        enqueue->onClick();
        table->selectRow (4);
        enqueue->onClick();
        expect (player.selectTrack (0));
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        expectEquals (player.getPlaylist().size(), 2);
        table->selectRow (2);
        more->onClick();
        expect (chooseOnlineMenuItem ("Play next"));
        expectEquals (player.getPlaylist().size(), 3);
        if (player.getPlaylist().size() == 3)
        {
            expectEquals (player.getPlaylist().getTrack (0)->source.itemId, juce::String ("before"));
            expectEquals (player.getPlaylist().getTrack (1)->source.itemId, juce::String ("two"));
            expectEquals (player.getPlaylist().getTrack (2)->source.itemId, juce::String ("last"));
        }
        expect (status->getText().contains ("Queued 1 track to play next"), status->getText());

        api.nextPage();
        if (! completed() || ! api.view().page) return;
        panel.refresh();
        const auto laterSource = api.view().page->items.front().track.source;
        expect (player.getLibrary().findTrackBySource (laterSource) == nullptr);
        table->selectRow (0);
        more->onClick();
        expect (chooseOnlineMenuItem ("Add to library"));
        const auto* laterInLibrary = player.getLibrary().findTrackBySource (laterSource);
        const auto laterLibraryId = laterInLibrary ? laterInLibrary->id : juce::String {};
        expect (laterLibraryId.isNotEmpty() && ! player.getLibrary().isFavourite (laterLibraryId));
        expect (status->getText().contains ("Added 1 track to library"), status->getText());
        more->onClick();
        expect (chooseOnlineMenuItem ("Add to favourites"));
        expect (laterLibraryId.isNotEmpty() && player.getLibrary().isFavourite (laterLibraryId));
        expect (status->getText().contains ("Added 1 track to favourites"), status->getText());

        // 6. Right-click context menu preserves multi-selection on selected row and selects unselected row
        beginTest ("Right-click context menu preserves multi-selection and selects unselected rows");
        api.previousPage();
        if (! completed() || ! api.view().page) return;
        panel.refresh();
        clickRow (1);
        clickRow (3, juce::ModifierKeys::commandModifier);
        expectEquals (table->getNumSelectedRows(), 2);
        rightClickRow (3);
        expectEquals (table->getNumSelectedRows(), 2);
        expect (table->isRowSelected (1) && table->isRowSelected (3));
        expect (chooseOnlineMenuItem ("Add to favourites"));
        const auto* oneTrack = player.getLibrary().findTrackBySource (api.view().page->items[1].track.source);
        expect (oneTrack != nullptr && player.getLibrary().isFavourite (oneTrack->id));

        const auto roadTripCountBefore = static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size());
        rightClickRow (0);
        expectEquals (table->getNumSelectedRows(), 1);
        expect (table->isRowSelected (0));
        expect (chooseOnlineMenuItem ("Road trip", "Add to playlist"));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size()), roadTripCountBefore + 1);
        expectEquals (playlistItemIds (roadTripId)[roadTripCountBefore], juce::String ("before"));

        // 7. Stale menu selections after page change are safely ignored
        beginTest ("Stale Add to playlist and context menu selections are ignored after page change");
        const auto countBeforeStale = static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size());
        table->selectRow (0);
        addToPlaylist->onClick();
        api.nextPage();
        if (! completed()) return;
        expect (chooseOnlineMenuItem ("Road trip"));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size()), countBeforeStale,
                      "A stale Add to playlist menu from an old page must not modify the playlist");
        panel.refresh();
        const auto playlistsBeforeStale = static_cast<int> (player.getLibrary().getPlaylists().size());
        rightClickRow (0);
        api.previousPage();
        if (! completed()) return;
        expect (chooseOnlineMenuItem (juce::String::fromUTF8 ("New playlist…"), "Add to playlist"));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylists().size()), playlistsBeforeStale,
                      "A stale context menu from an old page must not create a playlist");
        panel.refresh();

        // 8. Bounds and pairwise non-overlap across standard, wide, and compact sizes
        beginTest ("Online action bar stays within bounds without overlap across standard and compact sizes");
        expect (save->isVisible() && save->isEnabled());
        save->onClick();
        if (! completed()) return;
        panel.refresh();
        for (const auto size : { juce::Point<int> (1240, 800), juce::Point<int> (1040, 700),
                                 juce::Point<int> (850, 480), juce::Point<int> (440, 248) })
        {
            host.setSize (size.x, size.y);
            panel.setBounds (host.getLocalBounds());
            panel.refresh();
            std::vector<juce::Button*> visibleButtons;
            for (auto* child : panel.getChildren())
            {
                if (! child->isVisible() || dynamic_cast<UiContentTransition*> (child)) continue;
                expect (panel.getLocalBounds().contains (child->getBounds()) && ! child->getBounds().isEmpty(),
                        juce::String (size.x) + "x" + juce::String (size.y) + " " + child->getTitle());
                if (auto* button = dynamic_cast<juce::Button*> (child)) visibleButtons.push_back (button);
            }
            for (size_t a = 0; a < visibleButtons.size(); ++a)
            {
                expect (! visibleButtons[a]->getBounds().intersects (table->getBounds()), visibleButtons[a]->getTitle());
                for (size_t b = a + 1; b < visibleButtons.size(); ++b)
                    expect (! visibleButtons[a]->getBounds().intersects (visibleButtons[b]->getBounds()),
                            visibleButtons[a]->getTitle() + " vs " + visibleButtons[b]->getTitle());
            }
            if (size.x == 440) expect (! addToPlaylist->isVisible() && more->isVisible());
            else expect (addToPlaylist->isVisible() && more->isVisible());
        }
        player.setPlaying (false);
        player.clearPlaylist();
    }
};
static OnlineTrackActionsAndContextMenuTests onlineTrackActionsAndContextMenuTests;

class OnlineArtistAlbumNavigationUiTests final : public juce::UnitTest
{
public:
    OnlineArtistAlbumNavigationUiTests() : UnitTest ("Online artist and album browsing UI", "ui") {}
    void runTest() override
    {
        beginTest ("Artist songs, artist albums, album tracklist, back navigation and search fallback work end to end");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-online-artist-album-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        WavServer audio (4800, 48000, 2000);
        const auto script = root.getChildFile ("browse.js");
        const auto source = juce::String (R"JS(
moonwake.register({name:'Browse fixture',version:'1',providers:[
 {id:'rich',name:'Rich archive',actions:['search','artist','album','resolve'],qualities:['wav']},
 {id:'basic',name:'Search only',actions:['search']}
]}, async ({provider,action,params}) => {
 if(action==='resolve') return {url:'AUDIO_URL',version:'1'};
 const track=(id,title,album,albumId)=>({
   id, title, artists:['Northbound'], album, durationSeconds:210,
   artistRefs:[{id:'art.north',name:'Northbound'}],
   albumRef:albumId?{id:albumId,name:album}:undefined
 });
 if(provider==='basic') {
   if(params.query==='duet') return {items:[{id:'duet',title:'Night Tapes',artists:['Northbound','\u5317\u5cb8\u4e50\u56e2'],album:'Session '.repeat(32),durationSeconds:180}],nextCursor:null};
   return {items:[{id:'s1',title:'Found for ' + params.query,artists:['Northbound'],album:'Night Tapes',durationSeconds:180}],nextCursor:null,total:1};
 }
 if(action==='search') {
   if(params.query==='long list') return {items:Array.from({length:50},(_,i)=>track('long'+i,'Track '+i,'Harbour Sessions','alb.harbour')),nextCursor:null,total:50};
   if(params.query==='empty result') return {items:[],nextCursor:null,total:0};
   if(params.query==='request failure') throw Error('Catalogue unavailable');
   if(params.query==='namesakes') {
     const first=track('t1','First','Shared Title','alb.first');
     const second={...track('t2','Second','Shared Title','alb.second'),artistRefs:[{id:'art.second',name:'Northbound'}]};
     return {items:[{...first,id:'anonymous',artistRefs:[],albumRef:undefined},first,second],nextCursor:null};
   }
   return {items:[track('t1','Harbour Song','Harbour Sessions','alb.harbour'),
                  {...track('t2','Distant Bell','Harbour Sessions','alb.harbour'),artistRefs:[],albumRef:undefined},
                  track('t3','December','Winter Sketches','alb.winter')],nextCursor:null,total:3};
 }
 if(action==='artist') {
   if(params.section==='albums') {
     return {id:'art.north',name:'Northbound',items:params.cursor
       ? [{id:'alb.winter',name:'Winter Sketches',artists:['Northbound'],year:2022,trackCount:8}]
       : [{id:'alb.harbour',name:'Harbour Sessions',artists:['Northbound'],year:2024,trackCount:2}],
       nextCursor:params.cursor?null:'p2',total:2};
   }
   return {id:'art.north',name:'Northbound',items:[
     track('t1','Harbour Song','Harbour Sessions','alb.harbour'),
     track('t2','Distant Bell','Winter Sketches','alb.winter')
   ],nextCursor:null,total:2};
 }
 if(action==='album') {
   return {id:params.id,name:params.id==='alb.winter'?'Winter Sketches':'Harbour Sessions',
     artists:['Northbound'],artistRefs:[{id:'art.north',name:'Northbound'}],year:params.id==='alb.winter'?2022:2024,
     items:[track('a1','Opening Track','Harbour Sessions',params.id),track('a2','Closing Track','Harbour Sessions',params.id)],
     nextCursor:null,total:2};
 }
 throw Error('Unexpected action ' + action);
});
)JS").replace ("AUDIO_URL", audio.resource().url.toString (true));
        expect (script.replaceWithText (source));
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        CollectionPlayer player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"), root.getChildFile ("audio"),
            MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        auto& api = player.musicSources();
        const auto completed = [&]
        {
            const auto done = awaitCollections ([&] { return ! api.view().busy; });
            expect (done && api.view().error.isEmpty(), api.view().error);
            return done && api.view().error.isEmpty();
        };
        api.inspect (script);
        if (! completed() || ! api.view().inspected) return;
        expect (api.acceptInspected().wasOk());
        const auto sourceId = api.view().configuration.importedSources.front().id;
        expect (api.setEnabled (sourceId, true).wasOk());
        expect (api.selectCatalogue ("rich", sourceId).wasOk());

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
        TestUiRoot host;
        host.setLookAndFeel (&adapter);
        host.setSize (1240, 800);
        host.addToDesktop (0);
        host.setVisible (true);
        const juce::ScopeGuard clearLookAndFeel ([&] { host.removeFromDesktop(); host.setLookAndFeel (nullptr); });
        OnlineMusicPanel panel (player, adapter);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog.listening");
        host.addAndMakeVisible (panel);
        panel.setBounds (host.getLocalBounds());
        panel.refresh();

        auto* providerBox = collectionControl<juce::ComboBox> (panel, "Catalogue provider and extension");
        auto* query = collectionControl<juce::TextEditor> (panel, "Search terms");
        auto* search = collectionControl<juce::Button> (panel, "Search catalogue");
        auto* table = collectionControl<SourceItemTable> (panel, "Catalogue results");
        auto* albumList = collectionControl<juce::ListBox> (panel, "Artist albums");
        auto* back = collectionControl<juce::Button> (panel, "Previous view");
        auto* forward = collectionControl<juce::Button> (panel, "Next view");
        auto* songsTab = collectionControl<juce::Button> (panel, "Artist songs");
        auto* albumsTab = collectionControl<juce::Button> (panel, "Artist albums tab");
        auto* moreAlbums = collectionControl<juce::Button> (panel, "Load more albums");
        auto* more = collectionControl<juce::Button> (panel, "Actions");
        auto* heading = collectionControl<juce::Label> (panel, "Catalogue page title");
        expect (providerBox && query && search && table && albumList && back && forward && songsTab && albumsTab && moreAlbums && more && heading);
        if (! providerBox || ! query || ! search || ! table || ! albumList || ! back || ! forward || ! songsTab || ! albumsTab || ! moreAlbums || ! more || ! heading) return;

        const auto selectProvider = [&] (const juce::String& name)
        {
            for (int i = 0; i < providerBox->getNumItems(); ++i)
                if (providerBox->getItemText (i).startsWith (name))
                {
                    providerBox->setSelectedItemIndex (i, juce::sendNotificationSync);
                    return true;
                }
            return false;
        };
        expect (selectProvider ("Rich archive"));
        std::map<int, std::array<juce::Rectangle<int>, 5>> navigationBounds;
        const auto checkNavigationLayout = [&] (bool record)
        {
            for (int width : { 440, 1040, 1240, 1600 })
            {
                host.setSize (width, width == 440 ? 248 : width == 1040 ? 700 : 800);
                panel.setBounds (host.getLocalBounds());
                panel.refresh();
                expect (back->isVisible() && forward->isVisible());
                expect (back->getWidth() == forward->getWidth() && back->getHeight() == forward->getHeight());
                expectEquals (back->getBounds().getCentreY(), providerBox->getBounds().getCentreY());
                expectEquals (forward->getX() - back->getRight(), providerBox->getX() - forward->getRight());
                const std::array<juce::Rectangle<int>, 5> positions {
                    back->getBounds(), forward->getBounds(), providerBox->getBounds(),
                    query->getBounds(), search->getBounds()
                };
                if (record) navigationBounds[width] = positions;
                else
                {
                    const auto& expected = navigationBounds.at (width);
                    expect (positions[0] == expected[0] && positions[1] == expected[1]);
                    expectEquals (positions[2].getX(), expected[2].getX());
                    expect (positions[3] == expected[3] && positions[4] == expected[4]);
                }
            }
            host.setSize (1240, 800);
            panel.setBounds (host.getLocalBounds());
            panel.refresh();
        };
        checkNavigationLayout (true);
        expect (! back->isEnabled() && ! forward->isEnabled());
        query->setText ("harbour");
        search->onClick();
        checkNavigationLayout (false);
        if (! completed()) return;
        panel.refresh();
        checkNavigationLayout (false);
        expect (back->isVisible() && forward->isVisible() && ! back->isEnabled() && ! forward->isEnabled());
        expect (! songsTab->isVisible() && ! albumsTab->isVisible() && ! albumList->isVisible());
        expectEquals (heading->getText(), juce::String ("harbour"));

        const auto captureDir = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_ONLINE_BROWSE_CAPTURES", {});
        const auto capture = [&] (const juce::String& name)
        {
            if (captureDir.isEmpty()) return;
            auto file = juce::File (captureDir).getChildFile (name + ".png");
            expect (file.getParentDirectory().createDirectory().wasOk());
            juce::Image image (juce::Image::ARGB, host.getWidth(), host.getHeight(), true);
            juce::Graphics g (image);
            g.fillAll (juce::Colour (0xfff4f4f4));
            g.drawImageAt (host.createComponentSnapshot (host.getLocalBounds()), 0, 0);
            auto out = file.createOutputStream();
            expect (out && juce::PNGImageFormat().writeImageToStream (image, *out));
        };

        beginTest ("Search groups retain song order, deduplicate entities and open the matching album");
        auto* groups = collectionControl<juce::ComboBox> (panel, "Search result group");
        expect (groups && groups->isShowing());
        if (! groups) return;
        expectEquals (table->rowCount(), 3);
        groups->setSelectedId (2, juce::sendNotificationSync);
        expect (albumList->isShowing() && ! table->isShowing());
        expectEquals (albumList->getListBoxModel()->getNumRows(), 1);
        expectEquals (albumList->getListBoxModel()->getNameForRow (0), juce::String ("Northbound"));
        capture ("search-artists-1240");
        groups->setSelectedId (3, juce::sendNotificationSync);
        expectEquals (albumList->getListBoxModel()->getNumRows(), 2);
        capture ("search-albums-1240");
        albumList->getListBoxModel()->returnKeyPressed (1);
        if (! completed()) return;
        panel.refresh();
        checkNavigationLayout (false);
        expect (api.view().page && api.view().page->entityId == "alb.winter");
        back->onClick();
        panel.refresh();
        expect (groups->isShowing() && groups->getSelectedId() == 3);
        expect (! back->isEnabled() && forward->isEnabled());
        checkNavigationLayout (false);
        expectEquals (query->getText(), juce::String ("harbour"));
        forward->onClick();
        panel.refresh();
        expect (api.view().page && api.view().page->entityId == "alb.winter");
        expect (back->isEnabled() && ! forward->isEnabled());
        checkNavigationLayout (false);
        back->onClick();
        panel.refresh();
        groups->setSelectedId (1, juce::sendNotificationSync);
        expectEquals (table->row (0).title, juce::String ("Harbour Song"));
        expectEquals (table->row (2).title, juce::String ("December"));

        beginTest ("View artist and playlist actions remain distinct with 1001 saved playlists");
        for (int i = 1; i <= 1001; ++i)
            player.createSavedPlaylist ("Playlist " + juce::String (i));
        table->selectRow (0);
        more->onClick();
        expect (chooseOnlineMenuItem ("Playlist 1001", "Add to playlist"));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylists().back().entries.size()), 1);
        more->onClick();
        expect (chooseOnlineMenuItem ("View artist: Northbound"));
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "artist" && api.view().page->entityId == "art.north");
        expectEquals (static_cast<int> (player.getLibrary().getPlaylists().back().entries.size()), 1);
        expectEquals (heading->getText(), juce::String ("Northbound"));
        expect (back->isVisible() && songsTab->isVisible() && albumsTab->isVisible() && table->isVisible() && ! albumList->isVisible());

        capture ("artist-songs-1240");

        // 2. Switch to Artist Albums tab and load more albums
        albumsTab->onClick();
        if (! completed()) return;
        panel.refresh();
        expect (albumList->isVisible() && ! table->isVisible() && moreAlbums->isVisible());
        expectEquals (albumList->getListBoxModel()->getNumRows(), 1);
        moreAlbums->onClick();
        if (! completed()) return;
        panel.refresh();
        expectEquals (albumList->getListBoxModel()->getNumRows(), 2);
        expect (! moreAlbums->isVisible());
        capture ("artist-albums-1240");

        // 3. Activate second album from artist albums list -> opens Album page
        albumList->getListBoxModel()->returnKeyPressed (1);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "album" && api.view().page->entityId == "alb.winter");
        expectEquals (heading->getText(), juce::String ("Winter Sketches"));
        expect (back->isVisible() && table->isVisible() && ! albumList->isVisible() && ! songsTab->isVisible());
        capture ("album-tracks-1240");

        // 4. Layout bounds and pairwise non-overlap across standard and compact sizes in Album & Artist views
        const auto checkBounds = [&] (const juce::String& label)
        {
            for (const auto size : { juce::Point<int> (1240, 800), juce::Point<int> (1040, 700),
                                     juce::Point<int> (850, 480), juce::Point<int> (440, 248) })
            {
                host.setSize (size.x, size.y);
                panel.setBounds (host.getLocalBounds());
                panel.refresh();
                std::vector<juce::Button*> buttons;
                for (auto* child : panel.getChildren())
                {
                    if (! child->isVisible() || dynamic_cast<UiContentTransition*> (child)) continue;
                    expect (panel.getLocalBounds().contains (child->getBounds()) && ! child->getBounds().isEmpty(),
                            label + " " + juce::String (size.x) + "x" + juce::String (size.y) + " " + child->getTitle());
                    if (auto* b = dynamic_cast<juce::Button*> (child)) buttons.push_back (b);
                }
                for (size_t a = 0; a < buttons.size(); ++a)
                    for (size_t b = a + 1; b < buttons.size(); ++b)
                        expect (! buttons[a]->getBounds().intersects (buttons[b]->getBounds()),
                                label + " " + buttons[a]->getTitle() + " vs " + buttons[b]->getTitle());
            }
            host.setSize (1240, 800);
            panel.setBounds (host.getLocalBounds());
            panel.refresh();
        };
        checkBounds ("album");

        beginTest ("Back restores either artist section together with the loaded albums");
        back->onClick();
        panel.refresh();
        expect (api.view().page && api.view().page->action == "artist" && api.view().page->entityId == "art.north");
        expect (albumList->isVisible() && ! table->isVisible());
        expectEquals (albumList->getListBoxModel()->getNumRows(), 2);
        checkBounds ("artist-albums");
        host.setSize (248, 480);
        panel.setBounds (host.getLocalBounds());
        expect (songsTab->isVisible() && albumsTab->isVisible());
        host.setSize (190, 480);
        panel.setBounds (host.getLocalBounds());
        expect (songsTab->isVisible() && albumsTab->isVisible());
        songsTab->onClick();
        expect (table->isVisible() && ! albumList->isVisible());
        checkBounds ("artist-songs");
        table->selectRow (0);
        more->onClick();
        expect (chooseOnlineMenuItem ("View album: Harbour Sessions"));
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "album" && api.view().page->entityId == "alb.harbour");
        back->onClick();
        panel.refresh();
        expect (api.view().page && api.view().page->action == "artist" && api.view().artistAlbums);
        expect (table->isVisible() && ! albumList->isVisible());
        back->onClick();
        panel.refresh();
        expect (api.view().page && api.view().page->action == "search" && ! back->isEnabled());

        beginTest ("Switching providers discards the old page, history and pending browse request");
        api.artist (sourceId, "rich", "art.north");
        if (! completed()) return;
        panel.refresh();
        expect (back->isVisible() && api.view().canNavigateBack);
        api.album (sourceId, "rich", "alb.winter");
        expect (api.view().busy);
        expect (selectProvider ("Search only"));
        checkNavigationLayout (false);
        expect (back->isVisible() && forward->isVisible() && ! back->isEnabled() && ! forward->isEnabled()
            && ! api.view().canNavigateBack && ! api.view().page && ! api.view().busy);
        api.navigateBack();
        expect (! api.view().page);
        expect (selectProvider ("Rich archive"));
        expect (back->isVisible() && forward->isVisible() && ! back->isEnabled() && ! forward->isEnabled()
            && ! api.view().page);
        expect (selectProvider ("Search only"));

        beginTest ("Search-only provider keeps artist and album search fallback");
        query->setText ("initial");
        search->onClick();
        if (! completed()) return;
        panel.refresh();
        table->selectRow (0);
        more->onClick();
        expect (chooseOnlineMenuItem ("Search artist: Northbound"));
        if (! completed()) return;
        panel.refresh();
        expectEquals (query->getText(), juce::String ("Northbound"));
        expect (api.view().page && api.view().page->provider == "basic" && api.view().page->input == "Northbound");
        table->selectRow (0);
        more->onClick();
        expect (chooseOnlineMenuItem ("Search album: Night Tapes"));
        if (! completed()) return;
        panel.refresh();
        expectEquals (query->getText(), juce::String ("Night Tapes"));
        expect (api.view().page && api.view().page->input == "Night Tapes");

        beginTest ("Clicking metadata cells searches the displayed artist or album in one click");
        auto at = juce::Time::currentTimeMillis();
        const auto clickCell = [&] (int column)
        {
            at += 1000;
            const auto point = host.getLocalPoint (table, table->getCellPosition (column, 0, true).getCentre()).toFloat();
            auto* peer = host.getPeer();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, at);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point,
                                    juce::ModifierKeys::leftButtonModifier, 0, 0, at + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, at + 2);
        };
        clickCell (2);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->input == "Northbound");
        clickCell (4);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->input == "Night Tapes");

        beginTest ("A cell retains the complete album title and offers each credited artist");
        const auto searchDuet = [&]
        {
            panel.refresh();
            query->setText ("duet");
            query->onReturnKey();
            const bool finished = completed();
            panel.refresh();
            return finished;
        };
        if (! searchDuet()) return;
        clickCell (2);
        const auto artistName = juce::String::fromUTF8 ("北岸乐团");
        expect (chooseOnlineMenuItem (artistName));
        if (! completed()) return;
        expect (api.view().page && api.view().page->input == artistName);
        if (! searchDuet()) return;
        clickCell (4);
        if (! completed()) return;
        expect (api.view().page && api.view().page->input == juce::String::repeatedString ("Session ", 32).trimEnd());

        beginTest ("Different artist and album IDs with the same name keep separate entries");
        expect (selectProvider ("Rich archive"));
        query->setText ("namesakes");
        search->onClick();
        if (! completed()) return;
        panel.refresh();
        for (int group : { 2, 3 })
        {
            groups->setSelectedId (group, juce::sendNotificationSync);
            expectEquals (albumList->getListBoxModel()->getNumRows(), 3);
            const auto& recent = api.searchHistory().entries();
            expectEquals (static_cast<int> (std::count_if (recent.begin(), recent.end(), [&] (const auto& entry)
            {
                return entry.scope == "online" && entry.source == sourceId
                    && entry.provider == "rich" && entry.query == "namesakes";
            })), 1);
            expect (! recent.empty() && recent.front() == SearchHistoryEntry { "online", sourceId, "rich", "namesakes", juce::String (group) });
        }
        albumList->getListBoxModel()->returnKeyPressed (2);
        if (! completed()) return;
        expect (api.view().page && api.view().page->entityId == "alb.second");

        beginTest ("History restores the result selection and scroll position");
        query->setText ("long list");
        search->onClick();
        if (! completed()) return;
        panel.refresh();
        table->selectRow (35);
        table->getViewport()->setViewPosition (0, 420);
        const auto previousScroll = table->getViewport()->getViewPositionY();
        expect (previousScroll > 0);
        api.album (sourceId, "rich", "alb.harbour");
        if (! completed()) return;
        panel.refresh();
        table->selectRow (1);
        back->onClick();
        panel.refresh();
        expectEquals (query->getText(), juce::String ("long list"));
        expectEquals (table->getSelectedRow(), 35);
        expectEquals (table->getViewport()->getViewPositionY(), previousScroll);
        forward->onClick();
        panel.refresh();
        expect (api.view().page && api.view().page->entityId == "alb.harbour");
        expectEquals (table->getSelectedRow(), 1);

        beginTest ("Search history restores the saved source, provider, query and group");
        expect (selectProvider ("Search only"));
        auto* historyEditor = dynamic_cast<SearchHistoryEditor*> (query);
        expect (historyEditor != nullptr);
        if (! historyEditor) return;
        const SearchHistoryEntry saved { "online", sourceId, "rich", "harbour", "3" };
        auto& history = api.searchHistory().entries();
        expect (std::find (history.begin(), history.end(), saved) != history.end());
        expect (historyEditor->keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
        expect (chooseOnlineMenuItem ("harbour  (" + historyEditor->describe (saved) + ")"));
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->sourceId == sourceId && api.view().page->provider == "rich"
            && api.view().page->input == "harbour" && api.view().searchGroup == 3);
        expectEquals (groups->getSelectedId(), 3);

        beginTest ("Visible history restores context and empty search recovery follows request state");
        auto* historyButton = collectionControl<juce::Button> (panel, "Recent online searches");
        auto* changeSearch = collectionControl<juce::Button> (panel, "Change search");
        expect (historyButton && historyButton->isVisible() && changeSearch);
        if (! historyButton || ! changeSearch) return;
        historyButton->onClick();
        expect (chooseOnlineMenuItem ("harbour  (" + historyEditor->describe (saved) + ")"));
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->provider == "rich" && api.view().searchGroup == 3);
        groups->setSelectedId (1, juce::sendNotificationSync);
        query->setText ("empty result");
        search->onClick();
        panel.refresh();
        expect (! changeSearch->isVisible());
        if (! completed()) return;
        panel.refresh();
        expect (changeSearch->isVisible() && changeSearch->isEnabled());
        expect (panel.getLocalBounds().contains (changeSearch->getBounds()));
        changeSearch->onClick();
        expectEquals (query->getHighlightedRegion().getLength(), query->getText().length());

        beginTest ("Online search status resumes after a failed history write is retried");
        auto* status = collectionControl<juce::Label> (panel, "Online catalogue status");
        expect (status != nullptr);
        if (! status) return;
        expectEquals (status->getText(), juce::String::fromUTF8 ("No results for “empty result”."));
        host.setSize (1040, 248);
        panel.setBounds (host.getLocalBounds());
        panel.refresh();
        const auto ordinaryStatus = status->getText();
        const auto backup = root.getChildFile ("Search History.json.bak");
        expect (! backup.exists() || backup.deleteFile());
        expect (backup.createDirectory().wasOk());
        expect (backup.getChildFile ("block replacement").replaceWithText ("occupied"));
        const SearchHistoryEntry retry { "online", sourceId, "rich", "retry history", "1" };
        historyEditor->record (retry);
        const auto historyError = api.searchHistory().storageError();
        expect (historyError.isNotEmpty());
        expect (awaitCollections ([&] { return status->isVisible() && status->getText() == historyError; }));

        expect (backup.deleteRecursively());
        historyEditor->record (retry);
        expect (api.searchHistory().storageError().isEmpty());
        expect (awaitCollections ([&] { return status->getText() == ordinaryStatus; }));

        beginTest ("Compact history reports an unavailable source before results are loaded");
        expect (selectProvider ("Search only"));
        const auto beforeRestoreStatus = status->getText();
        const auto entries = api.searchHistory().entries();
        historyEditor->restore ({ "online", "missing source", "rich", "harbour", "3" });
        panel.refresh();
        expect (status->isVisible());
        expect (status->getText() != beforeRestoreStatus);
        expect (! api.view().busy && ! api.view().page && api.searchHistory().entries() == entries);

        expect (selectProvider ("Rich archive"));
        query->setText ("request failure");
        search->onClick();
        expect (awaitCollections ([&] { return ! api.view().busy; }));
        panel.refresh();
        expect (api.view().error.isNotEmpty() && ! changeSearch->isVisible());
    }
};
static OnlineArtistAlbumNavigationUiTests onlineArtistAlbumNavigationUiTests;

}
#endif
