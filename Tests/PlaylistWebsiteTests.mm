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
                account:{serviceUrl:'https://music.example',website:{page:'/#/my',routes:['/playlist?id=','/sets/'],listClass:'library',idPrefix:'set-',
                  loginButtonClass:'open',scanButtonClass:'scan',loginPanelClass:'box',libraryLinkClass:'profile',paginationClass:'pages'}}}]},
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
            PlaylistWebsite::inspect (browser, account, {}, [complete] (PlaylistWebsite::Page page)
            {
                complete (std::move (page.entries));
            });
            if (! waitForPage ([&] { return received->has_value(); })) { expect (false); return; }
            expect (received->value() == Items { { "set-7", "One", {}, {}, "https://art.example/set.jpg" },
                                                { "set-9", "Two" }, { "set-101", "Saved" }, { "set-42", "Dawn" }, { "set-88", "Second" } });

            auto options = account;
            options.website.loginClass = "account";
            options.website.libraryPage = "/me/created";
            options.website.likedPage = "/me/tracks";
            options.website.dailyPage = "/me/daily";
            options.website.trackRoutes = { "/song/" };
            const auto inspect = [&] (const juce::String& path, PlaylistWebsite::Step action = PlaylistWebsite::Step::read)
            {
                auto result = std::make_shared<std::optional<PlaylistWebsite::Page>>();
                PlaylistWebsite::inspect (browser, options, path, [result] (PlaylistWebsite::Page page) { *result = std::move (page); }, action);
                expect (waitForPage ([&] { return result->has_value(); }));
                return result->value_or (PlaylistWebsite::Page {});
            };
            const auto page = [&] (NSString* path, NSString* markup)
            {
                NSString* url = [@"https://music.example" stringByAppendingString:path];
                [browser loadHTMLString:markup baseURL:[NSURL URLWithString:url]];
                expect (waitForPage ([&] { return [browser.URL.absoluteString isEqualToString:url] && ! browser.loading; }));
            };
            beginTest ("The official login viewport follows the sign-in canvas and leaves unrelated canvases alone");
            options.website.page = "/login";
            page (@"/login", @"<div><p>扫码登录</p><div><canvas width=152 height=152></canvas></div></div>");
            const auto login = inspect ("/me/created");
            expect (juce::exactlyEqual (login.signInCode.size.width, 152.0) && !login.avatar && login.entries.empty());
            auto* preview = [[MWWebsiteLoginView alloc] initWithBrowser:browser];
            preview.frame = NSMakeRect (0, 0, 520, 320);
            [preview showCode:login.signInCode];
            [preview layoutSubtreeIfNeeded];
            const auto clip = browser.superview;
            auto target = login.signInCode;
            if (! browser.flipped) target.origin.y = NSHeight (browser.frame) - NSMaxY (login.signInCode);
            const auto mapped = [browser convertRect:target toView:clip];
            expect (NSContainsRect (clip.bounds, mapped) && NSContainsRect (preview.bounds, clip.frame)
                    && NSWidth (clip.frame) < 200, juce::String::fromUTF8 (NSStringFromRect (mapped).UTF8String)
                        + " inside " + juce::String::fromUTF8 (NSStringFromRect (clip.bounds).UTF8String));
            page (@"/", @"<div>扫码登录<div><canvas width=152 height=152></canvas></div></div><a href='/sets/55'>Public recommendation</a>");
            auto home = inspect ("/me/created");
            expect (NSIsEmptyRect (home.signInCode) && ! home.avatar && ! home.inLibrary && home.entries.empty());

            beginTest ("The compact view hides a scanned code while the same browser loads the account library");
            page (@"/login", @"<p>请在手机上确认登录</p>");
            const auto pending = inspect ("/me/created");
            [preview showCode:pending.signInCode];
            [preview layoutSubtreeIfNeeded];
            expect (preview.compact && NSIsEmptyRect (clip.frame) && ! pending.avatar && pending.entries.empty());
            page (@"/me/created", @"<div class='account'><img width=12 height=12></div>"
                   "<ul class='library'><li data-id='27'><h3>Mix</h3></li></ul>");
            const auto signedIn = inspect ("/me/created");
            expect (signedIn.avatar && signedIn.inLibrary && signedIn.entries.size() == 1
                    && signedIn.entries.front().id == "set-27" && preview.compact);
            beginTest ("A declared login panel opens the scan tab and keeps the provider's full choice of sign-in methods");
            page (@"/login", @"<form><button class=open onclick='document.body.innerHTML=0'>登录</button></form>"
                  "<div class=open><span onclick='this.hidden=true;document.querySelector(&quot;.scan&quot;).hidden=false'>登录</span> / 注册</div>"
                  "<div hidden class=scan onclick='this.hidden=true;document.querySelector(&quot;.box&quot;).hidden=false'>扫码登录更安全</div>"
                  "<div hidden class=box style='width:700px;height:514px'>扫码登录<iframe src='about:blank'></iframe></div>");
            const auto show = PlaylistWebsite::Step::presentLogin;
            expect (NSIsEmptyRect (inspect ("/me/created").signInCode));
            inspect ("/me/created", show);
            inspect ("/me/created", show);
            auto panel = inspect ("/me/created", show);
            expect (panel.loginPanel && juce::exactlyEqual (NSWidth (panel.signInCode), 700.0));
            [preview showPanel:panel.signInCode];
            [preview layoutSubtreeIfNeeded];
            expect (NSContainsRect (preview.bounds, clip.frame) && juce::exactlyEqual (NSHeight (clip.bounds), 514.0));
            [preview showWebsite];
            [preview layoutSubtreeIfNeeded];
            expect (NSEqualRects (browser.frame, preview.bounds));
            beginTest ("Dynamic account navigation ignores the home feed, cross-site links and unrelated profile areas");
            options.website.libraryPage.clear();
            page (@"/login", @"<a href='/sets/77'>Recommendation</a><a href='/unrelated'>我的歌单</a>"
                  "<div class=profile><a href='https://elsewhere.example/a'>我的音乐</a></div>");
            auto publicHome = inspect ("/login", show);
            expect (publicHome.libraryLink.isEmpty() && publicHome.entries.empty());
            page (@"/login", @"<div class=profile><a href='/u/me'>我的歌单</a></div>");
            expect (inspect ("/login", show).libraryLink == "/u/me");
            beginTest ("Localised account links, sign-in panels and scan instructions stay within the declared login page");
            for (NSString* label in @[@"マイプレイリスト", @"내 재생목록", @"Mis listas de reproducción", @"Mes playlists"])
            {
                page (@"/login", [NSString stringWithFormat:@"<div class=profile><a href='https://elsewhere.example/me'>%@</a>"
                      "<a href='/u/local'>%@</a></div>", label, label]);
                expect (inspect ("/login", show).libraryLink == "/u/local");
            }
            for (NSString* label in @[@"ログイン", @"로그인", @"Iniciar sesión", @"Se connecter"])
            {
                page (@"/login", [NSString stringWithFormat:@"<button class=open onclick='this.hidden=true;"
                      "document.querySelector(&quot;.box&quot;).hidden=false'>%@</button>"
                      "<div hidden class=box style='width:240px;height:180px'>%@</div>", label, label]);
                inspect ("/login", show);
                expect (inspect ("/login", show).loginPanel);
            }
            page (@"/login", @"<div class=box style='width:240px;height:180px'>Déconnexion</div>");
            expect (! inspect ("/login", show).loginPanel);
            for (NSString* label in @[@"QRコードをスキャン", @"QR 코드를 스캔", @"Escanea el código QR", @"Scannez le code QR"])
            {
                page (@"/login", [NSString stringWithFormat:@"<div>%@<div><canvas width=128 height=128></canvas></div></div>", label]);
                const auto qr = inspect ("/login", show);
                expect (! qr.loginPanel && ! NSIsEmptyRect (qr.signInCode));
            }
            options.website.libraryPage = "/me/created";
            beginTest ("Only a personal feed's next-page control advances, retaining repeated songs and disabling the last page");
            page (@"/me/tracks", @"<ul><li><a href='/song/A'>One</a></li></ul>"
                  "<button class=next onclick='document.body.innerHTML=0'>Next track</button>"
                  "<div class=pages><span class=current>1</span><button class=next onclick='this.disabled=true;"
                  "document.querySelector(&quot;.current&quot;).innerText=2;document.querySelector(&quot;ul&quot;).innerHTML+=document.querySelector(&quot;ul&quot;).innerHTML'>›</button></div>");
            const auto firstBatch = inspect ("/me/tracks");
            expect (firstBatch.hasNext && firstBatch.pageNumber == "1" && ! firstBatch.advanced);
            expect (inspect ("/me/tracks", PlaylistWebsite::Step::advance).advanced);
            const auto secondBatch = inspect ("/me/tracks");
            expect (! secondBatch.hasNext && secondBatch.pageNumber == "2" && secondBatch.entries.size() == 1
                    && secondBatch.entries.front().tracks == juce::StringArray { "A", "A" });
            beginTest ("Standalone Next links page the same feed without selecting a playback control");
            page (@"/me/tracks", @"<a href='/song/A'>One</a><a href='/me/tracks?page=2' class='next'>Next</a>");
            const auto standalone = inspect ("/me/tracks");
            expect (standalone.hasNext && ! standalone.incomplete && ! standalone.advanced);
            page (@"/me/tracks", @"<a href='/song/A'>One</a><button class=next>Next track</button>"
                  "<a href='/me/tracks?page=2' class=next onclick='this.hidden=true;return false'>Next</a>");
            expect (inspect ("/me/tracks", PlaylistWebsite::Step::advance).advanced);
            const auto end = inspect ("/me/tracks");
            expect (! end.hasNext && ! end.incomplete);
            beginTest ("Localised next buttons advance safely, while ambiguous or unsafe pagination stops automatic saving");
            for (NSString* label in @[@"下一页", @"Next page", @"次のページ", @"다음 페이지", @"Página siguiente", @"Page suivante"])
            {
                page (@"/me/tracks", [NSString stringWithFormat:@"<a href='/song/A'>One</a><nav>"
                      "<button aria-label='%@' onclick='this.disabled=true'>›</button></nav>", label]);
                const auto first = inspect ("/me/tracks");
                expect (first.hasNext && ! first.incomplete);
                expect (inspect ("/me/tracks", PlaylistWebsite::Step::advance).advanced);
                const auto last = inspect ("/me/tracks");
                expect (! last.hasNext && ! last.incomplete);
            }
            for (NSString* markup in @[@"<nav class=pages><button>More results</button></nav>",
                                      @"<button class=next onclick='this.remove()'>Next</button>",
                                      @"<span role=button class=next aria-label='Next'>›</span>",
                                      @"<a class=next href='/me/daily?page=2'>Next page</a>",
                                      @"<nav class=pages><a href='/me/daily?page=2'>Next page</a></nav>",
                                      @"<a rel=next href='/me/daily?page=2'>More</a>",
                                      @"<a class=next href='https://elsewhere.example/me/tracks?page=2'>Next</a>",
                                      @"<a class=next href='/me/daily?page=2'>Next</a>",
                                      @"<form><a class=next href='/me/tracks?page=2'>Next</a></form>",
                                      @"<nav><button>Suivant</button></nav>",
                                      @"<nav><span aria-current=page>1</span><button>2</button></nav>",
                                      @"<nav><a href='https://elsewhere.example/2'>Page suivante</a></nav>",
                                      @"<nav><form><button>次のページ</button></form></nav>"])
            {
                page (@"/me/tracks", [@"<a href='/song/A'>One</a>" stringByAppendingString:markup]);
                const auto uncertain = inspect ("/me/tracks", PlaylistWebsite::Step::advance);
                expect (! uncertain.advanced && uncertain.incomplete);
                expect (inspect ({}).incomplete);
            }
            beginTest ("A page without pagination cannot silently shorten an existing track snapshot");
            expect (PlaylistWebsite::needsSaveConfirmation (secondBatch.entries, firstBatch.entries, false));
            expect (! PlaylistWebsite::needsSaveConfirmation (firstBatch.entries, secondBatch.entries, false));
            expect (! PlaylistWebsite::needsSaveConfirmation (secondBatch.entries, Items { { "web.liked", "Likes" } }, false));
            expect (PlaylistWebsite::needsSaveConfirmation (secondBatch.entries, Items { { "web.liked", "Likes" } }, true));
            expect (PlaylistWebsite::needsSaveConfirmation (secondBatch.entries, Items { { "other", "Another list" } }, true));
            expect (! PlaylistWebsite::needsSaveConfirmation ({}, secondBatch.entries, true));
            beginTest ("Collection follows page identity and preserves all track occurrences");
            {
                using Mode = PlaylistWebsite::Mode;
                const Items saved { { "web.liked", "Likes", { "A", "B" } } };
                page (@"/me/tracks", @"<a href='/song/C'>C</a><a href='/song/D'>D</a>"
                      "<nav class=pages><span class=current>1</span><button aria-label='Next page'>›</button></nav>");
                const auto first = inspect ({});
                expect (first.hasNext && first.pageNumber == "1" && ! first.advanced);
                PlaylistWebsite::Selection manual;
                manual.merge (first, Mode::browse);
                manual.merge (first, Mode::browse);
                expect (manual.items.size() == 1 && manual.items.front().tracks == juce::StringArray { "C", "D" });
                expect (manual.needsReview (saved) && manual.needsReview ({}));
                page (@"/me/tracks", @"<a href='/song/D'>D</a><a href='/song/D'>D</a>"
                      "<nav class=pages><button>Previous page</button><span class=current>2</span></nav>");
                const auto last = inspect ({});
                expect (last.pageNumber == "2" && last.hasPrevious && ! last.hasNext);
                manual.merge (last, Mode::browse);
                manual.merge (last, Mode::browse);
                expect (manual.items.size() == 1 && manual.items.front().tracks == juce::StringArray { "C", "D", "D", "D" });
                expect (! manual.needsReview (saved));
                PlaylistWebsite::Selection backwards;
                backwards.merge (last, Mode::browse);
                expect (backwards.needsReview (saved));
                backwards.merge (first, Mode::browse);
                expect (backwards.items == manual.items && ! backwards.needsReview (saved));

                auto repeated = first;
                repeated.entries = last.entries;
                PlaylistWebsite::Selection identical;
                identical.merge (repeated, Mode::browse);
                identical.merge (last, Mode::browse);
                expect (identical.items.size() == 1 && identical.items.front().tracks == juce::StringArray { "D", "D", "D", "D" });
                PlaylistWebsite::Selection automatic;
                automatic.merge (first, Mode::refresh);
                expect (automatic.needsReview (saved)); // switched to manual browsing before the next page
                automatic.merge (last, Mode::refresh);
                expect (automatic.items == manual.items && ! automatic.needsReview (saved));
                automatic.merge (last, Mode::browse);
                expect (automatic.items == manual.items);
                auto missing = last;
                missing.pageNumber = "3";
                for (const auto mode : { Mode::browse, Mode::refresh })
                {
                    PlaylistWebsite::Selection gap;
                    gap.merge (first, mode);
                    gap.merge (missing, mode);
                    expect (gap.needsReview (saved), "A missing middle page must block automatic replacement");
                }

                auto unnumbered = first, unnumberedLast = last;
                unnumbered.pageNumber.clear();
                unnumberedLast.pageNumber.clear();
                PlaylistWebsite::Selection followed;
                followed.merge (unnumbered, Mode::refresh);
                followed.merge (unnumberedLast, Mode::refresh);
                expect (! followed.needsReview (saved) && followed.items == manual.items);
                PlaylistWebsite::Selection picked;
                picked.merge (unnumbered, Mode::browse);
                picked.merge (unnumberedLast, Mode::browse);
                expect (picked.needsReview (saved));

                for (NSString* path in @[@"/me/tracks?page=1", @"/me/tracks?pageIndex=1", @"/me/tracks?p=9&pageNo=1"])
                {
                    page (path, @"<a href='/song/C'>One</a><a href='/song/D'>Two</a>");
                    const auto single = inspect ({});
                    expect (single.pageNumber == "1" && ! single.hasNext && ! single.hasPrevious);
                    PlaylistWebsite::Selection capture;
                    capture.merge (single, Mode::browse);
                    expect (capture.needsReview (saved) && ! capture.needsReview (capture.items));
                    PlaylistWebsite::Selection refresh;
                    refresh.merge (single, Mode::refresh);
                    expect (! refresh.needsReview (saved));
                }
                beginTest ("The short page parameter distinguishes identical middle pages with matching controls");
                PlaylistWebsite::Selection middle;
                for (int index : { 2, 3 })
                {
                    page ([NSString stringWithFormat:@"/me/tracks?p=%d", index],
                          @"<a href='/song/C'>One</a><a href='/song/D'>Two</a>"
                          "<nav class=pages><button>Previous page</button><button>Next page</button></nav>");
                    const auto batch = inspect ({});
                    expect (batch.pageNumber == juce::String (index) && batch.hasPrevious && batch.hasNext);
                    middle.merge (batch, Mode::browse);
                    middle.merge (batch, Mode::browse);
                }
                expect (middle.items.size() == 1 && middle.items.front().tracks == juce::StringArray { "C", "D", "C", "D" });
                expect (middle.needsReview (saved));
            }
            beginTest ("Only the requested personal page supplies songs, preserving MID case, order and separate occurrences");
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
            expect (paged.hasNext && !paged.incomplete && paged.entries.size() == 2 && paged.entries.front().id == "set_a"
                    && paged.entries.front().name == "Songs" && paged.entries.back().id == "set_b");
            beginTest ("Visible lazy images and CSS covers keep only their public HTTPS paths");
            page (@"/me/created", @"<meta http-equiv='Content-Security-Policy' content=\"img-src 'none'\">"
                  "<ul class=collection><li data-id='a'><img width=48 height=48 data-src='//art.example/a.jpg?size=48'>My mix</li>"
                  "<li data-id='b' style='background-image:url(https://art.example/b.jpg#crop)'>Road</li></ul>");
            const auto covers = inspect ("/me/created");
            expect (covers.entries.size() == 2 && covers.entries[0].previewArtworkUrl == "https://art.example/a.jpg"
                    && covers.entries[1].previewArtworkUrl == "https://art.example/b.jpg");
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
        if (live.isEmpty())
        {
            const auto& savedWeb = reopened.view().configuration.importedSources.front().providers.at (provider).account.website;
            expect (savedWeb.loginPanelClass == "box" && savedWeb.loginButtonClass == "open" && savedWeb.scanButtonClass == "scan"
                    && savedWeb.libraryLinkClass == "profile" && savedWeb.paginationClass == "pages");
        }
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
                const auto previewKey = view.collections->items.front().previewCacheKey;
                const auto preview = player.resolveArtworkFile (previewKey);
                juce::String error;
                ArtworkStore artwork (root.getChildFile ("covers"));
                const juce::Image image (juce::Image::RGB, 32, 32, true);
                expect (artwork.storeThumbnail (previewKey, image, error).isNotEmpty() && preview.existsAsFile(), error);
                {
                    PlayerMusicSources nextLaunch (player, store, runtime, credentials);
                    nextLaunch.accountPlaylists (id, provider);
                    auto lists = nextLaunch.view().collections;
                    expect (lists && ! lists->items.empty() && lists->items.front().artworkUrl.isEmpty()
                            && artwork.isValid (lists->items.front().previewCacheKey));
                }
                expect (reopened.saveWebsitePlaylists (id, provider, imported.digest, { { "set-7", "Only this account" } }, second).wasOk());
                expect (view.collections && view.collections->items.size() == 1 && view.collections->accountBinding == second);
                expect (view.collections->items.front().previewCacheKey != previewKey);
                expect (waitForPage ([&] { return ! preview.existsAsFile(); }));
                expect (waitForPage ([&] { return ! contains (first); }, 5) && contains (second));
                reopened.disconnectAccount (id, provider);
                expect (waitForPage ([&] { return ! contains (second); }, 5) && ! view.collections);
            }
    }
};

PlaylistWebsiteTests playlistWebsiteTests;
}
