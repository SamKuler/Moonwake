#include "app/PlayerController.h"
#include "i18n/TranslationManager.h"
#include "library/LibraryRestore.h"
#include "state/AppStateStore.h"
#include "sources/MusicSourceStore.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "fixtures/LoopbackHttp.h"
#include "fixtures/LibraryAudioBackend.h"

#include <chrono>
#include <future>
#include <thread>

namespace
{
TrackItem catalogTrack (const juce::String& itemId, const juce::String& title)
{
    TrackItem track;
    track.source.kind = TrackSource::Kind::catalog;
    track.source.provider = "sessions";
    track.source.itemId = itemId;
    track.title = title;
    return track;
}

#if JUCE_MAC
WebDavConnection localConnection (const LoopbackHttp& server)
{
    return { "connection", "Music", server.address() + "/gateway", juce::String::fromUTF8 ("曲库"), {}, {} };
}

constexpr auto pathToRoot = "/gateway/%E6%9B%B2%E5%BA%93/";
constexpr auto rootEntry = R"(
    <D:response>
        <D:href>/gateway/%E6%9B%B2%E5%BA%93/</D:href>
        <D:propstat><D:prop><D:resourcetype><D:collection/></D:resourcetype></D:prop>
        <D:status>HTTP/1.1 200 OK</D:status></D:propstat>
    </D:response>
)";

juce::String directoryXml (const juce::String& children)
{
    return juce::String (R"(<D:multistatus xmlns:D="DAV:">)") + rootEntry + children + "</D:multistatus>";
}

WebDavListing fetchListing (const LoopbackHttp& server)
{
    return std::async (std::launch::async, [&]
    {
        return WebDavClient::list (localConnection (server), {}, SourceCredentials {});
    }).get();
}

SourceHttpResponse fetchHttp (const SourceHttpRequest& request)
{
    return std::async (std::launch::async, [&] { return SourceHttp::request (request); }).get();
}
#endif

class MusicSourceTests final : public juce::UnitTest
{
public:
    MusicSourceTests() : UnitTest ("MusicSource", "sources") {}

    void runTest() override
    {
        beginTest ("Cache policy defaults and saved preload choices survive reopening");
        {
            const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            juce::ScopeGuard cleanup { [&] { directory.deleteRecursively(); } };
            MusicSourceStore store (directory.getChildFile ("sources.xml"));
            MusicSourceConfiguration config;
            expect (store.load (config).wasOk());
            expect (config.cacheCurrentTrack);
            expectEquals (config.preloadTracks, 2);
            expectEquals (config.artworkCacheBudget, juce::int64 (0));
            config.artworkCacheBudget = 64 * 1024 * 1024;
            config.cacheCurrentTrack = false; config.preloadTracks = 5;
            expect (store.save (config).wasOk());
            MusicSourceConfiguration restored;
            expect (store.load (restored).wasOk());
            expect (! restored.cacheCurrentTrack);
            expectEquals (restored.preloadTracks, 5);
            expectEquals (restored.artworkCacheBudget, config.artworkCacheBudget);
            config.artworkCacheBudget = -1;
            expect (store.save (config).failed());
            config.artworkCacheBudget = 0;
            config.preloadTracks = 4;
            expect (store.save (config).failed());
            expect (store.load (restored).wasOk());
            expectEquals (restored.preloadTracks, 5);
        }

        beginTest ("Never overwrite a source file with an unsupported version or an unread suffix");
        {
            juce::TemporaryFile temp (".xml");
            const auto file = temp.getFile();
            const MusicSourceStore store (file);
            MusicSourceConfiguration config;
            MusicSourceStore::Revision revision;
            const juce::String valid = "<MusicSources version=\"9\"/>";
            const auto reject = [&]
            {
                juce::MemoryBlock before, after;
                expect (file.loadFileAsData (before));
                expect (store.load (config, &revision).failed());
                expect (! revision.loaded);
                expect (store.save (config).failed());
                expect (file.loadFileAsData (after) && before == after);
            };
            for (auto malformed : { valid + valid, valid + "garbage", valid.replace ("9", "9x"), valid.replace ("9", "4294967305") })
            {
                expect (file.replaceWithText (malformed));
                reject();
            }
            expect (file.replaceWithText (valid));
            expect (file.appendData ("\0extra", 6));
            reject();
            for (const auto utf16 : { false, true })
            {
                expect (file.replaceWithText ("<?xml version=\"1.0\"?>\n<!-- backup -->" + valid + "\n", utf16, true));
                expect (store.load (config, &revision).wasOk() && revision.loaded);
            }
        }

        beginTest ("A source revision detects creation, same-size edits, deletion and a failed reload");
        {
            juce::TemporaryFile temp (".xml");
            const auto file = temp.getFile();
            const MusicSourceStore store (file);
            MusicSourceStore::Revision revision;
            MusicSourceConfiguration local, external;
            expect (store.load (local, &revision).wasOk());
            expect (store.save (external).wasOk());
            expect (store.save (local, &revision).failed());
            expect (store.load (local, &revision).wasOk());
            local.preloadTracks = 3;
            expect (store.save (local, &revision).wasOk());
            local.preloadTracks = 5;
            expect (store.save (local, &revision).wasOk());
            const auto size = file.getSize();
            const auto modified = file.getLastModificationTime();
            external.preloadTracks = 1;
            expect (store.save (external).wasOk());
            expectEquals (file.getSize(), size);
            expect (file.setLastModificationTime (modified));
            const auto conflict = store.save (local, &revision);
            expect (conflict.failed());
            expectEquals (conflict.getErrorMessage(), I18n::tr ("library.configChanged"));
            expect (store.load (local, &revision).wasOk() && local.preloadTracks == 1);
            expect (file.deleteFile());
            expect (store.save (local, &revision).failed() && ! file.exists());
            expect (file.replaceWithText ("<MusicSources version=\"99\"/>"));
            expect (store.load (local, &revision).failed());
            expect (file.deleteFile());
            expect (store.save (external).wasOk());
            expect (store.save (local, &revision).failed());
        }

        beginTest ("Two writers sharing a revision cannot overwrite each other");
        {
            juce::TemporaryFile file (".xml");
            MusicSourceStore store (file.getFile());
            MusicSourceConfiguration initial;
            MusicSourceStore::Revision base;
            expect (store.save (initial).wasOk());
            expect (store.load (initial, &base).wasOk());
            std::promise<void> start;
            const auto write = [store, initial, base, ready = start.get_future().share()] (int tracks) mutable
            {
                initial.preloadTracks = tracks;
                ready.wait();
                return store.save (initial, &base).wasOk();
            };
            auto first = std::async (std::launch::async, write, 1);
            auto second = std::async (std::launch::async, write, 5);
            start.set_value();
            const bool savedFirst = first.get(), savedSecond = second.get();
            expect (savedFirst != savedSecond);
            MusicSourceConfiguration saved;
            expect (store.load (saved).wasOk());
            expectEquals (saved.preloadTracks, savedFirst ? 1 : 5);
        }

        beginTest ("Cache edits after a failed startup preserve recovered WebDAV, extensions and preferences");
        for (const bool preloadOnly : { false, true })
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            juce::ScopeGuard cleanup { [&] { root.deleteRecursively(); } };
            expect (root.createDirectory().wasOk());
            const auto file = root.getChildFile ("sources.xml");
            const MusicSourceStore store (file);
            const juce::String unsupported = "<MusicSources version=\"99\"/>";
            expect (file.replaceWithText (unsupported));
            PluginScannerConfiguration scanner;
            scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
            PlayerController player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"),
                                     root.getChildFile ("audio"), store);
            auto& service = player.musicSources();
            constexpr juce::int64 budget = 512 * 1024 * 1024;
            const auto measureWithConfigurationError = [&] (const juce::String& expected)
            {
                expectEquals (service.view().configurationError, expected);
                service.inspectAudioCache();
                expectEquals (service.view().configurationError, expected);
                const auto end = juce::Time::getMillisecondCounterHiRes() + 5000;
                while (service.view().busy && juce::Time::getMillisecondCounterHiRes() < end)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                expect (! service.view().busy && service.view().cacheUsage.has_value());
                expect (service.view().error.isEmpty(), service.view().error);
                expectEquals (service.view().configurationError, expected);
            };
            expectEquals (service.view().error, I18n::tr ("library.configUnsupported"));
            measureWithConfigurationError (I18n::tr ("library.configUnsupported"));
            expect (service.setAudioCacheBudget (budget).failed());
            expectEquals (file.loadFileAsString(), unsupported);
            expect (file.deleteFile());
            expect (service.setArtworkCacheBudget (0).failed() && ! file.exists());

            MusicSourceConfiguration backup;
            backup.webDavConnections.push_back ({ "saved", "Music", "https://example.test/dav", {}, "sam", "kept-credential" });
            auto& extension = backup.importedSources.emplace_back();
            extension.id = "source";
            extension.name = "Extension";
            extension.scriptFile = root.getChildFile ("fixture.js");
            extension.digest = "fixture";
            extension.providers["sessions"] = { "Sessions", { "resolve" }, { "flac" } };
            backup.preferences["sessions"] = { {}, extension.id, "flac", MusicSourcePreference::lrclib };
            backup.cacheCurrentTrack = false;
            backup.preloadTracks = 5;
            backup.artworkCacheBudget = 64 * 1024 * 1024;
            expect (store.save (backup).wasOk());
            const auto restored = file.loadFileAsString();
            expect (service.saveConnection ({ {}, "Unrelated", "https://example.test/other", {}, {}, {} }).failed());
            expectEquals (file.loadFileAsString(), restored);
            const auto edit = preloadOnly ? service.setAudioCachePolicy (std::nullopt, 3) : service.setAudioCacheBudget (budget);
            expect (edit.wasOk(), edit.getErrorMessage());
            expect (service.view().configurationError.isEmpty());
            const auto& live = service.view().configuration;
            expect (live.webDavConnections.size() == 1 && live.webDavConnections.front().id == "saved");
            expect (live.importedSources.size() == (MusicSourceRuntime::available ? 1u : 0u));
            expect (live.preferences.contains ("sessions") == MusicSourceRuntime::available);
            MusicSourceConfiguration saved;
            expect (store.load (saved).wasOk());
            expect (saved.webDavConnections.size() == 1 && saved.webDavConnections.front().credentialId == "kept-credential");
            expect (saved.importedSources.size() == 1 && saved.importedSources.front().providers == extension.providers);
            expect (saved.preferences.contains ("sessions") && saved.preferences.at ("sessions").playback == extension.id
                    && saved.preferences.at ("sessions").quality == "flac" && saved.preferences.at ("sessions").lyrics == MusicSourcePreference::lrclib);
            expectEquals (saved.audioCacheBudget, preloadOnly ? backup.audioCacheBudget : budget);
            expectEquals (saved.artworkCacheBudget, backup.artworkCacheBudget);
            expect (! saved.cacheCurrentTrack && saved.preloadTracks == (preloadOnly ? 3 : 5));
            expect (service.setAudioCachePolicy (true, std::nullopt).wasOk());
            expect (store.load (saved).wasOk() && saved.cacheCurrentTrack && saved.preloadTracks == (preloadOnly ? 3 : 5));

            if (saved.webDavConnections.empty()) { expect (false); continue; }
            juce::MemoryBlock previous;
            expect (file.loadFileAsData (previous));
            saved.webDavConnections.front().name = "Externally updated";
            expect (store.save (saved).wasOk());
            const auto replacement = file.loadFileAsString();
            expect (service.removeConnection ("saved").failed());
            expect (service.setAudioCachePolicy (false, 0).failed());
            expectEquals (service.view().error, I18n::tr ("library.configChanged"));
            {
                const auto previousLanguage = I18n::currentLanguage();
                juce::ScopeGuard restoreLanguage { [previousLanguage] { I18n::setLanguage (previousLanguage); } };
                I18n::setLanguage (I18n::Language::simplifiedChinese);
                expectEquals (service.view().error, I18n::tr ("library.configChanged"));
                expectEquals (service.view().configurationError, service.view().error);
                expect (! service.feedbackFormatter());
                expect (service.removeConnection ("unknown").failed());
                expectEquals (service.view().error, I18n::tr ("library.unknownWebDAVConnectionMessage"));
                measureWithConfigurationError (I18n::tr ("library.configChanged"));
            }
            expectEquals (service.view().configurationError, I18n::tr ("library.configChanged"));
            expectEquals (file.loadFileAsString(), replacement);
            expect (file.replaceWithData (previous.getData(), previous.getSize()));
            expect (service.setAudioCachePolicy (false, 0).wasOk());
            expect (service.view().configurationError.isEmpty());
        }

        beginTest ("Remote library records use provider identities and retain their IDs on refresh");
        {
            MusicLibrary library;
            auto first = catalogTrack ("123", "First");
            const auto id = library.upsertTrack (first);
            const auto second = library.upsertTrack (catalogTrack ("456", "Second"));
            expect (id.isNotEmpty() && second.isNotEmpty() && id != second);
            expectEquals (static_cast<int> (library.getTracks().size()), 2);
            first.title = "Updated title";
            first.id = juce::Uuid().toString();
            expectEquals (library.upsertTrack (first), id);
            if (const auto* restored = library.getTrack (id))
                expectEquals (restored->title, first.title);
            expect (library.findTrackByFile ({}) == nullptr);
            expect (! library.replaceTrack (id, catalogTrack ("456", "Collision")));
        }

        beginTest ("Remote queue occurrences retain separate IDs and bypass local file restoration");
        {
            PlayerAppState state;
            auto remote = catalogTrack ("123", "Remote");
            remote.artworkUrl = "https://covers.example.test/cover.jpg";
            remote.file = juce::File ("/private/audio-cache/temporary.wav");
            const auto oldLocal = juce::File ("/music/legacy.wav");
            state.playlist.addTrack (remote);
            state.playlist.addTrack (remote);
            state.playlist.addTrack ({ oldLocal, "Local", 12.3 });
            state.playlist.selectTrack (1);
            auto tree = AppStateStore::toValueTree (state);
            auto records = tree.getChildWithName ("MusicLibrary").getChildWithName ("Tracks");
            if (auto source = records.getChild (0).getChildWithName ("Source"); source.isValid())
            {
                source.setProperty ("url", "https://audio.example.test/song?secret=temporary", nullptr);
                source.setProperty ("password", "secret", nullptr);
            }
            auto restored = AppStateStore::fromValueTree (tree);
            expectEquals (restored.playlist.size(), 3);
            if (const auto* selected = restored.playlist.getSelectedTrack())
                expectEquals (selected->id, state.playlist.getTrack (1)->id);
            if (restored.playlist.size() != 3) return;
            const auto* first = restored.playlist.getTrack (0);
            const auto* duplicate = restored.playlist.getTrack (1);
            expect (first->id != duplicate->id && first->libraryId == duplicate->libraryId);
            expect (first->file == juce::File {} && first->source.isRemote());
            expectEquals (first->source.itemId, remote.source.itemId);
            expectEquals (first->artworkUrl, remote.artworkUrl);
            expect (restored.playlist.getTrack (2)->file == oldLocal);
            const auto exported = AppStateStore::toValueTree (restored);
            const auto savedRecord = exported.getChildWithName ("MusicLibrary")
                                             .getChildWithName ("Tracks").getChild (0);
            const auto savedSource = savedRecord.getChildWithName ("Source");
            expect (! savedRecord.hasProperty ("path") && ! savedSource.hasProperty ("url")
                    && ! savedSource.hasProperty ("password"));
            const auto sharedId = first->libraryId;
            juce::StringArray warnings;
            expect (prepareLibraryRestore (restored.library, restored.playlist, {}, nullptr, warnings));
           #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
            constexpr bool playable = true;
           #else
            constexpr bool playable = false;
           #endif
            expect (restored.playlist.getTrack (0)->available == playable);
            expect (restored.playlist.getTrack (1)->available == playable);
            expect (restored.library.getTrack (sharedId)->available == playable);
            expect (! restored.playlist.getTrack (2)->available);
        }

        beginTest ("Legacy local files survive current state roundtrip");
        {
            PlayerAppState state;
            const auto file = juce::File ("/music/older.wav");
            state.playlist.addTrack ({ file, "Older", 2.0 });
            auto legacy = AppStateStore::toValueTree (state);
            legacy.setProperty ("schemaVersion", 15, nullptr);
            const auto migrated = AppStateStore::fromValueTree (legacy);
            const auto roundtrip = AppStateStore::fromValueTree (AppStateStore::toValueTree (migrated));
            expectEquals (roundtrip.playlist.size(), 1);
            if (const auto* track = roundtrip.playlist.getTrack (0))
                expect (track->file == file && ! track->source.isRemote());
        }

        beginTest ("WebDAV resource identity keeps escaped slash and connection scope");
        {
            TrackSource first;
            first.kind = TrackSource::Kind::webdav;
            first.connectionId = "personal";
            first.path = "Music/%e6%9b%b2%2fDemo.flac";
            auto second = first;
            second.path = juce::String::fromUTF8 ("Music/曲%2FDemo.flac");
            expectEquals (first.identity(), second.identity());
            second.path = juce::String::fromUTF8 ("Music/曲/Demo.flac");
            expect (first.identity() != second.identity());
            second = first;
            second.connectionId = "studio";
            expect (first.identity() != second.identity());
            second.path = "Music/a%2F%2e%2e%2Fb";
            expect (second.identity().isEmpty());
            second.path = "Music/%2E%2e/away.flac";
            expect (second.identity().isEmpty());
            second.path = "Music/%FF.flac";
            expect (second.identity().isEmpty());
        }

        beginTest ("A WebDAV record restores its path and cache validators without a local file");
        {
            PlayerAppState state;
            TrackItem track;
            track.source.kind = TrackSource::Kind::webdav;
            track.source.connectionId = "account";
            track.source.path = juce::String::fromUTF8 ("音乐%2fA.flac");
            track.source.etag = "W/\"version\"";
            track.source.sizeBytes = 1024;
            track.source.modifiedAtMs = 784111777000;
            track.artworkUrl = "https://covers.example.test/artwork?signature=private";
            state.playlist.addTrack (track);
            const auto restored = AppStateStore::fromValueTree (AppStateStore::toValueTree (state));
            expectEquals (restored.playlist.size(), 1);
            if (const auto* saved = restored.playlist.getTrack (0))
            {
                expectEquals (saved->source.identity(), track.source.identity());
                expectEquals (saved->source.path, juce::String ("%E9%9F%B3%E4%B9%90%2FA.flac"));
                expectEquals (saved->source.etag, track.source.etag);
                expectEquals (saved->source.sizeBytes, track.source.sizeBytes);
                expectEquals (saved->source.modifiedAtMs, track.source.modifiedAtMs);
                expect (saved->file == juce::File {} && saved->artworkUrl.isEmpty());
            }
        }

        beginTest ("Account metadata is scoped to a supported playlist provider and validated on reopen");
        {
            const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile ("moonwake-accounts-" + juce::Uuid().toString());
            juce::ScopeGuard cleanup { [&] { folder.deleteRecursively(); } };
            const auto file = folder.getChildFile ("sources.xml");
            const MusicSourceStore store (file);
            MusicSourceConfiguration configured;
            auto& source = configured.importedSources.emplace_back();
            source.id = "source";
            source.name = "Archive";
            source.digest = "fixture-digest";
            source.scriptFile = folder.getChildFile ("source.js");
            source.allowInsecureHttp = true;
            auto& library = source.providers["library"];
            library = { "Library", { "collections", "playlist" }, {},
                        { "https://example.test/music/v1", "desktop", "playlists.read user:read" } };
            source.providers["other"] = { "Other", { "collections", "playlist" }, {},
                                           { "https://archive.example.test", "public-client", {} } };
            expect (store.save (configured).wasOk());
            MusicSourceConfiguration restored;
            expect (store.load (restored).wasOk());
            expect (restored.importedSources.size() == 1 && restored.importedSources.front().providers == source.providers);
            restored.webDavConnections.push_back ({ "archive", "Archive", "https://archive.example.test/dav" });
            expect (store.save (restored).wasOk());
            restored = {};
            expect (store.load (restored).wasOk());
            expect (restored.webDavConnections.size() == 1 && restored.importedSources.size() == 1
                    && restored.importedSources.front().providers == source.providers);
           #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
            expect (library.hasValidAccount (source.protocol));
           #else
            expect (! library.hasValidAccount (source.protocol));
           #endif
            const auto original = library.account;
            for (const auto* url : { "http://example.test", "https://user@example.test", "https://example.test?key=value",
                                     "https://example.test/#part", "https://example.test/../v1", "https://example.test//v1",
                                     "https://example.test/api%2Fv1", "https://example.test/%2e%2e", "https://example.test:70000" })
            {
                library.account.serviceUrl = url;
                expect (store.save (configured).failed());
            }
            library.account = original;
            source.protocol = MusicSourceProtocol::lxDesktop;
            expect (store.save (configured).failed());
            source.protocol = MusicSourceProtocol::moonwake1;
            library.actions.removeString ("playlist");
            expect (store.save (configured).failed());
            auto xml = juce::XmlDocument::parse (file);
            if (! xml) { expect (false); return; }
            auto* imported = xml->getChildByName ("ImportedSource");
            auto* provider = imported ? imported->getChildByName ("Provider") : nullptr;
            auto* account = provider ? provider->getChildByName ("Account") : nullptr;
            if (! account) { expect (false); return; }
            account->setAttribute ("accessToken", "private");
            expect (xml->writeTo (file));
            expect (store.load (restored).failed());
            account->removeAttribute ("accessToken");
            account->setAttribute ("serviceUrl", "http://example.test");
            expect (xml->writeTo (file));
            expect (store.load (restored).failed());
            expect (restored.importedSources.size() == 1 && restored.importedSources.front().providers.at ("library").account == original);
        }

        beginTest ("Stored account capabilities retain the provider mode and reject unsupported declarations");
        {
            juce::TemporaryFile file (".xml");
            const MusicSourceStore store (file.getFile());
            MusicSourceConfiguration configured, restored;
            auto& source = configured.importedSources.emplace_back();
            source.id = "catalogue";
            source.name = "Catalogue";
            source.digest = "fixture";
            source.scriptFile = file.getFile().withFileExtension ("js");
            auto& adapter = source.providers["adapter"];
            adapter = { "Adapter", { "collections", "playlist" }, {}, { "https://example.test", {}, {}, true } };
            adapter.account.capabilities = { "login", "account", "playlists", "daily", "liked", "recommendations", "logout" };
            auto& device = source.providers["device"];
            device = { "Device", { "collections", "playlist" }, {}, { "https://example.test", "desktop", {} } };
            device.account.capabilities = { "login", "playlists", "logout" };
            auto& website = source.providers["website"];
            website = { "Website", { "collections", "playlist" }, {}, { "https://example.test", {}, {} } };
            website.account.website.page = "/";
            website.account.website.listClass = "library";
            website.account.website.dailyPage = "/daily";
            website.account.capabilities = { "login", "playlists", "liked", "daily", "logout" };
            auto& legacy = source.providers["website-legacy"];
            legacy = website;
            legacy.account.capabilities.clear();
            legacy.account.website.likedPage = "/likes";
            const auto saved = store.save (configured);
            if (saved.failed()) { expect (false, saved.getErrorMessage()); return; }
            expect (store.load (restored).wasOk());
            expect (restored.importedSources.size() == 1 && restored.importedSources.front().providers == source.providers);

            device.account.capabilities.add ("account");
            expect (store.save (configured).failed());
            device.account.capabilities.removeString ("account");
            for (const auto* unsupported : { "account", "recommendations" })
            {
                website.account.capabilities.add (unsupported);
                expect (store.save (configured).failed());
                website.account.capabilities.removeString (unsupported);
            }
            website.account.website.dailyPage.clear();
            expect (store.save (configured).failed());
            website.account.website.dailyPage = "/daily";
            auto listsOnly = website.account;
            listsOnly.capabilities = { "login", "playlists", "logout" };
            expect (! listsOnly.isValid());
            listsOnly.website.dailyPage.clear();
            listsOnly.website.saved = { { "123", "Archive" } };
            expect (listsOnly.isValid());
            listsOnly.website.likedPage = "/likes";
            expect (! listsOnly.isValid());

            auto xml = juce::XmlDocument::parse (file.getFile());
            auto* imported = xml ? xml->getChildByName ("ImportedSource") : nullptr;
            auto* provider = imported ? imported->getChildByName ("Provider") : nullptr;
            auto* account = provider ? provider->getChildByName ("Account") : nullptr;
            if (! account) { expect (false); return; }
            for (const auto* invalid : { "", "login|playlists", "login|playlists|logout|login", "login|playlists|logout|extra" })
            {
                account->setAttribute ("capabilities", invalid);
                expect (xml->writeTo (file.getFile()));
                expect (store.load (restored).failed());
            }
            expect (restored.importedSources.size() == 1 && restored.importedSources.front().providers == source.providers);
        }

        beginTest ("Website controls round-trip in v9 and newer unsupported versions leave the configuration intact");
        {
            juce::TemporaryFile file (".xml");
            const MusicSourceStore store (file.getFile());
            MusicSourceConfiguration configured, restored;
            auto& source = configured.importedSources.emplace_back();
            source.id = "catalogue";
            source.name = "Catalogue";
            source.digest = "fixture";
            source.scriptFile = file.getFile().withFileExtension ("js");
            auto& website = source.providers["website"];
            website = { "Website", { "collections", "playlist" }, {}, { "https://example.test", {}, {} } };
            website.account.capabilities = { "login", "playlists", "logout" };
            auto& panel = website.account.website;
            panel.page = "/";
            panel.listClass = "library";
            expect (store.save (configured).wasOk());
            auto xml = juce::XmlDocument::parse (file.getFile());
            expect (xml && xml->getIntAttribute ("version") == 8);
            expect (store.load (restored).wasOk());

            panel.loginButtonClass = "login-button";
            panel.scanButtonClass = "scan-button";
            panel.loginPanelClass = "login-panel";
            panel.libraryLinkClass = "library-link";
            panel.paginationClass = "pagination";
            expect (store.save (configured).wasOk());
            xml = juce::XmlDocument::parse (file.getFile());
            if (! xml) { expect (false); return; }
            expectEquals (xml->getIntAttribute ("version"), 9);
            expect (store.load (restored).wasOk());
            expect (restored.importedSources.size() == 1 && restored.importedSources.front().providers == source.providers);

            xml->setAttribute ("version", 10);
            expect (xml->writeTo (file.getFile()));
            const auto original = file.getFile().loadFileAsString();
            const auto result = store.load (restored);
            expect (result.failed());
            expectEquals (result.getErrorMessage(), I18n::tr ("library.configUnsupported"));
            const auto write = store.save (configured);
            expect (write.failed());
            expectEquals (write.getErrorMessage(), I18n::format ("library.configKept", {{ "reason", result.getErrorMessage() }}));
            expect (restored.importedSources.size() == 1 && restored.importedSources.front().providers == source.providers);
            expectEquals (file.getFile().loadFileAsString(), original);
        }

        beginTest ("Website libraries upgrade numeric playlists and retain ordered tracks and local profiles");
        {
            juce::TemporaryFile file (".xml");
            const MusicSourceStore store (file.getFile());
            auto legacy = juce::XmlDocument::parse (R"XML(
                <MusicSources version="6">
                  <ImportedSource id="catalogue" name="Catalogue" digest="fixture" protocol="moonwake1">
                    <Provider id="library" name="Library">
                      <Action id="collections"/><Action id="playlist"/>
                      <Website serviceUrl="https://example.test" page="/" routes="/lists/" idPrefix="set-">
                        <Playlist id="set-007" name="Archive"/>
                      </Website>
                    </Provider>
                  </ImportedSource>
                </MusicSources>)XML");
            if (! legacy) { expect (false); return; }
            legacy->getChildByName ("ImportedSource")->setAttribute ("scriptPath", file.getFile().withFileExtension ("js").getFullPathName());
            expect (legacy->writeTo (file.getFile()));
            MusicSourceConfiguration configured;
            if (store.load (configured).failed() || configured.importedSources.empty()) { expect (false); return; }
            auto& library = configured.importedSources.front().providers.at ("library");
            auto& web = library.account.website;
            expect (web.saved == WebsitePlaylists::Items { { "set-007", "Archive" } } && web.profileID.isEmpty());
            web.saved.push_back ({ "set-A9_b-c", "Road trip" });
            expect (store.save (configured).failed());
            web.idFormat = "alphanumeric";
            web.loginClass = "account-name";
            web.libraryPage = "/#/library";
            web.dailyPage = "/today";
            web.likedPage = "/liked";
            web.savedPage = "/saved";
            web.profileID = juce::Uuid().toString();
            web.routes.clear();
            web.listClass = "playlist-group";
            web.trackRoutes = { "/song?id=", "/songs/" };
            web.saved.back().category = "Created";
            web.saved.back().tracks = { "0007", "S-a_1", "0007" };
            web.saved.push_back ({ "set-9", "Other", {}, "Saved" });
            web.saved.push_back ({ "web.daily", "Today", { "23" }, "Daily picks" });
            web.saved.push_back ({ "web.liked", "Favourites", { "9", "9" }, "Liked" });
            expect (store.save (configured).failed());
            library.actions.add ("details");
            const auto result = store.save (configured);
            expect (result.wasOk(), result.getErrorMessage());
            const auto valid = web;
            const auto reject = [&] (auto change)
            {
                change (web);
                expect (store.save (configured).failed());
                web = valid;
            };
            reject ([] (auto& w) { w.saved.back().tracks.clear(); });
            reject ([] (auto& w) { w.likedPage.clear(); });
            reject ([] (auto& w) { w.dailyPage.clear(); });
            reject ([] (auto& w) { w.saved.front().id = "set-000"; });
            reject ([] (auto& w) { w.saved.front().id = "web.unknown"; });
            reject ([] (auto& w) { w.saved.front().category = "Other"; });
            reject ([] (auto& w) { w.saved.front().tracks.add ("1|2"); });
            reject ([] (auto& w) { w.trackRoutes.clear(); });
            MusicSourceConfiguration restored;
            expect (store.load (restored).wasOk());
            expect (restored.importedSources.size() == 1 && restored.importedSources.front().providers.at ("library") == library);
            auto xml = juce::XmlDocument::parse (file.getFile());
            if (! xml || ! xml->getChildByName ("ImportedSource")) { expect (false); return; }
            auto* provider = xml->getChildByName ("ImportedSource")->getChildByName ("Provider");
            auto* website = provider ? provider->getChildByName ("Website") : nullptr;
            if (! website) { expect (false); return; }
            website->setAttribute ("profileID", "invalid");
            expect (xml->writeTo (file.getFile()));
            expect (store.load (restored).failed());
            expect (restored.importedSources.size() == 1 && restored.importedSources.front().providers.at ("library") == library);
        }

        beginTest ("WebDAV rejects account-scoped credentials without losing a valid connection");
        {
            const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            juce::ScopeGuard cleanup { [&] { folder.deleteRecursively(); } };
            const auto file = folder.getChildFile ("sources.xml");
            const MusicSourceStore store (file);
            const auto originalId = juce::Uuid().toString();
            MusicSourceConfiguration config, restored;
            config.webDavConnections.push_back ({ "music", "Music", "https://example.test/dav", {}, "sam", originalId });
            expect (store.save (config).wasOk());
            const auto privateKey = "music-account:" + juce::String::repeatedString ("a", 64);
            config.webDavConnections.front().credentialId = privateKey;
            expect (store.save (config).failed());
            expect (store.load (restored).wasOk());
            auto xml = juce::XmlDocument::parse (file);
            auto* webDav = xml ? xml->getChildByName ("WebDav") : nullptr;
            if (! webDav) { expect (false); return; }
            webDav->setAttribute ("credentialId", privateKey);
            expect (xml->writeTo (file));
            expect (store.load (restored).failed());
            expect (restored.webDavConnections.size() == 1 && restored.webDavConnections.front().credentialId == originalId);
        }

        beginTest ("Source configuration persists credential references and provider capabilities atomically");
        {
            const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile ("moonwake-test-sources-" + juce::Uuid().toString());
            const auto file = folder.getChildFile ("sources.xml");
            const MusicSourceStore store (file);
            MusicSourceConfiguration configured;
            configured.webDavConnections.push_back ({
                "connection", "Personal Music", "https://example.test/webdav",
                "/home/music", "sam", "credential-key"
            });
            ImportedMusicSource script;
            script.id = "source";
            script.name = "Local script";
            script.author = "Author";
            script.version = "1.2.3";
            script.scriptFile = folder.getChildFile ("source.js");
            script.digest = "fixture-digest";
            script.enabled = true;
            expect (! script.allowInsecureHttp);
            script.allowInsecureHttp = true;
            script.providers["sessions"] = { "Sessions", { "search", "resolve" }, { "128k", "flac" } };
            script.providers["performances"] = { "Recordings", { "resolve" }, { "320k" } };
            configured.importedSources.push_back (script);

            expect (store.save (configured).wasOk());
            MusicSourceConfiguration restored;
            expect (store.load (restored).wasOk());
            expectEquals (static_cast<int> (restored.webDavConnections.size()), 1);
            if (! restored.webDavConnections.empty())
            {
                const auto& connection = restored.webDavConnections.front();
                expectEquals (connection.credentialId, juce::String ("credential-key"));
                expectEquals (connection.baseUrl, configured.webDavConnections.front().baseUrl);
                expectEquals (connection.rootPath, configured.webDavConnections.front().rootPath);
                expectEquals (connection.username, configured.webDavConnections.front().username);

                TrackItem song;
                song.source.kind = TrackSource::Kind::webdav;
                song.source.connectionId = connection.id;
                song.source.path = "album/song.flac";
                MusicLibrary library;
                const auto libraryId = library.upsertTrack (std::move (song));
                const auto* saved = library.getTrack (libraryId);
                expect (saved != nullptr && saved->source.connectionId == connection.id);
            }
            expectEquals (static_cast<int> (restored.importedSources.size()), 1);
            if (! restored.importedSources.empty())
            {
                const auto& source = restored.importedSources.front();
                expect (source.enabled && source.scriptFile == script.scriptFile && source.allowInsecureHttp);
                expectEquals (source.digest, script.digest);
                expect (source.providers == script.providers && source.protocol == script.protocol);
            }

            const auto previous = file.loadFileAsString();
            if (auto legacy = juce::XmlDocument::parse (file))
            {
                legacy->setAttribute ("version", 1);
                auto* imported = legacy->getChildByName ("ImportedSource");
                imported->removeAttribute ("protocol");
                imported->removeAttribute ("allowInsecureHttp");
                for (auto* provider : imported->getChildIterator())
                {
                    provider->removeAttribute ("name");
                    provider->deleteAllChildElementsWithTagName ("Action");
                }
                expect (legacy->writeTo (file));
                MusicSourceConfiguration migrated;
                expect (store.load (migrated).wasOk());
                if (! migrated.importedSources.empty())
                {
                    const auto& source = migrated.importedSources.front();
                    expect (source.protocol == MusicSourceProtocol::lxDesktop);
                    expect (! source.allowInsecureHttp);
                    expect (source.providers.at ("performances").actions == juce::StringArray { "resolve" });
                    expect (source.providers.at ("performances").qualities == script.providers.at ("performances").qualities);
                }
                expect (file.replaceWithText (previous));
            }
            auto invalidId = configured;
            invalidId.webDavConnections.front().id = "Living Room";
            expect (store.save (invalidId).failed());
            expectEquals (file.loadFileAsString(), previous);

            configured.webDavConnections.front().baseUrl = "https://sam:password@example.test/webdav";
            expect (store.save (configured).failed());
            expectEquals (file.loadFileAsString(), previous);
            if (auto corrupted = juce::XmlDocument::parse (file))
            {
                corrupted->setAttribute ("version", 99);
                expect (corrupted->writeTo (file));
                expect (store.load (restored).failed());
                expectEquals (static_cast<int> (restored.webDavConnections.size()), 1);
            }
            expect (deleteTestDirectory (folder));
        }

#if JUCE_MAC
        beginTest ("PROPFIND collects namespaced properties, escaped leaves and directory entries");
        {
            const auto xml = directoryXml (R"(
                <response xmlns="DAV:">
                    <href>/gateway/%E6%9B%B2%E5%BA%93/%E9%9F%B3%E4%B9%90%2fMix%25+Take.flac</href>
                    <propstat><prop><getcontentlength>999</getcontentlength></prop>
                        <status>HTTP/1.1 404 Not Found</status></propstat>
                    <propstat><prop><resourcetype/><getcontentlength>1234</getcontentlength></prop>
                        <status>HTTP/1.1 200 OK</status></propstat>
                    <propstat><prop><getetag>&quot;abc&quot;</getetag>
                        <getlastmodified>Sun, 06 Nov 1994 08:49:37 GMT</getlastmodified></prop>
                        <status>HTTP/1.1 200 OK</status></propstat>
                </response>
                <D:response><D:href>/gateway/%E6%9B%B2%E5%BA%93/Live%20Sets/</D:href>
                    <D:propstat><D:prop><D:resourcetype><D:collection/></D:resourcetype></D:prop>
                    <D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>
            )");
            LoopbackHttp server (LoopbackHttp::reply ("207 Multi-Status", xml));
            const auto listing = fetchListing (server);
            expect (server.waitForRequest().startsWith (juce::String ("PROPFIND ") + pathToRoot + " HTTP/"));
            expect (listing.error.isEmpty(), listing.error);
            expectEquals (static_cast<int> (listing.entries.size()), 2);
            if (listing.entries.size() == 2)
            {
                const auto& file = listing.entries[0];
                expectEquals (file.path, juce::String ("%E9%9F%B3%E4%B9%90%2FMix%25+Take.flac"));
                expectEquals (file.displayName, juce::String::fromUTF8 ("音乐/Mix%+Take.flac"));
                expect (! file.directory);
                expectEquals (file.sizeBytes, juce::int64 (1234));
                expectEquals (file.etag, juce::String ("\"abc\""));
                expectEquals (file.modifiedAtMs, juce::int64 (784111777000));
                expect (listing.entries[1].directory);
                expectEquals (listing.entries[1].path, juce::String ("Live%20Sets"));
                LoopbackHttp media (LoopbackHttp::reply ("200 OK", "audio"));
                SourceHttpRequest download;
                download.url = WebDavClient::resourceUrl (localConnection (media), file.path);
                expectEquals (download.url.toString (true), media.address() + pathToRoot + file.path);
                expectEquals (fetchHttp (download).status, 200);
                expect (media.waitForRequest().startsWith (juce::String ("GET ") + pathToRoot + file.path + " HTTP/"));
            }
        }

        beginTest ("Empty WebDAV directories, authorization failures and unsafe hrefs are distinct results");
        {
            const LoopbackHttp empty (LoopbackHttp::reply ("207 Multi-Status", directoryXml ({})));
            const auto emptyListing = fetchListing (empty);
            expect (emptyListing.error.isEmpty() && emptyListing.entries.empty(), emptyListing.error);

            const LoopbackHttp denied (LoopbackHttp::reply ("401 Unauthorized", "Unauthorized"));
            const auto deniedListing = fetchListing (denied);
            expect (deniedListing.error.contains ("401") && deniedListing.entries.empty(), deniedListing.error);

            const auto xml = directoryXml (R"(<D:response><D:href>/gateway/foreign/song.flac</D:href></D:response>)");
            const LoopbackHttp unsafe (LoopbackHttp::reply ("207 Multi-Status", xml));
            const auto unsafeListing = fetchListing (unsafe);
            expect (unsafeListing.error.isNotEmpty() && unsafeListing.entries.empty());
            expect (WebDavClient::resourceUrl (localConnection (unsafe), "%2e%2e/foreign/song.flac").isEmpty());

            const auto dtd = R"(<!DOCTYPE D:multistatus [<!ENTITY track "forbidden">]>)";
            const LoopbackHttp entity (LoopbackHttp::reply ("207 Multi-Status", dtd + directoryXml ({})));
            const auto entityListing = fetchListing (entity);
            expect (entityListing.error.isNotEmpty() && entityListing.entries.empty());
        }

        beginTest ("WebDAV rejects a filename with an invalid UTF-8 continuation byte");
        {
            const auto xml = directoryXml (R"(
                <D:response><D:href>/gateway/%E6%9B%B2%E5%BA%93/%C3%41.flac</D:href>
                    <D:propstat><D:prop><D:resourcetype/></D:prop>
                    <D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>
            )");
            const LoopbackHttp server (LoopbackHttp::reply ("207 Multi-Status", xml));
            const auto listing = fetchListing (server);
            expect (listing.error.isNotEmpty() && listing.entries.empty());
        }

        beginTest ("HTTP redirect preserves public Range and drops origin credentials");
        {
            LoopbackHttp destination (LoopbackHttp::reply ("206 Partial Content", "range"));
            LoopbackHttp redirect (LoopbackHttp::reply ("302 Found", "",
                "Location: " + destination.address() + "/track\r\n"));
            SourceHttpRequest request;
            request.url = juce::URL::createWithoutParsing (redirect.address() + "/song");
            request.headers.set ("Authorization", "Bearer secret");
            request.headers.set ("X-Source-Token", "other-secret");
            request.headers.set ("Range", "bytes=0-4");
            const auto response = fetchHttp (request);
            expect (response.error.isEmpty(), response.error);
            expectEquals (response.status, 206);
            expectEquals (response.bytes.toString(), juce::String ("range"));
            const auto first = redirect.waitForRequest().toLowerCase();
            const auto next = destination.waitForRequest().toLowerCase();
            expect (first.contains ("authorization: bearer secret"));
            expect (next.contains ("range: bytes=0-4"));
            expect (! next.contains ("authorization:"), "Authorization reached the redirect target.");
            expect (! next.contains ("x-source-token:"), "The custom authentication header reached the redirect target.");
        }

        beginTest ("HTTP bounds the body and cancels a request whose response is stalled");
        {
            const LoopbackHttp oversized (LoopbackHttp::reply ("200 OK", juce::String::repeatedString ("data", 32)));
            SourceHttpRequest request;
            request.url = juce::URL::createWithoutParsing (oversized.address());
            request.maxResponseBytes = 17;
            const auto limited = fetchHttp (request);
            expectEquals (limited.status, 200);
            expect (limited.error.isNotEmpty() && limited.bytes.isEmpty());

            LoopbackHttp stalled ([] (juce::StreamingSocket& socket)
            {
                if (socket.waitUntilReady (true, 2500) == 1)
                {
                    char unused = 0;
                    socket.read (&unused, 1, false);
                }
            });
            request.url = juce::URL::createWithoutParsing (stalled.address());
            request.timeoutMs = 5000;
            std::atomic_bool cancelled { false };
            const auto start = juce::Time::getMillisecondCounterHiRes();
            auto response = std::async (std::launch::async, [&]
            {
                return SourceHttp::request (request, &cancelled);
            });
            expect (stalled.waitForRequest().isNotEmpty());
            cancelled = true;
            const auto stopped = response.get();
            expect (stopped.error.isNotEmpty() && stopped.status == 0 && stopped.bytes.isEmpty());
            expect (juce::Time::getMillisecondCounterHiRes() - start < 2000.0);
        }
#endif
    }
};

MusicSourceTests musicSourceTests;
}
