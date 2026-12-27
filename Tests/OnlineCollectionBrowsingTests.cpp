#include "ui/OnlineMusicPanel.h"
#include "ui/StatusFeedback.h"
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
#include "fixtures/AccountFeeds.h"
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

bool pressOnlineMenuItem (juce::Component* menu, const juce::String& title, juce::StringArray* names = nullptr)
{
    if (! menu) return false;
    if (names)
        for (auto* item : menu->getChildren())
            if (auto* accessible = item->getAccessibilityHandler()) names->add (accessible->getTitle());
    for (auto* item : menu->getChildren())
        if (auto* accessible = item->getAccessibilityHandler(); accessible && accessible->getTitle() == title)
            return accessible->getActions().invoke (juce::AccessibilityActionType::press);
    return false;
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
    auto* menu = awaitMenu (nullptr);
    if (submenu.isNotEmpty())
        menu = pressOnlineMenuItem (menu, submenu) ? awaitMenu (menu) : nullptr;
    const auto pressed = pressOnlineMenuItem (menu, title, names);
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

class AccountPlaylistUiTests final : public juce::UnitTest
{
public:
    AccountPlaylistUiTests() : UnitTest ("Online account playlists", "ui") {}

    void runTest() override
    {
        beginTest ("Opening a public catalogue leaves the account disconnected until explicitly selected");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto script = root.getChildFile ("accounts.js");
        expect (script.replaceWithText (R"JS(
moonwake.register({name:'Gallery',providers:[
    {id:'gallery',name:'Gallery Music',actions:['collections','playlist'],
     account:{serviceUrl:'https://library.example/v1',clientId:'gallery',scope:'playlists.read'}},
    {id:'public',name:'Public',actions:['collections','playlist']}
]},async ({action}) => action === 'collections'
    ? {items:[{kind:'playlist',id:'weekly',name:'Public weekly'}],nextCursor:null}
    : {id:'weekly',name:'Public weekly',items:[{id:'03',title:'Breeze',artists:['Solo'],album:'Dawn',durationSeconds:88}], nextCursor:null});
)JS"));
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        auto credentials = std::make_shared<accountFixture::MemoryCredentials>();
        auto service = std::make_shared<accountFixture::AccountService>();
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceRuntime runtime (juce::File (MOONWAKE_RUNNER_PATH));
        CollectionPlayer player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"),
            root.getChildFile ("audio"), store, runtime, credentials, nullptr);
        PlayerMusicSources api (player, store, runtime, credentials, accountFixture::transportFor (service));
        const juce::ScopeGuard release ([&] { service->allowScan.signal(); service->allowToken.signal(); });
        const auto& state = api.view();
        const auto done = [&] { return awaitCollections ([&] { return ! state.busy; }); };
        api.inspect (script);
        if (! expectReady (done() && state.inspected.has_value(), state.error)) return;
        expect (api.acceptInspected().wasOk());
        if (state.configuration.importedSources.empty()) return;
        const auto id = state.configuration.importedSources.front().id;
        expect (api.setEnabled (id, true).wasOk());
        api.collections (id, "gallery");
        if (! expectReady (done() && state.collections, state.error)) return;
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
        host.addToDesktop (0);
        host.setVisible (true);
        OnlineMusicPanel panel (player, adapter, api);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog.listening");
        host.addAndMakeVisible (panel);
        host.setSize (760, 420);
        panel.setBounds (host.getLocalBounds());
        panel.refresh();
        auto* scope = collectionControl<juce::ComboBox> (panel, "Collection type");
        auto* list = collectionControl<juce::TreeView> (panel, "Charts and playlists");
        auto* provider = collectionControl<juce::ComboBox> (panel, "Catalogue provider and extension");
        expect (scope && list && provider);
        if (! scope || ! list || ! provider) return;
        expect (credentials->empty() && state.accountSourceId.isEmpty() && ! state.accountPrompt);
        const auto personalItem = [&]
        {
            for (int i = 0; i < scope->getNumItems(); ++i)
                if (scope->getItemText (i) == "My playlists") return i;
            return -1;
        };
        expect (personalItem() >= 0);
        if (personalItem() < 0) return;
        scope->setSelectedItemIndex (personalItem(), juce::sendNotificationSync);
        expect (done() && state.accountSourceId == id && state.accountProvider == "gallery");
        panel.refresh();
        expect (! state.accountPrompt && ! state.collections && ! list->isVisible());
        auto* connect = collectionControl<juce::Button> (panel, "Sign in");
        expect (connect && connect->isShowing() && connect->isEnabled());
        if (! connect) return;
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_ACCOUNT_CAPTURE_DIR", {});
        const auto checkLayout = [&] (OnlineMusicPanel& target, const juce::String& stage)
        {
            for (const auto size : { juce::Point<int> (440, 248), juce::Point<int> (760, 420), juce::Point<int> (970, 520) })
                for (bool dark : { false, true })
                {
                    target.getProperties().set (JuceSkinAdapter::styleProperty, dark ? "onlineCatalog.studio" : "onlineCatalog.listening");
                    host.setSize (size.x, size.y);
                    target.setBounds (host.getLocalBounds());
                    target.refresh();
                    std::vector<juce::Component*> visible;
                    for (auto* child : target.getChildren())
                        if (child->isVisible())
                        {
                            expect (! child->getBounds().isEmpty() && target.getLocalBounds().contains (child->getBounds()), child->getTitle());
                            for (const auto* other : visible)
                                expect (! child->getBounds().intersects (other->getBounds()), child->getTitle() + " / " + other->getTitle());
                            visible.push_back (child);
                        }
                    if (captures.isEmpty()) continue;
                    juce::Image image (juce::Image::ARGB, size.x * 2, size.y * 2, true);
                    juce::Graphics canvas (image);
                    const auto* background = session->compiledSkin()->tokens.find<juce::Colour> (
                        dark ? "colors.studio.background" : "colors.listening.background");
                    if (background) canvas.fillAll (*background);
                    canvas.drawImageAt (host.createComponentSnapshot (host.getLocalBounds(), true, 2.0f), 0, 0);
                    const juce::File directory (captures);
                    expect (directory.createDirectory().wasOk());
                    auto file = directory.getChildFile (stage + "-" + juce::String (size.x) + (dark ? "-dark.png" : "-light.png"));
                    auto out = file.createOutputStream();
                    expect (out && out->setPosition (0) && out->truncate().wasOk() && juce::PNGImageFormat().writeImageToStream (image, *out));
                }
        };
        checkLayout (panel, "sign-in");

        beginTest ("The account prompt stays inline and cancels before pending authorisation can reach the catalogue");
        const auto startSignIn = [&]
        {
            connect->onClick();
            if (! expectReady (service->tokenRequested.wait (5000), state.error)) return false;
            if (! expectReady (awaitCollections ([&] { return state.accountPrompt || ! state.busy; })
                               && state.accountPrompt && state.accountPrompt->qr.isValid(), state.error)) return false;
            panel.refresh();
            return true;
        };
        if (! startSignIn()) return;
        auto* cancel = collectionControl<juce::Button> (panel, "Cancel");
        auto* open = collectionControl<juce::Button> (panel, "Open sign-in page");
        expect (cancel && cancel->isShowing() && open && open->isShowing());
        if (! cancel || ! open) return;
        checkLayout (panel, "approval");
        cancel->onClick();
        service->allowToken.signal();
        expect (! state.accountPrompt && ! state.busy && ! open->isVisible());
        expect (api.searchHistory().entries().empty());

        beginTest ("Approval shows personal entries, appends a page and opens the private playlist with the same ID as a public one");
        if (! startSignIn()) return;
        service->allowToken.signal();
        if (! expectReady (done() && state.collections && state.collections->personal, state.error)) return;
        panel.refresh();
        expect (list->isShowing() && list->getNumRowsInTree() == 1 && ! open->isVisible());
        if (! expectReady (awaitCollections ([&] { return state.collections && state.collections->items.size() == 2; }),
                            state.collectionAppendError)) return;
        panel.refresh();
        expectEquals (list->getNumRowsInTree(), 4);
        list->getItemOnRow (1)->setSelected (true, true);
        if (! expectReady (done() && state.page && ! state.page->accountBinding.isEmpty(), state.error)) return;
        expect (state.page->items.size() == 2 && state.collections && state.page->accountBinding == state.collections->accountBinding);
        panel.refresh();
        checkLayout (panel, "playlists");
        beginTest ("Returning to public collections restores browsing and never offers accounts on an unsupported provider");
        scope->setSelectedId (1, juce::sendNotificationSync);
        expect (done() && state.accountSourceId.isEmpty() && state.collections && ! state.collections->personal);
        panel.refresh();
        expect (list->isShowing() && list->getNumRowsInTree() == 1);
        list->getItemOnRow (0)->setSelected (true, true);
        expect (done() && state.page && state.page->accountBinding.isEmpty() && state.page->items.size() == 1);
        provider->setSelectedItemIndex (1, juce::sendNotificationSync);
        expect (done());
        panel.refresh();
        expect (personalItem() < 0 && state.collections && state.collections->provider == "public");

        beginTest ("A local account adapter can link by QR without a manual code and show phone confirmation");
        if (! expectReady (api.removeSource (id).wasOk() && done(), state.error)) return;
        api.inspect (juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("docs/examples/MoonwakeAccount.js"));
        if (! expectReady (done() && state.inspected.has_value() && api.acceptInspected().wasOk(), state.error)) return;
        const auto harbour = state.configuration.importedSources.front().id;
        if (! expectReady (api.setEnabled (harbour, true).wasOk(), state.error)) return;
        panel.refresh();
        if (! expectReady (done() && state.collections && ! state.collections->personal, state.error)) return;
        panel.refresh();
        if (! expectReady (personalItem() >= 0, state.error)) return;
        scope->setSelectedItemIndex (personalItem(), juce::sendNotificationSync);
        if (! expectReady (done() && state.accountSourceId == harbour, state.error)) return;
        panel.refresh();
        connect->onClick();
        if (! expectReady (awaitCollections ([&] { return state.accountPrompt || ! state.busy; })
                           && state.accountPrompt && state.accountPrompt->qr.isValid() && state.accountPrompt->code.isEmpty()
                           && ! state.accountPrompt->scanned, state.error)) return;
        panel.refresh();
        checkLayout (panel, "adapter-scan");
        service->allowScan.signal();
        if (! expectReady (awaitCollections ([&] { return ! state.busy || (state.accountPrompt && state.accountPrompt->scanned); })
                           && state.accountPrompt && state.accountPrompt->scanned, state.error)) return;
        panel.refresh();
        checkLayout (panel, "adapter-confirm");
        service->allowToken.signal();
        if (! expectReady (done() && state.collections && state.collections->personal, state.error)) return;
        expect (service->polls == 3 && service->renewals == 1);
        const auto binding = state.collections->accountBinding;
        panel.refresh();
        if (! expectReady (awaitCollections ([&] { return state.collections && state.collections->items.size() == 2; }),
                            state.collectionAppendError)) return;
        panel.refresh();
        checkLayout (panel, "adapter-library");
        list->getItemOnRow (1)->setSelected (true, true);
        if (! expectReady (done() && state.page && state.page->items.size() == 1, state.error)) return;
        expect (state.page->accountBinding == binding && state.page->items.front().track.source.itemId == "t9");
        panel.refresh();
        checkLayout (panel, "adapter-tracks");

        beginTest ("Reopening the adapter reuses the rotated grant and disconnect keeps the saved local copy");
        api.importPlaylist();
        if (! expectReady (done() && player.getLibrary().getPlaylists().size() == 1, state.error)) return;
        PlayerMusicSources reopened (player, store, runtime, credentials, accountFixture::transportFor (service));
        reopened.accountPlaylists (harbour, "harbour");
        const auto idle = [&] { return awaitCollections ([&] { return ! reopened.view().busy; }); };
        if (! expectReady (idle() && reopened.view().collections && reopened.view().collections->accountBinding == binding,
                           reopened.view().error)) return;
        expect (service->renewals == 1 && service->polls == 3);
        reopened.disconnectAccount (harbour, "harbour");
        expect (idle() && credentials->empty() && ! reopened.view().collections);
        expect (player.getLibrary().getPlaylists().front().catalogAccountBinding == binding);

        beginTest ("The public shortcut restores a saved account and its private feeds on demand");
        host.removeChildComponent (&panel);
        auto feeds = std::make_shared<accountFixture::FeedService>();
        MusicSourceStore feedStore (root.getChildFile ("feeds.xml"));
        PlayerMusicSources feedApi (player, feedStore, runtime, credentials, accountFixture::transportFor (feeds));
        const auto& view = feedApi.view();
        const auto ready = [&] { return awaitCollections ([&] { return ! view.busy; }) && view.error.isEmpty(); };
        feedApi.inspect (juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("docs/examples/MoonwakeAccountFeeds.js"));
        if (! expectReady (ready() && feedApi.acceptInspected().wasOk() && ! view.configuration.importedSources.empty(), view.error)) return;
        const auto feedSource = view.configuration.importedSources.front().id;
        if (! expectReady (feedApi.setEnabled (feedSource, true).wasOk(), view.error)) return;
        feedApi.connectAccount (feedSource, "harbour-feeds");
        if (! expectReady (ready() && view.collections && view.collections->personal, view.error)) return;
        const auto savedBinding = view.collections->accountBinding;
        const auto reads = feeds->personalReads.load();
        feedApi.collections (feedSource, "harbour-feeds");
        if (! expectReady (ready() && view.collections && ! view.collections->personal, view.error)) return;
        OnlineMusicPanel feedPanel (player, adapter, feedApi);
        host.addAndMakeVisible (feedPanel);
        checkLayout (feedPanel, "public");
        auto* shortcut = collectionControl<juce::Button> (feedPanel, "My playlists");
        if (! expectReady (shortcut && shortcut->isShowing() && shortcut->isEnabled() && feeds->personalReads == reads, view.error)) return;
        shortcut->onClick();
        if (! expectReady (ready() && view.collections && view.collections->accountBinding == savedBinding && ! view.accountPrompt, view.error)) return;
        checkLayout (feedPanel, "feeds");
        auto* directory = collectionControl<juce::TreeView> (feedPanel, "Charts and playlists");
        auto* heading = collectionControl<juce::Label> (feedPanel, "Catalogue page title");
        if (! expectReady (directory && directory->isShowing() && directory->getNumRowsInTree() == 6
                           && heading && heading->isShowing() && view.collections->accountName.isNotEmpty()
                           && heading->getText().contains (view.collections->accountName), view.error)) return;

        beginTest ("A daily feed can be paged and a profile warning leaves the directory usable");
        directory->getItemOnRow (2)->setSelected (true, true);
        if (! expectReady (ready() && view.page && view.page->accountBinding == savedBinding
                           && view.page->items.size() == 1 && view.page->items.front().track.source.itemId == "today", view.error)) return;
        checkLayout (feedPanel, "daily");
        expect (awaitCollections ([&] { return ! view.appending; }));
        feedPanel.refresh();
        if (! expectReady (view.page && view.page->items.size() == 2
                           && view.page->items.back().track.source.itemId == "encore"
                           && view.page->accountBinding == savedBinding, view.appendError)) return;
        feeds->profileOffline = true;
        auto* reload = collectionControl<juce::Button> (feedPanel, "Refresh collections");
        if (! expectReady (reload && reload->isShowing() && reload->isEnabled(), "Refresh unavailable after paging")) return;
        reload->onClick();
        if (! expectReady (ready() && view.collections && view.collections->accountWarning.isNotEmpty(), view.error)) return;
        checkLayout (feedPanel, "profile-warning");
        auto* warning = collectionControl<juce::Label> (feedPanel, "Online catalogue status");
        expect (warning && warning->isShowing() && warning->getText() == view.collections->accountWarning);
        directory->getItemOnRow (1)->setSelected (true, true);
        expect (ready() && view.page && view.page->items.size() == 1 && view.page->items.front().track.source.itemId == "favourite");
    }

private:
    bool expectReady (bool ready, const juce::String& reason)
    {
        expect (ready, reason);
        return ready;
    }
};
static AccountPlaylistUiTests accountPlaylistUiTests;

class OnlineResultRowLifetimeTests final : public juce::UnitTest
{
public:
    OnlineResultRowLifetimeTests() : UnitTest ("Online result row lifetime", "ui") {}

    void runTest() override
    {
        beginTest ("A pending retry footer leaves the selected row alive until column dispatch finishes");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto script = root.getChildFile ("paging.js");
        expect (script.replaceWithText (R"JS(
moonwake.register({name:'Paging',providers:[{id:'paged',name:'Paged',actions:['search']}]}, async ({params}) => {
    if (params.cursor) throw Error('Page unavailable');
    return {items:Array.from({length:50}, (_,i) => ({id:'song'+i,title:'Song '+i,artists:['Solo'],album:'Dawn',durationSeconds:88})),
            nextCursor:'more'};
});
)JS"));
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        CollectionPlayer player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"),
            root.getChildFile ("audio"), MusicSourceStore (root.getChildFile ("sources.xml")),
            MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        auto& api = player.musicSources();
        const auto& state = api.view();
        api.inspect (script);
        expect (awaitCollections ([&] { return ! state.busy; }) && state.inspected.has_value(), state.error);
        if (! state.inspected) return;
        expect (api.acceptInspected().wasOk());
        if (state.configuration.importedSources.empty()) return;
        const auto source = state.configuration.importedSources.front().id;
        expect (api.setEnabled (source, true).wasOk());
        expect (api.selectCatalogue ("paged", source).wasOk());
        api.search (source, "paged", "songs");
        expect (awaitCollections ([&] { return ! state.busy; }) && state.page, state.error);
        if (! state.page) return;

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
        host.setSize (900, 480);
        host.addToDesktop (0);
        host.setVisible (true);
        OnlineMusicPanel panel (player, adapter);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog.listening");
        host.addAndMakeVisible (panel);
        panel.setBounds (host.getLocalBounds());
        panel.refresh();
        auto* table = collectionControl<SourceItemTable> (panel, "Catalogue results");
        expect (table && table->isVisible());
        if (! table) return;
        api.appendPage();
        expect (awaitCollections ([&] { return ! state.appending; }) && state.appendError.isNotEmpty());

        auto* viewport = table->getViewport();
        const auto tail = table->getNumRowsOnScreen() + 3;
        viewport->setViewPosition (0, (tail - 2) * table->getRowHeight());
        const auto bounds = table->getBounds();
        juce::Component::SafePointer<juce::Component> row (table->getComponentForRowNumber (tail));
        expect (row != nullptr);
        table->selectRow (tail, true);
        expect (row != nullptr && table->getComponentForRowNumber (tail) == row.getComponent(),
                "JUCE reads the row and column after the selection callback returns");
        expect (table->getBounds() == bounds);
        if (! row || table->getBounds() != bounds) return;
        table->deselectAllRows();
        int clicked = -1;
        table->contextMenu = [&] (int index, juce::Point<int>) { clicked = index; };
        auto* peer = host.getPeer();
        const auto point = host.getLocalPoint (table, table->getCellPosition (1, tail, true).getCentre()).toFloat();
        const auto time = juce::Time::currentTimeMillis();
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time);
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point,
                                juce::ModifierKeys::rightButtonModifier, 0, 0, time + 1);
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time + 2);
        expectEquals (clicked, tail);
        expect (awaitCollections ([&] { return table->getHeight() < bounds.getHeight(); }));
        expect (! row, "The retry footer releases the last row component after dispatch");
        expect (table->isRowSelected (tail));
    }
};
static OnlineResultRowLifetimeTests onlineResultRowLifetimeTests;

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
  {id:'paged',name:'Long directory',actions:['collections','playlist','search']},
  {id:'cycle',name:'Cursor fixture',actions:['collections','playlist']},
  {id:'duplicates',name:'Identity fixture',actions:['collections','playlist']},
  {id:'legacy',name:'Search archive',actions:['search','playlist']},
  {id:'slow',name:'Delayed fixture',actions:['collections','playlist']}
]},async ({provider,action,params})=>{
  const track=id=>({id,title:id==='one'?'Night crossing':id==='two'?'Harbour lights':'Quiet morning',
    artists:['Field Ensemble'],album:'Harbour sessions',durationSeconds:183,artworkUrl:'https://art.example/'+id});
  if(action==='resolve')return {url:'AUDIO_URL',version:'fixture'};
  if(action==='collections'){
    if(params.limit!==50)throw Error('Missing bounded page size');
    if(provider==='slow')await new Promise((resolve,reject)=>moonwake.request('GATE_URL',{},error=>error?reject(error):resolve()));
    if(provider==='paged')return params.cursor
      ?{items:[{id:'later-chart',name:'Another chart',kind:'chart'},{id:'end',name:'Last playlist',kind:'playlist'}],nextCursor:null}
      :{items:Array.from({length:28},(_,i)=>({id:i===1?'weekly':'record-'+i,name:'Item '+i,kind:i?'playlist':'chart'})),nextCursor:'next'};
    if(provider==='cycle')return {items:[{id:params.cursor?'second':'first',name:'Cursor page',kind:'chart'}],nextCursor:'again'};
    if(provider==='duplicates')return {items:[{id:'repeated',name:'Repeated set',kind:'playlist'}],nextCursor:params.cursor?null:'next'};
    return {items:params.cursor?[{id:'archive-set',name:'Archive sessions',kind:'playlist'}]:[
      {id:'weekly',name:'Weekly recordings',kind:'chart',description:'Recordings ordered by the archive',artworkUrl:'https://art.example/weekly'},
      {id:'evening',name:'Evening sessions',kind:'playlist',artworkUrl:'https://art.example/two'}],nextCursor:params.cursor?null:'more',total:3};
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
        expect (api.view().appendingCollections && ! api.view().busy);
        if (! awaitCollections ([&] { return ! api.view().appendingCollections; })) { expect (false); return; }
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
            expect (awaitCollections ([&] { return ! api.view().appendingCollections; }));
            expect (api.view().collectionAppendError.isNotEmpty() && api.view().error.isEmpty() && api.view().collections == valid);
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
        const auto cover = [] (juce::Colour colour)
        {
            juce::Image image (juce::Image::RGB, 128, 128, true, juce::SoftwareImageType());
            juce::Graphics g (image);
            g.setGradientFill (juce::ColourGradient (colour.brighter (0.8f), 0, 0, colour.darker (1.f), 128, 128, false));
            g.fillAll();
            g.setColour (colour);
            g.fillEllipse (24, 24, 80, 80);
            juce::MemoryOutputStream png;
            juce::PNGImageFormat().writeImageToStream (image, png);
            return png.getMemoryBlock();
        };
        const auto weekly = juce::Colour (0xff167e85), firstSong = juce::Colour (0xffcc7038);
        OnlineMusicPanel panel (player, adapter, api,
            [week = cover (weekly), one = cover (firstSong), two = cover (juce::Colour (0xff995691))]
            (const SourceHttpRequest& request, const std::atomic_bool&)
            {
                SourceHttpResponse result;
                result.status = 200;
                const auto name = request.url.getFileName();
                result.bytes = name == "weekly" ? week : name == "one" ? one : two;
                return result;
            });
        expect (! api.view().busy && ! api.view().collections);
        panel.refresh();
        expect (! api.view().busy && ! api.view().collections);
        SkinComponentBindings bindings;
        std::vector<std::unique_ptr<juce::Component>> controls;
        double progress = 0;
        const std::map<juce::String, juce::String> navigationText {
            { "player.open", "Now Playing" }, { "library.open", "Library" }, { "library.online", "Online" },
            { "library.browseFavourites", "Favourites" }, { "library.back", "Back" }, { "library.forward", "Forward" },
            { "settings.open", "Settings" }, { "effects.open", "Effects" },
            { "player.fullscreen", "Full screen" }, { "player.mini", "Mini player" },
            { "player.appearance", "Dark appearance" }
        };
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            juce::Component* component;
            if (descriptor.id == "library.online.toolbar") component = &panel.toolbarComponent();
            else if (descriptor.kind == SkinComponentKind::onlineCatalog) component = &panel;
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
            if (component == &panel || component == &panel.toolbarComponent()) host.addChildComponent (component);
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
            hideTestNotification (bindings);
            panel.syncToolbar (bindings.find ("library.forward")->isVisible());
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
        apply (1240, false);
        expect (awaitCollections ([&] { return api.view().collections && api.view().collections->nextCursor.isEmpty(); }),
                "A short first page fills the available viewport automatically");
        const auto shownList = api.view().collections;
        const auto shownRevision = api.view().revision;
        panel.refresh(); panel.refresh();
        panel.setVisible (false); panel.refresh(); panel.setVisible (true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        expect (! api.view().busy && api.view().collections == shownList && api.view().revision == shownRevision);
        panel.refresh();
        auto* list = collectionControl<juce::TreeView> (panel, "Charts and playlists");
        auto* type = collectionControl<juce::ComboBox> (panel, "Collection type");
        auto* table = collectionControl<SourceItemTable> (panel, "Catalogue results");
        auto* providers = collectionControl<juce::ComboBox> (panel.toolbarComponent(), "Catalogue provider and extension");
        expect (list && type && table && providers);
        if (! list || ! type || ! table || ! providers) return;
        expect (list->isVisible() && list->getNumRowsInTree() == 5);
        auto* toggle = collectionControl<juce::Button> (panel.toolbarComponent(), "Hide collections");
        expect (toggle && toggle->isShowing() && providers->isShowing());
        if (! toggle) return;
        const auto priorWidth = list->getWidth();
        const auto originalToggle = toggle->getBounds();
        toggle->onClick();
        expect (! list->isShowing() && ! type->isShowing() && originalToggle == toggle->getBounds());
        toggle->onClick();
        expect (list->isShowing() && type->isShowing() && list->getWidth() == priorWidth);
        beginTest ("Replacing a directory while pressed retires the old row before the outgoing page is painted");
        auto* peer = host.getPeer();
        juce::Component::SafePointer<juce::Component> held (list->getItemComponent (list->getItemOnRow (0)));
        expect (held != nullptr && peer != nullptr && peer->getNativeHandle() == nullptr);
        if (! held || ! peer || peer->getNativeHandle() != nullptr) return;
        const auto point = host.getLocalPoint (held.getComponent(), held->getLocalBounds().getCentre()).toFloat();
        const auto now = juce::Time::currentTimeMillis();
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, now);
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point,
                                juce::ModifierKeys::leftButtonModifier, 0, 0, now + 1);
        expect (held && held->isMouseButtonDown());
        type->setSelectedId (2, juce::sendNotificationSync);
        expect (held == nullptr, "The pressed row must be retired with its tree item");
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, now + 2);
        if (held) return;
        expectEquals (list->getNumRowsInTree(), 1);
        {
            MusicLibraryPanel navigation (player, adapter);
            navigation.showOnline();
            juce::Image outgoing;
            navigation.onPageWillChange = [&]
            {
                if (navigation.page() == MusicLibraryPanel::Page::online)
                    outgoing = panel.createComponentSnapshot (panel.getLocalBounds());
            };
            navigation.onPageChanged = [&] { panel.setVisible (navigation.page() == MusicLibraryPanel::Page::online); };
            navigation.selectCollection ("favourites");
            expect (outgoing.isValid() && ! panel.isVisible() && player.getLibraryCollectionId() == "favourites");
            navigation.goBack();
            expect (panel.isShowing() && list->getNumRowsInTree() == 1);
        }
        session->animations().setReduceMotionEnabled (false);
        list->getItemOnRow (0)->setSelected (true, true);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->playlistId == "weekly");
        if (! api.view().page) return;
        const auto transition = [&]() -> UiContentTransition*
        {
            for (auto* child : panel.getChildren())
                if (auto* overlay = dynamic_cast<UiContentTransition*> (child)) return overlay;
            return nullptr;
        }();
        expect (transition && transition->isVisible(), "Opening a playlist should animate");
        if (! transition) return;
        expect (transition->getX() == table->getX() && ! transition->getBounds().intersects (list->getBounds()),
                "The outgoing playlist stays in the detail column");
        transition->finish();
        const auto originalPage = api.view().page;
        api.playlist (id, "archive", originalPage->input);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page != originalPage && ! transition->isVisible(), "A fresh response for the same playlist updates in place");
        table->selectRow (1);
        expect (awaitCollections ([&] { return ! api.view().appending; }));
        panel.refresh();
        expect (! transition->isVisible() && table->getSelectedRow() == 1 && table->rowCount() == 3,
                "Appending keeps the current list and the selected recording");
        session->animations().setReduceMotionEnabled (true);
        expectEquals (table->getHeader().getNumColumns (true), 5);
        for (int column = 0; column < 5; ++column)
            expectEquals (table->getHeader().getColumnIdOfIndex (column, true), std::array<int, 5> { 5, 1, 2, 4, 3 }[static_cast<size_t> (column)]);
        table->selectRow (0);
        const auto invoke = [&] (const char* title)
        {
            auto* button = collectionControl<juce::Button> (host, title);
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
        if (! completed()) return;
        panel.refresh();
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
        invoke ("Save playlist");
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

        beginTest ("The header and sidebar share playlist art while each track keeps its own cover");
        type->setSelectedId (1, juce::sendNotificationSync);
        table->deselectAllRows();
        auto* heading = collectionControl<juce::Label> (panel, "Catalogue page title");
        expect (heading != nullptr);
        if (! heading) return;
        const auto coversVisible = [&]
        {
            const auto snapshot = panel.createComponentSnapshot (panel.getLocalBounds());
            const auto hasColour = [&] (juce::Rectangle<int> where, juce::Colour colour)
            {
                where = where.getIntersection (snapshot.getBounds());
                for (int y = where.getY(); y < where.getBottom(); ++y)
                    for (int x = where.getX(); x < where.getRight(); ++x)
                        if (snapshot.getPixelAt (x, y) == colour) return true;
                return false;
            };
            return hasColour (list->getBounds(), weekly)
                && hasColour ({ table->getX(), heading->getY(), heading->getX() - table->getX(),
                                 table->getY() - heading->getY() }, weekly)
                && hasColour (panel.getLocalArea (table, table->getCellPosition (1, 0, true)), firstSong);
        };
        expect (awaitCollections (coversVisible), "Visible playlist and track thumbnails should resolve independently");
        expect (! transition->isVisible());
        beginTest ("Filtering the directory keeps the first collection title in place");
        const auto firstTitle = [&]
        {
            auto* item = list->getSelectedItem (0);
            if (! item) return juce::Image {};
            const auto area = item->getItemPosition (true).withTrimmedLeft (item->getItemHeight());
            return list->createComponentSnapshot (area);
        };
        const auto selectedRow = [&]
        {
            if (const auto* item = list->getSelectedItem (0)) return item->getRowNumberInTree();
            return -1;
        };
        expectEquals (selectedRow(), 1);
        const auto* headingItem = list->getItemOnRow (2);
        expect (headingItem && ! headingItem->canBeSelected()
                && headingItem->getItemHeight() < list->getItemOnRow (1)->getItemHeight());
        const auto unfiltered = firstTitle();
        type->setSelectedId (2, juce::sendNotificationSync);
        const auto filtered = firstTitle();
        expect (selectedRow() == 0 && unfiltered.isValid() && filtered.getBounds() == unfiltered.getBounds());
        const auto sameTitle = [&]
        {
            for (int y = 0; y < unfiltered.getHeight(); ++y)
                for (int x = 0; x < unfiltered.getWidth(); ++x)
                    if (unfiltered.getPixelAt (x, y) != filtered.getPixelAt (x, y)) return false;
            return true;
        };
        expect (sameTitle(), "The same selected chart must keep its title layout in both scopes");
        type->setSelectedId (1, juce::sendNotificationSync);
        beginTest ("The collection sidebar and selected track fit supported window sizes and appearances");
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_COLLECTION_CAPTURES", {});
        if (captures.isNotEmpty()) expect (juce::File (captures).createDirectory().wasOk());
        for (const auto width : { 1040, 1240 })
            for (const auto useDark : { false, true })
            {
                apply (width, useDark);
                expect (awaitCollections ([&] {
                    auto* view = list->getViewport();
                    return view->getViewedComponent()->getWidth() == view->getViewWidth()
                        && list->getItemOnRow (0)->getItemPosition (false).getY() == 0;
                }));
                auto* fullscreen = bindings.find ("player.fullscreen");
                auto* mini = bindings.find ("player.mini");
                if (! fullscreen || ! mini) { expect (false); return; }
                const auto icon = host.getLocalArea (toggle, toggle->getLocalBounds());
                const auto full = host.getLocalArea (fullscreen, fullscreen->getLocalBounds());
                const auto compact = host.getLocalArea (mini, mini->getLocalBounds());
                expect (icon.getWidth() == full.getWidth() && icon.getHeight() == full.getHeight() && icon.getY() == full.getY());
                expectEquals (full.getX() - icon.getRight(), compact.getX() - full.getRight());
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
        beginTest ("The playlist heading and collection filter start in separate columns at every height");
        const auto normalBounds = panel.getBounds();
        for (const auto width : { 440, 812 })
        {
            panel.setSize (width, 480);
            const auto header = type->getBounds();
            const auto split = table->getX();
            for (const int height : { 248, 480 })
            {
                panel.setSize (width, height);
                expect (awaitCollections ([&] {
                    const auto* item = list->getItemOnRow (1);
                    return item && item->getItemPosition (false).getHeight() == item->getItemHeight()
                        && list->getViewport()->getViewedComponent()->getWidth() == list->getViewport()->getViewWidth();
                }));
                expect (type->getBounds() == header && table->getX() == split && list->getRight() < split,
                        "Changing the detail height keeps the collection filter and divider in place");
                expect (heading->isVisible() && ! heading->getBounds().isEmpty() && heading->getX() >= split
                        && heading->getY() == header.getY() && heading->getBottom() <= table->getY(),
                        "The detail title stays above its own tracks");
                if (height == 248 && captures.isNotEmpty())
                {
                    auto file = juce::File (captures).getChildFile ("online-compact-" + juce::String (width) + ".png");
                    auto stream = file.createOutputStream();
                    const auto region = host.getLocalArea (&panel, panel.getLocalBounds());
                    expect (stream && stream->setPosition (0) && stream->truncate().wasOk()
                        && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (region), *stream));
                }
            }
        }
        panel.setBounds (normalBounds);
        beginTest ("Header actions play all pages without a selected row or a second library import");
        player.setShuffleEnabled (false);
        for (const auto& action : { juce::String ("Play all"), juce::String ("Shuffle"), juce::String ("Play all") })
        {
            const auto shuffle = action == "Shuffle" || player.getPlaylist().isShuffleEnabled();
            invoke (action.toRawUTF8());
            if (! completed()) return;
            panel.refresh();
            expect (awaitCollections ([&] { player.synchronizePlayback(); return player.getPlaylist().size() == 3; }));
            expectEquals (player.getPlaylist().size(), 3);
            expect (player.getPlaylist().isShuffleEnabled() == shuffle);
            if (! shuffle) expectEquals (player.getPlaylist().getSelectedIndex(), 0);
            expectEquals (static_cast<int> (player.getLibrary().getPlaylists().size()), 1);
        }
        player.setShuffleEnabled (false);
        beginTest ("Group headings stay out of the playlist selection and arrow navigation");
        list->getItemOnRow (2)->setSelected (true, true);
        expect (selectedRow() == 1 && ! api.view().busy);
        list->keyPressed (juce::KeyPress (juce::KeyPress::downKey));
        if (! completed()) return;
        panel.refresh();
        expect (selectedRow() == 3 && api.view().page && api.view().page->playlistId == "evening");
        list->keyPressed (juce::KeyPress (juce::KeyPress::upKey));
        if (! completed()) return;
        panel.refresh();
        expect (selectedRow() == 1 && api.view().page && api.view().page->playlistId == "weekly");

        beginTest ("Paging keeps the first visible playlist and its selection when earlier groups grow");
        const auto choose = [&] (const juce::String& name)
        {
            for (int i = 0; i < providers->getNumItems(); ++i)
                if (providers->getItemText (i).startsWith (name))
                {
                    providers->setSelectedItemIndex (i, juce::sendNotificationSync);
                    panel.refresh();
                    return true;
                }
            return false;
        };
        expect (choose ("Long directory"));
        if (! completed()) return;
        panel.refresh();
        expectEquals (list->getNumRowsInTree(), 30);
        const auto beforeHeading = api.view().revision;
        list->getItemOnRow (0)->setSelected (true, true);
        expect (selectedRow() < 0 && ! api.view().busy && api.view().revision == beforeHeading);
        list->getItemOnRow (3)->setSelected (true, true);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->playlistId == "weekly");
        expect (awaitCollections ([&] { return ! api.view().appending; }));
        panel.refresh();
        const auto chosenPage = api.view().page;
        auto* viewport = list->getViewport();
        const auto height = list->getItemOnRow (1)->getItemHeight();
        viewport->setViewPosition (0, viewport->getViewedComponent()->getHeight() - viewport->getViewHeight() - height / 2);
        const int anchor = viewport->getViewPositionY();
        expect (awaitCollections ([&] { return api.view().collections && api.view().collections->items.size() == 30; }),
                api.view().collectionAppendError);
        panel.refresh();
        expectEquals (viewport->getViewPositionY(), anchor + height);
        expectEquals (selectedRow(), 4);
        list->getItemOnRow (3)->setSelected (true, true);
        expectEquals (selectedRow(), 4);
        expect (chosenPage == api.view().page && api.view().error.isEmpty() && ! api.view().busy);

        beginTest ("A failed continuation stays local and retries only on demand");
        expect (choose ("Cursor fixture"));
        if (! completed()) return;
        panel.refresh();
        expect (awaitCollections ([&] { return api.view().collectionAppendError.isNotEmpty(); }));
        panel.refresh();
        const auto failedRevision = api.view().revision;
        auto* retry = collectionControl<juce::Button> (panel, "Retry loading collections");
        expect (retry && retry->isShowing() && retry->isEnabled() && list->getNumRowsInTree() == 1);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        expect (api.view().revision == failedRevision && api.view().error.isEmpty());
        if (! retry) return;
        retry->onClick();
        expect (api.view().appendingCollections && ! api.view().busy);
        expect (awaitCollections ([&] { return api.view().collectionAppendError.isNotEmpty(); }));
        panel.refresh();

        beginTest ("Search-only catalogues retain search while releasing the collection sidebar width");
        const auto providerBounds = providers->getBounds();
        expect (choose ("Search archive"));
        expect (! toggle->isShowing() && providerBounds == providers->getBounds());
        panel.refresh();
        expect (! list->isVisible() && ! type->isVisible());
        auto* query = collectionControl<juce::TextEditor> (panel.toolbarComponent(), "Search terms");
        expect (query != nullptr);
        if (query)
        {
            query->setText ("harbour");
            expect (awaitCollections ([&]
            {
                const auto* search = collectionControl<juce::Button> (panel.toolbarComponent(), "Search catalogue");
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
            expect (awaitCollections ([&] { return ! historyEditor->isReadOnly(); }),
                    "Restoring a search must switch back to the searchable provider before reading the results");
            if (! completed()) return;
            panel.refresh();
            expect (api.view().page && api.view().page->provider == "legacy" && api.view().page->input == saved.query,
                    "Restored search provider and query must match the history entry");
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
        beginTest ("A real double click plays across playlist pages from the clicked occurrence once");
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
        expect (awaitCollections ([&] { return ! api.view().appending; }));
        panel.refresh();
        const auto page = api.view().page;
        expect (page && table->rowCount() == 6);
        if (! page || table->rowCount() != 6) return;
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
        if (! completed()) return;
        panel.refresh();
        expectEquals (activations, 1);
        expectEquals (table->getSelectedRow(), 1);
        expectEquals (player.getPlaylist().size(), 6);
        expectEquals (player.getPlaylist().getSelectedIndex(), 1);
        expect (player.getViewState().loading);
        expectEquals (static_cast<int> (player.getPlaybackQueue().size()), 6);
        expect (api.view().page == page && ! api.view().busy, "Playback retains the current bounded catalogue page");
        expectEquals (second.requests.load(), 0);
        expectEquals (last.requests.load(), 0);
        if (player.getPlaylist().size() != 6) return;
        const auto queue = player.getPlaylist().getTracks();
        for (size_t i = 0; i < page->items.size(); ++i)
            expectEquals (queue[i].source.itemId, page->items[i].track.source.itemId);
        expectEquals (queue.back().source.itemId, juce::String ("later"));
        expect (queue[1].id != queue[3].id && queue[1].libraryId == queue[3].libraryId,
                "Repeated playlist recordings retain distinct queue occurrences");

        beginTest ("Return during remote preparation keeps a single queue and current occurrence");
        expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (activations, 2);
        if (! completed()) return;
        panel.refresh();
        expectEquals (player.getPlaylist().size(), 6);
        expectEquals (static_cast<int> (player.getPlaybackQueue().size()), 6);
        first.hold = false;
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        expect (player.isPlaying());
        const auto playbackQueue = player.getPlaylist().getTracks();
        expectEquals (player.getLoadedTrackId(), playbackQueue[1].id);
        const auto checkOrderedQueue = [&] (size_t current)
        {
            const auto visible = player.getPlaybackQueue();
            expectEquals (static_cast<int> (visible.size()), 6);
            for (size_t i = 0; i < std::min (visible.size(), playbackQueue.size()); ++i)
            {
                expectEquals (visible[i].track.id, playbackQueue[i].id);
                expect (visible[i].current == (i == current));
            }
        };
        checkOrderedQueue (1);
        expectEquals (last.requests.load(), 0, "Distant page entries are not resolved eagerly");

        beginTest ("Natural completion reads the next remote recording and retains repeated playlist positions");
        juce::AudioBuffer<float> pcm (2, 256);
        // The simulated device has no audio thread. Drive it in batches between UI dispatches,
        // checking each block so even the 100 ms recordings must be audible in order.
        const auto renderUntil = [&] (const auto& reached, const juce::String& description)
        {
            int blocks = 0;
            bool done = false;
            const bool success = awaitCollections ([&]
            {
                for (int n = 0; n < 32 && ! done; ++n)
                {
                    device->render (pcm);
                    player.synchronizePlayback();
                    ++blocks;
                    done = reached();
                }
                return done;
            });
            expect (success, description + " (blocks " + juce::String (blocks) + ", position "
                + juce::String (player.getCurrentPositionSeconds(), 3) + " s, requests "
                + juce::String (first.requests.load()) + "/" + juce::String (second.requests.load())
                + "/" + juce::String (last.requests.load()) + ")");
        };
        const auto audible = [&] (const juce::String& idToHear)
        {
            return player.getLoadedTrackId() == idToHear && pcm.getMagnitude (0, pcm.getNumSamples()) > 0;
        };
        for (const auto index : { 2, 3, 4, 5 })
        {
            renderUntil ([&] { return audible (playbackQueue[static_cast<size_t> (index)].id); },
                         "Expected audio from queue position " + juce::String (index));
            expectEquals (player.getPlaylist().getSelectedIndex(), index);
            checkOrderedQueue (static_cast<size_t> (index));
        }
        expect (second.requests.load() > 0 && last.requests.load() > 0);
        renderUntil ([&] { return ! player.isPlaying(); }, "Playback reaches the end of the queue");
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        expect (api.view().page == page && ! api.view().busy);

        beginTest ("Repeat all shows each queue occurrence once while retaining a repeated recording");
        player.setRepeatMode (RepeatMode::all);
        table->selectRow (1);
        expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        if (! completed()) return;
        panel.refresh();
        const auto checkCycle = [&] (int copies = 1)
        {
            const auto visible = player.getPlaybackQueue();
            expectEquals (static_cast<int> (visible.size()), 6 * copies);
            std::unordered_set<std::string> occurrenceIds;
            for (const auto& item : visible) occurrenceIds.insert (item.track.id.toStdString());
            expectEquals (static_cast<int> (occurrenceIds.size()), 6 * copies);
            expectEquals (static_cast<int> (std::count_if (visible.begin(), visible.end(), [] (const auto& item)
                { return item.track.source.itemId == "one"; })), 2 * copies);
            return visible;
        };
        checkCycle();
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        checkCycle();
        table->selectRow (4);
        expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        if (! completed()) return;
        panel.refresh();
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        const auto wrappedId = player.getPlaylist().getTrack (0)->id;
        renderUntil ([&] { return audible (wrappedId); }, "The last remote recording continues into the next repeat cycle");
        expect (player.isPlaying());
        checkCycle();
        expect (player.setPlaying (false));

        beginTest ("Starting on the last playlist row keeps shuffle and includes earlier pages without repeat");
        player.setRepeatMode (RepeatMode::off);
        player.setShuffleEnabled (true);
        table->selectRow (5);
        expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        if (! completed()) return;
        panel.refresh();
        expect (player.getPlaylist().isShuffleEnabled());
        expectEquals (player.getPlaylist().size(), 6);
        expectEquals (player.getPlaylist().getSelectedIndex(), 5);
        if (player.getPlaylist().size() != 6) return;
        expectEquals (player.getPlaylist().getTrack (5)->source.itemId, juce::String ("later"));
        checkCycle();

        beginTest ("Appending a whole playlist extends the active shuffle cycle and Next follows the displayed queue");
        const auto selectedId = player.getPlaylist().getTrack (5)->id;
        table->selectRangeOfRows (0, 5);
        auto* enqueue = collectionControl<juce::Button> (panel, "Add to queue");
        expect (enqueue && enqueue->isEnabled());
        if (enqueue && enqueue->isEnabled()) enqueue->onClick();
        expectEquals (player.getPlaylist().size(), 12);
        expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
        expectEquals (player.getLoadedTrackId(), selectedId);
        const auto extended = checkCycle (2);
        for (size_t i = 1; i < extended.size(); ++i)
        {
            expect (player.nextTrack());
            expect (awaitCollections ([&] { return ! player.getViewState().loading; }));
            expectEquals (player.getLoadedTrackId(), extended[i].track.id);
        }
        expect (! player.nextTrack());

        beginTest ("Online modifier selection and select all feed ordered bulk queue actions");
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
        expectEquals (table->getNumSelectedRows(), 6, "Select all includes the appended rows");
        player.clearPlaylist();
        enqueue->onClick();
        expectEquals (player.getPlaylist().size(), 6);
        expect (api.view().page == selectionPage && ! api.view().busy);

        beginTest ("Return starts from the last selected row while text select all stays in the search field");
        clickRow (*table, 1);
        clickRow (*table, 3, juce::ModifierKeys::shiftModifier);
        expect (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        if (! completed()) return;
        panel.refresh();
        expectEquals (player.getPlaylist().size(), 6);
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
 {id:'archive',name:'Recordings',actions:['search','playlist','collections','resolve']},
 {id:'web',name:'Library',actions:['playlist','collections'],
  account:{serviceUrl:'https://music.example',website:{page:'/#/my',routes:['/playlist?id=']}}}]},async ({action,params})=>{
 if(action==='resolve')return {url:'AUDIO_URL',version:'1'};
 if(params.input==='7')return {id:'7',name:'On repeat',items:[{id:'song',title:'Night',artists:['Fixture'],album:'Night',durationSeconds:180}],nextCursor:null};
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
        auto* save = collectionControl<juce::Button> (panel, "Save playlist");
        auto* more = collectionControl<juce::Button> (panel, "Actions");
        auto* status = collectionControl<juce::Label> (panel, "Online catalogue status");
        expect (table && enqueue && addToPlaylist && save && more && status);
        if (! table || ! enqueue || ! addToPlaylist || ! save || ! more || ! status) return;
        expect (! addToPlaylist->isVisible() && ! addToPlaylist->isEnabled());
        expect (awaitCollections ([&] { return ! api.view().appending; }));
        panel.refresh();
        expectEquals (table->rowCount(), 6);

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
        const auto rightClickRow = [&] (int row, const juce::String& command, const juce::String& submenu = {},
                                       std::function<void()> navigate = {})
        {
            const auto show = table->contextMenu;
            bool pressed = false;
            table->contextMenu = [&] (int index, juce::Point<int> screen)
            {
                show (index, screen);
                // Activate before the peer forwards this event to JUCE's
                // global listeners, which dismiss unfocused background menus.
                auto* menu = juce::Component::getCurrentlyModalComponent();
                if (! submenu.isEmpty())
                {
                    if (! pressOnlineMenuItem (menu, submenu)) return;
                    menu = juce::Component::getCurrentlyModalComponent();
                }
                if (navigate) navigate();
                pressed = pressOnlineMenuItem (menu, command);
            };
            time += 1000;
            const auto position = host.getLocalPoint (table, table->getCellPosition (1, row, true).getCentre()).toFloat();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, {}, 0, 0, time);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position,
                juce::ModifierKeys::rightButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, {}, 0, 0, time + 2);
            table->contextMenu = show;
            expect (pressed, "Missing row command: " + command);
            if (! pressed) juce::PopupMenu::dismissAllActiveMenus();
        };

        StatusFeedback notices;
        panel.onNotice = [&] (const juce::String& message) { notices.showSuccess (message, 0.0); };
        const auto metadata = status->getText();
        const auto checkNotice = [&]
        {
            expect (notices.message().isNotEmpty());
            expectEquals (status->getText(), metadata);
            expectEquals (status->getTooltip(), metadata);
            expect (api.view().message.isEmpty());
            expect (notices.expire (3.0));
            panel.refresh();
            expect (notices.message().isEmpty());
            expectEquals (status->getText(), metadata);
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
        checkNotice();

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
        checkNotice();

        // 3. Actions menu -> Add to existing playlist
        table->selectRow (2);
        more->onClick();
        expect (chooseOnlineMenuItem ("Road trip", "Add to playlist"));
        expect (playlistItemIds (roadTripId) == juce::StringArray { "before", "one", "one", "last", "two" });
        checkNotice();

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
        checkNotice();

        // 5. Play next, Add to library, Add to favourites
        player.clearPlaylist();
        table->selectRow (0);
        enqueue->onClick();
        checkNotice();
        table->selectRow (4);
        enqueue->onClick();
        checkNotice();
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
        checkNotice();

        const auto laterSource = api.view().page->items.back().track.source;
        expect (player.getLibrary().findTrackBySource (laterSource) == nullptr);
        table->selectRow (5);
        more->onClick();
        expect (chooseOnlineMenuItem ("Add to library"));
        const auto* laterInLibrary = player.getLibrary().findTrackBySource (laterSource);
        const auto laterLibraryId = laterInLibrary ? laterInLibrary->id : juce::String {};
        expect (laterLibraryId.isNotEmpty() && ! player.getLibrary().isFavourite (laterLibraryId));
        checkNotice();
        more->onClick();
        expect (chooseOnlineMenuItem ("Add to favourites"));
        expect (laterLibraryId.isNotEmpty() && player.getLibrary().isFavourite (laterLibraryId));
        checkNotice();

        // 6. Right-click context menu preserves multi-selection on selected row and selects unselected row
        beginTest ("Right-click context menu preserves multi-selection and selects unselected rows");
        clickRow (1);
        clickRow (3, juce::ModifierKeys::commandModifier);
        expectEquals (table->getNumSelectedRows(), 2);
        rightClickRow (3, "Add to favourites");
        expectEquals (table->getNumSelectedRows(), 2);
        expect (table->isRowSelected (1) && table->isRowSelected (3));
        expect (awaitCollections ([&]
        {
            const auto* track = player.getLibrary().findTrackBySource (api.view().page->items[1].track.source);
            return track && player.getLibrary().isFavourite (track->id);
        }));

        const auto roadTripCountBefore = static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size());
        rightClickRow (0, "Road trip", "Add to playlist");
        expectEquals (table->getNumSelectedRows(), 1);
        expect (table->isRowSelected (0));
        expect (awaitCollections ([&] {
            return static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size()) == roadTripCountBefore + 1;
        }));
        expectEquals (playlistItemIds (roadTripId)[roadTripCountBefore], juce::String ("before"));
        checkNotice();

        // 7. Stale menu selections after page change are safely ignored
        beginTest ("Stale Add to playlist and context menu selections are ignored during page changes");
        const auto countBeforeStale = static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size());
        const auto firstPage = api.view().page;
        table->selectRow (0);
        addToPlaylist->onClick();
        api.search (sourceId, "archive", "ordered");
        // Dispatch the old menu action as navigation starts. Waiting for the remote
        // response first lets JUCE dismiss the menu on a background desktop.
        expect (chooseOnlineMenuItem ("Road trip"));
        if (! completed()) return;
        expect (api.view().page && ! api.view().page->sameDestination (*firstPage));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size()), countBeforeStale,
                      "A stale Add to playlist menu from an old page must not modify the playlist");
        panel.refresh();
        const auto playlistsBeforeStale = static_cast<int> (player.getLibrary().getPlaylists().size());
        rightClickRow (0, juce::String::fromUTF8 ("New playlist…"), "Add to playlist", [&] { api.navigateBack(); });
        if (! completed()) return;
        expect (api.view().page && api.view().page->sameDestination (*firstPage));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylists().size()), playlistsBeforeStale,
                      "A stale context menu from an old page must not create a playlist");
        expect (notices.message().isEmpty());
        panel.refresh();

        // 8. Bounds and pairwise non-overlap across standard, wide, and compact sizes
        beginTest ("Online action bar stays within bounds without overlap across standard and compact sizes");
        expect (save->isVisible() && save->isEnabled());
        save->onClick();
        if (! completed()) return;
        panel.refresh();
        checkNotice();
        for (const auto size : { juce::Point<int> (1240, 800), juce::Point<int> (1040, 700),
                                 juce::Point<int> (850, 480), juce::Point<int> (440, 248) })
        {
            host.setSize (size.x, size.y);
            panel.setBounds (host.getLocalBounds());
            panel.refresh();
            table->selectRow (0);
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
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        beginTest ("Personal playlist commands follow selection and account actions require an explicit confirmation");
        auto* provider = collectionControl<juce::ComboBox> (panel, "Catalogue provider and extension");
        expect (provider && provider->getNumItems() == 2);
        if (! provider) return;
        provider->setSelectedItemIndex (1, juce::sendNotificationSync);
        if (! completed()) return;
        api.accountPlaylists (sourceId, "web");
        if (! completed()) return;
        const auto profile = juce::Uuid().toString();
        const auto saved = api.saveWebsitePlaylists (sourceId, "web", api.view().configuration.importedSources.front().digest,
                                                       { { "7", "On repeat" } }, profile);
        expect (saved.wasOk(), saved.getErrorMessage());
        if (saved.failed()) return;
        api.accountPlaylist (sourceId, "web", "7");
        if (! completed()) return;
        panel.setBounds (0, 0, 960, 520);
        panel.refresh();
        expect (table->isShowing() && table->getNumSelectedRows() == 0 && table->rowCount() == 1);
        more->onClick();
        juce::StringArray rootCommands, accountCommands;
        expect (pressOnlineMenuItem (juce::Component::getCurrentlyModalComponent(), "Account", &rootCommands));
        expect (! rootCommands.contains ("Add to playlist") && ! rootCommands.contains ("Play next")
                && ! rootCommands.contains ("Open source link") && ! rootCommands.contains ("Sign out"));
        expect (pressOnlineMenuItem (juce::Component::getCurrentlyModalComponent(), "Sign out", &accountCommands));
        const auto ellipsis = juce::String::charToString (0x2026);
        expect (accountCommands.contains ("Switch account" + ellipsis) && accountCommands.contains ("Browse website" + ellipsis));
        juce::PopupMenu::dismissAllActiveMenus();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
        expect (api.view().collections && api.view().collections->accountBinding == profile);
        table->selectRow (0);
        more->onClick();
        expect (chooseOnlineMenuItem ("Road trip", "Add to playlist"));
        expectEquals (static_cast<int> (player.getLibrary().getPlaylist (roadTripId)->entries.size()), countBeforeStale + 1);
       #endif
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
   if(params.query==='Northbound') return {items:[
     {id:'s1',title:'Northern Lights',artists:['Northbound'],album:'',durationSeconds:180},
     {id:'s3',title:'New single',artists:['A guest','Northbound'],album:'',durationSeconds:180},
     {id:'s4',title:'Northbound',artists:['Southbound'],album:'',durationSeconds:180}
   ],nextCursor:null,total:3};
   if(params.query==='\u5317\u5cb8\u4e50\u56e2') return {items:[{id:'solo',title:'Solo',artists:[params.query],album:'',durationSeconds:180}],nextCursor:null};
   if(params.query==='duet') return {items:[{id:'duet',title:'Night Tapes',artists:['Northbound','\u5317\u5cb8\u4e50\u56e2'],album:'Session '.repeat(32),durationSeconds:180}],nextCursor:null};
   if(params.query==='initial') return {items:[
     {id:'s1',title:'Northern Lights',artists:['Northbound'],album:'Night Tapes',durationSeconds:180},
     {id:'s2',title:'Sunrise',artists:['Southbound'],album:'Morning Tapes',durationSeconds:140}
   ],nextCursor:null,total:2};
   return {items:[{id:'s1',title:'Found for ' + params.query,artists:['Northbound'],album:'Night Tapes',durationSeconds:180}],nextCursor:null,total:1};
 }
 if(action==='search') {
   if(params.query==='long list') return {items:Array.from({length:50},(_,i)=>track('long'+i,'Track '+i,'Harbour Sessions','alb.harbour')),nextCursor:null,total:50};
   if(params.query==='empty result') return {items:[],nextCursor:null,total:0};
   if(params.query==='request failure') throw Error('Catalogue unavailable');
   if(params.query==='shared name') return {items:[
     {...track('same','Collaboration','Crossings'),artists:['Northbound','Northbound'],
      artistRefs:[{id:'art.north',name:'Northbound'},{id:'art.second',name:'Northbound'}]}
   ],nextCursor:null};
   if(params.query==='A, B & C') return {items:[{id:'band',title:'Band track',artists:[params.query],album:'',durationSeconds:180}],nextCursor:null};
   if(params.query==='guests') return {items:[
     {...track('guest','Union','Crossings'),artists:['A, B & C','Northbound']},
     track('solo','Solo','Winter Sketches')
   ],nextCursor:null};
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
   if(params.id==='art.long') return {id:params.id,name:'Long set',items:Array.from({length:50},(_,i)=>track('long'+i,'Track '+i,'Harbour Sessions','alb.harbour')),nextCursor:null};
   if(params.id==='art.second') return {id:params.id,name:'Northbound',items:[track('other','Solo set','Solo')],nextCursor:null};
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
                expect (providerBox->getRight() < back->getX() && back->getRight() < forward->getX());
                if (width >= 1040)
                {
                    expectEquals (query->getY(), back->getY());
                    expect (query->getX() > forward->getRight() && query->getRight() < search->getX());
                }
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

        const auto submit = [&] (const juce::String& input, const juce::String& terms, int group)
        {
            query->setText (input);
            panel.refresh();
            query->onReturnKey();
            if (! completed()) return false;
            panel.refresh();
            const auto& page = api.view().page;
            const bool matched = page && page->action == "search" && page->input == terms && page->searchGroup == group;
            expect (matched, "Search terms and type for " + input);
            return matched;
        };
        beginTest ("Combined search opens artist and album previews above the original songs");
        const auto combinedPage = api.view().page;
        auto* artistPreview = collectionControl<juce::Button> (panel, "Northbound");
        auto* albumPreview = collectionControl<juce::Button> (panel, "Harbour Sessions, Northbound");
        auto* showArtists = collectionControl<juce::Button> (panel, "Show all artists");
        auto* showAlbums = collectionControl<juce::Button> (panel, "Show all albums");
        auto* showSongs = collectionControl<juce::Button> (panel, "Show all songs");
        expect (combinedPage && combinedPage->searchGroup == 0 && table->isShowing());
        expect (artistPreview && albumPreview && showArtists && showAlbums && showSongs);
        if (! artistPreview || ! albumPreview || ! showArtists || ! showAlbums || ! showSongs) return;
        for (auto* button : { artistPreview, albumPreview, showArtists, showAlbums, showSongs })
            expect (button->isShowing() && button->isEnabled() && button->getBottom() <= table->getY());
        expect (! artistPreview->getBounds().intersects (albumPreview->getBounds()));
        expectEquals (table->rowCount(), 3);
        capture ("search-combined-1240");
        const auto combinedHistory = api.searchHistory().entries();
        artistPreview->onClick();
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "artist" && api.view().page->entityId == "art.north");
        back->onClick();
        expect (api.view().page == combinedPage && albumPreview->isShowing());
        albumPreview->onClick();
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "album" && api.view().page->entityId == "alb.harbour");
        back->onClick();
        expect (api.view().page == combinedPage && api.searchHistory().entries() == combinedHistory);

        beginTest ("Search headings and typed filters retain the query and restore the requested result type");
        showArtists->onClick();
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->searchGroup == 2 && api.view().page->input == "harbour");
        expectEquals (query->getText(), juce::String ("type:artists harbour"));
        expect (albumList->isShowing() && ! table->isShowing());
        expectEquals (albumList->getListBoxModel()->getNumRows(), 1);
        expectEquals (albumList->getListBoxModel()->getNameForRow (0), juce::String ("Northbound"));
        capture ("search-artists-1240");
        back->onClick();
        expect (api.view().page == combinedPage && ! back->isEnabled() && forward->isEnabled());
        if (! submit ("coast type:albums", "coast", 3)) return;
        expect (albumList->isShowing() && ! table->isShowing() && ! forward->isEnabled());
        expectEquals (albumList->getListBoxModel()->getNumRows(), 2);
        capture ("search-albums-1240");
        const auto albumsPage = api.view().page;
        albumList->getListBoxModel()->returnKeyPressed (1);
        if (! completed()) return;
        panel.refresh();
        checkNavigationLayout (false);
        expect (api.view().page && api.view().page->entityId == "alb.winter");
        back->onClick();
        panel.refresh();
        expect (api.view().page == albumsPage && albumList->isShowing());
        expect (back->isEnabled() && forward->isEnabled());
        checkNavigationLayout (false);
        expectEquals (query->getText(), juce::String ("type:albums coast"));
        forward->onClick();
        panel.refresh();
        expect (api.view().page && api.view().page->entityId == "alb.winter");
        expect (back->isEnabled() && ! forward->isEnabled());
        checkNavigationLayout (false);
        back->onClick();
        back->onClick();
        panel.refresh();
        expect (api.view().page == combinedPage && artistPreview->isShowing() && albumPreview->isShowing());
        if (! submit ("type:songs harbour", "harbour", 1)) return;
        expect (table->isShowing() && ! albumList->isShowing() && ! artistPreview->isShowing() && ! albumPreview->isShowing());
        back->onClick();
        expect (api.view().page == combinedPage && query->getText() == "harbour" && ! back->isEnabled());
        expectEquals (table->row (0).title, juce::String ("Harbour Song"));
        expectEquals (table->row (2).title, juce::String ("December"));

        auto at = juce::Time::currentTimeMillis();
        const auto clickPoint = [&] (juce::Point<int> local, int clicks = 1, int modifiers = 0)
        {
            const juce::ScopedValueSetter<juce::ModifierKeys> heldModifiers (
                juce::ModifierKeys::currentModifiers, juce::ModifierKeys (modifiers));
            at += 1000;
            const auto point = host.getLocalPoint (table, local).toFloat();
            auto* peer = host.getPeer();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, modifiers, 0, 0, at);
            for (int i = 0; i < clicks; ++i)
            {
                peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point,
                                        juce::ModifierKeys::leftButtonModifier | modifiers, 0, 0, at + i * 100 + 1);
                peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, modifiers, 0, 0, at + i * 100 + 2);
            }
        };
        const auto labelPoint = [&] (int column, int index)
        {
            const auto cell = table->getCellPosition (column, index, true);
            SkinRenderContext context;
            context.bounds = cell.toFloat();
            context.textAlignment = "left";
            const auto style = adapter.slotTextStyleFor (*table, SkinRenderTarget::table,
                column == 2 ? "cell.artist" : "cell.album", context);
            expect (style.has_value());
            return style ? juce::Point<int> { juce::roundToInt (style->bounds.getX() + style->font.getHeight()),
                                             juce::roundToInt (style->bounds.getCentreY()) } : cell.getCentre();
        };
        const auto clickCell = [&] (int column) { clickPoint (labelPoint (column, 0)); };
        beginTest ("Blank metadata selects and plays the row while modified clicks extend the selection");
        const auto activate = table->activate;
        int activated = -1;
        table->activate = [&] (int index) { activated = index; };
        const auto artistCell = table->getCellPosition (2, 0, true);
        const auto albumCell = table->getCellPosition (4, 1, true);
        table->deselectAllRows();
        clickPoint (labelPoint (2, 0), 0);
        auto* firstRow = table->getComponentForRowNumber (0);
        expect (firstRow && firstRow->getMouseCursor() == juce::MouseCursor::PointingHandCursor);
        clickPoint ({ artistCell.getRight() - 20, artistCell.getCentreY() });
        expect (firstRow && firstRow->getMouseCursor() == juce::MouseCursor::NormalCursor);
        expect (table->getSelectedRow() == 0 && ! api.view().busy);
        clickPoint ({ albumCell.getRight() - 20, albumCell.getCentreY() }, 2);
        expect (table->getSelectedRow() == 1 && activated == 1 && ! api.view().busy);
        table->activate = activate;
        clickPoint (labelPoint (2, 0), 1, juce::ModifierKeys::commandModifier);
        expect (table->isRowSelected (0) && table->isRowSelected (1) && ! api.view().busy);
        clickPoint (labelPoint (4, 2), 1, juce::ModifierKeys::shiftModifier);
        expect (table->isRowSelected (1) && table->isRowSelected (2) && ! api.view().busy);
        table->deselectAllRows();
        beginTest ("Song metadata opens details by ID, preserving the query, history and queue");
        const auto historyBefore = api.searchHistory().entries();
        const auto originalSearch = api.view().page;
        const auto queueSize = player.getPlaylist().size();
        clickCell (2);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "artist" && api.view().page->entityId == "art.north");
        expect (api.searchHistory().entries() == historyBefore && query->getText() == "harbour");
        back->onClick();
        expect (api.view().page == originalSearch && table->getSelectedRow() == 0);
        clickCell (4);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "album" && api.view().page->entityId == "alb.harbour");
        expect (! table->getHeader().isColumnVisible (4) && table->row (0).title == "Opening Track");
        auto* credit = dynamic_cast<juce::Button*> (panel.findChildWithID ("online.albumArtist"));
        expect (credit && credit->isShowing());
        if (credit) credit->onClick();
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->entityId == "art.north");
        back->onClick();
        back->onClick();
        expect (api.view().page == originalSearch && table->getHeader().isColumnVisible (4));
        expect (api.searchHistory().entries() == historyBefore && query->getText() == "harbour");
        expectEquals (player.getPlaylist().size(), queueSize);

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
        auto* grid = dynamic_cast<PlaylistGridComponent*> (panel.findChildWithID ("online.artistAlbums"));
        expect (grid && grid->isShowing() && ! table->isVisible() && moreAlbums->isVisible());
        if (! grid) return;
        expectEquals (grid->visibleCollectionCount(), 1);
        moreAlbums->onClick();
        if (! completed()) return;
        panel.refresh();
        expectEquals (grid->visibleCollectionCount(), 2);
        expect (! moreAlbums->isVisible());
        capture ("artist-albums-1240");

        auto* card = collectionControl<juce::Button> (*grid, "Winter Sketches");
        expect (card && card->isShowing(), "The second album must be available as a keyboard-accessible card");
        if (! card) return;
        card->grabKeyboardFocus();
        expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        expect (awaitCollections ([&] { return api.view().busy || (api.view().page && api.view().page->action == "album"); }));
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
        expect (grid->isShowing() && ! table->isVisible());
        expectEquals (grid->visibleCollectionCount(), 2);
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

        beginTest ("A name-only artist finds credits beyond the current list and restores the original search");
        if (! submit ("initial", "initial", 0)) return;
        const auto initialPage = api.view().page;
        const auto initialHistory = api.searchHistory().entries();
        expectEquals (table->rowCount(), 2);
        table->selectRow (0);
        more->onClick();
        expect (chooseOnlineMenuItem ("Find artist: Northbound"));
        if (! completed()) return;
        panel.refresh();
        const auto snapshot = api.view().page;
        expect (snapshot && snapshot->provider == "basic" && snapshot->action == "artistTracks"
                && snapshot->entityId.isEmpty() && snapshot->name == "Northbound");
        expect (table->isShowing() && ! albumsTab->isVisible() && ! songsTab->isVisible());
        expect (table->rowCount() == 2 && table->row (1).title == "New single");
        expect (query->getText() == "initial" && api.searchHistory().entries() == initialHistory);
        back->onClick();
        expect (api.view().page == initialPage && table->rowCount() == 2 && table->getSelectedRow() == 0);
        forward->onClick();
        expect (api.view().page == snapshot && table->rowCount() == 2);
        back->onClick();
        clickCell (2);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "artistTracks" && api.view().page->name == "Northbound"
                && ! api.view().busy && table->rowCount() == 2 && api.searchHistory().entries() == initialHistory);
        back->onClick();
        expect (api.view().page == initialPage && ! back->isEnabled());

        beginTest ("A name-only album offers an explicit song search");
        table->selectRow (0);
        more->onClick();
        expect (chooseOnlineMenuItem ("Search album: Night Tapes"));
        if (! completed()) return;
        panel.refresh();
        expectEquals (query->getText(), juce::String ("type:songs Night Tapes"));
        expect (api.view().page && api.view().page->input == "Night Tapes" && api.view().page->searchGroup == 1);

        const auto beforeClick = api.view().page;
        const auto beforeHistory = api.searchHistory().entries();
        clickCell (4);
        juce::PopupMenu::dismissAllActiveMenus();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
        expect (api.view().page == beforeClick && ! api.view().busy && api.searchHistory().entries() == beforeHistory);

        beginTest ("A cell retains the complete album title and offers each credited artist");
        if (! submit ("duet", "duet", 0)) return;
        const auto duetPage = api.view().page;
        const auto duetHistory = api.searchHistory().entries();
        const auto artistName = juce::String::fromUTF8 ("北岸乐团");
        expect (api.view().page && ! api.view().page->items.empty()
                && api.view().page->items.front().track.artistNames().contains (artistName),
                "The duet must expose both artist credits");
        const auto follow = table->followLink;
        const auto creditPoint = [&] (const juce::String& prefix)
        {
            const auto cell = table->getCellPosition (2, 0, true);
            SkinRenderContext context;
            context.bounds = cell.toFloat();
            context.textAlignment = "left";
            const auto style = adapter.slotTextStyleFor (*table, SkinRenderTarget::table, "cell.artist", context);
            return style ? labelPoint (2, 0).translated (juce::roundToInt (
                juce::GlyphArrangement::getStringWidth (style->font, prefix)), 0) : cell.getCentre();
        };
        clickCell (2);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "artistTracks" && api.view().page->name == "Northbound");
        back->onClick();
        expect (api.view().page == duetPage);
        clickPoint (creditPoint ("Northbound, "));
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->action == "artistTracks" && api.view().page->input == artistName
                && api.view().page->entityId.isEmpty());
        expect (query->getText() == "duet" && api.searchHistory().entries() == duetHistory);
        back->onClick();
        expect (api.view().page == duetPage);
        const auto longTitle = juce::String::repeatedString ("Session ", 32).trimEnd();
        expectEquals (table->getTableListBoxModel()->getCellTooltip (0, 4), longTitle);
        table->followLink = [&] (int row, int column, const juce::String& artistCredit, juce::Point<int> location)
        {
            follow (row, column, artistCredit, location);
            expect (pressOnlineMenuItem (juce::Component::getCurrentlyModalComponent(), "Search album: " + longTitle));
        };
        clickCell (4);
        table->followLink = follow;
        expect (awaitCollections ([&] { return query->getText() == "type:songs " + longTitle; }));
        if (! completed()) return;
        expect (api.view().page && api.view().page->input == longTitle && api.view().page->searchGroup == 1);

        expect (selectProvider ("Rich archive"));
        beginTest ("A band name stays intact when only the second artist has a reference");
        if (! submit ("guests", "guests", 0)) return;
        const auto guestPage = api.view().page;
        std::vector<juce::Button*> guestButtons;
        for (auto* child : panel.getChildren())
            if (auto* button = dynamic_cast<juce::Button*> (child); button && button->isShowing()
                    && (button->getTitle() == "A, B & C" || button->getTitle() == "Northbound"))
                guestButtons.push_back (button);
        expectEquals (static_cast<int> (guestButtons.size()), 2, "Both artist previews should be visible above the song list");
        if (guestButtons.size() == 2)
            expect (! guestButtons[0]->getBounds().intersects (guestButtons[1]->getBounds()));
        clickCell (2);
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->name == "A, B & C" && api.view().page->entityId.isEmpty()
                && api.view().page->items.size() == 1);
        back->onClick();
        expect (api.view().page == guestPage);
        clickPoint (creditPoint ("A, B & C, "));
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->entityId == "art.north" && albumsTab->isShowing());
        back->onClick();
        expect (api.view().page == guestPage);

        beginTest ("Two people credited under the same name remain separately reachable");
        if (! submit ("shared name", "shared name", 0)) return;
        const auto sameNamePage = api.view().page;
        table->followLink = [&] (int row, int column, const juce::String& artistCredit, juce::Point<int> location)
        {
            follow (row, column, artistCredit, location);
            expect (pressOnlineMenuItem (juce::Component::getCurrentlyModalComponent(), "Northbound (art.second)"));
        };
        clickCell (2);
        table->followLink = follow;
        expect (awaitCollections ([&] { return api.view().page && api.view().page->entityId == "art.second"; }));
        panel.refresh();
        expect (table->rowCount() == 1 && table->row (0).title == "Solo set");
        back->onClick();
        expect (api.view().page == sameNamePage);

        beginTest ("Same-name results retain both IDs and the anonymous match");
        for (int group : { 2, 3 })
        {
            if (! submit (group == 2 ? "type:artists namesakes" : "namesakes type:albums", "namesakes", group)) return;
            expect (albumList->isShowing() && ! table->isShowing());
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

        beginTest ("Selecting a recycled artist row keeps its click target alive through column dispatch");
        api.artist (sourceId, "rich", "art.long");
        if (! completed()) return;
        panel.refresh();
        const int rowHeight = table->getRowHeight();
        const int tail = table->getViewport()->getMaximumVisibleHeight() / rowHeight + 3;
        table->getViewport()->setViewPosition (0, (tail - 2) * rowHeight);
        const auto bounds = table->getBounds();
        const auto position = table->getViewport()->getViewPositionY();
        juce::Component::SafePointer<juce::Component> row (table->getComponentForRowNumber (tail));
        expect (row != nullptr);
        table->selectRow (tail, true);
        expect (row != nullptr && table->getComponentForRowNumber (tail) == row.getComponent()
                && table->getBounds() == bounds && table->getViewport()->getViewPositionY() == position);
        if (! row || table->getBounds() != bounds) return;
        for (const int column : { 2, 4 })
        {
            table->deselectAllRows();
            clickPoint (labelPoint (column, tail));
            if (! completed()) return;
            panel.refresh();
            expect (api.view().page && api.view().page->entityId == (column == 2 ? "art.north" : "alb.harbour"));
            back->onClick();
            panel.refresh();
            expectEquals (table->getViewport()->getViewPositionY(), position);
        }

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
        const SearchHistoryEntry saved { "online", sourceId, "rich", "namesakes", "3" };
        auto& history = api.searchHistory().entries();
        expect (std::find (history.begin(), history.end(), saved) != history.end());
        expect (historyEditor->keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
        expect (chooseOnlineMenuItem (saved.query + "  (" + historyEditor->describe (saved) + ")"));
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->sourceId == sourceId && api.view().page->provider == "rich"
            && api.view().page->input == saved.query && api.view().searchGroup == 3);
        expectEquals (query->getText(), juce::String ("type:albums namesakes"));
        expect (albumList->isShowing() && ! table->isShowing() && albumList->getListBoxModel()->getNumRows() == 3);

        beginTest ("Visible history restores context and empty search recovery follows request state");
        auto* historyButton = collectionControl<juce::Button> (panel, "Recent online searches");
        auto* changeSearch = collectionControl<juce::Button> (panel, "Change search");
        expect (historyButton && historyButton->isVisible() && changeSearch);
        if (! historyButton || ! changeSearch) return;
        historyButton->onClick();
        expect (chooseOnlineMenuItem (saved.query + "  (" + historyEditor->describe (saved) + ")"));
        if (! completed()) return;
        panel.refresh();
        expect (api.view().page && api.view().page->provider == "rich" && api.view().searchGroup == 3);
        if (! submit ("type:albums harbour", "harbour", 3)) return;
        expect (albumList->isShowing() && ! table->isShowing() && albumList->getListBoxModel()->getNumRows() == 1);
        expectEquals (albumList->getListBoxModel()->getNameForRow (0), juce::String ("Harbour Sessions, Northbound"));
        if (! submit ("harbour", "harbour", 0)) return;
        expect (artistPreview->isShowing() && albumPreview->isShowing() && table->isShowing() && ! albumList->isShowing());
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

        beginTest ("A new player visit replaces the pending artist page in forward history");
        MusicLibraryPanel navigation (player, adapter);
        navigation.showOnline();
        navigation.onOnlineHistoryChanged = [&] { panel.refresh(); navigation.updateNavigation (true); };
        if (! submit ("harbour", "harbour", 0)) return;
        const auto origin = api.view().page;
        api.artist (sourceId, "rich", "art.north");
        if (! completed()) return;
        navigation.updateNavigation (true);
        navigation.goBack();
        expect (api.view().page == origin && navigation.canGoForward());
        navigation.showPlayer();
        navigation.goBack();
        expect (navigation.page() == MusicLibraryPanel::Page::online && api.view().page == origin);
        navigation.goForward();
        expect (navigation.page() == MusicLibraryPanel::Page::player && ! navigation.canGoForward());
        navigation.goBack();
        api.album (sourceId, "rich", "alb.winter");
        if (! completed()) return;
        navigation.updateNavigation (true);
        expect (! navigation.canGoForward() && api.view().page && api.view().page->action == "album");
    }
};
static OnlineArtistAlbumNavigationUiTests onlineArtistAlbumNavigationUiTests;

}
#endif
