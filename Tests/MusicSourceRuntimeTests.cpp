#include "sources/MusicSourceRuntime.h"
#include "sources/SourceScriptResult.h"
#include <juce_events/juce_events.h>
#include <future>
#include <tuple>
#include "fixtures/LoopbackHttp.h"
#if JUCE_MAC
 #include <Security/Security.h>
 #include <juce_audio_formats/juce_audio_formats.h>
 #include "fixtures/WavServer.h"
 #include "fixtures/TemporaryDirectoryCleanup.h"
#endif

#if JUCE_MAC
namespace
{
template <typename T>
auto ownedCF (T* value)
{
    return std::unique_ptr<T, decltype (&CFRelease)> (value, &CFRelease);
}

class SourceRuntimeTests final : public juce::UnitTest
{
public:
    SourceRuntimeTests() : UnitTest ("MusicSourceRuntime", "Sources") {}
    void runTest() override
    {
        std::async (std::launch::async, [this] { runBackground(); }).get();
    }
private:
    void runBackground()
    {
        resultReader();
        const auto fixtures = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/sources");
        MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
        std::atomic_bool cancelled { false };
        beginTest ("Playlist providers expose only a public account declaration during inspection");
        {
            const auto inspect = [&] (const juce::String& account, const juce::String& actions = "'collections','playlist'")
            {
                juce::TemporaryFile file (".js");
                expect (file.getFile().replaceWithText (
                    "moonwake.register({name:'Archive', providers:[{id:'library',name:'Library',actions:["
                    + actions + "],account:" + account + "}]},async()=>({items:[],nextCursor:null}));"));
                return runtime.inspect (file.getFile(), cancelled);
            };
            auto direct = inspect ("{serviceUrl:'https://example.test:8443/v1/',clientId:'desktop',scope:'playlists.read user:read'}");
            expect (direct.status.wasOk(), direct.status.getErrorMessage());
            if (direct.status.wasOk())
            {
                const auto& account = direct.value.providers.at ("library").account;
                expectEquals (account.serviceUrl, juce::String ("https://example.test:8443/v1"));
                expectEquals (account.clientId, juce::String ("desktop"));
                expectEquals (account.scope, juce::String ("playlists.read user:read"));
                expect (account.capabilities.isEmpty());
            }
            const auto basic = "{serviceUrl:'https://example.test',clientId:'desktop'}";
            expect (inspect (basic).status.wasOk());
            expect (inspect (basic, "'playlist'").status.failed());
            const auto website = inspect ("{serviceUrl:'https://example.test',website:{page:'/#/login',routes:['/playlist?id=']}}");
            expect (website.status.wasOk() && website.value.providers.at ("library").account.usesWebsite(),
                    website.status.getErrorMessage());
            const auto libraryWebsite = R"JS({serviceUrl:'https://example.test',
                capabilities:['login','playlists','liked','daily','logout'],website:{
                page:'/login',libraryPage:'/#/my',likedPage:'/my/liked',savedPage:'/my/saved',dailyPage:'/today',
                loginButtonClass:'login',scanButtonClass:'scan',loginPanelClass:'modal',paginationClass:'pager',
                loginClass:'signed-in',idFormat:'alphanumeric',routes:['/songlist/gcid_'],
                trackRoutes:['/song?id=','/n/ryqq_v2/songDetail/']}})JS";
            const auto withDetails = "'collections','playlist','details'";
            const auto library = inspect (libraryWebsite, withDetails);
            expect (library.status.wasOk(), library.status.getErrorMessage());
            if (library.status.wasOk())
            {
                const auto& web = library.value.providers.at ("library").account.website;
                expect (web.libraryPage == "/#/my" && web.dailyPage == "/today" && web.likedPage == "/my/liked"
                        && web.savedPage == "/my/saved" && web.loginClass == "signed-in" && web.idFormat == "alphanumeric");
                expect (web.trackRoutes == juce::StringArray { "/song?id=", "/n/ryqq_v2/songDetail/" });
                expect (web.loginButtonClass == "login" && web.scanButtonClass == "scan"
                        && web.loginPanelClass == "modal" && web.paginationClass == "pager");
                expect (web.profileID.isEmpty() && web.saved.empty());
            }
            expect (inspect (libraryWebsite).status.failed());
            expect (inspect ("{serviceUrl:'https://example.test',website:{page:'/login',routes:[],listClass:'my-lists'},"
                             "capabilities:['login','playlists','liked','logout']}").status.wasOk());
            expect (inspect ("{serviceUrl:'https://example.test',website:{page:'/login',routes:[],listClass:'my-lists'},"
                             "capabilities:['login','playlists','logout']}").status.wasOk());
            expect (inspect ("{serviceUrl:'https://example.test',website:{page:'/',routes:['/list/'],likedPage:'/likes',dailyPage:'/today'}}").status.wasOk());
            expect (inspect ("{serviceUrl:'https://example.test',clientId:'desktop',capabilities:['login','playlists','logout']}").status.wasOk());
            for (const auto* capabilities : { "null", "[]", "['login','playlists']", "['login','playlists','logout','logout']",
                                             "['login','playlists','logout','other']", "['login','playlists','logout','account']" })
                expect (inspect (juce::String ("{serviceUrl:'https://example.test',clientId:'desktop',capabilities:")
                                 + capabilities + "}").status.failed(), capabilities);
            for (const auto* unavailable : { "account", "liked", "daily", "recommendations" })
                expect (inspect (juce::String ("{serviceUrl:'https://example.test',website:{page:'/',routes:['/list/']},")
                                 + "capabilities:['login','playlists','logout','" + unavailable + "']}").status.failed(), unavailable);
            for (const auto* undeclared : { "likedPage", "dailyPage" })
                expect (inspect (juce::String ("{serviceUrl:'https://example.test',website:{page:'/',routes:['/list/'],")
                                 + undeclared + ":'/feed'},capabilities:['login','playlists','logout']}").status.failed(), undeclared);
            for (const auto* field : { "libraryPage:'//other.test'", "dailyPage:'https://other.test/today'",
                                       "likedPage:'//other.test/liked'", "savedPage:'//other.test/saved'",
                                       "loginClass:'body input'", "loginPanelClass:'body > form'", "libraryLinkClass:'a[href]'",
                                       "loginButtonClass:'a,button'", "scanButtonClass:'*'", "paginationClass:'a.next'",
                                       "idFormat:'url'", "trackRoutes:['//other.test/song/']",
                                       "trackRoutes:Array(9).fill('/song/')", "profileID:'27e8c92924d1463d8bf8110bce9589b2'" })
                expect (inspect (juce::String ("{serviceUrl:'https://example.test',website:{page:'/',routes:['/list/'],")
                                 + field + "}}", withDetails).status.failed(), field);
            for (const auto* invalid : {
                    "null", "{}", "{serviceUrl:'http://example.test',clientId:'desktop'}",
                    "{serviceUrl:'https://example.test',website:{page:'/login',routes:[]}}",
                    "{serviceUrl:'https://example.test',website:{page:'//other.test',routes:['/list/']}}",
                    "{serviceUrl:'https://example.test',website:{page:'/login',routes:['https://other.test/list/']}}",
                    "{serviceUrl:'https://example.test',website:{page:'/login',routes:['/list/'],listClass:'body input'}}",
                    "{serviceUrl:'https://example.test',website:{page:'/login',routes:['/list/'],saved:[{id:'1',name:'Fake'}]}}",
                    "{serviceUrl:'https://example.test',clientId:'desktop',clientSecret:'private'}",
                    "{serviceUrl:'https://example.test',clientId:8}",
                    "{serviceUrl:'https://example.test',clientId:'desktop',scope:null}" })
                expect (inspect (invalid).status.failed());
        }

        beginTest ("Account adapters receive declared reads while the host owns login and logout");
        {
            juce::TemporaryFile file (".js");
            expect (file.getFile().replaceWithText (R"JS(
                const account = {serviceUrl:'https://music.example',adapter:{
                    authorization:{start:{path:'/new'},poll:{path:'/check',secretField:'ticket'}},
                    request:({action}) => '/' + action, map:({action,data}) => ({action,data})
                }}
                const provider = (id, extra) => ({id, name:id, actions:['collections','playlist'], account:{...account,...extra}})
                moonwake.register({name:'Library',providers:[
                    provider('legacy',{}),
                    provider('basic',{capabilities:['login','playlists','logout']}),
                    provider('full',{capabilities:Object.isFrozen(moonwake.accountActions) ? moonwake.accountActions : []})
                ]},async()=>({}))
            )JS"));
            auto installed = runtime.inspect (file.getFile(), cancelled);
            if (installed.status.failed()) { expect (false, installed.status.getErrorMessage()); return; }
            installed.value.enabled = true;
            const auto& providers = installed.value.providers;
            expect (providers.at ("legacy").account.capabilities.isEmpty());
            expect (providers.at ("full").account.capabilities == juce::StringArray {
                "login", "account", "playlists", "liked", "daily", "recommendations", "logout" });
            const auto call = [&] (const char* provider, const char* step, const char* operation)
            {
                juce::var params (new juce::DynamicObject);
                params.getDynamicObject()->setProperty ("step", step);
                params.getDynamicObject()->setProperty ("action", operation);
                return runtime.accountAdapter (installed.value, provider, params, cancelled);
            };
            for (const auto* operation : { "playlists", "playlist", "account", "liked", "daily", "recommendations" })
            {
                const auto request = call ("full", "request", operation);
                expect (request.status.wasOk() && request.value.toString() == juce::String ("/") + operation, operation);
                const auto mapped = call ("full", "map", operation);
                expect (mapped.status.wasOk() && mapped.value["action"].toString() == operation, operation);
            }
            expect (call ("legacy", "request", "collections").status.wasOk());
            expect (call ("legacy", "request", "playlists").status.failed());
            expect (call ("basic", "map", "liked").status.failed());
            for (const auto* operation : { "login", "logout", "collections" })
                expect (call ("full", "request", operation).status.failed());
        }

        beginTest ("Account mapping runs offline while the public catalogue retains its declared network access");
        {
            LoopbackHttp server (LoopbackHttp::reply ("200 OK", "public"));
            juce::TemporaryFile file (".js");
            const auto script = juce::String (R"JS(
                function load() {
                    return new Promise((resolve, reject) => moonwake.request('LOCAL', {}, (error, response, body) =>
                        error ? reject(error) : resolve({body})))
                }
                moonwake.register({name:'Offline',providers:[{
                    id:'one', name:'One', actions:['collections','playlist'],
                    account:{serviceUrl:'https://music.example',adapter:{
                        authorization:{start:{path:'/new'},poll:{path:'/check',secretField:'ticket'}},
                        request:()=>'/lists', map:load
                    }}
                }]},load)
            )JS").replace ("LOCAL", server.address());
            expect (file.getFile().replaceWithText (script));
            auto installed = runtime.inspect (file.getFile(), cancelled);
            expect (installed.status.wasOk(), installed.status.getErrorMessage());
            installed.value.enabled = installed.value.allowInsecureHttp = true;
            const auto params = juce::JSON::parse (R"({"step":"map","action":"collections","data":[]})");
            expect (runtime.accountAdapter (installed.value, "one", params, cancelled).status.failed());
            auto result = runtime.invoke (installed.value, "one", "collections", params, cancelled);
            expect (result.status.wasOk() && result.value["body"].toString() == "public", result.status.getErrorMessage());
        }

        beginTest ("Native catalogue actions preserve IDs, duplicate playlist entries and errors");
        auto native = runtime.inspect (fixtures.getChildFile ("catalogue.js"), cancelled);
        expect (native.status.wasOk(), native.status.getErrorMessage());
        if (native.status.failed()) return;
        expect (! native.value.enabled);
        native.value.enabled = true;
        const auto catalogue = [&] (const char* action, const char* json)
        {
            auto result = runtime.invoke (native.value, "evening", action, juce::JSON::parse (json), cancelled);
            expect (result.status.wasOk(), result.status.getErrorMessage());
            return result.value;
        };
        const auto page = catalogue ("search", R"({"query":"session","limit":1})");
        expectEquals (page["items"][0]["id"].toString(), juce::String ("07"));
        expectEquals (page["nextCursor"].toString(), juce::String ("08"));
        const auto next = catalogue ("search", R"({"query":"session","limit":1,"cursor":"08"})");
        expectEquals (next["items"][0]["id"].toString(), juce::String ("08"));
        expect (next["nextCursor"].isVoid());
        const auto playlist = catalogue ("playlist", R"({"input":"show","limit":10})");
        expectEquals (playlist["id"].toString(), juce::String ("show"));
        expectEquals (playlist["items"].size(), 2);
        expectEquals (playlist["items"][0]["id"].toString(), playlist["items"][1]["id"].toString());
        const auto details = catalogue ("details", R"({"ids":["0008","0007"]})");
        expectEquals (details["items"][1]["id"].toString(), juce::String ("0007"));
        expectEquals (catalogue ("lyrics", R"({"id":"07"})")["lyric"].toString(), juce::String ("Under the trees"));
        expectEquals (catalogue ("artwork", R"({"id":"07"})")["url"].toString(), juce::String ("https://example.test/cover"));
        auto failed = runtime.invoke (native.value, "evening", "search",
            juce::JSON::parse (R"({"query":"reject"})"), cancelled);
        expect (failed.status.getErrorMessage().contains ("Recording unavailable"));
        TrackSource track;
        track.kind = TrackSource::Kind::catalog;
        track.provider = "evening";
        track.itemId = "07";
        const auto resolved = runtime.resolve (native.value, track, "wav", {}, cancelled);
        expect (resolved.status.wasOk(), resolved.status.getErrorMessage());
        expectEquals (resolved.value.identity, track.identity());
        expectEquals (resolved.value.headers["X-Session"], juce::String ("fixture"));
        expectEquals (resolved.value.sizeBytes, juce::int64 (2048));
        track.itemId = "private";
        expect (runtime.resolve (native.value, track, "wav", {}, cancelled).status.failed());
        beginTest ("LX receives its declared source key, exact musicInfo and local action shape");
        auto legacy = runtime.inspect (fixtures.getChildFile ("legacy.js"), cancelled);
        expect (legacy.status.wasOk(), legacy.status.getErrorMessage());
        if (legacy.status.failed()) return;
        legacy.value.enabled = true;
        expectEquals (legacy.updateLog, juce::String ("Updated recording notes"));
        track.provider = "performances";
        track.itemId = "00Mir";
        const auto info = juce::JSON::parse (R"({"songmid":"00Mir","songid":11})");
        auto url = runtime.resolve (legacy.value, track, "320k", info, cancelled);
        expect (url.status.wasOk(), url.status.getErrorMessage());
        expectEquals (url.value.url.toString (true), juce::String ("https://example.test/00Mir"));
        expect (runtime.resolve (legacy.value, track, "flac", info, cancelled).status.failed());
        expect (runtime.resolve (legacy.value, track, "320k", {}, cancelled).status.failed());
        track.provider = "sessions";
        track.itemId = "00017";
        url = runtime.resolve (legacy.value, track, "320k", juce::JSON::parse (R"({"id":"00017"})"), cancelled);
        expect (url.status.wasOk(), url.status.getErrorMessage());
        expectEquals (url.value.identity, track.identity());
        expectEquals (url.value.url.toString (true), juce::String ("https://example.test/00017"));
        track.provider = "undeclared";
        expect (runtime.resolve (legacy.value, track, "320k", info, cancelled).status.failed());
        track.provider = "local";
        track.itemId = "local1";
        url = runtime.resolve (legacy.value, track, {}, juce::JSON::parse (R"({"id":"local1"})"), cancelled);
        expectEquals (url.value.url.toString (true), juce::String ("https://example.test/local1"));
        auto params = juce::JSON::parse (R"({"publicMusicInfo":{"title":"Field take"}})");
        expectEquals (runtime.invoke (legacy.value, "local", "lyrics", params, cancelled).value["lyric"].toString(),
                      juce::String ("Field take"));
        expectEquals (runtime.invoke (legacy.value, "local", "artwork", params, cancelled).value["url"].toString(),
                      juce::String ("https://example.test/photo"));

        beginTest ("Moonwake Source API 1 accepts and delivers artist and album actions while LX rejects them");
        {
            juce::TemporaryFile entityScript (".js");
            expect (entityScript.getFile().replaceWithText (R"JS(
moonwake.register({
    name: 'Artist and album fixture',
    providers: [{ id: 'archive', name: 'Archive', actions: ['artist', 'album'] }]
}, async ({ provider, action, params }) => ({
    provider, action, id: params.id, section: params.section ?? null, limit: params.limit ?? null
}));
)JS"));
            auto inspected = runtime.inspect (entityScript.getFile(), cancelled);
            expect (inspected.status.wasOk(), inspected.status.getErrorMessage());
            if (inspected.status.wasOk())
            {
                const auto it = inspected.value.providers.find ("archive");
                expect (it != inspected.value.providers.end()
                    && it->second.actions.contains ("artist")
                    && it->second.actions.contains ("album"));
                inspected.value.enabled = true;
                const auto artistTracks = runtime.invoke (inspected.value, "archive", "artist",
                    juce::JSON::parse (R"({"id":"art-7","section":"tracks","limit":50})"), cancelled);
                expect (artistTracks.status.wasOk(), artistTracks.status.getErrorMessage());
                expectEquals (artistTracks.value["action"].toString(), juce::String ("artist"));
                expectEquals (artistTracks.value["id"].toString(), juce::String ("art-7"));
                expectEquals (artistTracks.value["section"].toString(), juce::String ("tracks"));
                const auto artistAlbums = runtime.invoke (inspected.value, "archive", "artist",
                    juce::JSON::parse (R"({"id":"art-7","section":"albums","limit":50})"), cancelled);
                expect (artistAlbums.status.wasOk(), artistAlbums.status.getErrorMessage());
                expectEquals (artistAlbums.value["section"].toString(), juce::String ("albums"));
                const auto albumReply = runtime.invoke (inspected.value, "archive", "album",
                    juce::JSON::parse (R"({"id":"alb-3","limit":50})"), cancelled);
                expect (albumReply.status.wasOk(), albumReply.status.getErrorMessage());
                expectEquals (albumReply.value["action"].toString(), juce::String ("album"));
                expectEquals (albumReply.value["id"].toString(), juce::String ("alb-3"));
            }
            juce::TemporaryFile badLx (".js");
            expect (badLx.getFile().replaceWithText (R"JS(/** @name Bad LX */
lx.on(lx.EVENT_NAMES.request, async () => ({}));
lx.send(lx.EVENT_NAMES.inited, { sources: { archive: { type: 'music', actions: ['artist'], qualitys: ['320k'] } } });
)JS"));
            expectEquals (runtime.inspect (badLx.getFile(), cancelled).status.getErrorMessage(), juce::String ("Invalid LX actions"));
        }
        declaredLxCapabilities (runtime, fixtures, cancelled);
        headerAndConsole (runtime, fixtures, cancelled);
        timers (runtime, fixtures, cancelled);
        utilities (runtime, fixtures, cancelled);
        network (runtime, fixtures, cancelled);
        lifecycle (runtime, fixtures, cancelled);
        logMessage ("Healthy helper: peak RSS " + juce::String (native.peakResidentBytes)
            + " bytes, peak physical footprint " + juce::String (native.peakPhysicalFootprintBytes) + " bytes");
    }
    static juce::var object() { return juce::var (new juce::DynamicObject); }

    void declaredLxCapabilities (MusicSourceRuntime& runtime, const juce::File& fixtures, const std::atomic_bool& cancelled)
    {
        beginTest ("LX provider IDs, declared qualities and implemented actions reach the original source");
        const auto fixture = fixtures.getChildFile ("declared-lx.js");
        auto inspected = runtime.inspect (fixture, cancelled);
        expect (inspected.status.wasOk(), inspected.status.getErrorMessage());
        if (inspected.status.failed()) return;
        inspected.value.enabled = true;
        const auto info = juce::JSON::parse (R"({"id":"00017","title":"Field take"})");
        TrackSource track;
        track.kind = TrackSource::Kind::catalog;
        track.itemId = "00017";
        for (const auto& [provider, original, quality] : {
            std::tuple { "git", "git", "hires" }, std::tuple { "git", "git", "atmos" },
            std::tuple { "performances", "performances", "studio.master-24_96~" }, std::tuple { "sessions", "sessions", "hires" } })
        {
            track.provider = provider;
            const auto resolved = runtime.resolve (inspected.value, track, quality, info, cancelled);
            expect (resolved.status.wasOk(), resolved.status.getErrorMessage());
            expectEquals (resolved.value.url.toString (true),
                "https://example.test/" + juce::String (original) + "/" + quality + "/00017");
        }
        track.provider = "git";
        expect (runtime.resolve (inspected.value, track, "undeclared", info, cancelled).status.failed());
        auto params = object();
        params.getDynamicObject()->setProperty ("publicMusicInfo", info);
        for (const auto& [provider, original] : { std::pair { "git", "git" }, std::pair { "sessions", "sessions" } })
        {
            const auto lyric = runtime.invoke (inspected.value, provider, "lyrics", params, cancelled);
            expect (lyric.status.wasOk(), lyric.status.getErrorMessage());
            expectEquals (lyric.value["lyric"].toString(), "[00:00.00]" + juce::String (original) + ": Field take");
            const auto cover = runtime.invoke (inspected.value, provider, "artwork", params, cancelled);
            expect (cover.status.wasOk(), cover.status.getErrorMessage());
            expectEquals (cover.value["url"].toString(), "https://example.test/" + juce::String (original) + "/cover");
        }

        beginTest ("LX declarations retain quality bounds, local semantics and unambiguous routing");
        const auto inspectSources = [&] (const juce::var& sources)
        {
            juce::TemporaryFile script (".js");
            expect (script.getFile().replaceWithText ("/** @name LX declaration fixture */\nglobalThis.fixtureSources="
                + juce::JSON::toString (sources, true) + ";\n" + fixture.loadFileAsString()));
            return runtime.inspect (script.getFile(), cancelled);
        };
        auto declarations = juce::JSON::parse (R"({"git":{"type":"music","actions":["musicUrl"],"qualitys":["hires"]}})");
        auto* provider = declarations["git"].getDynamicObject();
        juce::Array<juce::var> invalidQualities {
            juce::JSON::parse (R"(["bad/name"])"), juce::JSON::parse (R"(["hires","hires"])"),
            juce::var (juce::Array<juce::var> { juce::String::repeatedString ("q", 129) }) };
        juce::Array<juce::var> excessive;
        for (int i = 0; i < 33; ++i) excessive.add (juce::String (i));
        invalidQualities.add (juce::var (excessive));
        for (const auto& values : invalidQualities)
        {
            provider->setProperty ("qualitys", values);
            expectEquals (inspectSources (declarations).status.getErrorMessage(), juce::String ("Invalid LX qualities"));
        }
        provider->setProperty ("qualitys", juce::JSON::parse (R"(["hires"])"));
        provider->setProperty ("actions", juce::JSON::parse (R"(["upload"])"));
        expectEquals (inspectSources (declarations).status.getErrorMessage(), juce::String ("Invalid LX actions"));
        expectEquals (inspectSources (juce::JSON::parse (
            R"({"local":{"type":"music","actions":["musicUrl"],"qualitys":["hires"]}})")).status.getErrorMessage(),
            juce::String ("Invalid LX qualities"));
        provider->setProperty ("actions", juce::JSON::parse (R"(["musicUrl"])"));
        beginTest ("LX preserves every two-letter provider key without aliases");
        for (int offset = 0; offset < 26 * 26; offset += 64)
        {
            auto sources = object();
            juce::StringArray ids;
            for (int i = offset; i < juce::jmin (offset + 64, 26 * 26); ++i)
            {
                const auto id = juce::String::charToString (static_cast<juce::juce_wchar> ('a' + i / 26))
                              + juce::String::charToString (static_cast<juce::juce_wchar> ('a' + i % 26));
                ids.add (id);
                sources.getDynamicObject()->setProperty (id, declarations["git"]);
            }
            const auto result = inspectSources (sources);
            expect (result.status.wasOk(), result.status.getErrorMessage());
            expectEquals (static_cast<int> (result.value.providers.size()), ids.size());
            for (const auto& id : ids) expect (result.value.providers.contains (id), "Missing provider " + id);
        }
    }

    void headerAndConsole (MusicSourceRuntime& runtime, const juce::File& fixtures, const std::atomic_bool& cancelled)
    {
        beginTest ("Block-comment script metadata and grouped console calls preserve HTTP playback resolution");
        const auto authored = fixtures.getChildFile ("legacy-header.js").loadFileAsString();
        for (const auto opener : { "/*!", "/**", "/*" })
        {
            juce::TemporaryFile script (".js");
            expect (script.getFile().replaceWithText (juce::String (opener) + authored.substring (3)));
            auto inspected = runtime.inspect (script.getFile(), cancelled);
            expect (inspected.status.wasOk(), inspected.status.getErrorMessage());
            if (inspected.status.failed()) continue;
            expectEquals (inspected.value.name, juce::String ("Archive recordings"));
            expectEquals (inspected.value.version, juce::String ("1.0.0"));
            expectEquals (inspected.value.author, juce::String ("Moonwake Tests"));
            inspected.value.enabled = true;
            LoopbackHttp server (LoopbackHttp::reply ("200 OK", R"({"url":"https://example.test/recording.wav"})",
                                                     "Content-Type: application/json\r\n"));
            TrackSource track;
            track.kind = TrackSource::Kind::catalog; track.provider = "performances"; track.itemId = "00Archive";
            auto info = object();
            info.getDynamicObject()->setProperty ("endpoint", server.address());
            info.getDynamicObject()->setProperty ("songmid", track.itemId);
            const auto resolved = runtime.resolve (inspected.value, track, "320k", info, cancelled);
            expect (resolved.status.wasOk(), resolved.status.getErrorMessage());
            expectEquals (resolved.value.url.toString (true), juce::String ("https://example.test/recording.wav"));
            expect (server.waitForRequest().startsWith ("GET /performances/00Archive/320k "));
        }
    }

    void timers (MusicSourceRuntime& runtime, const juce::File& fixtures, const std::atomic_bool& cancelled)
    {
        beginTest ("Timers register asynchronously and preserve callback arguments, order and cancellation");
        auto script = runtime.inspect (fixtures.getChildFile ("timers.js"), cancelled);
        expect (script.status.wasOk(), script.status.getErrorMessage());
        if (script.status.failed()) return;
        script.value.enabled = true;
        const auto invoke = [&] (const juce::String& mode)
        {
            auto params = object(); params.getDynamicObject()->setProperty ("mode", mode);
            return runtime.invoke (script.value, "fixture", "details", params, cancelled);
        };
        const auto ordered = invoke ({});
        expect (ordered.status.wasOk(), ordered.status.getErrorMessage());
        expectEquals (ordered.value["order"].size(), 2);
        expectEquals (ordered.value["order"][0].toString(), juce::String ("outer-argument"));
        expectEquals (ordered.value["order"][1].toString(), juce::String ("peer"));
        const auto overdue = invoke ("overdue");
        expect (overdue.status.wasOk(), overdue.status.getErrorMessage());
        expectEquals (overdue.value["order"][0].toString(), juce::String ("earlier"));
        expectEquals (overdue.value["order"][1].toString(), juce::String ("later"));
        expectEquals (invoke ("error").status.getErrorMessage(), juce::String ("Timer callback failed"));

        beginTest ("Recursive zero-delay timers yield to HTTP and pending timers respect task cancellation");
        LoopbackHttp server ([] (juce::StreamingSocket& socket)
        {
            std::this_thread::sleep_for (std::chrono::milliseconds (40));
            LoopbackHttp::reply ("200 OK", "ready") (socket);
        });
        auto params = object();
        params.getDynamicObject()->setProperty ("mode", "http");
        params.getDynamicObject()->setProperty ("url", server.address());
        const auto http = runtime.invoke (script.value, "fixture", "details", params, cancelled);
        expect (http.status.wasOk(), http.status.getErrorMessage());
        expectEquals (static_cast<int> (http.value["status"]), 200);
        expect (static_cast<int> (http.value["ticks"]) > 0);
        std::atomic_bool stop { false };
        params.getDynamicObject()->setProperty ("mode", "wait");
        auto pending = std::async (std::launch::async, [&]
            { return runtime.invoke (script.value, "fixture", "details", params, stop); });
        expect (pending.wait_for (std::chrono::milliseconds (40)) == std::future_status::timeout);
        stop.store (true);
        const auto stopped = pending.get();
        expectEquals (stopped.status.getErrorMessage(), juce::String ("Source job cancelled."));
    }

    void resultReader()
    {
        using namespace std::chrono;
        using namespace sourceScriptResult;
        std::atomic_bool cancelled { false };
        const auto parse = [&] (const std::string& text, size_t nodes, juce::var& value)
        {
            std::unique_ptr<FILE, decltype (&std::fclose)> input (std::tmpfile(), std::fclose);
            if (! input || std::fwrite (text.data(), 1, text.size(), input.get()) != text.size())
                return juce::Result::fail ("Could not prepare JSON fixture.");
            std::rewind (input.get());
            return read (input.get(), text.size(), { cancelled }, value, nodes);
        };
        beginTest ("JSON work charges containers, keys and scalar values before decoding");
        juce::var value;
        const std::string small = R"({"items":[[[]],[0]]})";
        expect (parse (small, 7, value).wasOk());
        expect (value["items"].size() == 2 && value["items"][0][0].isArray());
        expect (parse (small, 6, value).failed());

        beginTest ("JSON preserves signed integer boundaries, lexical strings and finite floating values");
        const auto numeric = parse (R"({"min":-9223372036854775808,"max":9223372036854775807,"label":"00017","decimal":-3.125,"exponent":1.25e+2,"largeFloat":9223372036854775808.0})", 32, value);
        expect (numeric.wasOk(), numeric.getErrorMessage());
        if (numeric.wasOk())
        {
            expect (value["min"].isInt64() && static_cast<juce::int64> (value["min"]) == INT64_MIN);
            expect (value["max"].isInt64() && static_cast<juce::int64> (value["max"]) == INT64_MAX);
            expectEquals (value["label"].toString(), juce::String ("00017"));
            expect (value["decimal"].isDouble() && juce::exactlyEqual (static_cast<double> (value["decimal"]), -3.125));
            expect (value["exponent"].isDouble() && juce::exactlyEqual (static_cast<double> (value["exponent"]), 125.0));
            expect (value["largeFloat"].isDouble() && juce::exactlyEqual (static_cast<double> (value["largeFloat"]), 0x1p63));
        }
        expect (parse ("[9223372036854775808]", 4, value).failed());
        expect (parse ("[-9223372036854775809]", 4, value).failed());

        beginTest ("Cancellation and deadline during result reads preserve the previous output");
        for (bool expire : { false, true })
        {
            struct ReadState { std::atomic_bool& stop; bool expire; std::chrono::steady_clock::time_point until; int reads = 0; };
            ReadState state { cancelled, expire, steady_clock::now() + seconds (1) };
            auto onRead = [] (void* opaque, char* data, int capacity)
            {
                auto& context = *static_cast<ReadState*> (opaque);
                if (capacity < 2) return -1;
                ++context.reads;
                std::memcpy (data, "{}", 2);
                if (context.expire) std::this_thread::sleep_until (context.until);
                else context.stop.store (true);
                return 2;
            };
            std::unique_ptr<FILE, decltype (&std::fclose)> stream (funopen (&state, onRead, nullptr, nullptr, nullptr), std::fclose);
            expect (stream != nullptr);
            if (! stream) return;
            value = "previous";
            const auto status = read (stream.get(), 2, { cancelled, state.until }, value);
            expectEquals (state.reads, 1);
            expect (status.getErrorMessage().contains (expire ? "deadline" : "cancel"), status.getErrorMessage());
            expectEquals (value.toString(), juce::String ("previous"));
            cancelled.store (false);
        }
    }


    void utilities (MusicSourceRuntime& runtime, const juce::File& fixtures, std::atomic_bool& cancel)
    {
        beginTest ("Byte views, AES-CBC/ECB vectors, MD5, RSA decryption and bounded zlib streams");
        auto probe = runtime.inspect (fixtures.getChildFile ("utility.js"), cancel);
        expect (probe.status.wasOk(), probe.status.getErrorMessage());
        probe.value.enabled = true;
        const auto call = [&] (juce::var params) { return runtime.invoke (probe.value, "fixture", "details", params, cancel); };
        auto result = call (object());
        expect (result.status.wasOk(), result.status.getErrorMessage());
        expectEquals (result.value["view"].toString(), juce::String ("6163"));
        expectEquals (result.value["copy"].toString(), juce::String ("YmM="));
        expectEquals (result.value["roundTrip"].toString(), juce::String ("ac"));
        expectEquals (result.value["digest"].toString(), juce::String ("900150983cd24fb0d6963f7d28e17f72"));
        expectEquals (result.value["ecb"].toString(), juce::String ("1d25821c3e311eea2d4dd8633a25c1b5"));
        expectEquals (result.value["cbc"].toString(), juce::String ("a0e69686d97ad28fde5a4f3d3eeb455b"));
        expectEquals (static_cast<int> (result.value["random"]), 23);
        expect (static_cast<bool> (result.value["pure"]));

        const auto verifyRsa = [&]
        {
            const auto ready = [this] (bool ok, const juce::String& message = {})
            {
                expect (ok, message);
                return ok;
            };
            const int bits = 2048;
            const auto keySize = ownedCF (CFNumberCreate (nullptr, kCFNumberIntType, &bits));
            if (! ready (keySize != nullptr)) return;
            const void* keys[] { kSecAttrKeyType, kSecAttrKeySizeInBits };
            const void* values[] { kSecAttrKeyTypeRSA, keySize.get() };
            const auto attrs = ownedCF (CFDictionaryCreate (nullptr, keys, values, 2,
                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
            if (! ready (attrs != nullptr)) return;
            const auto secret = ownedCF (SecKeyCreateRandomKey (attrs.get(), nullptr));
            if (! ready (secret != nullptr)) return;
            const auto publicKey = ownedCF (SecKeyCopyPublicKey (secret.get()));
            if (! ready (publicKey != nullptr)) return;
            const auto der = ownedCF (SecKeyCopyExternalRepresentation (publicKey.get(), nullptr));
            if (! ready (der != nullptr)) return;
            juce::var params = juce::JSON::parse (R"({"mode":"rsa"})");
            params.getDynamicObject()->setProperty ("pem", "-----BEGIN RSA PUBLIC KEY-----\n"
                + juce::Base64::toBase64 (CFDataGetBytePtr (der.get()), static_cast<size_t> (CFDataGetLength (der.get())))
                + "\n-----END RSA PUBLIC KEY-----");
            const auto encrypted = call (params);
            if (! ready (encrypted.status.wasOk(), encrypted.status.getErrorMessage())) return;
            juce::MemoryOutputStream decoded;
            if (! ready (juce::Base64::convertFromBase64 (decoded, encrypted.value["encrypted"].toString()))) return;
            const auto cipher = ownedCF (CFDataCreate (nullptr, static_cast<const UInt8*> (decoded.getData()),
                                                        static_cast<CFIndex> (decoded.getDataSize())));
            if (! ready (cipher != nullptr)) return;
            const auto clear = ownedCF (SecKeyCreateDecryptedData (secret.get(), kSecKeyAlgorithmRSAEncryptionPKCS1, cipher.get(), nullptr));
            if (! ready (clear != nullptr)) return;
            expect (CFDataGetLength (clear.get()) == 9 && std::memcmp (CFDataGetBytePtr (clear.get()), "recording", 9) == 0);
        };
        verifyRsa();
        juce::MemoryOutputStream packed;
        {
            juce::GZIPCompressorOutputStream compress (&packed, 6, false, 15);
            std::array<char, 65536> chunk {};
            for (int i = 0; i < 256; ++i) compress.write (chunk.data(), chunk.size());
            compress.writeByte (0);
        }
        auto overflow = juce::JSON::parse (R"({"mode":"inflate"})");
        overflow.getDynamicObject()->setProperty ("encoded", juce::Base64::toBase64 (packed.getData(), packed.getDataSize()));
        expect (call (overflow).status.getErrorMessage().contains ("16 MiB"));
        overflow.getDynamicObject()->setProperty ("encoded", "AAAA");
        expect (call (overflow).status.failed());
    }

    void network (MusicSourceRuntime& runtime, const juce::File& fixtures, std::atomic_bool& cancel)
    {
        beginTest ("Asynchronous HTTP registration uses a real loopback response");
        const juce::TemporaryFile initialisation (".js");
        LoopbackHttp bootstrap (LoopbackHttp::reply ("200 OK", R"({"name":"Live registration"})", "Content-Type: application/json\r\n"));
        expect (initialisation.getFile().replaceWithText ("moonwake.request('" + bootstrap.address()
            + "', {}, (err, resp, data) => { if (err) throw err; moonwake.register({ name:data.name, "
              "providers:[{ id:'fixture', name:'Fixture', actions:['details'] }] }, async () => ({})) })"));
        const auto registration = runtime.inspect (initialisation.getFile(), cancel);
        expect (registration.status.wasOk(), registration.status.getErrorMessage());
        expectEquals (registration.value.name, juce::String ("Live registration"));
        auto inspected = runtime.inspect (fixtures.getChildFile ("network.js"), cancel);
        expect (inspected.status.wasOk(), inspected.status.getErrorMessage());
        inspected.value.enabled = true;
        const auto call = [&] (const LoopbackHttp& server, juce::var params)
        {
            params.getDynamicObject()->setProperty ("url", server.address());
            return runtime.invoke (inspected.value, "fixture", "details", params, cancel);
        };

        beginTest ("Form encoding, multipart, response decoding, non-2xx responses and redirect header isolation");
        LoopbackHttp encoded (LoopbackHttp::reply ("418 Tea", R"({"ok":true})", "Content-Type: application/json\r\n"));
        auto result = call (encoded, juce::JSON::parse (R"({"options":{"method":"POST","form":{"name":"a b&c"}}})"));
        expect (result.status.wasOk(), result.status.getErrorMessage());
        expect (encoded.waitForRequest().endsWith ("name=a+b%26c"));
        expectEquals (static_cast<int> (result.value["status"]), 418);
        expect (static_cast<bool> (result.value["value"]["ok"]));
        LoopbackHttp multipart (LoopbackHttp::reply ("200 OK", "xy", "Content-Type: application/octet-stream\r\n"));
        result = call (multipart, juce::JSON::parse (R"({"options":{"method":"POST","formData":{"cover":{"value":"xyz","options":{"filename":"take.txt","contentType":"text/plain"}}}}})"));
        const auto sent = multipart.waitForRequest();
        expect (sent.contains ("filename=\"take.txt\"\r\nContent-Type: text/plain\r\n\r\nxyz\r\n"));
        expectEquals (result.value["value"].toString(), juce::String ("7879"));
        LoopbackHttp destination (LoopbackHttp::reply ("200 OK", "next", "Content-Type: text/plain\r\n"));
        LoopbackHttp redirect (LoopbackHttp::reply ("302 Found", {}, "Location: " + destination.address() + "\r\n"));
        result = call (redirect, juce::JSON::parse (R"({"options":{"headers":{"Authorization":"Bearer fixture"}}})"));
        expectEquals (result.value["value"].toString(), juce::String ("next"));
        expect (redirect.waitForRequest().containsIgnoreCase ("Authorization: Bearer fixture"));
        const auto forwarded = destination.waitForRequest();
        expect (forwarded.isNotEmpty() && ! forwarded.containsIgnoreCase ("Authorization:"));
        LoopbackHttp invalid (LoopbackHttp::reply ("200 OK", "{", "Content-Type: application/json\r\n"));
        expect (call (invalid, object()).value["error"].toString().isNotEmpty());

        beginTest ("HTTP cancellation, timeout, four-request limit and bounded incoming body");
        const auto slow = [] (juce::StreamingSocket&) { juce::Thread::sleep (180); };
        LoopbackHttp delayed (slow);
        result = call (delayed, juce::JSON::parse (R"({"options":{"timeout":40}})"));
        expect (result.value["error"].toString().containsIgnoreCase ("timed out"), result.value.toString());
        expectEquals (static_cast<int> (result.value["callbackCount"]), 1);
        beginTest ("Transport failures remain visible when source callbacks throw");
        for (const auto* requestApi : { "moonwake", "lx" })
        {
            LoopbackHttp callbackTimeout (slow);
            auto params = juce::JSON::parse (R"({"options":{"timeout":40},"throwInCallback":true})");
            params.getDynamicObject()->setProperty ("requestApi", requestApi);
            const auto callbackFailure = call (callbackTimeout, params);
            expect (callbackFailure.status.failed());
            expectEquals (callbackFailure.status.getErrorMessage(),
                juce::String ("The source request timed out. Source HTTP callback failed: Callback fixture failed"));
        }
        LoopbackHttp forwardedTimeout (slow);
        const auto forwardedFailure = call (forwardedTimeout,
            juce::JSON::parse (R"({"options":{"timeout":40},"rethrowTransport":true})"));
        expectEquals (forwardedFailure.status.getErrorMessage(), juce::String ("The source request timed out."));
        LoopbackHttp successfulCallback (LoopbackHttp::reply ("200 OK", "ready", "Content-Type: text/plain\r\n"));
        const auto successfulCallbackFailure = call (successfulCallback,
            juce::JSON::parse (R"({"throwInCallback":true})"));
        expectEquals (successfulCallbackFailure.status.getErrorMessage(), juce::String ("Callback fixture failed"));

        beginTest ("HTTP cancellation, four-request limit and bounded incoming body");
        LoopbackHttp cancelledServer (slow);
        result = call (cancelledServer, juce::JSON::parse (R"({"cancel":true})"));
        expect (result.value["error"].toString().containsIgnoreCase ("cancel"));
        expectEquals (static_cast<int> (result.value["callbackCount"]), 1);
        LoopbackHttp busy (slow);
        result = call (busy, juce::JSON::parse (R"({"limit":true})"));
        expectEquals (static_cast<int> (result.value["active"]), 4);
        expect (result.value["error"].toString().contains ("Four"));
        LoopbackHttp excess ([] (juce::StreamingSocket& socket)
        {
            const std::string head = "HTTP/1.1 200 OK\r\nContent-Length: 8388609\r\n\r\n";
            socket.write (head.data(), static_cast<int> (head.size()));
            std::array<char, 65536> block {};
            size_t left = 8388609;
            while (left > 0 && socket.waitUntilReady (false, 3000) == 1)
            {
                const auto count = socket.write (block.data(), static_cast<int> (std::min (left, block.size())));
                if (count <= 0) return;
                left -= static_cast<size_t> (count);
            }
        });
        const auto oversized = call (excess, object());
        expect (oversized.value["error"].toString().contains ("byte limit"),
                oversized.status.getErrorMessage() + " " + juce::JSON::toString (oversized.value, true));
    }

    void lifecycle (MusicSourceRuntime& runtime, const juce::File& fixtures, std::atomic_bool& cancel)
    {
        using namespace std::chrono;
        beginTest ("Registration errors, UTF-8 input, script digest, encoding and size limits");
        const juce::TemporaryFile temp (".js");
        const auto file = temp.getFile();
        const auto native = fixtures.getChildFile ("lifecycle.js").loadFileAsString();
        expect (file.replaceWithText (native + "\nmoonwake.register(manifest, async () => ({}));"));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("Duplicate"));
        expect (file.replaceWithText (native + "\nlx.send(lx.EVENT_NAMES.inited,{ sources:{} })"));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("ambiguous"));
        expect (file.replaceWithText ("throw Error('No registration today')"));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("No registration today"));
        const std::array<unsigned char, 3> malformed { 0xe1, 0x41, 0x80 };
        expect (file.replaceWithData (malformed.data(), malformed.size()));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("UTF-8"));
        std::string excess (2 * 1024 * 1024 + 1, ' ');
        expect (file.replaceWithData (excess.data(), excess.size()));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("2 MiB"));
        expect (file.replaceWithText (native));
        auto job = runtime.inspect (file, cancel);
        expect (job.status.wasOk(), job.status.getErrorMessage());
        job.value.enabled = true;
        const auto call = [&] (juce::String mode, const std::atomic_bool& flag)
        {
            auto params = object();
            params.getDynamicObject()->setProperty ("mode", mode);
            return runtime.invoke (job.value, "fixture", "details", params, flag);
        };
        expect (call ("large", cancel).status.getErrorMessage().contains ("8 MiB"));
        expect (call ("wide", cancel).status.getErrorMessage().contains ("field count"));
        expect (call ("deep", cancel).status.getErrorMessage().contains ("nesting"));
        expect (file.replaceWithText (native + "\n// revision"));
        expect (call ("ready", cancel).status.getErrorMessage().contains ("changed"));
        expect (file.replaceWithText (native));

        beginTest ("Busy helpers and queued requests cancel independently; pending work reaches its deadline");
        std::atomic_bool stopOne { false }, stopTwo { false }, stopQueue { false };
        auto first = std::async (std::launch::async, [&] { return call ("busy", stopOne); });
        auto second = std::async (std::launch::async, [&] { return call ("pending", stopTwo); });
        juce::Thread::sleep (180);
        auto queued = std::async (std::launch::async, [&] { return call ("ready", stopQueue); });
        expect (queued.wait_for (milliseconds (100)) == std::future_status::timeout);
        stopQueue = true;
        expect (queued.wait_for (seconds (1)) == std::future_status::ready);
        const auto waiting = queued.get();
        expect (waiting.status.getErrorMessage().contains ("cancel") && waiting.peakResidentBytes == 0);
        const auto start = steady_clock::now();
        const auto awakeStart = clock_gettime_nsec_np (CLOCK_UPTIME_RAW);
        stopOne = true;
        expect (first.wait_for (seconds (1)) == std::future_status::ready);
        expect (first.get().status.getErrorMessage().contains ("cancel"));
        const auto timed = second.get();
        const auto duration = duration_cast<milliseconds> (steady_clock::now() - start).count();
        expect (timed.status.getErrorMessage().contains ("deadline"), timed.status.getErrorMessage());
        const auto awakeMs = (clock_gettime_nsec_np (CLOCK_UPTIME_RAW) - awakeStart) / 1000000;
        expect (duration > 18000 && awakeMs < 24000);
        logMessage ("Pending helper after queue cancellation: " + juce::String (static_cast<juce::int64> (duration))
                    + " ms elapsed, " + juce::String (static_cast<juce::int64> (awakeMs)) + " ms awake");
        beginTest ("RSS supervision terminates an over-budget helper and the next job succeeds");
        const auto over = call ("memory", cancel);
        expect (over.status.getErrorMessage().contains ("256 MiB"), over.status.getErrorMessage());
        expect (std::max (over.peakResidentBytes, over.peakPhysicalFootprintBytes) > 256LL * 1024 * 1024);
        logMessage ("Budget termination: peak RSS " + juce::String (over.peakResidentBytes)
            + " bytes, peak physical footprint " + juce::String (over.peakPhysicalFootprintBytes) + " bytes");
        expect (static_cast<bool> (call ("ready", cancel).value["ready"]));
    }


};
static SourceRuntimeTests sourceRuntimeTests;

class SourceHttpPolicyTests final : public juce::UnitTest
{
public:
    SourceHttpPolicyTests() : UnitTest ("Music source HTTP policy", "Sources") {}
    void runTest() override
    {
        std::async (std::launch::async, [this]
        {
            beginTest ("Manifest and request mutations cannot grant native HTTP permission");
            MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
            std::atomic_bool cancelled {};
            juce::TemporaryFile file (".js");
            expect (file.getFile().replaceWithText (R"JS(
const originalStringify = JSON.stringify;
JSON.stringify = (value, ...rest) => {
    if (value && value.url && value.headers) value.allowInsecureHttp = true;
    return originalStringify(value, ...rest);
};
Object.prototype.allowInsecureHttp = true;
moonwake.register({name:'HTTP permission fixture', allowInsecureHttp:true,
    providers:[{id:'fixture', name:'Fixture', actions:['details','resolve']}]},
    async ({action, params}) => {
        if (action === 'resolve') {
            if (params.publicMusicInfo?.url)
                await new Promise((resolve,reject) => moonwake.request(params.publicMusicInfo.url,
                    {allowInsecureHttp:true}, error => error ? reject(error) : resolve()));
            return {url:'http://example.com/audio.wav', allowInsecureHttp:true};
        }
        return new Promise(resolve => moonwake.request(params.url,
            {allowInsecureHttp:true, headers:{'X-Allow-Insecure-Http':'true'}},
            (error, response) => resolve({error:error ? error.message : '', body:response?.body})));
    });
)JS"));
            auto source = runtime.inspect (file.getFile(), cancelled);
            expect (source.status.wasOk(), source.status.getErrorMessage());
            if (source.status.failed()) return;
            expect (! source.value.allowInsecureHttp);
            source.value.enabled = true;
            const auto blocked = runtime.invoke (source.value, "fixture", "details",
                juce::JSON::parse (R"({"url":"http://example.com/","allowInsecureHttp":true})"), cancelled);
            expect (blocked.status.wasOk(), blocked.status.getErrorMessage());
            expect (blocked.value["error"].toString().isNotEmpty());
            expect (blocked.value["body"].isVoid());

            beginTest ("The configured permission reaches native requests and resolved resources");
            LoopbackHttp server (LoopbackHttp::reply ("200 OK", "permitted"));
            source.value.allowInsecureHttp = true;
            juce::var params (new juce::DynamicObject);
            params.getDynamicObject()->setProperty ("url", server.address());
            const auto allowed = runtime.invoke (source.value, "fixture", "details", params, cancelled);
            expect (allowed.status.wasOk(), allowed.status.getErrorMessage());
            expectEquals (allowed.value["error"].toString(), juce::String {});
            expectEquals (allowed.value["body"].toString(), juce::String ("permitted"));
            expect (server.waitForRequest().isNotEmpty());
            TrackSource track;
            track.kind = TrackSource::Kind::catalog; track.provider = "fixture"; track.itemId = "song";
            beginTest ("Resolve handlers inherit permission for their own HTTP requests");
            LoopbackHttp resolveServer (LoopbackHttp::reply ("200 OK", "ready"));
            params.getDynamicObject()->setProperty ("url", resolveServer.address());
            const auto internalAllowed = runtime.resolve (source.value, track, {}, params, cancelled);
            expect (internalAllowed.status.wasOk(), internalAllowed.status.getErrorMessage());
            expect (internalAllowed.value.allowInsecureHttp);
            expect (resolveServer.waitForRequest().isNotEmpty());
            source.value.allowInsecureHttp = false;
            const auto internalBlocked = runtime.resolve (source.value, track, {},
                juce::JSON::parse (R"({"url":"http://example.com/"})"), cancelled);
            expect (internalBlocked.status.failed());
            expect (internalBlocked.status.getErrorMessage().isNotEmpty());
            for (const bool permission : { true, false })
            {
                source.value.allowInsecureHttp = permission;
                const auto resolved = runtime.resolve (source.value, track, {}, {}, cancelled);
                expect (resolved.status.wasOk(), resolved.status.getErrorMessage());
                expect (resolved.value.allowInsecureHttp == permission);
            }
            const auto revoked = runtime.invoke (source.value, "fixture", "details",
                juce::JSON::parse (R"({"url":"http://example.com/"})"), cancelled);
            expect (revoked.status.wasOk(), revoked.status.getErrorMessage());
            expect (revoked.value["error"].toString().isNotEmpty());
            expect (revoked.value["body"].isVoid());
        }).get();
    }
};
static SourceHttpPolicyTests sourceHttpPolicyTests;

}
#endif


#if JUCE_MAC
class PlaybackResourceTests final : public juce::UnitTest
{
public:
    PlaybackResourceTests() : juce::UnitTest ("Playback resource results", "Sources") {}
    void runTest() override
    {
        std::async (std::launch::async, [this]
        {
            MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
            const std::atomic_bool cancelled {};
            TrackSource track;
            track.kind = TrackSource::Kind::catalog;
            track.provider = "fixture";
            track.itemId = "001";
            for (const auto lx : { true, false })
            {
                beginTest (lx ? "LX objects preserve playback metadata and host-owned permissions"
                              : "Native resolvers accept plain addresses and preserve resource metadata");
                juce::TemporaryFile script (".js");
                expect (script.getFile().replaceWithText (lx ? R"JS(/** @name LX fixture */
                    lx.on(lx.EVENT_NAMES.request, async ({info}) => info.musicInfo.result)
                    lx.send(lx.EVENT_NAMES.inited, {sources:{fixture:{type:'music',actions:['musicUrl'],qualitys:['320k']}}})
                )JS" : R"JS(
                    moonwake.register({name:'Native',providers:[{id:'fixture',name:'Test',actions:['resolve'],qualities:['320k']}]},
                                      async ({params}) => params.publicMusicInfo.result)
                )JS"));
                auto source = runtime.inspect (script.getFile(), cancelled);
                expect (source.status.wasOk(), source.status.getErrorMessage());
                if (source.status.failed()) continue;
                source.value.enabled = true;
                const auto resolve = [&] (const juce::var& value)
                {
                    juce::var info (new juce::DynamicObject);
                    info.getDynamicObject()->setProperty ("result", value);
                    return runtime.resolve (source.value, track, "320k", info, cancelled);
                };
                const juce::String address = "https://media.example/stream?sig=ab%2Bc&part=1&part=2";
                const auto plain = resolve (address);
                expect (plain.status.wasOk() && plain.value.url.toString (true) == address, plain.status.getErrorMessage());
                auto resource = juce::JSON::parse (R"({"headers":{"X-Media":"fixture"},"version":"v1","mimeType":"audio/wav","sizeBytes":1234,"allowInsecureHttp":true})");
                resource.getDynamicObject()->setProperty ("url", address);
                const auto rich = resolve (resource);
                expect (rich.status.wasOk(), rich.status.getErrorMessage());
                expect (rich.value.url.toString (true) == address && rich.value.headers["X-Media"] == "fixture"
                        && rich.value.version == "v1" && rich.value.mimeType == "audio/wav" && rich.value.sizeBytes == 1234);
                expect (! rich.value.allowInsecureHttp && rich.value.identity == track.identity());
                resource.getDynamicObject()->setProperty ("headers", juce::JSON::parse (R"({"X-Media":"a\r\nBad:b"})"));
                expect (resolve (resource).status.failed());
                resource.getDynamicObject()->removeProperty ("headers");
                resource.getDynamicObject()->setProperty ("ekey", "fixture-only");
                const auto protectedMedia = resolve (resource);
                expect (protectedMedia.status.failed() && protectedMedia.value.url.isEmpty());
            }
        }).get();
    }
} playbackResourceTests;

class ScriptAudioStreamTests final : public juce::UnitTest
{
public:
    ScriptAudioStreamTests() : juce::UnitTest ("Script audio stream", "Sources") {}
    void runTest() override
    {
        std::async (std::launch::async, [this]
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            const juce::ScopeGuard cleanup ([&] { expect (deleteTestDirectory (root)); });
            RemoteAudioCache cache (root);
            MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
            auto cancelled = std::make_shared<std::atomic_bool> (false);
            TrackSource track;
            track.kind = TrackSource::Kind::catalog;
            track.provider = "fixture";
            track.itemId = "001";
            WavServer audio;
            juce::var info (new juce::DynamicObject);
            info.getDynamicObject()->setProperty ("url", audio.resource().url.toString (true));
            info.getDynamicObject()->setProperty ("size", audio.resource().sizeBytes);
            const auto resolve = [&] (const juce::String& code)
            {
                juce::TemporaryFile script (".js");
                expect (script.getFile().replaceWithText (code));
                auto source = runtime.inspect (script.getFile(), *cancelled);
                expect (source.status.wasOk(), source.status.getErrorMessage());
                source.value.enabled = true;
                source.value.allowInsecureHttp = true;
                return runtime.resolve (source.value, track, "320k", info, *cancelled);
            };
            const juce::String native = R"JS(
                moonwake.register({name:'Fixture',providers:[{id:'fixture',name:'Fixture',actions:['resolve'],qualities:['320k']}]},
                    async ({params:{publicMusicInfo:info}}) => media(info))
            )JS";
            beginTest ("A script supplies a playable prefix while the rest is blocked, then the decoder seeks in the same track");
            audio.holdFar = true;
            auto result = resolve (native + R"JS(
                function media({url,size}) {
                    async function* chunks() {
                        for (const range of ['0-393215', '393216-' + (size - 1)])
                            yield await new Promise((ok,fail) => moonwake.request(url, {headers:{Range:'bytes=' + range}},
                                (error, response) => error ? fail(error) : ok(response.body)))
                    }
                    return {stream:chunks(), sizeBytes:size, mimeType:'audio/wav'}
                }
            )JS");
            expect (result.status.wasOk(), result.status.getErrorMessage());
            if (result.status.wasOk())
            {
                auto opened = cache.open (result.value, cancelled);
                expect (opened.stream != nullptr, opened.error);
                expect (audio.farBlocked.wait (2000) && audio.bytes == 393216);
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::AudioFormatReader> reader (opened.stream ? wav.createReaderFor (opened.stream.release(), true) : nullptr);
                expect (reader != nullptr);
                if (reader)
                {
                    juce::AudioBuffer<float> sample (1, 1);
                    for (int frame : { 100, 690123, 110 })
                    {
                        if (frame == 690123) audio.holdFar = false;
                        expect (reader->read (&sample, 0, 1, frame, true, true));
                        expectWithinAbsoluteError (sample.getSample (0, 0), WavServer::sample (frame) / 32768.0f, 0.00001f);
                    }
                }
            }
            audio.holdFar = false;

            beginTest ("LX can return a byte view with a nonzero offset and no playback address");
            audio.mime = false;
            auto lx = resolve (R"JS(/** @name Stream fixture */
                lx.on(lx.EVENT_NAMES.request, async ({info}) => {
                    const buffer = await new Promise((ok, fail) => lx.request(info.musicInfo.url, {responseType:'arraybuffer'},
                        (error, response) => error ? fail(error) : ok(response.body)))
                    const body = new Uint8Array(buffer)
                    const padded = new Uint8Array(body.length + 7)
                    padded.set(body, 3)
                    return padded.subarray(3, body.length + 3)
                })
                lx.send(lx.EVENT_NAMES.inited, {sources:{fixture:{type:'music',actions:['musicUrl'],qualitys:['320k']}}})
            )JS");
            expect (lx.status.wasOk() && lx.value.sizeBytes == audio.resource().sizeBytes, lx.status.getErrorMessage());
            if (lx.status.wasOk())
            {
                auto opened = cache.open (lx.value, cancelled);
                expect (opened.stream != nullptr, opened.error);
                juce::MemoryBlock received;
                if (opened.stream) opened.stream->readIntoMemoryBlock (received);
                expect (received == audio.wav.getMemoryBlock());
            }

            beginTest ("An unknown-length generator exceeds the JSON limit and publishes only at EOF");
            auto large = resolve (native + R"JS(
                async function* media() {
                    const block = new Uint8Array(256 * 1024)
                    for (let i = 0; i < 36; ++i) {
                        block[0] = i
                        yield block.buffer
                    }
                }
            )JS");
            expect (large.status.wasOk(), large.status.getErrorMessage());
            if (large.status.wasOk())
            {
                auto opened = cache.open (large.value, cancelled);
                expect (opened.stream != nullptr, opened.error);
                if (opened.stream)
                {
                    expect (opened.stream->getTotalLength() == 9 * 1024 * 1024);
                    expect (opened.stream->setPosition (35 * 256 * 1024) && opened.stream->readByte() == 35);
                }
            }
            beginTest ("A short stream, a producer error at the declared end, and a malformed chunk publish no audio");
            for (const auto* body : { "yield new ArrayBuffer(3)", "yield new ArrayBuffer(4); throw Error('interrupted')",
                                      "yield 'not bytes'", "yield new ArrayBuffer(5)" })
            {
                auto bad = resolve (native + "function media(){return {sizeBytes:4,stream:(async function*(){"
                                    + body + "})()}}");
                expect (bad.status.wasOk(), bad.status.getErrorMessage());
                if (bad.status.failed()) continue;
                auto opened = cache.open (bad.value, cancelled);
                expect (! opened.stream && opened.status && opened.status->failure() == RemoteStreamStatus::Failure::script);
            }
            expect (resolve (native + "function media({url}){return {url,stream:new Uint8Array(4)}}").status.failed());

            beginTest ("Cancelling a stalled producer releases the cache reservation and helper slot even with a retained resolution");
            RemoteAudioCache::Usage usage;
            expect (cache.inspectUsage (true, *cancelled, usage).wasOk());
            std::vector<ResolvedMusicResource> held;
            for (int i = 0; i <= sourceScriptLimits::helperJobs; ++i)
            {
                auto stalled = resolve (native + R"JS(
                    function media() {
                        async function* chunks() { yield new ArrayBuffer(65536); await new Promise(() => {}) }
                        return {stream:chunks(), sizeBytes:524288}
                    }
                )JS");
                expect (stalled.status.wasOk(), stalled.status.getErrorMessage());
                if (stalled.status.failed()) break;
                held.push_back (std::move (stalled.value));
                const auto cancel = std::make_shared<std::atomic_bool> (false);
                auto opened = cache.open (held.back(), cancel, [&] (auto, auto) { *cancel = true; });
                expect (*cancel && ! opened.stream);
                expect (cache.inspectUsage (false, *cancelled, usage).wasOk() && usage.used == 0);
            }
        }).get();
    }
} scriptAudioStreamTests;

class LxSourceHttpCompatibilityTests final : public juce::UnitTest
{
public:
    LxSourceHttpCompatibilityTests() : UnitTest ("LX source HTTP compatibility", "Sources") {}
    void runTest() override
    {
        std::async (std::launch::async, [this]
        {
            MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
            std::atomic_bool cancelled { false };
            const juce::TemporaryFile script (".js");
            beginTest ("Initialise the LX HTTP fixture in the supervised runtime");
            expect (script.getFile().replaceWithText (R"JS(
                moonwake.register({name:'LX HTTP fixture',providers:[{id:'fixture',name:'Fixture',actions:['details','resolve']}]},
                    async ({params}) => new Promise((resolve,reject) => {
                        lx.request(params.url, params.options || {}, (error,response,body) => {
                            if (error) return reject(error);
                            if (params.rejectHttp && response.statusCode >= 400) return reject(Error(params.message || 'Service unavailable'));
                            resolve({body,status:response.statusCode,sameBody:body === response.body});
                        });
                    }));
            )JS"));
            auto source = runtime.inspect (script.getFile(), cancelled);
            expect (source.status.wasOk(), source.status.getErrorMessage());
            if (source.status.failed()) return;
            source.value.enabled = true;
            const auto invoke = [&] (const LoopbackHttp& server, juce::var params = juce::var (new juce::DynamicObject))
            {
                params.getDynamicObject()->setProperty ("url", server.address());
                return runtime.invoke (source.value, "fixture", "details", params, cancelled);
            };
            beginTest ("LX decodes JSON independently of response MIME and preserves non-JSON text");
            for (const auto* mime : {"text/plain", "application/octet-stream", ""})
            {
                LoopbackHttp server (LoopbackHttp::reply ("200 OK", R"({"code":0,"value":17})",
                    juce::String (mime).isEmpty() ? juce::String {} : "Content-Type: " + juce::String (mime) + "\r\n"));
                const auto result = invoke (server);
                expect (result.status.wasOk(), result.status.getErrorMessage());
                expectEquals (static_cast<int> (result.value["body"]["value"]), 17);
                expect (static_cast<bool> (result.value["sameBody"]));
            }
            LoopbackHttp mislabeled (LoopbackHttp::reply ("200 OK", "upstream is warming up", "Content-Type: application/json\r\n"));
            const auto text = invoke (mislabeled);
            expect (text.status.wasOk(), text.status.getErrorMessage());
            expectEquals (text.value["body"].toString(), juce::String ("upstream is warming up"));

            beginTest ("Sources can handle non-2xx responses and rejected work retains the HTTP status");
            LoopbackHttp handled (LoopbackHttp::reply ("503 Service Unavailable", "<html>Unavailable</html>", "Content-Type: text/html\r\n"));
            const auto response = invoke (handled);
            expect (response.status.wasOk(), response.status.getErrorMessage());
            expectEquals (static_cast<int> (response.value["status"]), 503);
            LoopbackHttp failed (LoopbackHttp::reply ("503 Service Unavailable", "<html>Unavailable</html>", "Content-Type: text/html\r\n"));
            const auto rejection = invoke (failed, juce::JSON::parse (R"({"rejectHttp":true})"));
            expect (rejection.status.failed());
            expect (rejection.status.getErrorMessage().contains ("Service unavailable"));
            expect (rejection.status.getErrorMessage().contains ("HTTP 503"));

            LoopbackHttp longFailure (LoopbackHttp::reply ("503 Service Unavailable", "unavailable"));
            auto longParams = juce::JSON::parse (R"({"rejectHttp":true})");
            longParams.getDynamicObject()->setProperty ("message", juce::String::repeatedString ("x", 1024));
            const auto longRejection = invoke (longFailure, longParams);
            expect (longRejection.status.failed());
            expect (longRejection.status.getErrorMessage().length() <= 1024);
            expect (longRejection.status.getErrorMessage().contains ("HTTP 503"));

            beginTest ("A retired playback resource fails once while the extension can still handle an HTTP error");
            LoopbackHttp gone (LoopbackHttp::reply ("410 Gone", "unavailable"));
            const auto rejected = juce::JSON::parse (R"({"rejectHttp":true})");
            rejected.getDynamicObject()->setProperty ("url", gone.address());
            const auto goneResult = runtime.invoke (source.value, "fixture", "resolve", rejected, cancelled);
            expect (goneResult.status.failed() && goneResult.retryAfterSeconds == 0);
            expect (goneResult.status.getErrorMessage().contains ("HTTP 410"));
            expect (goneResult.status.getErrorMessage().contains ("Service unavailable"));
            expect (! goneResult.status.getErrorMessage().startsWith (source.value.name + " (HTTP 410)"));
            LoopbackHttp fallback (LoopbackHttp::reply ("410 Gone", "unavailable"));
            auto accepted = juce::JSON::parse (R"({"rejectHttp":false})");
            accepted.getDynamicObject()->setProperty ("url", fallback.address());
            const auto handledGone = runtime.invoke (source.value, "fixture", "resolve", accepted, cancelled);
            expect (handledGone.status.wasOk() && static_cast<int> (handledGone.value["status"]) == 410);

            beginTest ("Default LX HTTP waits beyond ten seconds within the supervised job deadline");
            LoopbackHttp late ([] (juce::StreamingSocket& socket)
            {
                juce::Thread::sleep (10500);
                LoopbackHttp::reply ("200 OK", R"({"ready":true})", "Content-Type: text/plain\r\n") (socket);
            });
            const auto ready = invoke (late);
            expect (ready.status.wasOk(), ready.status.getErrorMessage());
            expect (static_cast<bool> (ready.value["body"]["ready"]));
        }).get();
    }
};
static LxSourceHttpCompatibilityTests lxSourceHttpCompatibilityTests;
#endif
