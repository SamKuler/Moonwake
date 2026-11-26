#include "library/OnlineMusicCatalog.h"

class OnlineMusicCatalogTests final : public juce::UnitTest
{
public:
    OnlineMusicCatalogTests() : UnitTest ("OnlineMusicCatalog") {}
    void runTest() override
    {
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
    }
};
static OnlineMusicCatalogTests onlineMusicCatalogTests;

#if JUCE_MAC
#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/WavServer.h"
#include <sys/stat.h>
#include "fixtures/LoopbackHttp.h"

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

class SourceOperationsTests final : public juce::UnitTest
{
public:
    SourceOperationsTests() : UnitTest ("OnlineMusicCatalog source operations") {}
    void runTest() override
    {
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
        const auto fixtures = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/sources");
        auto script = root.getChildFile ("source.js");
        auto code = fixtures.getChildFile ("managed-catalogue.js").loadFileAsString()
            .replace ("AUDIO_URL", base + "/music.wav").replace ("ART_URL", image.address());
        expect (script.replaceWithText (code));
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceConfiguration savedConnections;
        savedConnections.webDavConnections.push_back ({"bound", "Bound", "https://original.invalid", {}, "user", "test-reference"});
        expect (store.save (savedConnections).wasOk());
        MusicSourceRuntime runtime (juce::File (MOONWAKE_RUNNER_PATH));
        auto device = std::make_unique<LibraryAudioBackend>();
        auto* output = device.get();
        OfflineSourcePlayer player (std::move (device), {}, root.getChildFile ("covers"), root.getChildFile ("cache"), store, runtime);
        const int initialSetupChanges = output->setupChanges;
        auto& api = player.musicSources();
        const auto completed = [&]
        {
            expect (await ([&] { return ! api.view().busy; }));
            expect (api.view().error.isEmpty(), api.view().error);
            return api.view().error.isEmpty();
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
        beginTest ("Inspect and enable a managed script, page forward/back and suppress superseded searches");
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
        auto manual = root.getChildFile ("manual.lrc");
        manual.replaceWithText ("[00:00.00]Hand-timed");
        loaded.reset(); lyrics.importFile (track, manual, done);
        expect (await ([&] { return loaded.has_value(); }));
        loaded.reset(); api.loadLyrics (lyrics, track, done, true);
        expect (await ([&] { return loaded.has_value(); }));
        expect (loaded && loaded->document.lines.size() == 1 && loaded->document.lines.front().text == "Hand-timed");
        juce::String key;
        bool coverDone = false;
        api.loadArtwork (track, [&] (auto result, auto cached) { expect (result.wasOk(), result.getErrorMessage()); key = cached; coverDone = true; });
        expect (await ([&] { return coverDone; }));
        const auto libraryCover = player.resolveArtworkFile (key);
        expect (libraryCover.existsAsFile());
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
            expect (previousPreview.existsAsFile() && libraryCover.existsAsFile());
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
        api.inspectAudioCache (true); completed();
        expect (api.view().cacheUsage && api.view().cacheUsage->used > 0);
        auto lxFile = root.getChildFile ("lx.js");
        expect (lxFile.replaceWithText (juce::String (R"JS(/** @name Paired recording */
lx.on(lx.EVENT_NAMES.request, async ({source, action, info}) => {
    if (source !== 'performances' || action !== 'musicUrl' || info.musicInfo.songmid !== '01'
        || info.musicInfo.songid !== 11 || info.type !== '320k') throw Error('Wrong metadata')
    return 'AUDIO_URL'
})
lx.send(lx.EVENT_NAMES.inited, {sources:{performances:{type:'music',name:'Recording',actions:['musicUrl'],qualitys:['320k']}}})
)JS").replace ("AUDIO_URL", base + "/music.wav")));
        auto lx = install (lxFile);
        if (lx.isEmpty()) { expect (false, "Could not install LX fixture"); return; }
        expect (OnlineMusicCatalog::selected (api.view().configuration, "performances", true) == nullptr);
        expect (! OnlineMusicCatalog::supports (api.view().configuration.importedSources.back(), "performances", "search"));
        expect (api.selectSources ("performances", {native, lx, "320k"}).wasOk());
        play (track.id);
        MusicSourceConfiguration restarted;
        expect (store.load (restarted).wasOk());
        auto restored = std::async (std::launch::async, [&, restarted]
        {
            std::atomic_bool cancelled {false};
            ResolvedMusicResource resolved;
            return OnlineMusicCatalog (runtime).resolve (restarted, track.source, {}, cancelled, resolved).wasOk()
                && resolved.identity == track.source.identity() && resolved.url.toString (true) == base + "/music.wav";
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
        beginTest ("Disabling a resolver while its audio is buffering suppresses stale success");
        audio.hold = true;
        expect (player.playLibraryTracks ({track.id}));
        expect (api.setEnabled (lx, false).wasOk());
        audio.hold = false;
        expect (await ([&] { return ! player.getViewState().loading; }));
        expect (player.getViewState().remotePlaybackError.isNotEmpty());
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
        expect (api.removeConnection (connection).wasOk());
        expect (api.removeSource (native).wasOk());
    }
};
static SourceOperationsTests sourceOperationsTests;
}
#endif
