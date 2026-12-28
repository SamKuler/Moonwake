#include "library/OnlineMusicCatalog.h"
#include "i18n/TranslationManager.h"

class OnlineMusicCatalogTests final : public juce::UnitTest
{
public:
    OnlineMusicCatalogTests() : UnitTest ("OnlineMusicCatalog") {}
    void runTest() override
    {
        beginTest ("Catalogue and website diagnostics preserve track numbers, provider names and third-party details");
        {
            const auto priorLanguage = I18n::currentLanguage();
            juce::ScopeGuard restoreLanguage ([priorLanguage] { I18n::setLanguage (priorLanguage); });
            CatalogPage badPage;
            const auto invalidCursor = OnlineMusicCatalog::parsePage ("test", "playlist",
                juce::JSON::parse (R"({"items":[]})"), 50, badPage);
            const auto invalidPlaylist = OnlineMusicCatalog::parsePage ("test", "playlist",
                juce::JSON::parse (R"({"items":[],"nextCursor":null})"), 50, badPage);
            expect (invalidCursor.failed() && invalidPlaylist.failed());
            for (const auto& language : I18n::languageOptions)
            {
                if (language.id == I18n::Language::system) continue;
                I18n::setLanguage (language.id);
                expectEquals (I18n::mediaError (invalidCursor.getErrorMessage()), I18n::tr ("status.diag.sourcesCursor"));
                expectEquals (I18n::mediaError (invalidPlaylist.getErrorMessage()), I18n::tr ("status.diag.sourcesPlaylist"));
                expectEquals (I18n::mediaError ("Missing catalogue details for playlist track 51."),
                              I18n::format ("status.diag.sourcesMissingDetails", {{ "count", "51" }}));
                expectEquals (I18n::mediaError ("Choose an enabled playback source for demo.music."),
                              I18n::format ("library.chooseProviderPlayback", {{ "provider", "demo.music" }}));
                expectEquals (I18n::mediaError ("Reopen My playlists with the original account."), I18n::tr ("status.diag.remoteSiteAccount"));
                expectEquals (I18n::mediaError ("Missing catalogue details for playlist track custom."),
                              juce::String ("Missing catalogue details for playlist track custom."));
            }
        }
        beginTest ("Lyrics extensions share the catalogue track namespace independently of playback");
        {
            MusicSourceConfiguration config;
            for (const auto* name : { "Directory", "First lyrics", "Second lyrics" })
            {
                ImportedMusicSource source;
                source.id = source.name = name;
                source.enabled = true;
                source.providers["archive"].actions.add (source.name == "Directory" ? "search" : "lyrics");
                config.importedSources.push_back (source);
            }
            const auto resolve = [&] { return OnlineMusicCatalog::contentSource (config, "archive", "lyrics"); };
            expect (resolve() == nullptr);
            config.importedSources.back().enabled = false;
            expect (resolve() == &config.importedSources[1]);
            config.importedSources.front().providers.at ("archive").actions.add ("lyrics");
            expect (resolve() == &config.importedSources.front());
            config.preferences["archive"].lyrics = "First lyrics";
            expect (resolve() == &config.importedSources[1]);
            config.preferences["archive"].lyrics = MusicSourcePreference::lrclib;
            expect (resolve() == nullptr);
        }
        beginTest ("Pages retain the requested namespace, exact metadata types and repeated items");
        auto item = juce::JSON::parse (R"({"id":"song.a","provider":"other","title":"Song","artists":["A","B"],"album":"LP","durationSeconds":1.5,"publicMusicInfo":{"number":41,"text":"0041","flag":true}})");
        juce::var page (new juce::DynamicObject);
        page.getDynamicObject()->setProperty ("items", juce::Array<juce::var>{ item, item });
        page.getDynamicObject()->setProperty ("nextCursor", "opaque/2");
        CatalogPage parsed;
        expect (OnlineMusicCatalog::parsePage ("personal", "search", page, 50, parsed).wasOk());
        expectEquals (static_cast<int> (parsed.items.size()), 2);
        if (! parsed.items.empty())
        {
            const auto& first = parsed.items.front();
            expectEquals (first.track.source.identity(), juce::String ("catalog:personal:song.a"));
            expect (first.track.artists == juce::StringArray { "A", "B" });
            expect (first.publicMusicInfo["number"].isInt() || first.publicMusicInfo["number"].isInt64());
            expectEquals (first.publicMusicInfo["text"].toString(), juce::String ("0041"));
            expect (first.publicMusicInfo["flag"].isBool());
        }
        expectEquals (parsed.nextCursor, juce::String ("opaque/2"));
        beginTest ("Limited search results preserve their scope without changing track or page identity");
        expect (parsed.searchScope == CatalogPage::SearchScope::catalogue);
        const auto regular = parsed;
        for (const auto& [scope, expected] : { std::pair { "suggestions", CatalogPage::SearchScope::suggestions },
                                               { "artist", CatalogPage::SearchScope::artist }, { "album", CatalogPage::SearchScope::album } })
        {
            page.getDynamicObject()->setProperty ("searchScope", scope);
            expect (OnlineMusicCatalog::parsePage ("personal", "search", page, 50, parsed).wasOk());
            expect (parsed.searchScope == expected && parsed.sameDestination (regular) && parsed.nextCursor == regular.nextCursor);
            expect (parsed.items.size() == 2 && parsed.items[0].track.source.identity() == regular.items[0].track.source.identity());
        }
        page.getDynamicObject()->setProperty ("searchScope", "invalid");
        expect (OnlineMusicCatalog::parsePage ("personal", "search", page, 50, parsed).failed());
        page.getDynamicObject()->removeProperty ("searchScope");
        beginTest ("Search distinguishes absent, empty and populated categories and validates each entry");
        {
            expect (! regular.artistResultsProvided && ! regular.albumResultsProvided);
            auto response = juce::JSON::parse (R"({
                "items":[], "nextCursor":null, "total":0, "artistResults":[],
                "albumResults":[{"id":"01","name":"Tide","artists":["Duo"],"year":2024,
                                 "artworkUrl":"https://example.invalid/tide.jpg"},{"id":"01","name":"Duplicate"}]
            })");
            CatalogPage categories;
            const auto parse = [&] (int limit = 50)
            {
                return OnlineMusicCatalog::parsePage ("personal", "search", response, limit, categories);
            };
            expect (parse().wasOk() && categories.items.empty() && categories.total == 0);
            expect (categories.artistResultsProvided && categories.artistResults.empty());
            expect (categories.albumResultsProvided && categories.albumResults.size() == 1);
            if (categories.albumResults.size() == 1)
            {
                const auto& summary = categories.albumResults.front();
                expect (summary.name == "Tide" && summary.artists == juce::StringArray { "Duo" } && summary.year == 2024
                    && summary.artworkUrl == "https://example.invalid/tide.jpg");
            }
            expect (parse (1).failed());
            for (const auto* invalid : { "{}", R"([{"id":"a","name":""}])", R"([{"id":"a/b","name":"Duo"}])",
                                         R"([{"id":"a","name":"Duo","artworkUrl":"http://example.invalid/a.jpg"}])",
                                         R"([{"id":"a","name":"Duo","year":"2022"}])",
                                         R"([{"id":"a","name":"Duo","artists":[7]}])" })
            {
                response.getDynamicObject()->setProperty ("artistResults", juce::JSON::parse (invalid));
                expect (parse().failed());
            }
        }
        beginTest ("Collection pages preserve chart and playlist identity without synthesising tracks");
        auto collectionPage = juce::JSON::parse (R"({"items":[{"id":"weekly","name":"Weekly recordings","kind":"chart"},{"id":"evening","name":"Evening set","kind":"playlist","description":"Live recordings","artworkUrl":"https://example.invalid/cover.png"}],"nextCursor":null,"total":2})");
        CatalogCollectionPage collections;
        expect (OnlineMusicCatalog::parseCollections ("archive", collectionPage, 50, collections).wasOk());
        expectEquals (collections.provider, juce::String ("archive"));
        expectEquals (static_cast<int> (collections.items.size()), 2);
        if (collections.items.size() == 2)
        {
            expectEquals (collections.items[0].kind, juce::String ("chart"));
            expectEquals (collections.items[1].id, juce::String ("evening"));
            expectEquals (collections.items[1].description, juce::String ("Live recordings"));
        }
        expect (collections.nextCursor.isEmpty() && collections.total == 2);
        beginTest ("Collection response validation rejects unsupported kinds, duplicates and unsafe artwork");
        expect (OnlineMusicCatalog::parseCollections ("archive", collectionPage, 1, collections).failed());
        auto first = collectionPage["items"].getArray()->getReference (0);
        first.getDynamicObject()->setProperty ("kind", "newRelease");
        first.getDynamicObject()->setProperty ("category", "Archive premieres");
        expect (OnlineMusicCatalog::parseCollections ("archive", collectionPage, 50, collections).wasOk());
        if (! collections.items.empty())
        {
            expectEquals (collections.items.front().kind, juce::String ("newRelease"));
            expectEquals (collections.items.front().category, juce::String ("Archive premieres"));
        }
        first.getDynamicObject()->setProperty ("kind", "album");
        expect (OnlineMusicCatalog::parseCollections ("archive", collectionPage, 50, collections).failed());
        first.getDynamicObject()->setProperty ("kind", "chart");
        first.getDynamicObject()->setProperty ("id", "evening");
        expect (OnlineMusicCatalog::parseCollections ("archive", collectionPage, 50, collections).failed());
        first.getDynamicObject()->setProperty ("id", "weekly");
        first.getDynamicObject()->setProperty ("artworkUrl", "file:///private/cover.png");
        expect (OnlineMusicCatalog::parseCollections ("archive", collectionPage, 50, collections).failed());
        beginTest ("Invalid duration, identity, public addresses and page budgets reject the response");
        item.getDynamicObject()->setProperty ("id", "bad/id");
        expect (OnlineMusicCatalog::parsePage ("personal", "search", page, 50, parsed).failed());
        item.getDynamicObject()->setProperty ("id", "song.a");
        expect (OnlineMusicCatalog::parsePage ("personal", "search", page, 50, parsed).wasOk());
        expect (OnlineMusicCatalog::parsePage ("personal", "search", page, 1, parsed).failed());
        item.getDynamicObject()->setProperty ("durationSeconds", std::numeric_limits<double>::infinity());
        expect (OnlineMusicCatalog::parsePage ("personal", "search", page, 50, parsed).failed());
        item.getDynamicObject()->setProperty ("durationSeconds", 1.0);
        item.getDynamicObject()->setProperty ("artworkUrl", "file:///private/file.png");
        expect (OnlineMusicCatalog::parsePage ("personal", "search", page, 50, parsed).failed());

        beginTest ("Tracks accept optional artistRefs, albumRef, trackNumber, discNumber and year while rejecting invalid values");
        auto richPage = juce::JSON::parse (R"({
            "items": [{
                "id": "song.rich",
                "title": "Evening Rain",
                "artists": ["Duo A", "Solo B"],
                "album": "Night Sessions",
                "durationSeconds": 215,
                "artistRefs": [{"id": "art.1", "name": "Duo A"}, {"id": "art.2", "name": "Solo B"}],
                "albumRef": {"id": "alb.9", "name": "Night Sessions"},
                "trackNumber": 4,
                "discNumber": 2,
                "year": 2024
            }, {
                "id": "song.nulls",
                "title": "Plain",
                "artists": ["Solo B"],
                "album": "",
                "durationSeconds": 90,
                "artistRefs": null,
                "albumRef": null,
                "trackNumber": null,
                "discNumber": null,
                "year": null
            }],
            "nextCursor": null
        })");
        expect (OnlineMusicCatalog::parsePage ("personal", "search", richPage, 50, parsed).wasOk());
        expectEquals (static_cast<int> (parsed.items.size()), 2);
        if (parsed.items.size() == 2)
        {
            const auto& rich = parsed.items[0];
            expectEquals (static_cast<int> (rich.artistRefs.size()), 2);
            if (rich.artistRefs.size() == 2)
            {
                expect (rich.artistRefs[0] == CatalogEntityRef { "art.1", "Duo A" });
                expect (rich.artistRefs[1] == CatalogEntityRef { "art.2", "Solo B" });
            }
            expect (rich.albumRef.has_value() && *rich.albumRef == CatalogEntityRef { "alb.9", "Night Sessions" });
            expectEquals (rich.track.trackNumber, 4);
            expectEquals (rich.track.discNumber, 2);
            expectEquals (rich.track.year, 2024);

            const auto& plain = parsed.items[1];
            expect (plain.artistRefs.empty());
            expect (! plain.albumRef.has_value());
            expectEquals (plain.track.trackNumber, 0);
            expectEquals (plain.track.discNumber, 0);
            expectEquals (plain.track.year, 0);
        }
        auto badTrackPage = juce::JSON::parse (juce::JSON::toString (richPage));
        auto badTrack = badTrackPage["items"].getArray()->getReference (0);
        badTrack.getDynamicObject()->setProperty ("artistRefs", juce::JSON::parse (R"([{"id":"bad/id","name":"Duo"}])"));
        expect (OnlineMusicCatalog::parsePage ("personal", "search", badTrackPage, 50, parsed).failed());
        badTrack.getDynamicObject()->setProperty ("artistRefs", juce::JSON::parse (R"([{"id":"art.1","name":"   "}])"));
        expect (OnlineMusicCatalog::parsePage ("personal", "search", badTrackPage, 50, parsed).failed());
        badTrack.getDynamicObject()->setProperty ("artistRefs", juce::JSON::parse (R"([{"id":"art.1","name":"Duo"}])"));
        badTrack.getDynamicObject()->setProperty ("albumRef", juce::JSON::parse (R"({"id":"alb/bad","name":"Album"})"));
        expect (OnlineMusicCatalog::parsePage ("personal", "search", badTrackPage, 50, parsed).failed());
        auto longAlbumRef = juce::var (new juce::DynamicObject);
        longAlbumRef.getDynamicObject()->setProperty ("id", "alb.1");
        longAlbumRef.getDynamicObject()->setProperty ("name", juce::String::repeatedString ("a", 1025));
        badTrack.getDynamicObject()->setProperty ("albumRef", longAlbumRef);
        expect (OnlineMusicCatalog::parsePage ("personal", "search", badTrackPage, 50, parsed).failed());
        badTrack.getDynamicObject()->setProperty ("albumRef", juce::JSON::parse (R"({"id":"alb.1","name":"Album"})"));
        badTrack.getDynamicObject()->setProperty ("trackNumber", -1);
        expect (OnlineMusicCatalog::parsePage ("personal", "search", badTrackPage, 50, parsed).failed());
        badTrack.getDynamicObject()->setProperty ("trackNumber", 100001);
        expect (OnlineMusicCatalog::parsePage ("personal", "search", badTrackPage, 50, parsed).failed());
        badTrack.getDynamicObject()->setProperty ("trackNumber", 1);
        badTrack.getDynamicObject()->setProperty ("discNumber", -2);
        expect (OnlineMusicCatalog::parsePage ("personal", "search", badTrackPage, 50, parsed).failed());
        badTrack.getDynamicObject()->setProperty ("discNumber", 1);
        badTrack.getDynamicObject()->setProperty ("year", -1999);
        expect (OnlineMusicCatalog::parsePage ("personal", "search", badTrackPage, 50, parsed).failed());

        beginTest ("Playlist, album and artist pages parse entity metadata and enforce validation rules");
        auto playlistDoc = juce::JSON::parse (R"({"id":"pl.1","name":"Evening Set","items":[],"nextCursor":null})");
        expect (OnlineMusicCatalog::parsePage ("personal", "playlist", playlistDoc, 50, parsed).wasOk());
        expectEquals (parsed.playlistId, juce::String ("pl.1"));
        expectEquals (parsed.entityId, juce::String ("pl.1"));

        auto albumDoc = juce::JSON::parse (R"({
            "id": "alb.42",
            "name": "Harbour Lights",
            "description": "Recorded live by the pier",
            "artworkUrl": "https://example.invalid/album.png",
            "artists": ["Harbour Ensemble"],
            "artistRefs": [{"id": "art.7", "name": "Harbour Ensemble"}],
            "year": 2023,
            "items": [{"id": "t1", "title": "Opening", "artists": ["Harbour Ensemble"], "album": "Harbour Lights", "durationSeconds": 120, "trackNumber": 1}],
            "nextCursor": "p2",
            "total": 10
        })");
        expect (OnlineMusicCatalog::parsePage ("personal", "album", albumDoc, 50, parsed).wasOk());
        expectEquals (parsed.entityId, juce::String ("alb.42"));
        expectEquals (parsed.name, juce::String ("Harbour Lights"));
        expectEquals (parsed.description, juce::String ("Recorded live by the pier"));
        expectEquals (parsed.artworkUrl, juce::String ("https://example.invalid/album.png"));
        expect (parsed.artists == juce::StringArray { "Harbour Ensemble" });
        expect (parsed.artistRefs.size() == 1 && parsed.artistRefs[0] == CatalogEntityRef { "art.7", "Harbour Ensemble" });
        expectEquals (parsed.year, 2023);
        expectEquals (parsed.nextCursor, juce::String ("p2"));
        expect (parsed.total == 10);

        albumDoc.getDynamicObject()->setProperty ("artworkUrl", "file:///etc/passwd");
        expect (OnlineMusicCatalog::parsePage ("personal", "album", albumDoc, 50, parsed).failed());
        albumDoc.getDynamicObject()->setProperty ("artworkUrl", "https://example.invalid/album.png");
        albumDoc.getDynamicObject()->setProperty ("name", "   ");
        expect (OnlineMusicCatalog::parsePage ("personal", "album", albumDoc, 50, parsed).failed());
        albumDoc.getDynamicObject()->setProperty ("name", "Harbour Lights");
        albumDoc.getDynamicObject()->setProperty ("id", "bad/album");
        expect (OnlineMusicCatalog::parsePage ("personal", "album", albumDoc, 50, parsed).failed());

        auto artistDoc = juce::JSON::parse (R"({
            "id": "art.7",
            "name": "Harbour Ensemble",
            "description": "Chamber folk group",
            "artworkUrl": "https://example.invalid/artist.png",
            "items": [{"id": "t1", "title": "Opening", "artists": ["Harbour Ensemble"], "album": "Harbour Lights", "durationSeconds": 120}],
            "nextCursor": null,
            "total": 1
        })");
        expect (OnlineMusicCatalog::parsePage ("personal", "artist", artistDoc, 50, parsed).wasOk());
        expectEquals (parsed.entityId, juce::String ("art.7"));
        expectEquals (parsed.name, juce::String ("Harbour Ensemble"));
        expectEquals (parsed.description, juce::String ("Chamber folk group"));
        expectEquals (parsed.artworkUrl, juce::String ("https://example.invalid/artist.png"));
        artistDoc.getDynamicObject()->setProperty ("artworkUrl", "ftp://example.invalid/artist.png");
        expect (OnlineMusicCatalog::parsePage ("personal", "artist", artistDoc, 50, parsed).failed());

        beginTest ("parseArtistAlbums validates album summaries, duplicates and optional fields");
        auto albumsDoc = juce::JSON::parse (R"({
            "id": "art.7",
            "name": "Harbour Ensemble",
            "description": "Discography",
            "artworkUrl": "https://example.invalid/artist.png",
            "items": [
                {"id": "alb.1", "name": "First Tide", "artists": ["Harbour Ensemble"], "year": 2021, "trackCount": 8, "description": "Debut", "artworkUrl": "https://example.invalid/a1.png"},
                {"id": "alb.2", "name": "Second Tide"}
            ],
            "nextCursor": "next-albums",
            "total": 5
        })");
        CatalogArtistAlbumsPage albumsPage;
        expect (OnlineMusicCatalog::parseArtistAlbums ("personal", albumsDoc, 50, albumsPage).wasOk());
        expectEquals (albumsPage.artistId, juce::String ("art.7"));
        expectEquals (albumsPage.name, juce::String ("Harbour Ensemble"));
        expectEquals (albumsPage.nextCursor, juce::String ("next-albums"));
        expect (albumsPage.total == 5);
        expectEquals (static_cast<int> (albumsPage.items.size()), 2);
        if (albumsPage.items.size() == 2)
        {
            expectEquals (albumsPage.items[0].id, juce::String ("alb.1"));
            expectEquals (albumsPage.items[0].year, 2021);
            expect (albumsPage.items[0].trackCount == 8);
            expect (albumsPage.items[0].artists == juce::StringArray { "Harbour Ensemble" });
            expectEquals (albumsPage.items[1].id, juce::String ("alb.2"));
            expect (! albumsPage.items[1].trackCount.has_value());
            expectEquals (albumsPage.items[1].year, 0);
        }
        expect (OnlineMusicCatalog::parseArtistAlbums ("personal", albumsDoc, 1, albumsPage).failed());
        auto secondAlbum = albumsDoc["items"].getArray()->getReference (1);
        secondAlbum.getDynamicObject()->setProperty ("id", "alb.1");
        expect (OnlineMusicCatalog::parseArtistAlbums ("personal", albumsDoc, 50, albumsPage).failed());
        secondAlbum.getDynamicObject()->setProperty ("id", "alb.2");
        secondAlbum.getDynamicObject()->setProperty ("trackCount", -3);
        expect (OnlineMusicCatalog::parseArtistAlbums ("personal", albumsDoc, 50, albumsPage).failed());
        secondAlbum.getDynamicObject()->setProperty ("trackCount", 4);
        secondAlbum.getDynamicObject()->setProperty ("year", -1);
        expect (OnlineMusicCatalog::parseArtistAlbums ("personal", albumsDoc, 50, albumsPage).failed());
        secondAlbum.getDynamicObject()->setProperty ("year", 2022);
        secondAlbum.getDynamicObject()->setProperty ("artworkUrl", "file:///local.png");
        expect (OnlineMusicCatalog::parseArtistAlbums ("personal", albumsDoc, 50, albumsPage).failed());
    }
};
static OnlineMusicCatalogTests onlineMusicCatalogTests;

#if JUCE_MAC
#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/WavServer.h"
#include <sys/stat.h>
#include "fixtures/LoopbackHttp.h"
#include "sources/SourceScriptLimits.h"

namespace
{
bool await (std::function<bool()> finished)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
    while (! finished() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return finished();
}

class OfflineSourcePlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
};

class UnavailableCredentialCleanup final : public SourceCredentials
{
public:
    juce::Result remove (const juce::String& id) const override
    {
        ++calls;
        return juce::Result::fail ("Fixture keychain is locked for " + id);
    }
    mutable int calls = 0;
};

class MusicSourceUrlImportTests final : public juce::UnitTest
{
public:
    MusicSourceUrlImportTests() : UnitTest ("Music source URL import", "Sources") {}
    void runTest() override
    {
        beginTest ("A signed raw URL is inspected in the helper before a private, disabled installation");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const MusicSourceStore store (root.getChildFile ("sources.xml"));
        OfflineSourcePlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"),
            root.getChildFile ("cache"), store, MusicSourceRuntime (juce::File { MOONWAKE_RUNNER_PATH }));
        auto& api = player.musicSources();
        const auto& view = api.view();
        const auto ready = [&] { return await ([&] { return ! view.busy; }); };
        const juce::String address = "https://extensions.example/raw?a=a%2Bb&v=1&v=2";
        const juce::String code = R"JS(moonwake.register({name:'Collection',version:'1',
            providers:[{id:'fixture',name:'Fixture',actions:['search']}]},async()=>({items:[],nextCursor:null}));)JS";
        const auto response = [] (const juce::String& body)
        {
            SourceHttpResponse result;
            result.status = 200;
            result.bytes.append (body.toRawUTF8(), body.getNumBytesAsUTF8());
            return result;
        };
        std::atomic_int calls { 0 };
        const auto download = [&] (const SourceHttpRequest& request, const std::atomic_bool&)
        {
            ++calls;
            if (request.url.toString (true) != address || request.allowInsecureHttp
                || request.maxResponseBytes != sourceScriptLimits::script || request.method != "GET")
                return SourceHttpResponse {};
            return response (code);
        };
        api.inspectUrl ("  " + address + "  ", download);
        expect (ready() && view.inspected.has_value(), view.error);
        if (! view.inspected) return;
        const auto staged = view.inspected->scriptFile;
        expect (view.configuration.importedSources.empty() && staged.loadFileAsString() == code);
        api.discardInspected();
        expect (! staged.exists() && ! view.inspected && view.configuration.importedSources.empty());
        api.inspectUrl (address, download);
        expect (ready() && view.inspected.has_value(), view.error);
        expect (api.acceptInspected().wasOk(), view.error);
        if (view.configuration.importedSources.size() != 1) return;
        const auto first = view.configuration.importedSources.front();
        expect (! first.enabled && ! first.allowInsecureHttp && first.scriptFile.loadFileAsString() == code);
        MusicSourceConfiguration persisted;
        expect (first.scriptUrl.isEmpty() && ! first.automaticUpdates);
        expect (store.load (persisted).wasOk() && ! persisted.importedSources.empty()
            && persisted.importedSources.front().scriptUrl.isEmpty());
        struct stat info {};
        expect (::stat (first.scriptFile.getFullPathName().toRawUTF8(), &info) == 0 && (info.st_mode & 077) == 0);

        beginTest ("A replacement keeps the installed source until review and supports rollback");
        const auto next = code.replace ("version:'1'", "version:'2'");
        api.inspectUrl (address, [&] (const auto&, const auto&) { return response (next); });
        expect (ready() && view.inspected && view.configuration.importedSources.front().digest == first.digest);
        expect (api.acceptInspected (first.id).wasOk(), view.error);
        const auto& installed = view.configuration.importedSources.front();
        expect (installed.id == first.id && installed.rollbackDigest == first.digest && installed.scriptFile.loadFileAsString() == next);
        api.rollback (first.id);
        expect (ready() && view.configuration.importedSources.front().digest == first.digest, view.error);

        beginTest ("Invalid addresses never reach the transport and unusable responses cannot be installed");
        for (const auto* invalid : { "file:///local.js", "http://example.test/music.js", "https://name@example.test/raw" })
        {
            api.inspectUrl (invalid, download);
            expect (ready() && ! view.inspected && view.error.isNotEmpty());
        }
        expectEquals (calls.load(), 2);
        for (const auto kind : { 0, 1, 2, 3 })
        {
            api.inspectUrl (address, [&, kind] (const auto&, const auto&)
            {
                auto result = response (code);
                if (kind == 0) result.status = 404;
                if (kind == 1) result.headers.set ("Content-Type", "text/html; charset=utf-8");
                if (kind == 2) result.bytes.setSize (sourceScriptLimits::script + 1, true);
                if (kind == 3) result.bytes.reset();
                return result;
            });
            expect (ready() && ! view.inspected && view.error.isNotEmpty() && api.acceptInspected().failed());
        }

        beginTest ("Cancelling an in-flight download leaves no candidate and a subsequent import succeeds");
        juce::WaitableEvent started, release;
        std::atomic_bool observed { false };
        api.inspectUrl (address, [&] (const auto&, const std::atomic_bool& cancelled)
        {
            started.signal();
            release.wait (3000);
            observed = cancelled.load();
            return response (next);
        });
        expect (started.wait (3000));
        api.cancel();
        release.signal();
        expect (! view.busy && ! view.inspected);
        api.inspectUrl (address, download);
        expect (ready() && observed && view.inspected && view.inspected->digest == first.digest, view.error);
        api.discardInspected();
        expect (store.scriptsDirectory().findChildFiles (juce::File::findFiles, false, "*.stage").isEmpty());

        beginTest ("An unchanged script can acquire a reusable link without replacing its installed file");
        const juce::String link = "https://extensions.example/collection.js";
        const auto original = [&] (const auto&, const auto&) { return response (code); };
        const auto revised = [&] (const auto&, const auto&) { return response (next); };
        api.inspectUrl (link, original);
        expect (ready() && view.inspected && view.inspected->scriptUrl == link);
        expect (api.acceptInspected (first.id).wasOk(), view.error);
        const auto linked = view.configuration.importedSources.front();
        expect (linked.automaticUpdates && linked.scriptUrl == link && linked.lastUpdateCheckMs > 0);
        expect (linked.scriptFile == first.scriptFile && ! linked.updateAvailable);
        api.checkForSourceUpdates (revised);
        expect (view.checkingUpdateId.isEmpty());

        beginTest ("Manual checks bypass the interval and opt-out without running or installing the downloaded script");
        expect (api.setAutomaticUpdates (first.id, false).wasOk());
        const auto checked = [&] { return await ([&] { return view.checkingUpdateId.isEmpty(); }); };
        api.checkSourceUpdate (first.id, [&] (const auto&, const auto&) { return response ("throw new Error('do not execute')"); });
        expect (! view.busy && ! view.inspected && view.checkingUpdateId == first.id);
        expect (checked() && view.updateErrors.empty());
        expect (view.configuration.importedSources.front().updateAvailable && ! view.inspected && first.scriptFile.loadFileAsString() == code);
        expect (store.load (persisted).wasOk() && persisted.importedSources.front().updateAvailable
            && ! persisted.importedSources.front().automaticUpdates);
        api.checkSourceUpdate (first.id, original);
        expect (checked() && ! view.configuration.importedSources.front().updateAvailable);
        api.inspectUrl (link, revised);
        expect (ready() && api.acceptInspected (first.id).wasOk(), view.error);
        expect (! view.configuration.importedSources.front().automaticUpdates);
        api.rollback (first.id);
        expect (ready() && view.configuration.importedSources.front().scriptUrl == link
            && ! view.configuration.importedSources.front().automaticUpdates);

        beginTest ("A due background check uses only a linked script URL, and errors retain the previous notification");
        expect (store.load (persisted).wasOk());
        auto& saved = persisted.importedSources.front();
        saved.lastUpdateCheckMs = juce::Time::currentTimeMillis() - 24 * 60 * 60 * 1000;
        saved.updateUrl = "https://publisher.example/notes";
        expect (store.save (persisted).wasOk());
        OfflineSourcePlayer restarted (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"),
            root.getChildFile ("cache"), store, MusicSourceRuntime (juce::File { MOONWAKE_RUNNER_PATH }));
        auto& checks = restarted.musicSources();
        const auto& status = checks.view();
        const auto finished = [&] { return await ([&] { return status.checkingUpdateId.isEmpty(); }); };
        checks.checkForSourceUpdates (revised);
        expect (status.checkingUpdateId.isEmpty());
        expect (checks.setAutomaticUpdates (first.id, true).wasOk());
        checks.checkForSourceUpdates ([&] (const SourceHttpRequest& request, const auto&)
            { return request.url.toString (true) == link ? response (next) : SourceHttpResponse {}; });
        expect (status.checkingUpdateId == first.id && ! status.busy);
        expect (finished() && status.updateErrors.empty() && status.configuration.importedSources.front().updateAvailable);
        checks.checkForSourceUpdates (original);
        expect (status.checkingUpdateId.isEmpty());
        checks.checkSourceUpdate (first.id, [] (const auto&, const auto&) { return SourceHttpResponse {}; });
        expect (finished() && status.updateErrors.contains (first.id) && status.configuration.importedSources.front().updateAvailable);
        expect (status.error.isEmpty() && ! status.busy);

        beginTest ("Deleting an extension retires its in-flight update without recreating the source");
        checks.checkSourceUpdate (first.id, original);
        expect (checks.removeSource (first.id).wasOk());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        expect (status.checkingUpdateId.isEmpty() && status.updateErrors.empty() && status.configuration.importedSources.empty());
        expect (store.load (persisted).wasOk() && persisted.importedSources.empty());

        beginTest ("A stale update check cannot restore an extension removed by another instance");
        const auto lastCheck = view.configuration.importedSources.front().lastUpdateCheckMs;
        const auto available = view.configuration.importedSources.front().updateAvailable;
        if (available) api.checkSourceUpdate (first.id, original);
        else api.checkSourceUpdate (first.id, revised);
        expect (checked() && view.updateErrors.contains (first.id));
        expect (view.configuration.importedSources.front().lastUpdateCheckMs == lastCheck);
        expect (view.configuration.importedSources.front().updateAvailable == available);
        expect (view.configurationError.isNotEmpty() && view.updateErrors.at (first.id) == view.configurationError);
        const auto previousLanguage = I18n::currentLanguage();
        juce::ScopeGuard restoreLanguage { [previousLanguage] { I18n::setLanguage (previousLanguage); } };
        I18n::setLanguage (I18n::Language::japanese);
        expectEquals (api.view().configurationError, I18n::tr ("library.configChanged"));
        expectEquals (api.view().updateErrors.at (first.id), I18n::tr ("library.configChanged"));
        expect (store.load (persisted).wasOk() && persisted.importedSources.empty());
    }
} musicSourceUrlImportTests;

class SourceHttpSettingsTests final : public juce::UnitTest
{
public:
    SourceHttpSettingsTests() : UnitTest ("Music source HTTP settings", "Sources") {}
    void runTest() override
    {
        beginTest ("New imports default to HTTPS policy and explicit updates and rollback retain permission");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        WavServer audio;
        const auto script = root.getChildFile ("source.js");
        const auto code = juce::String (R"JS(
moonwake.register({name:'HTTP settings', version:'1',
    providers:[{id:'fixture',name:'Fixture',actions:['search','resolve']}]},
    async ({action,params}) => {
        if (action === 'resolve') return {url:'AUDIO_URL'};
        if (params.query.startsWith('http://'))
            await new Promise((resolve,reject) => moonwake.request(params.query, {},
                error => error ? reject(error) : resolve()));
        return {items:[{id:'song',title:'HTTP fixture',artists:['Fixture'],album:'Fixture album',durationSeconds:16}],nextCursor:null};
    });
)JS").replace ("AUDIO_URL", audio.resource().url.toString (true));
        expect (script.replaceWithText (code));
        const auto configFile = root.getChildFile ("sources.xml");
        MusicSourceStore store (configFile);
        MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* output = backend.get();
        OfflineSourcePlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile ("cache"), store, runtime);
        auto& api = player.musicSources();
        const auto completed = [&]
        {
            expect (await ([&] { return ! api.view().busy; }));
            expect (api.view().error.isEmpty(), api.view().error);
            return ! api.view().busy && api.view().error.isEmpty();
        };
        api.inspect (script);
        if (! completed() || ! api.view().inspected) return;
        expect (! api.view().inspected->allowInsecureHttp);
        expect (api.acceptInspected().wasOk());
        if (api.view().configuration.importedSources.empty()) return;
        const auto id = api.view().configuration.importedSources.front().id;
        const auto permission = [&] { return api.view().configuration.importedSources.front().allowInsecureHttp; };
        expect (! permission());
        expect (api.setEnabled (id, true).wasOk());
        expect (api.setAllowInsecureHttp (id, true).wasOk());
        MusicSourceConfiguration disk;
        expect (store.load (disk).wasOk());
        expect (disk.importedSources.front().allowInsecureHttp);
        expect (script.replaceWithText (code.replace ("version:'1'", "version:'2'")));
        api.inspect (script);
        if (! completed()) return;
        expect (api.acceptInspected (id).wasOk());
        expect (permission());
        expectEquals (api.view().configuration.importedSources.front().version, juce::String ("2"));
        api.rollback (id);
        if (! completed()) return;
        expect (permission());
        expectEquals (api.view().configuration.importedSources.front().version, juce::String ("1"));

        beginTest ("Revoking permission cancels a script request captured under the previous policy");
        juce::WaitableEvent entered, release;
        LoopbackHttp pending ([&] (juce::StreamingSocket& socket)
        {
            entered.signal(); release.wait (3000);
            LoopbackHttp::reply ("200 OK", "ready") (socket);
        });
        api.search (id, "fixture", pending.address());
        expect (entered.wait (3000));
        expect (api.setAllowInsecureHttp (id, false).wasOk());
        expect (! api.view().busy && ! permission());
        release.signal();
        api.search (id, "fixture", "song");
        if (! completed()) return;
        expect (api.view().page && api.view().page->input == "song");

        beginTest ("Policy changes refresh active audio and preserve paused position and playing intent");
        expect (api.setAudioCachePolicy (true, 0).wasOk());
        expect (api.useTracks ({0}, CatalogTrackAction::play).wasOk());
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        juce::AudioBuffer<float> pcm (2, 256);
        expect (await ([&] { output->render (pcm); return pcm.getMagnitude (0, 0, pcm.getNumSamples()) > 0.001f; }));
        expect (player.setPlaying (false));
        expect (player.seekToSeconds (3));
        expect (await ([&] { return ! player.getViewState().loading; }));
        const auto requests = audio.requests.load();
        expect (api.setAllowInsecureHttp (id, true).wasOk());
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        expect (! player.isPlaying());
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 3.0, 0.001);
        expect (audio.requests.load() > requests);
        expect (player.setPlaying (true));
        expect (api.setAllowInsecureHttp (id, false).wasOk());
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.isPlaying());
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        player.clearPlaylist();

        beginTest ("A failed configuration write preserves effective permission and reports the error");
        const auto saved = configFile.loadFileAsString();
        expect (configFile.replaceWithText ("invalid configuration"));
        expect (api.setAllowInsecureHttp (id, true).failed());
        expect (! permission());
        expect (api.view().error.isNotEmpty());
        expect (configFile.replaceWithText (saved));
        expect (api.setAllowInsecureHttp ("missing", true).failed());
        expect (! permission());
        expect (store.load (disk).wasOk());
        expect (! disk.importedSources.front().allowInsecureHttp);
    }
};
static SourceHttpSettingsTests sourceHttpSettingsTests;

class PlaybackFallbackTests final : public juce::UnitTest
{
public:
    PlaybackFallbackTests() : UnitTest ("Playback source fallback", "sources") {}
    void runTest() override
    {
        beginTest ("A web page from the preferred source retries the same recording through an enabled LX source");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup { [&] { root.deleteRecursively(); } };
        WavServer backup, excluded, streamed (48000);
        LoopbackHttp page (LoopbackHttp::reply ("200 OK", "<!DOCTYPE html><html>Not found</html>",
                                                "Content-Type: application/octet-stream\r\n"));
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
        MusicSourceConfiguration config;
        config.cacheCurrentTrack = false;
        config.preloadTracks = 0;
        const auto install = [&] (const juce::String& id, const juce::String& body, bool enabled = true)
        {
            const auto script = root.getChildFile (id + ".js");
            expect (script.replaceWithText (body));
            const std::atomic_bool cancel {};
            auto entry = std::async (std::launch::async, [&] { return runtime.inspect (script, cancel); }).get();
            expect (entry.status.wasOk(), entry.status.getErrorMessage());
            entry.value.id = id;
            entry.value.enabled = enabled;
            config.importedSources.push_back (std::move (entry.value));
        };
        const auto lx = juce::String (R"JS(/**
 * @name Alternative
 */
lx.on(lx.EVENT_NAMES.request, async ({info}) => {
    if (info.musicInfo.songmid !== 'song' || info.type !== '320k') throw Error('Wrong track or quality')
    return 'AUDIO'
})
lx.send(lx.EVENT_NAMES.inited, {sources:{fixture:{type:'music',name:'Audio',actions:['musicUrl'],qualitys:['320k']}}})
)JS");
        const auto other = lx.replace ("AUDIO", excluded.resource().url.toString (true));
        install ("disabled", other, false);
        install ("different", other.replace ("fixture:", "different:"));
        install ("backup", lx.replace ("AUDIO", backup.resource().url.toString (true)));
        install ("unusable", lx.replace ("return 'AUDIO'", "return {url:'AUDIO',ekey:'fixture-only'}")
                               .replace ("AUDIO", excluded.resource().url.toString (true)));
        install ("stream", lx.replace ("return 'AUDIO'", R"JS(
            return new Promise((ok, fail) => moonwake.request('STREAM', {},
                (error, response) => error ? fail(error) : ok(response.body)))
        )JS").replace ("STREAM", streamed.resource().url.toString (true)));
        install ("document", lx.replace ("return 'AUDIO'", "return moonwake.utils.buffer.from('<html>unavailable</html>')"));
        install ("interrupted", lx.replace ("return 'AUDIO'", R"JS(
            return (async function*(){ yield new ArrayBuffer(32); throw Error('Source stopped') })()
        )JS"));
        install ("preferred", juce::String (R"JS(
moonwake.register({name:'Preferred', providers:[{id:'fixture',name:'Music',actions:['resolve','details'],qualities:['lossless']}]},
    async ({action,params}) => {
        if (action === 'details') return {items:params.ids.map(id => ({id,title:id,artists:['Artist'],album:'',durationSeconds:16,publicMusicInfo:{songmid:id}}))}
        if (params.id !== 'song' || params.quality !== 'lossless') throw Error('Unexpected selection')
        return {url:'PAGE'}
    })
)JS").replace ("PAGE", page.address()));
        config.preferences["fixture"] = { "preferred", "preferred", "lossless" };
        if (const auto saved = store.save (config); saved.failed()) { expect (false, saved.getErrorMessage()); return; }
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* output = backend.get();
        OfflineSourcePlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile ("audio"), store, runtime);
        TrackMetadataResult song;
        song.ok = true;
        song.track.title = "Recording";
        song.track.source.kind = TrackSource::Kind::catalog;
        song.track.source.provider = "fixture";
        song.track.source.itemId = "song";
        player.importPreparedTracks ({ song }, "all");
        expect (player.playLibraryTracks ({ song.track.id }));
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (page.waitForRequest().isNotEmpty());
        expect (player.isPlaying() && player.getViewState().remotePlaybackError.isEmpty(), player.getLastStatusMessage());
        expect (backup.requests > 0 && excluded.requests == 0);
        juce::AudioBuffer<float> pcm (2, 256);
        output->render (pcm);
        expect (pcm.getMagnitude (0, 256) > 0.001f);
        expect (player.getPlaylist().size() == 1 && player.getPlaylist().getSelectedTrack()->libraryId == song.track.id);
        const auto& choice = player.musicSources().view().configuration.preferences.at ("fixture");
        expect (choice.playback == "preferred" && choice.quality == "lossless");

        beginTest ("An unusable LX result falls back before the player contacts the rejected address");
        player.clearPlaylist();
        expect (player.musicSources().selectSources ("fixture", { "preferred", "unusable", "320k" }).wasOk());
        const auto before = backup.requests.load();
        expect (player.playLibraryTracks ({ song.track.id }));
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.isPlaying() && player.getViewState().remotePlaybackError.isEmpty(), player.getLastStatusMessage());
        output->render (pcm);
        expect (pcm.getMagnitude (0, 256) > 0.001f && backup.requests > before && excluded.requests == 0);
        expect (player.musicSources().view().configuration.preferences.at ("fixture").playback == "unusable");

        beginTest ("An LX byte result reaches the player without a second retrieval");
        player.clearPlaylist();
        expect (player.musicSources().selectSources ("fixture", { "preferred", "stream", "320k" }).wasOk());
        const auto previous = backup.requests.load();
        expect (player.playLibraryTracks ({ song.track.id }));
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.isPlaying(), player.getLastStatusMessage());
        pcm.clear();
        output->render (pcm);
        expect (pcm.getMagnitude (0, 256) > 0.001f && streamed.requests == 1 && backup.requests == previous);

        beginTest ("A document or a producer failure before playback falls back to a URL for the same song");
        for (const auto* failed : { "document", "interrupted" })
        {
            player.clearPlaylist();
            expect (player.musicSources().selectSources ("fixture", { "preferred", failed, "320k" }).wasOk());
            const auto count = backup.requests.load();
            expect (player.playLibraryTracks ({ song.track.id }));
            expect (await ([&] { return ! player.getViewState().loading; }));
            expect (player.isPlaying() && player.getViewState().remotePlaybackError.isEmpty(), player.getLastStatusMessage());
            expect (backup.requests > count && streamed.requests == 1 && excluded.requests == 0);
        }

        beginTest ("Preload, PCM playback and system playback share one script stream and its original bytes");
        config.preferences["fixture"] = { "preferred", "stream", "320k" };
        RemotePlaybackService playback (root.getChildFile ("preload"), store);
        playback.setResolver ([runtime, config] (const TrackSource& track, const std::atomic_bool& cancel, ResolvedMusicResource& out)
        {
            return OnlineMusicCatalog (runtime).resolve (config, track, juce::JSON::parse (R"({"songmid":"song"})"), cancel, out);
        });
        const auto& track = song.track.source;
        playback.setPreloadTargets ({ track });
        expect (await ([&] { return playback.preloadStatus().completed == 1; }), playback.preloadStatus().error);
        auto prepared = playback.reference (track) (juce::AudioChannelSet::stereo());
        expect (await ([&] { return prepared->read (pcm, 1024, 256) == PreparedRead::ready; }), prepared->error());
        auto lease = playback.systemReference (track)();
        expect (await ([&] { return lease->poll().ready || lease->poll().error.isNotEmpty(); }));
        auto media = lease->poll().media.stream;
        std::array<char, 128> bytes {};
        expect (media && media->fileExtension() == "wav" && media->readAt (0, bytes.data(), 128) == 128
                && std::memcmp (bytes.data(), streamed.wav.getData(), bytes.size()) == 0, lease->poll().error);
        expectEquals (streamed.requests.load(), 2);

        beginTest ("Only the final failure reaches the player and each cause is attributed to the configured extension");
        LoopbackHttp gone (LoopbackHttp::reply ("404 Not Found", "missing"));
        config.importedSources.clear();
        install ("second", lx.replace ("Alternative", "Second source").replace ("return 'AUDIO'", "throw Error('No matching take')"));
        install ("first", juce::String (R"JS(
            moonwake.register({name:'First source',providers:[{id:'fixture',name:'Music',actions:['resolve','details']}]},
                async ({action,params}) => action === 'details'
                    ? {items:params.ids.map(id => ({id,title:id,artists:['Artist'],album:'',durationSeconds:16,publicMusicInfo:{songmid:id}}))}
                    : 'MISSING')
        )JS").replace ("MISSING", gone.address()));
        config.preferences["fixture"] = { "first", "first", "" };
        MusicSourceStore allFailed (root.getChildFile ("all-failed.xml"));
        expect (allFailed.save (config).wasOk());
        OfflineSourcePlayer unavailable (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"),
                                         root.getChildFile ("missing"), allFailed, runtime);
        unavailable.importPreparedTracks ({ song }, "all");
        expect (unavailable.playLibraryTracks ({ song.track.id }));
        bool premature = false;
        expect (await ([&] {
            const auto state = unavailable.getViewState();
            premature |= state.loading && state.remotePlaybackError.isNotEmpty();
            return ! state.loading;
        }));
        const auto errors = juce::StringArray::fromLines (unavailable.getViewState().remotePlaybackError);
        expect (! premature && ! unavailable.isPlaying() && gone.waitForRequest().isNotEmpty());
        expect (errors.size() == 2 && errors[0].contains ("First source") && errors[0].contains ("404")
                && errors[1].contains ("Second source") && errors[1].contains ("No matching take"), errors.joinIntoString (" | "));
    }
} playbackFallbackTests;

class CatalogueRequestTests final : public juce::UnitTest
{
public:
    CatalogueRequestTests() : UnitTest ("Catalogue request scheduling", "sources") {}
    void runTest() override
    {
        beginTest ("Matching reads share a helper, cancelled callers leave independently and metadata copies are isolated");
        WavServer server (16);
        LoopbackHttp limit (LoopbackHttp::reply ("429 Too Many Requests", "slow down", "Retry-After: 1\r\n"));
        LoopbackHttp optionalLimit (LoopbackHttp::reply ("503 Service Unavailable", "", "Retry-After: 30\r\n"));
        auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto script = root.getChildFile ("catalog.js");
        const auto code = juce::String (R"JS(
moonwake.register({name:'Catalogue',providers:['p','other'].map(id=>({id,name:id,actions:['search','playlist','collections','artist','album','details','resolve']}))},
async ({action,params})=>{
  const request = url => new Promise((resolve,reject)=>moonwake.request(url,{},(error,response)=>{
    if (error || response.statusCode!==200) reject(error || new Error('Unavailable'));
    else resolve(response.headers);
  }));
  if (params.query==='slow') await request('LIMIT_URL');
  if (params.query==='business') throw Object.assign(new Error('Service busy'),{retryAfterSeconds:1});
  if (action==='resolve') return {url:'https://audio.example/' + params.id};
  if (params.query==='partial' || params.query==='partial-service') {
    if (params.query==='partial') await request('OPTIONAL_URL').catch(()=>{});
    else moonwake.reportRateLimit();
    await request('COUNT_URL').catch(()=>{});
    return {items:[{id:'kept',title:'Available',artists:[],album:'',durationSeconds:3}],nextCursor:null};
  }
  const headers = await request('COUNT_URL');
  const changed = Object.entries(headers).some(([key,value])=>key.toLowerCase()==='etag' && value.includes('v2'));
  if (changed && action==='collections') throw Error('Directory unavailable');
  if (params.query==='invalid') return {items:[{}],nextCursor:null};
  const track=id=>({id,title:id,artists:['Artist'],album:'Album',durationSeconds:18,publicMusicInfo:{edition:1}});
  if (action==='collections') return {items:[{id:'list',name:'List',kind:'playlist'}],nextCursor:null};
  if (action==='details') return {items:params.ids.map(track)};
  if (params.input==='recover') {
    if (params.cursor && !changed) throw Object.assign(new Error('Slow down'),{retryAfterSeconds:1});
    return {id:'recover',name:'Concert',items:[track(params.cursor?'ending':'start')],nextCursor:params.cursor?null:'next'};
  }
  const id=params.input || params.id || 'track';
  return {id,name:'Artist',items:[track(id)],nextCursor:null};
});
)JS").replace ("COUNT_URL", server.resource().url.toString (true)).replace ("LIMIT_URL", limit.address())
     .replace ("OPTIONAL_URL", optionalLimit.address());
        expect (script.replaceWithText (code));
        MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
        OnlineMusicCatalog catalogue (runtime);
        std::atomic_bool active { false }, cancelled { false };
        const auto inspect = std::async (std::launch::async, [&] { return runtime.inspect (script, active); }).get();
        expect (inspect.status.wasOk(), inspect.status.getErrorMessage());
        if (inspect.status.failed()) return;
        auto source = inspect.value;
        source.id = "fixture";
        source.enabled = true;
        source.scriptFile = script;
        const auto query = [&] (const juce::String& input, const juce::String& provider = "p", int group = 1)
        {
            return std::async (std::launch::async, [&, input, provider, group, reader = catalogue]
            {
                CatalogPage result;
                auto status = reader.page (source, provider, "search", input, {}, active, result, group);
                return std::pair { status, result };
            });
        };
        server.hold = true;
        auto first = query ("shared");
        expect (server.arrived.wait (3000));
        auto second = query ("shared");
        auto leaving = std::async (std::launch::async, [&]
        {
            CatalogPage page;
            return catalogue.page (source, "p", "search", "shared", {}, cancelled, page);
        });
        cancelled = true;
        const bool released = leaving.wait_for (std::chrono::seconds (1)) == std::future_status::ready;
        server.hold = false;
        expect (released && leaving.get().failed());
        auto a = first.get(), b = second.get();
        expect (a.first.wasOk() && b.first.wasOk() && a.second.items.size() == 1 && b.second.items.size() == 1);
        if (a.second.items.empty() || b.second.items.empty()) return;
        a.second.items[0].publicMusicInfo.getDynamicObject()->setProperty ("edition", 2);
        auto cached = query ("shared").get();
        expect (cached.first.wasOk() && cached.second.items.size() == 1
                && static_cast<int> (cached.second.items[0].publicMusicInfo["edition"]) == 1);
        expectEquals (server.requests.load(), 1);

        beginTest ("Provider, search type and source identity partition cached reads and refresh only affects its scope");
        expect (query ("shared", "other").get().first.wasOk());
        expect (query ("shared", "p", 2).get().first.wasOk());
        catalogue.invalidate ("fixture", "p");
        expect (query ("shared").get().first.wasOk() && query ("shared", "other").get().first.wasOk());
        source.id = "other-copy";
        expect (query ("shared").get().first.wasOk());
        source.id = "fixture";
        expectEquals (server.requests.load(), 5);

        beginTest ("HTTP Retry-After delays uncached work while other providers and cached pages remain available");
        expect (query ("slow").get().first.failed());
        expect (query ("shared").get().first.wasOk());
        expect (query ("new").get().first.failed());
        expect (query ("new", "other").get().first.wasOk());
        expectEquals (server.requests.load(), 6);
        juce::Thread::sleep (1050);
        expect (query ("new").get().first.wasOk());
        expectEquals (server.requests.load(), 7);

        beginTest ("Malformed replies are not retained and a provider pause survives explicit refresh");
        expect (query ("invalid").get().first.failed());
        expect (query ("invalid").get().first.failed());
        expectEquals (server.requests.load(), 9);
        expect (query ("business").get().first.failed());
        catalogue.invalidate ("fixture");
        expect (query ("new").get().first.failed());
        expectEquals (server.requests.load(), 9);

        beginTest ("Double activation, revisiting a playlist and explicit catalogue refresh have distinct request counts");
        OfflineSourcePlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("art"),
            root.getChildFile ("audio"), MusicSourceStore (root.getChildFile ("sources.xml")), runtime);
        auto& api = player.musicSources();
        auto done = [&]
        {
            const bool ready = await ([&] { return ! api.view().busy; });
            expect (ready && api.view().error.isEmpty(), api.view().error);
            return ready && api.view().error.isEmpty();
        };
        api.inspect (script);
        if (! done() || ! api.view().inspected) return;
        expect (api.acceptInspected().wasOk());
        if (api.view().configuration.importedSources.empty()) return;
        const auto id = api.view().configuration.importedSources.front().id;
        expect (api.setEnabled (id, true).wasOk());
        server.hold = true;
        api.playlist (id, "p", "list");
        expect (await ([&] { return server.requests.load() == 10; }));
        api.playlist (id, "p", "list");
        server.hold = false;
        if (! done()) return;
        api.artist (id, "p", "solo");
        if (! done()) return;
        api.playlist (id, "p", "list");
        if (! done()) return;
        expectEquals (server.requests.load(), 11);
        api.refreshCollections (id, "p");
        if (! done()) return;
        api.playlist (id, "p", "list");
        if (! done()) return;
        expectEquals (server.requests.load(), 13);

        beginTest ("An interrupted continuation resumes on the failed page and a failed refresh retains its directory");
        const auto directory = api.view().collections;
        api.playlist (id, "p", "recover");
        if (! done()) return;
        const auto prefix = api.view().page;
        const auto append = [&] (bool retry)
        {
            api.appendPage (retry);
            expect (await ([&] { return ! api.view().appending; }));
        };
        append (false);
        expect (api.view().page == prefix && api.view().appendError.isNotEmpty());
        const auto reads = server.requests.load();
        append (false);
        append (true);
        expect (api.view().page == prefix && server.requests == reads);
        server.changed = true;
        juce::Thread::sleep (1050);
        append (true);
        const auto resumed = api.view().page;
        expect (api.view().appendError.isEmpty() && api.view().error.isEmpty() && resumed
                && resumed->items.size() == 2 && resumed->items.front().track.source.itemId == "start"
                && resumed->items.back().track.source.itemId == "ending" && resumed->nextCursor.isEmpty());
        expectEquals (server.requests.load(), reads + 1);
        api.refreshCollections (id, "p");
        expect (await ([&] { return ! api.view().busy; }));
        expect (api.view().error.isNotEmpty() && directory && api.view().collections == directory && api.view().page == resumed);

        beginTest ("A partial catalogue page remains readable while optional requests pause the provider");
        const auto before = server.requests.load();
        for (const auto& provider : { juce::String ("p"), juce::String ("other") })
        {
            const auto term = provider == "p" ? "partial" : "partial-service";
            auto page = query (term, provider).get();
            expect (page.first.wasOk() && page.second.items.size() == 1);
            expect (query (term, provider).get().first.wasOk());
            expect (query ("uncached", provider).get().first.failed());
            expectEquals (server.requests.load(), before);
        }

        beginTest ("A native resolver can open a saved ID while fresh catalogue details are paused");
        MusicSourceConfiguration config;
        config.importedSources.push_back (source);
        TrackSource saved;
        saved.kind = TrackSource::Kind::catalog;
        saved.provider = "p";
        saved.itemId = "007";
        const auto resolveSaved = [&]
        {
            return std::async (std::launch::async, [&]
            {
                ResolvedMusicResource resource;
                return catalogue.resolve (config, saved, {}, active, resource).wasOk()
                    && resource.url.toString (true) == "https://audio.example/007";
            }).get();
        };
        expect (resolveSaved());
        active = true;
        expect (! resolveSaved());
        expectEquals (server.requests.load(), before);
    }
};
static CatalogueRequestTests catalogueRequestTests;

class SourceOperationsTests final : public juce::UnitTest
{
public:
    SourceOperationsTests() : UnitTest ("OnlineMusicCatalog source operations") {}
    void runTest() override
    {
        beginTest ("Inspect and enable a managed script, page forward/back and suppress superseded searches");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard remove ([&] { root.deleteRecursively(); });
        WavServer audio;
        audio.davListings = true;
        const auto base = "http://127.0.0.1:" + juce::String (audio.listener.getBoundPort());
        juce::MemoryOutputStream png;
        juce::Image cover (juce::Image::RGB, 4, 4, true);
        cover.setPixelAt (0, 0, juce::Colours::red);
        juce::PNGImageFormat().writeImageToStream (cover, png);
        const auto sendImage = [&] (juce::StreamingSocket& socket)
        {
            const auto header = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + juce::String (static_cast<int> (png.getDataSize())) + "\r\n\r\n";
            socket.write (header.toRawUTF8(), static_cast<int> (header.getNumBytesAsUTF8()));
            socket.write (png.getData(), static_cast<int> (png.getDataSize()));
        };
        LoopbackHttp image (sendImage);
        juce::WaitableEvent lyricStarted, releaseLyric;
        LoopbackHttp lyricGate ([&] (juce::StreamingSocket& socket)
        {
            lyricStarted.signal(); releaseLyric.wait (3000);
            LoopbackHttp::reply ("200 OK", "ready") (socket);
        });
        const auto fixtures = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/sources");
        auto script = root.getChildFile ("source.js");
        auto code = fixtures.getChildFile ("managed-catalogue.js").loadFileAsString()
            .replace ("AUDIO_URL", base + "/music.wav").replace ("ART_URL", image.address()).replace ("LYRIC_URL", lyricGate.address())
            .replace ("title: 'Field ' + id", "title: (params.query === 'renamed' ? 'Revised ' : 'Field ') + id")
            .replace ("if (params.query === 'pending')", R"JS(
    if (params.query === 'page-history') {
        const page = Number(params.cursor || '1')
        return {items:[track(String(page))], nextCursor:page === 203 ? '100' : String(page + 1)}
    }
    if (params.query === 'pending'))JS");
        expect (script.replaceWithText (code));
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceConfiguration savedConnections;
        savedConnections.webDavConnections.push_back ({"bound", "Bound", "https://original.invalid", {}, "user", "test-reference"});
        savedConnections.webDavConnections.push_back ({"edit-auth", "Bound account", base, "album", "user", "test-other"});
        expect (store.save (savedConnections).wasOk());
        MusicSourceRuntime runtime (juce::File (MOONWAKE_RUNNER_PATH));
        auto device = std::make_unique<LibraryAudioBackend>();
        auto* output = device.get();
        auto credentials = std::make_shared<UnavailableCredentialCleanup>();
        OfflineSourcePlayer player (std::move (device), {}, root.getChildFile ("covers"), root.getChildFile ("cache"), store, runtime, credentials);
        const int initialSetupChanges = output->setupChanges;
        auto& api = player.musicSources();
        const auto completed = [&]
        {
            const auto finished = await ([&] { return ! api.view().busy; });
            expect (finished);
            expect (api.view().error.isEmpty(), api.view().error);
            return finished && api.view().error.isEmpty();
        };
        auto install = [&] (juce::File from)
        {
            api.inspect (from);
            if (! completed() || ! api.view().inspected || ! api.acceptInspected().wasOk()) return juce::String {};
            auto source = api.view().configuration.importedSources.back();
            expect (! source.enabled && source.scriptFile != from && source.scriptFile.existsAsFile());
            struct stat permissions {};
            expect (::stat (source.scriptFile.getFullPathName().toRawUTF8(), &permissions) == 0 && (permissions.st_mode & 0777) == 0600);
            expect (::stat (source.scriptFile.getParentDirectory().getFullPathName().toRawUTF8(), &permissions) == 0 && (permissions.st_mode & 0777) == 0700);
            expect (api.setEnabled (source.id, true).wasOk());
            return source.id;
        };
        auto native = install (script);
        if (native.isEmpty()) { expect (false, "Import failed"); return; }
        api.search (native, "performances", "pending");
        api.search (native, "performances", "field");
        if (! completed() || ! api.view().page || api.view().page->items.empty()) { expect (false, "Missing search result"); return; }
        expectEquals (api.view().page->items.front().track.source.itemId, juce::String ("01"));
        api.nextPage(); completed();
        expect (api.view().canGoBack);
        expectEquals (api.view().page->items.front().track.source.itemId, juce::String ("02"));
        api.previousPage(); completed();
        expect (! api.view().canGoBack);
        beginTest ("A continuous result hands off to page navigation after 200 pages and keeps its cursor history");
        api.search (native, "performances", "page-history");
        if (! completed()) return;
        for (int page = 2; page <= 200; ++page)
        {
            api.appendPage();
            if (! await ([&] { return ! api.view().appending; }) || api.view().appendError.isNotEmpty()
                || ! api.view().page || static_cast<int> (api.view().page->items.size()) != page)
            { expect (false, api.view().appendError); return; }
        }
        expect (api.view().appendLimitReached);
        api.appendPage (true);
        expect (! api.view().appending);
        api.nextPage();
        if (! completed()) return;
        expect (! api.view().appendLimitReached && api.view().pageNumber == 201);
        api.nextPage();
        if (! completed()) return;
        const auto currentItem = [&]
        {
            const auto& page = api.view().page;
            return page && page->items.size() == 1 ? page->items.front().track.source.itemId : juce::String {};
        };
        expectEquals (currentItem(), juce::String ("202"));
        api.previousPage();
        if (! completed()) return;
        expectEquals (currentItem(), juce::String ("201"));
        api.nextPage();
        if (! completed()) return;
        expectEquals (currentItem(), juce::String ("202"));
        const auto lastGoodPage = api.view().page;
        api.nextPage();
        expect (await ([&] { return ! api.view().busy; }));
        expect (api.view().page == lastGoodPage);
        expectEquals (api.view().error, juce::String ("Catalogue returned a repeated page cursor."));
        beginTest ("Rejected details supersede an in-flight search and keep its validation error");
        {
            juce::WaitableEvent entered, release;
            LoopbackHttp delayed ([&] (juce::StreamingSocket& socket)
            {
                entered.signal(); release.wait (3000); LoopbackHttp::reply ("200 OK", "ready") (socket);
            });
            api.search (native, "performances", delayed.address());
            expect (entered.wait (3000));
            api.details ("missing-source", "performances", {"01"});
            auto rejected = api.view().error;
            expect (! api.view().busy && rejected.isNotEmpty());
            release.signal();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (350);
            expect (api.view().page == lastGoodPage && api.view().error == rejected);
        }
        beginTest ("Imported duplicate playlist entries refresh from the persisted stable playlist ID");
        api.playlist (native, "performances", "share/field"); completed();
        api.importPlaylist(); completed();
        if (player.getLibrary().getPlaylists().empty()) { expect (false, "Missing imported playlist"); return; }
        const auto original = player.getLibrary().getPlaylists().front();
        expectEquals (static_cast<int> (original.entries.size()), 3);
        if (original.entries.size() != 3) return;
        expect (original.entries[0].id != original.entries[1].id && original.entries[0].trackId == original.entries[1].trackId);
        expect (original.entries[1].trackId != original.entries[2].trackId && original.catalogPlaylistId == "field");
        api.refreshPlaylist (original.id); completed();
        expect (player.getLibrary().getPlaylist (original.id)->entries == original.entries);
        const auto track = *player.getLibrary().getTrack (original.entries[0].trackId);
        beginTest ("Playlist-only native sources receive the typed public metadata of later pages on play");
        api.playlist (native, "recordings", "share/field"); completed();
        api.importPlaylist(); completed();
        const auto& later = player.getLibrary().getPlaylists().back().entries.back().trackId;
        expect (player.playLibraryTracks ({later}));
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        beginTest ("A playback-only provider finds LRCLIB lyrics and can switch independently to a lyrics extension");
        {
            auto recording = *player.getPlaylist().getSelectedTrack();
            recording.durationSeconds = 0;
            recording.album.clear();
            const auto decodedDuration = player.getLengthInSeconds();
            expect (decodedDuration > 0);
            expectWithinAbsoluteError (api.lyricsDuration (recording), decodedDuration, 0.001);
            auto nextSong = recording;
            nextSong.id = juce::Uuid().toString();
            expectWithinAbsoluteError (api.lyricsDuration (nextSong), 0.0, 0.001);
            std::atomic<int> requests { 0 };
            LyricsService fallback (root.getChildFile ("recording-lyrics"), [&] (const juce::URL& url, const auto&)
            {
                ++requests;
                if (url.getParameterNames().contains ("album_name") || ! url.getParameterNames().contains ("duration"))
                    return LyricsService::HttpResponse {400, {}, {}};
                juce::var record (new juce::DynamicObject);
                auto* fields = record.getDynamicObject();
                fields->setProperty ("trackName", recording.title);
                fields->setProperty ("artistName", recording.artist);
                fields->setProperty ("albumName", "Takes");
                fields->setProperty ("duration", decodedDuration);
                fields->setProperty ("syncedLyrics", "[00:00]Catalogue fallback");
                return LyricsService::HttpResponse { 200, juce::JSON::toString (record), {} };
            });
            const auto checkLyrics = [&] (const juce::String& expected)
            {
                std::optional<LyricsLoadResult> result;
                api.loadLyrics (fallback, recording, [&] (auto value) { result = std::move (value); });
                expect (await ([&] { return result.has_value(); }));
                if (result) expectEquals (result->document.plainText, expected);
                else fallback.cancel();
            };
            checkLyrics ("Catalogue fallback");
            const auto file = root.getChildFile ("recording-lyrics.js");
            expect (file.replaceWithText (R"JS(
moonwake.register({name:'Recording texts',providers:[{id:'recordings',name:'Recordings',actions:['lyrics']}]},
    async ({params}) => ({lyric:'[00:00]Extension ' + params.id}))
)JS"));
            const auto lyricId = install (file);
            expect (lyricId.isNotEmpty());
            expect (api.selectSources ("recordings", {{}, {}, {}, lyricId}).wasOk());
            checkLyrics ("Extension " + recording.source.itemId);
            expect (api.selectSources ("recordings", {{}, {}, {}, MusicSourcePreference::lrclib}).wasOk());
            checkLyrics ("Catalogue fallback");
            expectEquals (requests.load(), 1);
            expect (api.removeSource (lyricId).wasOk());
        }
        player.clearPlaylist();
        beginTest ("Source lyrics and cover use caches while a manual lyrics import wins on refresh");
        LyricsService lyrics (root.getChildFile ("lyrics"));
        std::optional<LyricsLoadResult> loaded;
        const auto done = [&] (LyricsLoadResult result) { loaded = std::move (result); };
        expect (lyrics.setOnlineLookupEnabled (false).wasOk());
        api.loadLyrics (lyrics, track, done);
        expect (await ([&] { return loaded.has_value(); }));
        expect (loaded && loaded->state == LyricsLoadResult::State::notFound);
        expect (lyrics.setOnlineLookupEnabled (true).wasOk());
        loaded.reset();
        api.loadLyrics (lyrics, track, done);
        expect (await ([&] { return loaded.has_value(); }));
        expect (loaded && loaded->document.lines.size() == 1 && loaded->document.lines.front().text == "Source lyric");
        if (loaded && ! loaded->document.lines.empty())
        {
            expectEquals (loaded->document.lines.front().translation, juce::String::fromUTF8 ("来源歌词"));
            expectEquals (loaded->document.lines.front().romanization, juce::String ("yuan lai ge ci"));
        }
        beginTest ("Slow active content survives an unrelated saved WebDAV connection");
        TrackItem slow = track;
        slow.id = juce::Uuid().toString(); slow.source.itemId = "slow";
        juce::WaitableEvent artStarted, releaseArt;
        LoopbackHttp slowCover ([&] (juce::StreamingSocket& socket)
        { artStarted.signal(); releaseArt.wait (3000); sendImage (socket); });
        slow.artworkUrl = slowCover.address();
        bool artworkArrived = false;
        loaded.reset(); api.loadLyrics (lyrics, slow, done);
        api.loadArtwork (slow, [&] (auto r, auto) { artworkArrived = r.wasOk(); });
        expect (lyricStarted.wait (3000) && artStarted.wait (3000));
        juce::WaitableEvent searchStarted, releaseSearch;
        LoopbackHttp searchGate ([&] (juce::StreamingSocket& socket)
        { searchStarted.signal(); releaseSearch.wait (3000); LoopbackHttp::reply ("200 OK", "ready") (socket); });
        api.search (native, "performances", searchGate.address());
        expect (searchStarted.wait (3000));
        expect (api.saveConnection ({{}, "Independent connection", base, {}, {}, {}}).wasOk());
        expect (api.selectSources ("performances", {native, native, "original"}).wasOk());
        expect (api.view().busy);
        releaseLyric.signal(); releaseArt.signal(); releaseSearch.signal();
        completed();
        expect (api.view().page && api.view().page->input == searchGate.address());
        expect (await ([&] { return artworkArrived && loaded.has_value(); }), "Both original content requests must complete.");
        expect (api.selectSources ("performances", {}).wasOk());
        beginTest ("Remote canonical, queue and search representations share manual lyrics and artwork");
        auto manual = root.getChildFile ("manual.lrc");
        manual.replaceWithText ("[00:00.00]Hand-timed");
        loaded.reset(); lyrics.importFile (track, manual, done);
        expect (await ([&] { return loaded.has_value(); }));
        loaded.reset(); api.loadLyrics (lyrics, track, done, true);
        expect (await ([&] { return loaded.has_value(); }));
        expect (loaded && loaded->document.lines.size() == 1 && loaded->document.lines.front().text == "Hand-timed");
        expect (player.enqueueLibraryTracks ({track.id}, false));
        const auto occurrence = *player.getPlaylist().getTrack (0);
        loaded.reset(); api.loadLyrics (lyrics, occurrence, done, true);
        expect (await ([&] { return loaded.has_value(); }));
        expect (loaded && loaded->document.lines.size() == 1 && loaded->document.lines.front().text == "Hand-timed");
        beginTest ("Saved queue lyric overrides and offsets migrate to the stable remote resource");
        auto legacy = track;
        legacy.id = "legacy-library"; legacy.source.itemId = "legacy";
        TrackItem oldQueue;
        oldQueue.libraryId = legacy.id;
        auto historic = root.getChildFile ("lyrics").getChildFile (LyricsService::trackKey (oldQueue) + ".override.json");
        lyrics.importFile (oldQueue, manual, done);
        bool offsetSaved = false;
        lyrics.setTimingOffset (oldQueue, 1.25, [&] (auto status) { offsetSaved = status.wasOk(); });
        expect (await ([&] { return offsetSaved; }) && historic.existsAsFile());
        loaded.reset(); api.loadLyrics (lyrics, legacy, done);
        expect (await ([&] { return loaded.has_value(); }));
        expect (loaded && loaded->document.lines.size() == 1 && loaded->document.lines.front().text == "Hand-timed"
            && juce::approximatelyEqual (loaded->offsetSeconds, 1.25) && ! historic.existsAsFile());
        auto legacyRow = legacy; legacyRow.id = juce::Uuid().toString();
        loaded.reset(); api.loadLyrics (lyrics, legacyRow, done);
        expect (await ([&] { return loaded.has_value(); }));
        expect (loaded && loaded->document.lines.size() == 1 && loaded->document.lines.front().text == "Hand-timed");
        juce::String key;
        bool coverDone = false;
        api.loadArtwork (track, [&] (auto result, auto cached) { expect (result.wasOk(), result.getErrorMessage()); key = cached; coverDone = true; });
        expect (await ([&] { return coverDone; }));
        const auto libraryCover = player.resolveArtworkFile (key);
        expect (libraryCover.existsAsFile());
        beginTest ("Explicit cover cleanup includes the selected online recording without editing the queue");
        const auto playingId = player.getPlaylist().getSelectedTrack()->id;
        bool cleared = false;
        api.inspectArtworkCache (ArtworkStore::Action::clearCache, [&] (auto usage)
        {
            expect (usage.error.isEmpty(), usage.error);
            cleared = true;
        });
        expect (await ([&] { return cleared; }));
        expect (! libraryCover.existsAsFile() && player.getPlaylist().getSelectedTrack()->id == playingId);
        api.search (native, "performances", "field"); completed();
        TrackMetadataResult customCover;
        customCover.ok = true;
        customCover.track = track;
        customCover.artworkData = png.getMemoryBlock();
        player.importPreparedTracks ({customCover}, "all");
        const auto customCoverFile = player.resolveArtworkFile (player.getLibrary().getTrack (track.id)->artworkCacheKey);
        expect (customCoverFile.existsAsFile() && customCoverFile != libraryCover);
        LoopbackHttp rowCover (sendImage);
        auto row = api.view().page->items.front().track;
        row.artworkUrl = rowCover.address();
        loaded.reset(); api.loadLyrics (lyrics, row, done);
        expect (await ([&] { return loaded.has_value(); }));
        expect (loaded && loaded->document.lines.size() == 1 && loaded->document.lines.front().text == "Hand-timed");
        bool searchCoverArrived = false;
        api.loadArtwork (row, [&] (auto r, auto cached)
        { expect (r.wasOk() && player.resolveArtworkFile (cached) == customCoverFile); searchCoverArrived = true; });
        expect (await ([&] { return searchCoverArrived; }));
        beginTest ("Optional covers complete without an error or cache file");
        for (const auto* provider : { "recordings", "performances" })
        {
            TrackItem withoutCover;
            withoutCover.id = juce::Uuid().toString();
            withoutCover.source = track.source;
            withoutCover.source.provider = provider;
            withoutCover.source.itemId = "no-cover";
            bool finished = false;
            api.loadArtwork (withoutCover, [&] (auto result, auto cacheKey)
            {
                expect (result.wasOk(), result.getErrorMessage());
                expect (cacheKey.isEmpty());
                finished = true;
            });
            expect (await ([&] { return finished; }));
        }
        beginTest ("Only the current search preview cover is retained");
        juce::File previousPreview;
        for (const auto& id : {"uncatalogued1", "uncatalogued2"})
        {
            LoopbackHttp previewServer (sendImage);
            TrackItem preview = track;
            preview.id = juce::Uuid().toString();
            preview.source.itemId = id;
            preview.artworkUrl = previewServer.address();
            coverDone = false;
            api.loadArtwork (preview, [&] (auto result, auto cached) { expect (result.wasOk()); key = cached; coverDone = true; });
            expect (await ([&] { return coverDone; }));
            if (previousPreview != juce::File {}) expect (! previousPreview.existsAsFile());
            previousPreview = player.resolveArtworkFile (key);
            expect (previousPreview.existsAsFile() && customCoverFile.existsAsFile());
        }
        beginTest ("Native and LX resolutions deliver loopback audio through the original queue and cache");
        const auto play = [&] (const juce::String& id)
        {
            expect (player.playLibraryTracks ({ id }));
            expect (await ([&] { return ! player.getViewState().loading; }));
            expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
            juce::AudioBuffer<float> rendered (2, 256);
            expect (await ([&] { output->render (rendered); return rendered.getMagnitude (0, 0, rendered.getNumSamples()) > 0.001f; }));
        };
        play (track.id);
        beginTest ("Re-enqueuing an active catalogue track updates its title and retains decoded source metadata");
        const auto playing = player.getViewState();
        expect (playing.isPlaying && playing.selectedTrackFormat.isNotEmpty());
        expectEquals (playing.selectedTrackChannelCount, 1);
        expectWithinAbsoluteError (playing.selectedTrackSampleRate, 48000.0, 0.001);
        expectEquals (playing.selectedTrackEstimatedKbps, 768);
        api.search (native, "performances", "renamed");
        if (! completed() || ! api.view().page || api.view().page->items.empty()) return;
        expect (api.useTracks ({ 0 }, CatalogTrackAction::enqueue).wasOk());
        const auto* canonical = player.getLibrary().getTrack (track.id);
        expect (canonical && canonical->inspectedPresentation);
        if (canonical)
        {
            expectEquals (canonical->title, juce::String ("Revised 01"));
            expectEquals (canonical->formatName, playing.selectedTrackFormat);
            expectEquals (canonical->channelCount, 1);
            expectWithinAbsoluteError (canonical->sampleRate, 48000.0, 0.001);
        }
        const auto queue = player.getPlaybackQueue();
        expectEquals (static_cast<int> (queue.size()), 2);
        for (const auto& entry : queue)
        {
            expectEquals (entry.track.libraryId, track.id);
            expectEquals (entry.track.title, juce::String ("Revised 01"));
            expect (entry.track.inspectedPresentation);
            expectEquals (entry.track.formatName, playing.selectedTrackFormat);
            expectEquals (entry.track.channelCount, 1);
            expectWithinAbsoluteError (entry.track.sampleRate, 48000.0, 0.001);
        }
        const auto shown = player.getViewState();
        expect (shown.isPlaying && shown.selectedTrackId == playing.selectedTrackId);
        expectEquals (shown.selectedTrackTitle, juce::String ("Revised 01"));
        expectEquals (shown.selectedTrackFormat, playing.selectedTrackFormat);
        expectEquals (shown.selectedTrackChannelCount, 1);
        expectWithinAbsoluteError (shown.selectedTrackSampleRate, 48000.0, 0.001);
        api.inspectAudioCache (true); completed();
        expect (api.view().cacheUsage && api.view().cacheUsage->used > 0);
        WavServer alternateAudio (WavServer::frames, 32000);
        const auto alternateUrl = alternateAudio.resource().url.toString (true);
        auto lxFile = root.getChildFile ("lx.js");
        expect (lxFile.replaceWithText (juce::String (R"JS(/** @name Paired recording */
lx.on(lx.EVENT_NAMES.request, async ({source, action, info}) => {
    if (source !== 'performances' || action !== 'musicUrl' || info.musicInfo.songmid !== '01'
        || info.musicInfo.songid !== 11 || !['160k','320k'].includes(info.type)) throw Error('Wrong metadata')
    lx.send(lx.EVENT_NAMES.updateAlert, {log:'Playback revision available', updateUrl:'https://example.test/releases'})
    return info.type === '160k' ? 'LOW_URL' : 'AUDIO_URL'
})
lx.send(lx.EVENT_NAMES.inited, {sources:{performances:{type:'music',name:'Recording',actions:['musicUrl'],qualitys:['160k','320k']}}})
)JS").replace ("AUDIO_URL", alternateUrl).replace ("LOW_URL", audio.resource().url.toString (true))));
        auto lx = install (lxFile);
        if (lx.isEmpty()) { expect (false, "Could not install LX fixture"); return; }
        expect (OnlineMusicCatalog::selected (api.view().configuration, "performances", true) == nullptr);
        expect (! OnlineMusicCatalog::supports (api.view().configuration.importedSources.back(), "performances", "search"));
        beginTest ("Changing the playback source and quality clears observations until the new representation is decoded");
        expect (api.selectSources ("performances", {native, lx, "320k"}).wasOk());
        expect (api.useTracks ({ 0 }, CatalogTrackAction::library).wasOk());
        const auto* invalidated = player.getLibrary().getTrack (track.id);
        expect (invalidated && ! invalidated->inspectedPresentation && invalidated->formatName.isEmpty()
            && invalidated->sampleRate <= 0.0 && invalidated->channelCount == 0);
        expect (await ([&] { return ! player.getViewState().loading; }));
        const auto* verified = player.getLibrary().getTrack (track.id);
        expect (verified && verified->inspectedPresentation && verified->formatName.isNotEmpty());
        if (verified) expectWithinAbsoluteError (verified->sampleRate, 32000.0, 0.001);
        const auto replaced = player.getViewState();
        expect (replaced.isPlaying && replaced.remotePlaybackError.isEmpty(), replaced.remotePlaybackError);
        expectWithinAbsoluteError (replaced.selectedTrackSampleRate, 32000.0, 0.001);
        expectEquals (replaced.selectedTrackEstimatedKbps, 512);
        beginTest ("Quality changes retain paused position and the final choice during rapid switching");
        expect (player.setPlaying (false));
        expect (player.seekToSeconds (3));
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (api.selectSources ("performances", {native, lx, "160k"}).wasOk());
        expect (api.selectSources ("performances", {native, lx, "320k"}).wasOk());
        expect (api.selectSources ("performances", {native, lx, "160k"}).wasOk());
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (! player.isPlaying());
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 3.0, 0.001);
        expectWithinAbsoluteError (player.getViewState().selectedTrackSampleRate, 48000.0, 0.001);
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        expect (api.selectSources ("performances", {native, lx, "320k"}).wasOk());
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.setPlaying (true));
        expect (await ([&] { return api.view().configuration.importedSources.back().updateLog == "Playback revision available"; }));
        const auto revisionWithNotice = api.view().revision;
        play (track.id);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        expect (api.view().revision == revisionWithNotice);
        MusicSourceConfiguration restarted;
        expect (store.load (restarted).wasOk());
        auto restored = std::async (std::launch::async, [&, restarted]
        {
            std::atomic_bool cancelled {false};
            ResolvedMusicResource resolved;
            return OnlineMusicCatalog (runtime).resolve (restarted, track.source, {}, cancelled, resolved).wasOk()
                && resolved.identity == track.source.identity() && resolved.url.toString (true) == alternateUrl;
        });
        expect (restored.get());
        PlayerAppState snapshot, recovered;
        juce::String stateError;
        expect (player.captureStateSnapshot (snapshot, stateError), stateError);
        const auto snapshotFile = root.getChildFile ("player.xml");
        expect (AppStateStore::writeAtomically (snapshot, snapshotFile, stateError), stateError);
        expect (AppStateStore::readFromFile (snapshotFile, recovered, stateError), stateError);
        auto* savedPlaylist = recovered.library.getPlaylist (original.id);
        expect (savedPlaylist && savedPlaylist->catalogSourceId == native && savedPlaylist->catalogProvider == "performances"
            && savedPlaylist->catalogPlaylistId == "field" && savedPlaylist->entries == original.entries);
        beginTest ("Disabling a buffering source uses the enabled alternative and preserves the preference");
        audio.hold = true;
        expect (player.playLibraryTracks ({track.id}));
        expect (api.setEnabled (lx, false).wasOk());
        audio.hold = false;
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isEmpty() && player.isPlaying(), player.getLastStatusMessage());
        expectWithinAbsoluteError (player.getViewState().selectedTrackSampleRate, 48000.0, 0.001);
        const auto candidates = OnlineMusicCatalog::playbackSources (api.view().configuration, "performances");
        expect (candidates.size() == 1 && candidates.front()->id == native);
        beginTest ("Explicit updates retain one rollback and exact declared capabilities");
        expect (script.replaceWithText (code.replace ("version: '1'", "version: '2'")
            .replace ("[track('01'),track('01')]", "[track('02'),track('01')]")));
        api.inspect (script); completed();
        expect (api.acceptInspected (native).wasOk());
        expectEquals (api.view().configuration.importedSources.front().version, juce::String ("2"));
        api.refreshPlaylist (original.id); completed();
        const auto refreshed = player.getLibrary().getPlaylist (original.id)->entries;
        expect (refreshed.size() == 3 && refreshed[0] == original.entries[2] && refreshed[1] == original.entries[0]
            && refreshed[2].trackId == original.entries[2].trackId && refreshed[2].id != refreshed[0].id);
        api.rollback (native); completed();
        expectEquals (api.view().configuration.importedSources.front().version, juce::String ("1"));
        MusicSourceConfiguration disk;
        expect (store.load (disk).wasOk());
        expectEquals (disk.preferences.at ("performances").playback, lx);
        beginTest ("Replacing a resolver reconciles its selected quality in saved and effective playback");
        expect (api.selectSources ("performances", {native, native, "original"}).wasOk());
        auto defaultOnly = code.replace ("version: '1'", "version: '3'").replace ("qualities:['original']", "qualities:[]")
            .replace ("params.quality !== 'original'", "params.quality !== undefined");
        expect (script.replaceWithText (defaultOnly));
        api.inspect (script); completed(); expect (api.acceptInspected (native).wasOk());
        expect (store.load (disk).wasOk());
        expect (disk.preferences.at ("performances").quality.isEmpty());
        play (track.id);
        // Simulate two restarts from the exact saved XML. The original player
        // stays alive for the rollback checks below, so its file must not be
        // overwritten by another running player. Keep the same scripts directory.
        const auto restartFile = root.getChildFile ("restart-sources.xml");
        expect (root.getChildFile ("sources.xml").copyFileTo (restartFile));
        MusicSourceStore restartStore (restartFile);
        {
            OfflineSourcePlayer restartedPlayer (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("restart-art"),
                root.getChildFile ("restart-audio"), restartStore, runtime, credentials);
            expect (restartedPlayer.musicSources().setAudioCacheBudget (786432).wasOk());
            expect (await ([&] { return ! restartedPlayer.musicSources().view().busy; }));
        }
        {
            auto restartDevice = std::make_unique<LibraryAudioBackend>();
            auto* restartOutput = restartDevice.get();
            OfflineSourcePlayer restartedPlayer (std::move (restartDevice), {}, root.getChildFile ("restart-art"),
                root.getChildFile ("restart-audio"), restartStore, runtime, credentials);
            auto& restartedSources = restartedPlayer.musicSources();
            restartedSources.inspectAudioCache();
            expect (await ([&] { return ! restartedSources.view().busy; }));
            expect (restartedSources.view().cacheUsage && restartedSources.view().cacheUsage->limit == 786432);
            TrackMetadataResult originalTrack;
            originalTrack.ok = true;
            originalTrack.track = *recovered.library.getTrack (track.id);
            restartedPlayer.importPreparedTracks ({ originalTrack }, "all");
            expect (restartedPlayer.playLibraryTracks ({ originalTrack.track.id }));
            juce::AudioBuffer<float> pcm (2, 256);
            expect (await ([&]
            {
                restartOutput->render (pcm);
                return ! restartedPlayer.getViewState().loading && pcm.getMagnitude (0, 256) > 0.001f;
            }), restartedPlayer.getViewState().remotePlaybackError);
        }
        auto afterRestart = std::async (std::launch::async, [&, disk]
        {
            ResolvedMusicResource resource;
            std::atomic_bool cancel {};
            return OnlineMusicCatalog (runtime).resolve (disk, track.source, {}, cancel, resource);
        });
        expect (afterRestart.get().wasOk());
        api.rollback (native); completed(); play (track.id);
        const auto expanded = code.replace ("version: '1'", "version: '4'").replace ("qualities:['original']", "qualities:['original','live']");
        for (auto preference : { "original", "live" })
        {
            expect (script.replaceWithText (expanded)); api.inspect (script); completed();
            expect (api.acceptInspected (native).wasOk());
            expect (api.selectSources ("performances", {native, native, preference}).wasOk());
            api.rollback (native); completed();
            expect (store.load (disk).wasOk());
            expectEquals (disk.preferences.at ("performances").quality, juce::String (preference) == "original" ? juce::String ("original") : juce::String {});
            play (track.id);
        }

        beginTest ("WebDAV draft browse, selected-root import, stable library ID and seekable queue audio");
        WebDavDraft moved {"bound", "Bound", base, {}, "user", {}};
        api.browse (moved);
        expect (! api.view().busy && api.view().error.isNotEmpty());
        expect (api.saveConnection (moved).failed());
        expectEquals (api.view().configuration.webDavConnections.front().baseUrl, juce::String ("https://original.invalid"));
        WebDavDraft draft {{}, "Loopback", base, {}, {}, {}};
        api.browse (draft); completed();
        expect (api.view().entries.size() == 1 && api.view().entries.front().directory);
        expect (api.saveConnection (draft).wasOk());
        auto connection = api.view().configuration.webDavConnections.back().id;
        draft.id = connection;
        beginTest ("Unsaved server, root, account and password changes can browse but cannot import their listing");
        WavServer other;
        other.davListings = true;
        const auto changedBase = "http://127.0.0.1:" + juce::String (other.listener.getBoundPort());
        for (auto changed : {WebDavDraft {connection, "Changed", changedBase, "album", {}, {}},
                             WebDavDraft {connection, "Changed", base, "album", {}, {}},
                             WebDavDraft {connection, "Changed", base, "album", "second", juce::String ("private")},
                             WebDavDraft {"edit-auth", "Changed", base, "album", "user", juce::String ("private")}})
        {
            api.browse (changed); completed();
            expect (api.view().browsedConnectionId.isEmpty() && ! api.view().entries.empty());
            if (! api.view().entries.empty())
            {
                api.importFile (changed.id, api.view().entries.front());
                expect (api.view().error.isNotEmpty());
            }
            api.importDirectory (changed.id, {});
            expect (! api.view().busy && api.view().error.isNotEmpty());
            api.cancel();
        }
        api.browse (draft); completed();
        expectEquals (api.view().browsedConnectionId, connection);
        api.importDirectory (connection, {}); completed();
        const auto& last = player.getLibrary().getTracks().back();
        const auto davId = last.id;
        expectEquals (last.source.path, juce::String ("album/music.wav"));
        player.setTrackFavourites ({davId}, true);
        api.importDirectory (connection, "album"); completed();
        expect (player.getLibrary().isFavourite (davId));
        expectEquals (player.getLibrary().getTracks().back().id, davId);
        play (davId);
        expect (player.seekToSeconds (5.0));
        expect (await ([&] { return ! player.getViewState().loading; }));
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 5.0, 0.1);
        expectEquals (output->setupChanges, initialSetupChanges);
        player.clearPlaylist();
        api.inspectAudioCache (true); completed();
        expect (api.view().cacheUsage && api.view().cacheUsage->cleared > 0);
        beginTest ("Committed credential removal switches pending playback even if retiring the old secret fails");
        TrackMetadataResult pending;
        pending.ok = true; pending.track.title = "Rebound";
        pending.track.source.kind = TrackSource::Kind::webdav;
        pending.track.source.connectionId = "bound"; pending.track.source.path = "album/music.wav";
        auto pendingId = pending.track.id;
        player.importPreparedTracks ({pending}, "all");
        expect (player.playLibraryTracks ({pendingId}));
        const bool committed = api.saveConnection ({"bound", "Guest", base, {}, {}, {}}).wasOk();
        expect (committed && credentials->calls == 1);
        expect (api.view().message.isNotEmpty() && api.view().error.isNotEmpty());
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        juce::AudioBuffer<float> rebound (2, 256);
        expect (await ([&] { output->render (rebound); return rebound.getMagnitude (0, 0, 256) > 0.001f; }));
        beginTest ("Content from a shared action source follows the selected search-only catalogue");
        juce::WaitableEvent releaseOld (true), lyricDone, artworkDone;
        LoopbackHttp oldLyric ([&] (auto& socket)
        { releaseOld.wait (5000); LoopbackHttp::reply ("200 OK", "ready") (socket); lyricDone.signal(); });
        LoopbackHttp oldArt ([&] (auto& socket) { releaseOld.wait (5000); sendImage (socket); artworkDone.signal(); });
        LoopbackHttp firstArt (sendImage);
        LoopbackHttp secondArt ([&] (auto& socket)
        {
            juce::Image blue (juce::Image::RGB, 4, 4, true);
            blue.setPixelAt (0, 0, juce::Colours::blue);
            juce::MemoryOutputStream data;
            juce::PNGImageFormat().writeImageToStream (blue, data);
            const auto header = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + juce::String (static_cast<int> (data.getDataSize())) + "\r\n\r\n";
            socket.write (header.toRawUTF8(), static_cast<int> (header.getNumBytesAsUTF8()));
            socket.write (data.getData(), static_cast<int> (data.getDataSize()));
        });
        auto addScript = [&] (const juce::String& name, const juce::String& body)
        {
            auto file = root.getChildFile (name + ".js");
            expect (file.replaceWithText (body));
            return install (file);
        };
        const juce::String directoryScript = R"JS(
moonwake.register({name:'EDITION',providers:[{id:'editions',name:'Archive',actions:['search']}]},
    async () => ({items:['warm','pending'].map(id => ({id, title:id, artists:[], album:'', durationSeconds:1,
        publicMusicInfo:{edition:'EDITION'}})),nextCursor:null}))
)JS";
        const auto first = addScript ("first", directoryScript.replace ("EDITION", "first"));
        const auto second = addScript ("second", directoryScript.replace ("EDITION", "second"));
        const auto actions = addScript ("actions", juce::String (R"JS(
moonwake.register({name:'Media',providers:[{id:'editions',name:'Archive',actions:['resolve','lyrics','artwork']}]},
    async ({action, params}) => {
        const edition = params.publicMusicInfo.edition;
        if (action === 'lyrics') {
            if (params.id === 'pending' && edition === 'first')
                await new Promise((resolve,reject) => moonwake.request('WAIT_URL',{}, error => error ? reject(error) : resolve()))
            return {lyric:'[00:00.00]' + edition}
        }
        return {url:edition === 'second' ? 'SECOND_ART' : params.id === 'pending' ? 'WAIT_ART' : 'FIRST_ART'}
    })
)JS").replace ("WAIT_URL", oldLyric.address()).replace ("WAIT_ART", oldArt.address())
            .replace ("FIRST_ART", firstArt.address()).replace ("SECOND_ART", secondArt.address()));
        const auto selectEdition = [&] (const juce::String& source)
        {
            expect (api.selectSources ("editions", {source, actions, {}}).wasOk());
            api.search (source, "editions", "takes");
            return completed() && api.view().page && api.view().page->items.size() == 2;
        };
        if (! selectEdition (first)) { expect (false, "Missing first edition"); return; }
        const auto warm = api.view().page->items[0].track, pendingEdition = api.view().page->items[1].track;
        expect (api.useTracks ({0}, CatalogTrackAction::library).wasOk());
        juce::String coverKey;
        const auto checkWarm = [&] (const juce::String& edition, juce::Colour expected)
        {
            loaded.reset(); coverKey.clear();
            api.loadLyrics (lyrics, warm, done);
            api.loadArtwork (warm, [&] (auto result, auto cachedKey) { expect (result.wasOk()); coverKey = cachedKey; });
            expect (await ([&] { return loaded && coverKey.isNotEmpty(); }));
            expect (loaded && loaded->document.lines.size() == 1 && loaded->document.lines.front().text == edition);
            auto cached = juce::ImageFileFormat::loadFrom (player.resolveArtworkFile (coverKey));
            expect (cached.isValid() && cached.getPixelAt (0, 0) == expected);
        };
        checkWarm ("first", juce::Colours::red);
        const auto firstKey = coverKey;
        int staleDeliveries = 0;
        api.loadLyrics (lyrics, pendingEdition, [&] (auto) { ++staleDeliveries; });
        api.loadArtwork (pendingEdition, [&] (auto, auto) { ++staleDeliveries; });
        expect (oldLyric.waitForRequest().isNotEmpty() && oldArt.waitForRequest().isNotEmpty());
        expect (api.selectSources ("editions", {second, actions, {}}).wasOk());
        releaseOld.signal();
        expect (lyricDone.wait (5000));
        expect (artworkDone.wait (5000));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        expectEquals (staleDeliveries, 0);
        api.search (second, "editions", "takes");
        if (! completed()) return;
        checkWarm ("second", juce::Colours::blue);
        expect (coverKey != firstKey);
        expect (api.removeConnection (connection).wasOk());
        expect (api.removeSource (native).wasOk());
    }
};
static SourceOperationsTests sourceOperationsTests;

class CollectionPlaybackTests final : public juce::UnitTest
{
public:
    CollectionPlaybackTests() : UnitTest ("OnlineMusicCatalog collection playback", "sources") {}

    void runTest() override
    {
        beginTest ("Play all starts at the first occurrence and keeps duplicates across uneven pages");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        WavServer audio;
        juce::WaitableEvent entered { true }, release;
        LoopbackHttp gate ([&] (juce::StreamingSocket& socket)
        {
            entered.signal();
            release.wait (8000);
            LoopbackHttp::reply ("200 OK", "ready") (socket);
        });
        const juce::ScopeGuard unblock ([&] { release.signal(); });
        WavServer shortTrack (4800), preparing (48000);
        preparing.hold = true;
        juce::WaitableEvent latePage { true }, allowPage;
        LoopbackHttp lateGate ([&] (juce::StreamingSocket& socket)
        {
            latePage.signal();
            allowPage.wait (8000);
            LoopbackHttp::reply ("200 OK", "ready") (socket);
        });
        const juce::ScopeGuard releaseBoth ([&] { allowPage.signal(); preparing.hold = false; });
        const auto script = root.getChildFile ("sets.js");
        const auto code = juce::String (R"JS(
moonwake.register({name:'Live sets',providers:[
    {id:'sets',name:'Sets',actions:['playlist','album','resolve']},
    {id:'lists',name:'Lists',actions:['playlist']},
    {id:'shelf',name:'Shelf',actions:['collections','playlist','details','album','resolve'],
     account:{serviceUrl:'https://music.example',website:{page:'/library',routes:['/list/'],trackRoutes:['/song/']}}}
]}, async ({action,params}) => {
    const track = id => ({id,title:'Take ' + id,artists:['Band'],album:'Concert',durationSeconds:16,
                          publicMusicInfo:{recording:id}});
    if (action === 'resolve') {
        if (params.publicMusicInfo?.recording !== params.id) throw Error('Missing recording');
        if (params.id === 'short') return {url:'SHORT_URL'};
        if (params.id === 'preparing') return {url:'PREPARING_URL'};
        return {url:'AUDIO_URL'};
    }
    if (action === 'playlist' && params.input === 'large') {
        if (params.cursor) throw Error('The full track order was supplied on the first page');
        const order = Array.from({length:3389}, (_,n) => 'N' + n);
        return {id:'large',name:'Favourites',orderedTrackIds:order,total:order.length,
                items:order.slice(0,50).map(track),nextCursor:'more'};
    }
    if (action === 'playlist' && ['throttled','snapshot','mismatch'].includes(params.input)) {
        if (params.cursor) throw Error('406: too many playlist requests');
        const first = ['10','11','12','13','14','15'];
        return {id:params.input,name:'Library',items:first.map(track),nextCursor:'later',total:9,
                orderedTrackIds:params.input==='throttled'?undefined:
                    [...(params.input==='mismatch'?[...first].reverse():first),'11','16','11']};
    }
    if (action === 'details') return {items:params.ids.reverse().map(track)};
    if (action === 'album') return {id:params.id,name:'Concert',items:(params.cursor ? ['A2','A3'] : ['A1']).map(track),
                                    nextCursor:params.cursor ? null : 'disc2'};
    if (params.input === 'delayed' && params.cursor)
        await new Promise((resolve,reject)=>moonwake.request('GATE_URL',{},err=>err?reject(err):resolve()));
    if (params.input === 'late' || params.input === 'preparation') {
        if (params.input === 'late' && params.cursor)
            await new Promise((resolve,reject)=>moonwake.request('LATE_URL',{},err=>err?reject(err):resolve()));
        const first = params.input === 'late' ? ['short'] : ['other','preparing'];
        return {id:params.input,name:'Concert',items:(params.cursor?['encore']:first).map(track),nextCursor:params.cursor?null:'two'};
    }
    if (params.input === 'archive') {
        const page = Number(params.cursor || '0');
        return {id:'archive',name:'Archive',items:Array.from({length:50},(_,i) => track('L' + (50 * page + i))),
                nextCursor:page < 11 ? String(page + 1) : null};
    }
    if (params.input === 'empty') return {id:'empty',name:'Empty',items:[],nextCursor:null};
    if (params.cursor && params.input === 'broken') throw Error('Missing page');
    const id = params.cursor && params.input === 'changed' ? 'other' : 'chart';
    return {id,name:'Chart',items:(params.cursor ? ['03','01','04'] : ['01','02']).map(track),
            nextCursor:params.cursor && params.input !== 'cycle' ? null : 'opaque/2'};
});
)JS").replace ("AUDIO_URL", audio.resource().url.toString (true)).replace ("GATE_URL", gate.address())
     .replace ("SHORT_URL", shortTrack.resource().url.toString (true)).replace ("LATE_URL", lateGate.address())
     .replace ("PREPARING_URL", preparing.resource().url.toString (true));
        expect (script.replaceWithText (code));
        auto device = std::make_unique<LibraryAudioBackend>();
        auto* output = device.get();
        OfflineSourcePlayer player (std::move (device), {}, root.getChildFile ("covers"), root.getChildFile ("cache"),
                                    MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File { MOONWAKE_RUNNER_PATH }));
        auto& api = player.musicSources();
        const auto& view = api.view();
        const auto& queue = player.getPlaylist();
        const auto& library = player.getLibrary();
        const auto done = [&] (bool success = true)
        {
            expect (await ([&] { return ! view.busy; }));
            expect (view.error.isEmpty() == success, view.error);
            return ! view.busy && view.error.isEmpty() == success;
        };
        const auto playing = [&]
        {
            expect (await ([&] { return ! player.getViewState().loading; }));
            const auto state = player.getViewState();
            expect (state.isPlaying && state.remotePlaybackError.isEmpty(), state.remotePlaybackError);
            return state.isPlaying && state.remotePlaybackError.isEmpty();
        };
        const auto filled = [&] (int count)
        {
            const bool ready = await ([&]
            {
                player.synchronizePlayback();
                return queue.size() == count || view.appendError.isNotEmpty();
            });
            expect (ready && queue.size() == count, view.appendError);
            return ready && queue.size() == count;
        };
        const auto ids = [&] (bool occurrences = false)
        {
            juce::StringArray result;
            for (const auto& track : queue.getTracks()) result.add (occurrences ? track.id : track.source.itemId);
            return result;
        };
        api.inspect (script);
        if (! done()) return;
        expect (api.acceptInspected().wasOk());
        if (view.configuration.importedSources.empty()) { expect (false); return; }
        const auto source = view.configuration.importedSources.front().id;
        expect (api.setEnabled (source, true).wasOk());
        api.playlist (source, "sets", "share/chart");
        if (! done()) return;
        api.nextPage();
        if (! done()) return;
        const auto displayed = view.page;
        player.setShuffleEnabled (true);
        api.playCollection (false);
        if (! done() || ! playing()) return;
        const juce::StringArray order { "01", "02", "03", "01", "04" };
        if (! filled (order.size())) return;
        expect (view.page == displayed && view.pageNumber == 2);
        expect (ids() == order && ! queue.isShuffleEnabled() && queue.getSelectedIndex() == 0);
        if (queue.size() != order.size()) return;
        expect (queue.getTrack (0)->libraryId == queue.getTrack (3)->libraryId && queue.getTrack (0)->id != queue.getTrack (3)->id);
        expect (library.getSavedTrackCount() == 0 && library.getPlaylists().empty() && library.getFavouriteTrackIds().empty());
        juce::AudioBuffer<float> rendered (2, 256);
        expect (await ([&] { output->render (rendered); return rendered.getMagnitude (0, 0, rendered.getNumSamples()) > 0.001f; }));

        beginTest ("A page row starts at its exact occurrence and shuffle visits each queue entry once");
        api.playCollection (false, 1);
        if (! done() || ! playing()) return;
        expect (ids() == order && queue.getSelectedIndex() == 3);
        expect (player.nextTrack());
        if (! playing()) return;
        expectEquals (queue.getSelectedIndex(), 4);
        api.playCollection (true);
        if (! done() || ! playing()) return;
        if (! filled (order.size())) return;
        expect (queue.isShuffleEnabled() && ids() == order);
        auto expected = ids (true);
        juce::StringArray planned;
        for (const auto& entry : player.getPlaybackQueue()) planned.add (entry.track.id);
        expect (planned[0] == player.getLoadedTrackId());
        expected.sort (false);
        planned.sort (false);
        expect (planned == expected);

        beginTest ("Unavailable playback, empty collections and invalid rows keep the current queue");
        const auto original = ids (true);
        const auto loaded = player.getLoadedTrackId();
        const auto unchanged = [&] { expect (queue.isShuffleEnabled() && ids (true) == original && player.getLoadedTrackId() == loaded); };
        api.playCollection (false, 3);
        if (! done (false)) return;
        unchanged();
        for (const auto* input : { "empty", "metadata" })
        {
            api.playlist (source, juce::String (input) == "metadata" ? "lists" : "sets", input);
            if (! done()) return;
            api.playCollection (false);
            if (! done (false)) return;
            unchanged();
        }
        beginTest ("Play all renders audio before the next page is released and keeps the current occurrence");
        api.playlist (source, "sets", "delayed");
        if (! done()) return;
        api.playCollection (false);
        expect (! view.busy && queue.size() == 2);
        if (! playing()) return;
        const auto firstId = player.getLoadedTrackId();
        expect (await ([&] { player.synchronizePlayback(); return entered.wait (0); }));
        rendered.clear();
        expect (await ([&] { output->render (rendered); return rendered.getMagnitude (0, 0, rendered.getNumSamples()) > 0.001f; }));
        expect (queue.size() == 2 && view.appending);
        release.signal();
        if (! filled (order.size())) return;
        expect (ids() == order && firstId == player.getLoadedTrackId() && queue.getSelectedIndex() == 0);

        beginTest ("A late page continues after the first recording has run out");
        api.playlist (source, "sets", "late");
        if (! done()) return;
        api.playCollection (false);
        if (! playing()) return;
        expect (await ([&] { player.synchronizePlayback(); return latePage.wait (0); }));
        for (int block = 0; block < 100; ++block) output->render (rendered);
        player.synchronizePlayback();
        const auto waiting = player.getViewState();
        expect (waiting.loading && ! waiting.playbackFinished && waiting.transportIntent == TransportIntent::playing);
        allowPage.signal();
        if (! filled (2)) return;
        bool heardNext = false;
        expect (await ([&]
        {
            if (! heardNext)
            {
                output->render (rendered);
                player.synchronizePlayback();
                heardNext = queue.getSelectedIndex() == 1 && rendered.getMagnitude (0, rendered.getNumSamples()) > 0;
            }
            return heardNext;
        }));

        beginTest ("Shuffle includes the first occurrence when a later start is still preparing during append");
        api.playlist (source, "sets", "preparation");
        if (! done()) return;
        api.playCollection (true, 1);
        const auto beforeAppend = player.getPlaybackQueueVersion();
        api.appendPage();
        expect (await ([&] { return ! view.appending; }));
        expect (queue.size() == 3 && player.getViewState().loading);
        expect (player.getPlaybackQueueVersion() != beforeAppend);
        const auto beforeToggle = player.getPlaybackQueueVersion();
        player.setShuffleEnabled (false);
        expect (player.getPlaybackQueueVersion() != beforeToggle);
        player.setShuffleEnabled (true);
        const auto preview = player.getPlaybackQueue();
        expect (preview.size() == 3 && preview.front().track.id == queue.getTrack (1)->id);
        preparing.hold = false;
        if (! playing()) return;
        expectEquals (queue.getSelectedIndex(), 1);
        const auto published = player.getPlaybackQueue();
        expect (std::ranges::equal (preview, published, [] (const auto& a, const auto& b) { return a.track.id == b.track.id; }));

        beginTest ("Shuffle draws from all 3389 positions before the remaining pages are loaded");
        api.playlist (source, "shelf", "large");
        if (! done()) return;
        expect (view.page->items.size() == 50 && view.page->total == 3389);
        // Advance to a draw in the unloaded suffix without replacing the thread's random seed.
        const auto nextUnloadedRow = [] (int count, int first)
        {
            auto& random = juce::Random::getSystemRandom();
            for (;;)
            {
                const auto row = juce::Random (random.getSeed()).nextInt (count);
                if (row >= first) return row;
                random.nextInt();
            }
        };
        const auto expectedRow = nextUnloadedRow (3389, 100);
        api.playCollection (true);
        if (! done() || ! playing()) return;
        expect (queue.isShuffleEnabled() && queue.getSelectedTrack() != nullptr);
        if (! queue.getSelectedTrack()) return;
        const auto seedId = queue.getSelectedTrack()->id;
        expectEquals (queue.getSelectedTrack()->source.itemId, "N" + juce::String (expectedRow));
        expect (player.getLoadedTrackId() == seedId && view.page->items.size() < 3389);
        expect (player.setPlaying (false));
        if (! view.appending) api.appendPage();
        expect (await ([&] { return ! view.appending; }));
        expect (queue.getSelectedTrack() && queue.getSelectedTrack()->id == seedId
            && queue.getTrack (50) && queue.getTrack (50)->source.itemId == "N50");
        expect (player.setPlaying (true));

        beginTest ("An incomplete shuffle cannot silently replace playback with only the loaded prefix");
        api.playlist (source, "sets", "broken");
        if (! done()) return;
        const auto beforeFailure = ids (true);
        api.playCollection (true);
        if (! done (false)) return;
        expect (ids (true) == beforeFailure && player.getLoadedTrackId() == seedId);

        beginTest ("Without a track order, shuffle collects the full set before drawing the first track");
        api.album (source, "sets", "concert");
        if (! done()) return;
        api.playCollection (true);
        if (! done() || ! playing()) return;
        expect (queue.isShuffleEnabled() && queue.size() == 3 && view.page->nextCursor.isEmpty());

        beginTest ("An explicit row starts immediately with shuffle on and a pause defers the next album page");
        api.album (source, "sets", "concert");
        if (! done()) return;
        api.playCollection (true, 0);
        expect (queue.size() == 1 && queue.isShuffleEnabled() && ! view.busy);
        if (! playing()) return;
        expect (player.setPlaying (false));
        player.synchronizePlayback();
        expect (! player.getViewState().isPlaying);
        expect (player.setPlaying (true));
        if (! filled (3)) return;
        expect (ids() == juce::StringArray { "A1", "A2", "A3" } && queue.isShuffleEnabled());
        expectEquals (static_cast<int> (player.getPlaybackQueue().size()), 3);

        beginTest ("A later-page restart still respects cancellation and newer transport intent");
        api.playlist (source, "sets", "share/chart");
        if (! done()) return;
        api.nextPage();
        if (! done()) return;
        const auto beforeCancel = ids (true);
        api.playCollection (false);
        api.cancel();
        if (! done (false)) return;
        expect (ids (true) == beforeCancel);
        api.playCollection (false);
        expect (player.setPlaying (false));
        if (! done (false)) return;
        expect (! player.getViewState().isPlaying && ids (true) == beforeCancel);

        beginTest ("An account-bound snapshot keeps repeated IDs on either side of its page boundary");
        api.accountPlaylists (source, "shelf");
        if (! done()) return;
        juce::StringArray saved;
        for (int i = 1; i <= 50; ++i) saved.add (juce::String (i));
        saved.add ("1");
        const auto binding = juce::Uuid().toString();
        const auto digest = view.configuration.importedSources.front().digest;
        auto repeated = saved;
        for (int i = 2; i <= 50; ++i) repeated.add (juce::String (i));
        expect (api.saveWebsitePlaylists (source, "shelf", digest,
            { { "7", "Weekly", saved }, { "8", "Repeated", repeated } }, binding).wasOk());
        api.accountPlaylist (source, "shelf", "8");
        if (! done()) return;
        const auto picked = nextUnloadedRow (repeated.size(), 50);
        api.playCollection (true);
        if (! done() || ! playing() || ! filled (repeated.size())) return;
        expect (ids() == repeated && queue.getSelectedIndex() == picked);
        expect (queue.getTrack (picked)->id == player.getLoadedTrackId()
                && queue.getTrack (picked - 50)->id != player.getLoadedTrackId());
        player.setShuffleEnabled (false);
        expect (queue.getSelectedIndex() == picked && ids() == repeated);
        api.accountPlaylist (source, "shelf", "7");
        if (! done()) return;
        api.playCollection (false, 1);
        if (! playing() || ! filled (saved.size())) return;
        expect (ids() == saved && queue.getSelectedIndex() == 1 && player.getLoadedTrackId() == queue.getTrack (1)->id);
        api.accountPlaylist (source, "shelf", "7");
        if (! done()) return;
        api.nextPage();
        if (! done()) return;
        api.playCollection (false, 0);
        if (! done() || ! playing()) return;
        expect (view.page && view.page->accountBinding == binding && ids() == saved && queue.getSelectedIndex() == 50);

        beginTest ("A public album retains the paged account playlist as its return destination");
        const auto accountPage = view.page;
        expect (accountPage && accountPage->firstTrackIndex == 50);
        api.album (source, "shelf", "concert");
        if (! done()) return;
        expect (view.canNavigateBack && view.page && view.page->entityId == "concert");
        api.nextPage();
        if (! done()) return;
        expect (view.page && view.page->firstTrackIndex == 1 && view.page->items.size() == 2);
        api.navigateBack();
        expect (view.page == accountPage && view.pageNumber == 2 && view.canNavigateForward);
        api.navigateForward();
        expect (view.page && view.page->entityId == "concert" && view.page->accountBinding == binding);

        beginTest ("Resolution metadata for unbrowsed pages outlives the 512-item browsing cache");
        api.playlist (source, "sets", "archive");
        if (! done()) return;
        api.playCollection (false);
        if (! done() || ! playing()) return;
        expect (queue.size() < 600);
        if (! filled (600)) return;
        expect (player.selectTrack (50));
        if (! playing()) return;
        expectEquals (queue.getSelectedIndex(), 50);
        expect (library.getSavedTrackCount() == 0 && library.getPlaylists().empty() && library.getFavouriteTrackIds().empty());

        const auto append = [&]
        {
            api.appendPage();
            const auto finished = await ([&] { return ! view.appending; });
            expect (finished && view.appendError.isEmpty(), view.appendError);
            return finished && view.appendError.isEmpty();
        };
        beginTest ("A repeated account track on an appended page starts at the displayed occurrence");
        api.accountPlaylist (source, "shelf", "7");
        if (! done() || ! append()) return;
        expect (view.page && view.page->items.size() == 51 && view.page->accountBinding == binding);
        api.playCollection (false, 50);
        if (! done() || ! playing()) return;
        expect (ids() == saved && queue.getSelectedIndex() == 50);

        beginTest ("A continuous result keeps the first recording playable past the browsing cache");
        api.playlist (source, "sets", "archive");
        if (! done()) return;
        for (int i = 1; i < 12; ++i)
            if (! append()) return;
        expect (view.page && view.page->items.size() == 600 && view.page->nextCursor.isEmpty());
        expect (api.useTracks ({ 0, 599 }, CatalogTrackAction::play).wasOk());
        if (! playing()) return;
        expect (ids() == juce::StringArray { "L0", "L599" });
        expect (api.useTracks ({ 1 }, CatalogTrackAction::playNext).wasOk());
        expect (player.nextTrack());
        if (! playing()) return;
        expect (ids() == juce::StringArray { "L0", "L1", "L599" } && queue.getSelectedIndex() == 1);

        beginTest ("Continuous playlist playback and import each gather all occurrences once");
        api.playlist (source, "sets", "share/chart");
        if (! done() || ! append()) return;
        const auto all = view.page;
        expect (all && all->items.size() == 5 && all->cursor.isEmpty() && all->firstTrackIndex == 0);
        api.album (source, "sets", "concert");
        if (! done() || ! append()) return;
        api.playCollection (false, 2);
        if (! done() || ! playing()) return;
        expect (ids() == juce::StringArray { "A1", "A2", "A3" } && queue.getSelectedIndex() == 2);
        api.navigateBack();
        expect (view.page == all);
        api.playCollection (false, 3);
        if (! done() || ! playing()) return;
        expect (ids() == order && queue.getSelectedIndex() == 3);
        api.importPlaylist();
        if (! done() || library.getPlaylists().empty()) { expect (false); return; }
        juce::StringArray imported;
        for (const auto& entry : library.getPlaylists().back().entries)
            if (const auto* track = library.getTrack (entry.trackId)) imported.add (track->source.itemId);
        expect (imported == order);

        beginTest ("A single song plays before a throttled next page, and a failed continuation leaves it audible");
        api.playlist (source, "sets", "throttled");
        if (! done()) return;
        const auto limited = view.page;
        api.playCollection (false, 1);
        expect (! view.busy && ! view.appending && queue.size() == 6 && queue.getSelectedIndex() == 1);
        if (! playing()) return;
        expect (await ([&] { player.synchronizePlayback(); return ! view.appendError.isEmpty(); }));
        const auto currentQueue = ids (true);
        expect (view.page == limited && queue.size() == 6 && queue.getSelectedIndex() == 1 && player.isPlaying());
        expect (await ([&] { output->render (rendered); return rendered.getMagnitude (0, 0, rendered.getNumSamples()) > 0.001f; }));
        player.synchronizePlayback();
        expect (! view.appending && ids (true) == currentQueue);

        beginTest ("The next batch uses ordered IDs even after leaving the playlist and retains repeated recordings");
        api.playlist (source, "shelf", "snapshot");
        if (! done()) return;
        const auto visit = view.page->visit;
        api.playCollection (false, 0);
        if (! playing()) return;
        expectEquals (queue.size(), 6);
        api.album (source, "shelf", "concert");
        if (! done()) return;
        const auto otherPage = view.page;
        expect (await ([&] { player.synchronizePlayback(); return queue.size() == 9; }));
        const juce::StringArray full { "10", "11", "12", "13", "14", "15", "11", "16", "11" };
        expect (ids() == full && queue.getSelectedIndex() == 0 && view.page == otherPage && player.isPlaying());
        if (queue.size() != 9) return;
        expect (player.selectTrack (5));
        if (! playing()) return;
        expect (player.nextTrack());
        if (! playing()) return;
        expectEquals (queue.getSelectedIndex(), 6);
        api.navigateBack();
        expect (view.page && view.page->items.size() == 9 && view.page->visit == visit
                && view.page->nextCursor.isEmpty() && view.page->items.back().track.source.itemId == "11");

        beginTest ("Play all and shuffle use the same complete track order without rereading playlist pages");
        api.playlist (source, "shelf", "snapshot");
        if (! done()) return;
        api.playCollection (false);
        if (! done() || ! playing()) return;
        if (! filled (full.size())) return;
        expect (ids() == full && view.page->items.size() == 9 && view.page->nextCursor.isEmpty());
        const auto complete = view.page;
        api.playCollection (true);
        if (! done() || ! playing()) return;
        expect (ids() == full && queue.isShuffleEnabled() && view.page == complete);
        const auto beforeMismatch = ids (true);
        api.playlist (source, "shelf", "mismatch");
        if (! done (false)) return;
        expect (ids (true) == beforeMismatch && view.page == complete);

        beginTest ("A failed or mismatched continuation preserves the usable prefix and waits for explicit retry");
        for (const auto* input : { "broken", "changed", "cycle" })
        {
            api.playlist (source, "sets", input);
            if (! done()) return;
            const auto prefix = view.page;
            api.playCollection (false);
            if (! playing()) return;
            expect (await ([&] { player.synchronizePlayback(); return view.appendError.isNotEmpty(); }));
            expect (queue.size() == static_cast<int> (prefix->items.size()) && player.isPlaying());
            expect (view.page == prefix && view.appendError.isNotEmpty() && view.error.isEmpty());
            expect (api.useTracks ({ 0 }, CatalogTrackAction::library).wasOk());
            api.appendPage();
            expect (! view.appending && view.appendError.isNotEmpty());
            api.appendPage (true);
            expect (view.appending && view.appendError.isEmpty());
            expect (await ([&] { return ! view.appending; }));
            expect (view.page == prefix && view.appendError.isNotEmpty());
        }
    }
};
static CollectionPlaybackTests collectionPlaybackTests;

class ArtistAlbumBrowsingTests final : public juce::UnitTest
{
public:
    ArtistAlbumBrowsingTests() : UnitTest ("OnlineMusicCatalog artist and album browsing") {}
    void runTest() override
    {
        beginTest ("Artist and album browsing support pagination, artistAlbums, navigation stack and invalidation");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard remove ([&] { root.deleteRecursively(); });
        auto script = root.getChildFile ("artist-album.js");
        const juce::String code = R"JS(
moonwake.register({
    name: 'Discography fixture', version: '1',
    providers: [
        { id: 'discog', name: 'Discography', actions: ['search', 'artist', 'album', 'details'] },
        { id: 'entity-only', name: 'Entity Only', actions: ['artist', 'album'] }
    ]
}, async ({ provider, action, params }) => {
    const track = (id, title, num) => ({
        id, title, artists: ['Harbour Ensemble'], album: 'First Tide', durationSeconds: 180,
        artistRefs: [{ id: 'art-1', name: 'Harbour Ensemble' }],
        albumRef: { id: 'alb-1', name: 'First Tide' },
        trackNumber: num, discNumber: 1, year: 2022
    });
    if (action === 'details') return {items:params.ids.map(id=>id==='together'
        ? {...track(id,'Original',1),artists:['Guest','Duo'],artistRefs:[{id:'g',name:'Guest'},{id:'d',name:'Duo'}]}
        : track(id,'Original',1))};
    if (action === 'search' && params.query === 'Harbour Ensemble') {
        return {items:[],artistResults:[{id:'one',name:params.query},{id:'two',name:params.query}],nextCursor:null};
    }
    if (action === 'search' && params.query === 'Duo') {
        if (params.type === 'artists') return {items:[],artistResults:[{id:'other',name:'Duo Live'}],nextCursor:null};
        const duet = {...track('new','Union',1),artists:['Guest','Duo'],artistRefs:[],publicMusicInfo:{take:2}};
        const other = {...track('trio','Duo',2),artists:['Duo and friends'],artistRefs:[]};
        return params.cursor ? {items:[other,{...duet,id:'next'}],nextCursor:null}
              : {items:[duet,other],total:4,nextCursor:'more'};
    }
    if (action === 'search' && params.query === 'Guest')
        return {items:[],artistResults:[{id:'other',name:'Guest Band'},{id:'solo',name:'guest'}],nextCursor:null};
    if (action === 'search') {
        if (params.query === 'mixed') {
            const first = {id:'01',name:'Duo'};
            const record = {id:'01',name:'First Tide',artists:['Duo'],year:2022};
            if (params.type === 'artists') return {items:[],total:0,nextCursor:null,artistResults:[first]};
            if (params.type === 'albums') return {items:[],total:0,nextCursor:null,albumResults:[record]};
            if (params.type === 'songs') return {items:[track('solo','Solo',1)],nextCursor:null};
            if (params.type !== 'all') throw Error('Missing search type');
            if (params.cursor === 'tail') return {items:[],artistResults:[first,{id:'02',name:'Trio'}],nextCursor:null};
            const duet = {...track('duet','Open',1),artists:['Guest','Duo'],artistRefs:[],publicMusicInfo:{take:1}};
            const other = {...track('trio','Close',2),artists:['Duo and friends'],artistRefs:[]};
            return {items:[duet,other,duet],artistResults:[first],albumResults:[record],nextCursor:'tail'};
        }
        if (params.query === 'across') {
            if (!params.cursor) return {items:[track('s-1', 'Opening', 1)], nextCursor:'gap', total:3, searchScope:'artist'};
            if (params.cursor === 'gap') return {items:[], nextCursor:'encore'};
            if (params.cursor === 'repeat') return {items:[], nextCursor:'gap'};
            const later = track('s-2', 'Encore', 2);
            later.artistRefs = [{id:'art-2', name:'Harbour Duo'}];
            later.albumRef = {id:'alb-2', name:'Second Tide'};
            return {items:[later, track('s-1', 'Opening', 1)], nextCursor:'repeat'};
        }
        return { items: [track('s-1', 'Search Opening', 1)], nextCursor: null, total: 1 };
    }
    if (action === 'artist') {
        if (params.id === 'art-mismatch') {
            return { id: 'art-other', name: 'Wrong Artist', items: [], nextCursor: null };
        }
        if (params.section === 'albums') {
            if (params.id === 'art-dup') {
                return {
                    id: 'art-dup', name: 'Dup Artist',
                    items: [{ id: 'dup-alb', name: 'Repeated Album' }],
                    nextCursor: params.cursor ? null : 'dup-p2'
                };
            }
            if (params.id === 'art-cycle') {
                return {
                    id: 'art-cycle', name: 'Cycle Artist',
                    items: [{ id: params.cursor ? 'cyc-2' : 'cyc-1', name: 'Cycle Album' }],
                    nextCursor: 'loop'
                };
            }
            return {
                id: params.id, name: 'Harbour Ensemble', description: 'Chamber folk',
                items: params.cursor
                    ? [{ id: 'alb-2', name: 'Second Tide', artists: ['Harbour Ensemble'], year: 2024, trackCount: 9 }]
                    : [{ id: 'alb-1', name: 'First Tide', artists: ['Harbour Ensemble'], year: 2022, trackCount: 8 }],
                nextCursor: params.cursor ? null : 'albums-2', total: 2
            };
        }
        if (params.section !== 'tracks') throw Error('Expected section tracks');
        return {
            id: params.id, name: 'Harbour Ensemble', description: 'Chamber folk',
            items: params.cursor ? [track('at-2', 'Artist Track 2', 2)] : [track('at-1', 'Artist Track 1', 1)],
            nextCursor: params.cursor ? null : 'tracks-2', total: 2
        };
    }
    if (action === 'album') {
        if (params.id === 'alb-mismatch') {
            return { id: 'alb-other', name: 'Wrong Album', items: [], nextCursor: null };
        }
        return {
            id: params.id, name: 'First Tide', description: 'Live debut',
            artists: ['Harbour Ensemble'], artistRefs: [{ id: 'art-1', name: 'Harbour Ensemble' }], year: 2022,
            items: params.cursor ? [track('al-2', 'Album Track 2', 2)] : [track('al-1', 'Album Track 1', 1)],
            nextCursor: params.cursor ? null : 'alb-p2', total: 2
        };
    }
    throw Error('Unexpected action');
});
)JS";
        expect (script.replaceWithText (code));
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceRuntime runtime (juce::File (MOONWAKE_RUNNER_PATH));
        OfflineSourcePlayer player (std::make_unique<LibraryAudioBackend>(), {},
            root.getChildFile ("covers"), root.getChildFile ("cache"), store, runtime);
        auto& api = player.musicSources();
        const auto completed = [&]
        {
            const auto finished = await ([&] { return ! api.view().busy; });
            expect (finished);
            expect (api.view().error.isEmpty(), api.view().error);
            return finished && api.view().error.isEmpty();
        };
        api.inspect (script);
        if (! completed() || ! api.view().inspected) return;
        expect (api.acceptInspected().wasOk());
        const auto sourceId = api.view().configuration.importedSources.back().id;
        expect (api.setEnabled (sourceId, true).wasOk());

        expect (OnlineMusicCatalog::selected (api.view().configuration, "entity-only", false) != nullptr);

        api.search (sourceId, "discog", "harbour");
        if (! completed() || ! api.view().page) return;
        expect (! api.view().canNavigateBack);
        const auto searchPage = api.view().page;

        api.artist (sourceId, "discog", "art-1");
        if (! completed() || ! api.view().page) return;
        expectEquals (api.view().page->action, juce::String ("artist"));
        expectEquals (api.view().page->entityId, juce::String ("art-1"));
        expectEquals (api.view().page->name, juce::String ("Harbour Ensemble"));
        expect (api.view().canNavigateBack);
        expect (! api.view().artistAlbums);

        api.artistAlbums (sourceId, "discog", "art-1", false);
        if (! completed() || ! api.view().artistAlbums) return;
        expectEquals (static_cast<int> (api.view().artistAlbums->items.size()), 1);
        expect (api.view().page && api.view().page->action == "artist" && api.view().page->entityId == "art-1");

        api.artistAlbums (sourceId, "discog", "art-1", true);
        if (! completed() || ! api.view().artistAlbums) return;
        expectEquals (static_cast<int> (api.view().artistAlbums->items.size()), 2);
        expect (api.view().artistAlbums->nextCursor.isEmpty());
        const auto loadedAlbums = api.view().artistAlbums;

        api.nextPage();
        if (! completed() || ! api.view().page) return;
        expectEquals (api.view().page->items.front().track.source.itemId, juce::String ("at-2"));
        expect (api.view().canGoBack);
        expect (api.view().artistAlbums == loadedAlbums);
        api.previousPage();
        if (! completed() || ! api.view().page) return;
        expectEquals (api.view().page->items.front().track.source.itemId, juce::String ("at-1"));
        expect (! api.view().canGoBack);
        expect (api.view().artistAlbums == loadedAlbums);

        api.album (sourceId, "discog", "alb-1");
        if (! completed() || ! api.view().page) return;
        expectEquals (api.view().page->action, juce::String ("album"));
        expectEquals (api.view().page->entityId, juce::String ("alb-1"));
        expectEquals (api.view().page->year, 2022);
        expect (! api.view().artistAlbums);
        expect (api.view().canNavigateBack);
        const auto albumPage = api.view().page;

        api.album (sourceId, "discog", "alb-mismatch");
        expect (await ([&] { return ! api.view().busy; }));
        expect (api.view().error.isNotEmpty());
        expect (api.view().page == albumPage && api.view().canNavigateBack);

        api.nextPage();
        if (! completed() || ! api.view().page) return;
        expectEquals (api.view().page->items.front().track.source.itemId, juce::String ("al-2"));
        api.previousPage();
        if (! completed() || ! api.view().page) return;
        expectEquals (api.view().page->items.front().track.source.itemId, juce::String ("al-1"));

        const auto savedPlaylistId = player.createSavedPlaylist ("Harbour Picks");
        const auto currentAlbum = api.view().page;
        expect (api.useTracks ({ 0 }, CatalogTrackAction::library, savedPlaylistId).wasOk());
        const auto* savedAlbum = player.getLibrary().getPlaylist (savedPlaylistId);
        const auto* recording = player.getLibrary().findTrackBySource (currentAlbum->items.front().track.source);
        expect (recording && recording->inLibrary && savedAlbum && savedAlbum->entries.size() == 1
                && savedAlbum->entries.front().trackId == recording->id);
        expect (api.view().message.isEmpty());
        expect (api.useTracks ({ 0 }, CatalogTrackAction::favourite).wasOk());
        expect (api.view().message.isEmpty());
        expect (api.useTracks ({ 0 }, CatalogTrackAction::library).wasOk());
        const auto* retained = player.getLibrary().findTrackBySource (currentAlbum->items.front().track.source);
        expect (retained && retained->inLibrary && player.getLibrary().isFavourite (retained->id));
        expect (api.view().page == currentAlbum && api.view().message.isEmpty());

        api.navigateBack();
        expect (api.view().page && api.view().page->action == "artist" && api.view().page->entityId == "art-1");
        expect (api.view().artistAlbums == loadedAlbums);
        expect (api.view().canNavigateBack);

        api.navigateBack();
        expect (api.view().page == searchPage);
        expect (! api.view().artistAlbums);
        expect (! api.view().canNavigateBack);

        beginTest ("Online history restores pages independently of result pagination");
        api.setSearchGroup (3);
        expect (api.view().canNavigateForward);
        api.navigateForward();
        expect (api.view().page && api.view().page->action == "artist");
        expect (api.view().artistAlbums == loadedAlbums);
        api.artist (sourceId, "discog", "art-1");
        if (! completed()) return;
        expect (api.view().canNavigateForward && api.view().artistAlbums == loadedAlbums,
                "Reloading the same artist preserves forward navigation and the album list");
        api.navigateForward();
        expect (api.view().page && api.view().page->action == "album");
        expect (! api.view().canNavigateForward);
        api.nextPage();
        if (! completed()) return;
        expectEquals (api.view().pageNumber, 2);
        const auto secondAlbumPage = api.view().page;
        api.search (sourceId, "discog", "new search");
        if (! completed()) return;
        expectEquals (api.view().pageNumber, 1);
        api.navigateBack();
        expect (api.view().page == secondAlbumPage);
        expectEquals (api.view().pageNumber, 2);
        api.navigateForward();
        expect (api.view().page && api.view().page->input == "new search");
        api.navigateBack();
        api.search (sourceId, "discog", "replacement search");
        if (! completed()) return;
        expect (! api.view().canNavigateForward);
        api.navigateBack();
        api.navigateBack();
        api.navigateBack();
        expect (api.view().page == searchPage);
        expectEquals (api.view().searchGroup, 3);

        beginTest ("artistAlbums rejects mismatched ID, duplicate album IDs and cursor cycles");
        api.artist (sourceId, "discog", "art-mismatch");
        expect (await ([&] { return ! api.view().busy; }));
        expect (api.view().error.isNotEmpty() && api.view().page == searchPage);

        for (const auto* badArtist : { "art-dup", "art-cycle" })
        {
            api.artistAlbums (sourceId, "discog", badArtist, false);
            if (! completed() || ! api.view().artistAlbums) return;
            const auto firstPage = api.view().artistAlbums;
            api.artistAlbums (sourceId, "discog", badArtist, true);
            expect (await ([&] { return ! api.view().busy; }));
            expect (api.view().error.isNotEmpty() && api.view().artistAlbums == firstPage);
        }

        beginTest ("Continuous search crosses an empty page and retains later artist and album references through navigation");
        const auto& view = api.view();
        api.search (sourceId, "discog", "across", 3);
        if (! completed() || ! view.page) return;
        const auto initial = view.page;
        const auto generation = view.pageGeneration;
        api.appendPage();
        expect (view.appending && ! view.busy && view.page == initial);
        expect (api.useTracks ({ 0 }, CatalogTrackAction::library).wasOk());
        const auto pending = view.revision;
        api.appendPage();
        expect (view.appending && view.revision == pending);
        expect (await ([&] { return ! view.appending; }));
        expect (view.page != initial && view.page->items.size() == 1 && view.page->nextCursor == "encore");
        api.appendPage();
        expect (await ([&] { return ! view.appending; }));
        const auto combined = view.page;
        if (! combined || combined->items.size() != 3) { expect (false, view.appendError); return; }
        expect (view.pageGeneration == generation && view.searchGroup == 3 && combined->total == 3);
        expect (combined->searchScope == CatalogPage::SearchScope::artist && initial->items.size() == 1);
        expect (combined->items[0].track.source.itemId == combined->items[2].track.source.itemId);
        expect (combined->items[0].track.id != combined->items[2].track.id);
        const auto& later = combined->items[1];
        if (later.artistRefs.empty() || ! later.albumRef) { expect (false); return; }
        api.artist (sourceId, "discog", later.artistRefs.front().id);
        if (! completed()) return;
        api.appendPage();
        expect (await ([&] { return ! view.appending; }));
        expect (view.page && view.page->entityId == "art-2" && view.page->items.size() == 2 && view.page->nextCursor.isEmpty());
        api.navigateBack();
        expect (view.page == combined && view.searchGroup == 3 && view.pageGeneration != generation);
        api.album (sourceId, "discog", later.albumRef->id);
        if (! completed()) return;
        expect (view.page && view.page->entityId == "alb-2");
        api.navigateBack();
        expect (view.page == combined);
        api.appendPage();
        expect (await ([&] { return ! view.appending; }));
        expect (view.page == combined && view.appendError.isNotEmpty());
        api.navigateForward();
        expect (view.appendError.isEmpty());
        api.navigateBack();
        expect (view.appendError.isNotEmpty());

        beginTest ("A replacement search supersedes pending continuation of the same query");
        api.search (sourceId, "discog", "across");
        if (! completed()) return;
        const auto reloaded = view.pageGeneration;
        api.appendPage();
        api.search (sourceId, "discog", "across", 2);
        expect (! view.appending && view.busy);
        if (! completed()) return;
        expect (view.pageGeneration != reloaded && view.searchGroup == 2 && view.appendError.isEmpty());
        expect (view.page && view.page->items.size() == 1 && view.page->nextCursor == "gap");
        api.appendPage();
        api.retainCatalogueView (sourceId, "entity-only");
        expect (! view.appending && ! view.page && ! view.canNavigateBack);

        beginTest ("Mixed search carries type and independent entity results through paging and history");
        api.search (sourceId, "discog", "mixed", 0);
        if (! completed() || ! view.page) return;
        expect (view.searchGroup == 0 && view.page->items.size() == 3 && view.page->artistResults.size() == 1
            && view.page->albumResults.size() == 1);
        api.appendPage();
        expect (await ([&] { return ! view.appending; }));
        const auto mixed = view.page;
        expect (mixed->artistResults.size() == 2 && mixed->albumResults.size() == 1 && mixed->nextCursor.isEmpty());
        api.search (sourceId, "discog", "mixed", 2);
        if (! completed()) return;
        expect (view.searchGroup == 2 && view.page->items.empty() && view.page->artistResults.size() == 1);
        api.search (sourceId, "discog", "mixed", 3);
        if (! completed()) return;
        expect (view.searchGroup == 3 && view.page->items.empty() && view.page->albumResults.size() == 1);
        api.search (sourceId, "discog", "mixed");
        if (! completed()) return;
        expect (view.searchGroup == 1 && view.page->items.size() == 1 && ! view.page->artistResultsProvided);
        api.navigateBack();
        expect (view.searchGroup == 3);
        api.navigateBack();
        expect (view.searchGroup == 2);
        api.navigateBack();
        expect (view.page == mixed && view.searchGroup == 0);

        beginTest ("Artist lookup prefers the clicked recording and leaves ambiguous names for the listener");
        api.artistByName ("Guest & Duo", "together");
        if (! completed()) return;
        expect (view.page && view.page->action == "artistChoices" && view.page->artistResults.size() == 2
            && view.page->artistResults.front().id == "g" && view.page->artistResults.back().id == "d");
        api.navigateBack();
        expect (view.page == mixed);
        api.artistByName ("Harbour Ensemble", "duet");
        if (! completed()) return;
        expect (view.page && view.page->entityId == "art-1" && view.page->action == "artist");
        api.navigateBack();
        expect (view.page == mixed);
        api.artistByName ("Harbour Ensemble");
        if (! completed()) return;
        expect (view.page && view.searchGroup == 2 && view.page->artistResults.size() == 2);
        api.navigateBack();
        api.artistByName ("Guest");
        if (! completed()) return;
        expect (view.page && view.page->entityId == "solo" && view.page->action == "artist");
        api.navigateBack();
        expect (view.page == mixed);

        beginTest ("A name-only artist search keeps exact credits and metadata across catalogue pages");
        api.artistByName (" Duo ");
        if (! completed()) return;
        const auto grouped = view.page;
        expect (grouped && grouped->isArtist() && grouped->entityId.isEmpty() && grouped->input == "Duo"
            && grouped->name == "Duo" && grouped->nextCursor == "more" && ! grouped->total && ! view.canNavigateForward);
        if (! grouped || grouped->items.size() != 1) { expect (false); return; }
        expect (grouped->items.front().track.source.itemId == "new"
            && static_cast<int> (grouped->items.front().publicMusicInfo["take"]) == 2);
        api.appendPage();
        expect (await ([&] { return ! view.appending; }));
        expect (view.page && view.page->items.size() == 2 && view.page->items.back().track.source.itemId == "next");
        api.navigateBack();
        expect (view.page == mixed && view.searchGroup == 0);

        beginTest ("Disabling or updating the source invalidates artistAlbums and navigationStack");
        api.artist (sourceId, "discog", "art-1");
        if (! completed()) return;
        api.artistAlbums (sourceId, "discog", "art-1", false);
        if (! completed()) return;
        expect (api.view().artistAlbums && api.view().canNavigateBack);
        expect (api.setEnabled (sourceId, false).wasOk());
        expect (! api.view().page && ! api.view().artistAlbums && ! api.view().canNavigateBack);
        expect (api.setEnabled (sourceId, true).wasOk());
        api.search (sourceId, "discog", "harbour");
        if (! completed()) return;
        api.artist (sourceId, "discog", "art-1");
        if (! completed()) return;
        api.artistAlbums (sourceId, "discog", "art-1", false);
        if (! completed()) return;
        expect (script.replaceWithText (code.replace ("version: '1'", "version: '2'")));
        api.inspect (script);
        if (! completed()) return;
        expect (api.acceptInspected (sourceId).wasOk());
        expect (! api.view().page && ! api.view().artistAlbums && ! api.view().canNavigateBack);
    }
};
static ArtistAlbumBrowsingTests artistAlbumBrowsingTests;
}
#endif
