#include "ui/PlaylistWebsite_mac.h"
#include "sources/WebsiteSession.h"
#include "app/PlayerController.h"
#include "fixtures/AccountService.h"
#include "fixtures/LibraryAudioBackend.h"

namespace
{
bool waitForPage (const std::function<bool()>& ready, double seconds = 15)
{
    const auto until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000;
    while (! ready() && juce::Time::getMillisecondCounterHiRes() < until)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
    return ready();
}

class WebsitePlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
};

class ColdWebsiteRemovalTests final : public juce::UnitTest
{
public:
    ColdWebsiteRemovalTests() : UnitTest ("Cold website removal", "sources") {}

    void runTest() override
    {
        if (@available (macOS 14.0, *))
        {
            beginTest ("Cleanup completes on the main thread before the first browser opens");
            auto completed = std::make_shared<int> (0);
            for (int i = 0; i < 3; ++i)
                WebsiteSession::remove (juce::Uuid().toString(), [completed] (juce::Result)
                {
                    if ([NSThread isMainThread]) ++*completed;
                });
            expect (waitForPage ([&] { return *completed == 3; }));
        }
    }
};
static ColdWebsiteRemovalTests coldWebsiteRemovalTests;

class PlaylistWebsiteTests final : public juce::UnitTest
{
public:
    PlaylistWebsiteTests() : UnitTest ("Playlist website", "sources") {}

    void runTest() override
    {
        const auto live = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_TEST_PLAYLIST_WEBSITE", {});
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        beginTest ("Install an isolated website catalogue and switch to My playlists");
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        auto file = root.getChildFile ("source.js");
        if (live.isEmpty())
        {
            expect (file.replaceWithText (R"JS(
              moonwake.register({name:'Website',providers:[{id:'web',name:'Web',actions:['collections','playlist'],
                account:{serviceUrl:'https://music.example',website:{page:'/#/my',routes:['/playlist?id=','/sets/'],listClass:'library',idPrefix:'set-'}}}]},
                async ({action,params})=>action==='collections'?{items:[],nextCursor:null}:
                {id:params.input,name:'Test',items:[{id:'one',title:'Sea',artists:['Test'],album:'Sky',durationSeconds:5}],nextCursor:null})
            )JS"));
        }
        else file = juce::File (live);

        auto credentials = std::make_shared<accountFixture::MemoryCredentials>();
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceRuntime runtime (juce::File (MOONWAKE_RUNNER_PATH));
        WebsitePlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"),
                             root.getChildFile ("cache"), store, runtime, credentials, nullptr);
        PlayerMusicSources api (player, store, runtime, credentials);
        const auto& state = api.view();
        const auto idle = [&] { return waitForPage ([&] { return ! state.busy; }, 30); };
        api.inspect (file);
        if (! idle() || ! state.inspected || api.acceptInspected().failed()) { expect (false, state.error); return; }
        const auto imported = state.configuration.importedSources.front();
        const auto id = imported.id;
        const auto provider = imported.providers.begin()->first;
        const auto account = imported.providers.at (provider).account;
        if (! account.usesWebsite() || ! api.setEnabled (id, true).wasOk()) { expect (false); return; }
        api.accountPlaylists (id, provider);
        expect (idle() && ! state.collections && ! state.accountPrompt && credentials->empty());
        using Items = WebsitePlaylists::Items;
        auto received = std::make_shared<std::optional<Items>>();
        const auto complete = [received] (Items links) { *received = std::move (links); };
        if (live.isEmpty())
        {
            beginTest ("Only visible, same-origin playlist links enter the catalogue, once per ID");
            auto* config = [WKWebViewConfiguration new];
            config.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
            WKWebView* browser = [[WKWebView alloc] initWithFrame:NSMakeRect (0,0,1000,620) configuration:config];
            [browser loadHTMLString:@"<meta http-equiv='Content-Security-Policy' content=\"img-src 'none'\">"
                "<a href='/playlist?id=42&x=1'>Dawn</a><a href='/#/playlist?id=42'>Duplicate</a>"
                "<ul class='library'><li data-id='7'><img width=40 height=40 src='https://art.example/set.jpg?size=40#detail'><p class='name'>One</p><p>59</p></li>"
                "<li id='generated-571' data-matcher='playlist-9'><a title='Two'>Two</a></li><li data-id='2' hidden>Hidden</li></ul>"
                "<ul class='library'><li id='generated-572' data-matcher='/my/music/playlist?id=101'><p class='name'>Saved</p></li></ul>"
                "<ul><li data-id='12'>Unrelated</li></ul>"
                "<a href='/sets/88'>Second</a><a hidden href='/sets/77'>Hidden</a>"
                "<a href='https://other.example/sets/11'>Other</a><a href='/sets/33a'>Invalid</a>"
                baseURL:[NSURL URLWithString:@"https://music.example/"]];
            if (! waitForPage ([&] { return browser.URL != nil && ! browser.loading; })) { expect (false); return; }
            PlaylistWebsite::readPage (browser, account, complete);
            if (! waitForPage ([&] { return received->has_value(); })) { expect (false); return; }
            expect (received->value() == Items { { "set-7", "One", {}, {}, "https://art.example/set.jpg" },
                                                { "set-9", "Two" }, { "set-101", "Saved" }, { "set-42", "Dawn" }, { "set-88", "Second" } });

            beginTest ("Only the requested personal page supplies songs, preserving MID case, order and separate occurrences");
            auto options = account;
            options.website.loginClass = "account";
            options.website.libraryPage = "/me/created";
            options.website.likedPage = "/me/tracks";
            options.website.dailyPage = "/me/daily";
            options.website.trackRoutes = { "/song/" };
            const auto inspect = [&] (const juce::String& path)
            {
                auto result = std::make_shared<std::optional<PlaylistWebsite::Page>>();
                PlaylistWebsite::inspect (browser, options, path, [result] (PlaylistWebsite::Page page) { *result = std::move (page); });
                expect (waitForPage ([&] { return result->has_value(); }));
                return result->value_or (PlaylistWebsite::Page {});
            };
            const auto page = [&] (NSString* path, NSString* markup)
            {
                [browser loadHTMLString:markup baseURL:[NSURL URLWithString:[@"https://music.example" stringByAppendingString:path]]];
                expect (waitForPage ([&] { return [browser.URL.path isEqualToString:path] && ! browser.loading; }));
            };
            page (@"/", @"<a href='/sets/55'>Public recommendation</a>");
            auto home = inspect ("/me/created");
            expect (! home.avatar && ! home.inLibrary && home.entries.empty());
            page (@"/me/tracks", @"<div class='account'><img width=12 height=12></div>"
                   "<ul><li><a href='/song/Aa'>A</a><a href='/song/Aa'>A</a></li>"
                   "<li><a href='/song/Bb'>B</a></li><li><a href='/song/Aa'>A</a></li></ul>"
                   "<a href='https://another.example/song/cc'>Other site</a>");
            expect (inspect ("/me/daily").entries.empty());
            const auto likes = inspect ("/me/tracks");
            expect (likes.avatar && likes.inLibrary && likes.entries.size() == 1
                    && likes.entries[0].id == "web.liked" && likes.entries[0].tracks == juce::StringArray { "Aa", "Bb", "Aa" });
            page (@"/me/daily", @"<a href='/song/Today'>Today</a>");
            const auto daily = inspect ("/me/daily");
            expect (daily.entries.size() == 1 && daily.entries[0].id == "web.daily" && daily.entries[0].tracks[0] == "Today");
            page (@"/sets/42", @"<h1>Album</h1><a href='/song/Excerpt'>Partial preview</a>");
            const auto ordinary = inspect ({});
            expect (ordinary.entries.size() == 1 && ordinary.entries.front().tracks.isEmpty());
            page (@"/sets/73", @"<header><h1>Library</h1></header><main><h1 hidden>Previous</h1>"
                   "<div role='heading' aria-level='1'>Field notes</div></main>");
            const auto detail = inspect ({});
            expect (detail.entries == Items { { "set-73", "Field notes" } });

            beginTest ("Collection rows with non-numeric IDs are confined to the declared personal list");
            options.website.listClass = "collection";
            options.website.idFormat = "alphanumeric";
            options.website.idPrefix.clear();
            page (@"/me/created", @"<ul><li class=collection data-globalcollectionid='collection_1_A'><div class=item-title>Mix</div></li>"
                   "<li data-globalcollectionid='collection_2_B'>Unrelated</li></ul>");
            const auto library = inspect ("/me/created");
            expect (library.entries.size() == 1 && library.entries.front().id == "collection_1_A" && library.entries.front().name == "Mix");
            page (@"/me/created", @"<ul class='collection'><li data-collection-id='set_a'>"
                   "<span>12</span><span itemprop='name'>Songs</span></li>"
                   "<li data-playlist-id='set_b'><h3>Studio</h3></li><li data-user-id='12'>Account</li></ul>"
                   "<a rel='next' href='/me/created?p=2'>More</a>");
            const auto paged = inspect ("/me/created");
            expect (paged.incomplete && paged.entries.size() == 2 && paged.entries.front().id == "set_a"
                    && paged.entries.front().name == "Songs" && paged.entries.back().id == "set_b");
        }
        else
        {
            beginTest ("Interactive website import with a temporary WebKit session");
            NSWindow* host = NSApp.keyWindow;
            if (! host) { expect (false, "Interactive test needs a native test window."); return; }
            [host setContentSize:NSMakeSize (1080,690)];
            [host center];
            PlaylistWebsite::open (host, account, complete);
            if (! waitForPage ([&] { return received->has_value(); }, 300))
            {
                if (auto* current = host.attachedSheet) [host endSheet:current returnCode:NSModalResponseCancel];
                expect (false, "Selection timed out.");
                return;
            }
            logMessage ("Selected playlist count: " + juce::String (static_cast<int> (received->value().size())));
            for (const auto* label : { "Created", "Saved", "Liked", "Daily picks" })
            {
                int lists = 0, tracks = 0;
                for (const auto& item : **received)
                    if (item.category == label) { ++lists; tracks += item.tracks.size(); }
                logMessage (juce::String (label) + " lists=" + juce::String (lists) + " visible tracks=" + juce::String (tracks));
            }
        }
        if (received->value().empty()) { expect (false, "No playlists selected."); return; }
        beginTest ("Reopen selected links, fetch a playlist through the catalogue and clear links without a login grant");
        expect (api.saveWebsitePlaylists (id, provider, "changed", **received).failed());
        if (api.saveWebsitePlaylists (id, provider, imported.digest, **received).failed()) { expect (false); return; }
        if (live.isEmpty())
            expect (state.collections && ! state.collections->items.empty()
                    && state.collections->items.front().artworkUrl == "https://art.example/set.jpg");
        PlayerMusicSources reopened (player, store, runtime, credentials);
        reopened.accountPlaylists (id, provider);
        const auto& view = reopened.view();
        if (! view.collections || view.collections->items.size() != received->value().size()) { expect (false); return; }
        expect (view.collections->personal && view.collections->accountBinding.isEmpty());
        if (live.isEmpty()) expect (view.collections->items.front().artworkUrl.isEmpty());
        size_t count = 0;
        for (const auto& row : view.collections->items)
        {
            reopened.accountPlaylist (id, provider, row.id);
            if (! waitForPage ([&] { return ! view.busy; }, 30)) break;
            if (view.page && view.page->playlistId == row.id && ! view.page->items.empty()) break;
            if (++count >= 3) break;
        }
        expect (view.page && ! view.page->items.empty());
        if (view.page) logMessage ("First page track count: " + juce::String (static_cast<int> (view.page->items.size())));
        reopened.disconnectAccount (id, provider);
        expect (! view.collections && ! view.page && credentials->empty());
        MusicSourceConfiguration restored;
        expect (store.load (restored).wasOk() && restored.importedSources.front().providers.at (provider).account.website.saved.empty());
        if (live.isEmpty())
            if (@available (macOS 14.0, *))
            {
                beginTest ("Switching account replaces personal entries and sign out removes only the matching WebKit store");
                const auto first = juce::Uuid().toString();
                const auto second = juce::Uuid().toString();
                const auto identifier = [] (const juce::String& value)
                {
                    return [[NSUUID alloc] initWithUUIDBytes:juce::Uuid (value).getRawData()];
                };
                const auto contains = [&] (const juce::String& profile)
                {
                    NSUUID* key = identifier (profile);
                    auto found = std::make_shared<std::optional<bool>>();
                    [WKWebsiteDataStore fetchAllDataStoreIdentifiers:^(NSArray<NSUUID*>* ids)
                    {
                        *found = [ids containsObject:key];
                    }];
                    return waitForPage ([&] { return found->has_value(); }) && **found;
                };
                const juce::ScopeGuard clear ([&]
                {
                    for (const auto& key : { first, second })
                        if (contains (key)) WebsiteSession::remove (key, [] (juce::Result) {});
                });
                @autoreleasepool
                {
                    for (const auto& key : { first, second })
                    {
                        auto* data = [WKWebsiteDataStore dataStoreForIdentifier:identifier (key)];
                        auto* config = [WKWebViewConfiguration new];
                        config.websiteDataStore = data;
                        WKWebView* v = [[WKWebView alloc] initWithFrame:NSMakeRect (0,0,300,200) configuration:config];
                        [v loadHTMLString:@"<p>Library</p>" baseURL:[NSURL URLWithString:@"https://music.example/"]];
                        expect (waitForPage ([&] { return v.URL != nil && ! v.loading; }));
                    }
                }
                expect (contains (first) && contains (second));
                expect (reopened.saveWebsitePlaylists (id, provider, imported.digest, **received, first).wasOk());
                expect (view.collections && view.collections->accountBinding == first);
                expect (reopened.saveWebsitePlaylists (id, provider, imported.digest, { { "set-1234", "Only this account" } }, second).wasOk());
                expect (view.collections && view.collections->items.size() == 1 && view.collections->accountBinding == second);
                expect (waitForPage ([&] { return ! contains (first); }, 5) && contains (second));
                reopened.disconnectAccount (id, provider);
                expect (waitForPage ([&] { return ! contains (second); }, 5) && ! view.collections);
            }
    }
};

PlaylistWebsiteTests playlistWebsiteTests;
}
