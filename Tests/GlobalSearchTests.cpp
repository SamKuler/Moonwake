#include <juce_core/juce_core.h>

#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/LoopbackHttp.h"
#include "fixtures/WavServer.h"
#include "library/WebDavLibraryImport.h"
#include "sources/SourceScriptLimits.h"

namespace
{
class SearchPlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
};

class GlobalSearchTests final : public juce::UnitTest
{
public:
    GlobalSearchTests() : UnitTest ("Global song search", "Sources") {}

    void runTest() override
    {
        beginTest ("Indexed files and WebDAV match immediately while extensions are disabled");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        WavServer audio;
        juce::WaitableEvent release, releaseOld;
        LoopbackHttp slow ([&] (auto& socket)
        {
            release.wait (8000);
            LoopbackHttp::reply ("200 OK", "ready") (socket);
        });
        LoopbackHttp obsolete ([&] (auto& socket)
        {
            releaseOld.wait (8000);
            LoopbackHttp::reply ("200 OK", "ready") (socket);
        });
        juce::ScopeGuard unblock ([&] { release.signal(); releaseOld.signal(); });
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* output = backend.get();
        SearchPlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile ("cache"),
                             MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File { MOONWAKE_RUNNER_PATH }));
        auto& api = player.musicSources();
        const auto& online = api.view();
        const auto& search = api.globalSearchView();
        const auto& queue = player.getPlaylist();
        const auto& library = player.getLibrary();
        const auto await = [this] (auto complete)
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 6000;
            while (juce::Time::getMillisecondCounterHiRes() < deadline)
            {
                if (complete()) return true;
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            }
            expect (false, "Operation did not complete.");
            return false;
        };
        const auto arrived = [&]
        {
            return std::none_of (search.sources.begin(), search.sources.end(), [] (const auto& item) { return item.loading; });
        };
        const auto install = [&] (const juce::String& code)
        {
            const auto file = root.getChildFile (juce::Uuid().toString() + ".js");
            expect (file.replaceWithText (code));
            api.inspect (file);
            if (! await ([&] { return ! online.busy; })) return juce::String {};
            expect (online.inspected.has_value(), online.error);
            if (! online.inspected) return juce::String {};
            const auto saved = api.acceptInspected();
            expect (saved.wasOk(), saved.getErrorMessage());
            return saved.wasOk() ? online.configuration.importedSources.back().id : juce::String {};
        };
        const auto source = install (juce::String (R"JS(
moonwake.register({name:'Studio', providers:[
    {id:'a', name:'Archive', actions:['search','resolve']},
    {id:'b', name:'Broadcast', actions:['search','resolve']},
    {id:'c', name:'Collection', actions:['search']},
    {id:'d', name:'Audio only', actions:['resolve']}
]}, async ({provider, action, params}) => {
    if (action === 'resolve') {
        if (params.id !== 'take' || params.publicMusicInfo?.origin !== provider) throw Error('Wrong version');
        return {url:'AUDIO_URL'};
    }
    if (params.type !== 'songs' || params.limit !== 50) throw Error('Unexpected request');
    if (provider === 'a' && ['Field','Old'].includes(params.query))
        await new Promise((resolve, reject) => moonwake.request(params.query === 'Field' ? 'SLOW_URL' : 'OLD_URL',
            {}, error => error ? reject(error) : resolve()));
    const song = {id:'take',title:params.query,artists:['Band'],album:'EP',durationSeconds:16,
                  publicMusicInfo:{origin:provider}};
    if (provider === 'c') return {items:params.query === 'Preview' ? [song] : Array(51).fill(song), nextCursor:null};
    return {items:[song, song, {...song, id:'other', title:params.query + ' encore'}], nextCursor:'more'};
});
)JS").replace ("AUDIO_URL", audio.resource().url.toString (true))
       .replace ("SLOW_URL", slow.address()).replace ("OLD_URL", obsolete.address()));
        if (source.isEmpty()) return;
        const auto base = "http://127.0.0.1:" + juce::String (audio.listener.getBoundPort());
        expect (api.saveConnection ({ {}, "Room / 2", base, {}, {}, {} }).wasOk());
        if (online.configuration.webDavConnections.empty()) return;
        auto remote = WebDavLibraryImport::prepareFile (online.configuration.webDavConnections.front(),
                                                      { "music.wav", "Field.wav", {} });
        expect (remote.has_value());
        if (! remote) return;
        auto localFile = root.getChildFile ("Field.wav");
        expect (localFile.replaceWithData (audio.wav.getData(), audio.wav.getDataSize()));
        auto local = TrackMetadataReader().read (localFile);
        for (auto* item : { &local.track, &remote->track })
        {
            item->title = "Field";
            item->artist = "Band";
            item->album = "EP";
            item->durationSeconds = 16;
        }
        player.importPreparedTracks ({ local, *remote }, "all");
        api.globalSearch (" band field ");
        expect (search.sources.empty() && search.results.size() == 2);
        if (search.results.size() != 2) return;
        const auto fileHit = search.results[0], davHit = search.results[1];
        expect (fileHit.track.file == localFile && davHit.track.source.identity() == remote->track.source.identity());
        expect (davHit.track.available && davHit.sourceName == "WebDAV / Room / 2");
        expect (api.useSearchResult (fileHit, CatalogTrackAction::play).wasOk());
        const auto initialTrack = player.getLoadedTrackId();

        beginTest ("Fast providers publish while one is blocked, bad pages stay isolated and Online keeps navigation");
        expect (api.setEnabled (source, true).wasOk());
        for (auto input : { "artist", "album" })
        {
            api.search (source, "b", input);
            if (! await ([&] { return ! online.busy; })) return;
            expect (online.error.isEmpty(), online.error);
        }
        const auto original = online.page;
        const auto revision = online.revision;
        api.globalSearch ("Field", false);
        expect (search.sources.empty() && search.results.size() == 2);
        const auto currentDav = search.results.at (1);
        api.globalSearch ("Field");
        expect (search.sources.size() == 3 && search.results.size() == 2);
        if (search.sources.size() != 3) return;
        expect (slow.waitForRequest().isNotEmpty());
        const auto currentGeneration = search.generation;
        api.globalSearch ("Band", false, SearchSurface::quick);
        const auto& quick = api.globalSearchView (SearchSurface::quick);
        expect (quick.query == "Band" && quick.results.size() == 2);
        api.cancelGlobalSearch (SearchSurface::quick);
        expect (quick.results.empty() && search.generation == currentGeneration && search.query == "Field");
        if (! await ([&] { return ! search.sources[1].loading && ! search.sources[2].loading; })) return;
        expect (search.sources[0].loading && search.sources[1].count == 2 && search.sources[2].error.isNotEmpty());
        expect (search.results.size() == 4);
        if (search.results.size() != 4) return;
        const auto selected = search.results[2];
        expect (selected.provider == "b" && selected.track.source.itemId == "take");
        release.signal();
        if (! await (arrived)) return;
        expect (search.results.size() == 6 && search.results[2].provider == "a" && search.results[3].track.id == selected.track.id);
        expect (online.revision == revision && online.page == original && online.canNavigateBack && online.error.isEmpty());
        expect (queue.size() == 1 && player.getLoadedTrackId() == initialTrack && library.getTracks().size() == 2);

        beginTest ("Selection survives rank changes and carries the chosen provider through playback, queue and saved tracks");
        expect (api.useSearchResult (selected, CatalogTrackAction::play).wasOk());
        if (! await ([&] { return ! player.getViewState().loading; })) return;
        expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
        juce::AudioBuffer<float> pcm (2, 256);
        if (! await ([&] { output->render (pcm); return pcm.getMagnitude (0, 0, 256) > 0.001f; })) return;
        const auto archive = search.results[2];
        expect (api.useSearchResult (currentDav, CatalogTrackAction::enqueue).wasOk());
        expect (api.useSearchResult (archive, CatalogTrackAction::playNext).wasOk());
        expect (queue.size() == 3 && queue.getTrack (0)->source.identity() == selected.track.source.identity()
                && queue.getTrack (1)->source.identity() == archive.track.source.identity()
                && queue.getTrack (2)->libraryId == davHit.track.libraryId);
        const auto saved = player.createSavedPlaylist ("Session");
        expect (api.useSearchResult (selected, CatalogTrackAction::library, saved).wasOk());
        expect (api.useSearchResult (archive, CatalogTrackAction::favourite).wasOk());
        expect (queue.size() == 3 && library.getPlaylist (saved)->entries.size() == 1
                && library.getPlaylist (saved)->entries.front().trackId == queue.getTrack (0)->libraryId
                && library.getFavouriteTrackIds() == std::vector<juce::String> { queue.getTrack (1)->libraryId });
        api.globalSearch ("Field");
        if (! await (arrived)) return;
        expect (search.results.size() == 6 && std::count_if (search.results.begin(), search.results.end(),
            [] (const auto& hit) { return hit.track.inLibrary; }) == 4);
        expect (api.useSearchResult (selected, CatalogTrackAction::enqueue).failed() && queue.size() == 3);
        expect (online.revision == revision && online.page == original);

        beginTest ("A search-only version can be saved without replacing the playing queue");
        api.globalSearch ("Preview");
        if (! await (arrived)) return;
        const auto preview = std::find_if (search.results.begin(), search.results.end(), [] (const auto& hit) { return hit.provider == "c"; });
        expect (preview != search.results.end(), search.sources.at (2).error);
        if (preview == search.results.end()) return;
        expect (! preview->track.available && api.useSearchResult (*preview, CatalogTrackAction::play).failed());
        expect (api.useSearchResult (*preview, CatalogTrackAction::library, saved).wasOk());
        const auto* added = library.findTrackBySource (preview->track.source);
        expect (added && library.getPlaylist (saved)->entries.back().trackId == added->id
            && queue.size() == 3 && queue.getTrack (0)->source.identity() == selected.track.source.identity());
        player.clearPlaylist();

        beginTest ("New queries cancel pending requests and catalogue selection resolves ambiguous providers");
        api.globalSearch ("Old");
        expect (obsolete.waitForRequest().isNotEmpty());
        api.globalSearch ("New");
        if (! await (arrived)) return;
        releaseOld.signal();
        expect (search.results.size() == 4 && std::all_of (search.results.begin(), search.results.end(),
                [] (const auto& hit) { return hit.track.title.startsWith ("New"); }));
        const auto alternate = install (R"JS(
moonwake.register({name:'Second', providers:[{id:'a',name:'Second archive',actions:['search']}]},
    async () => ({items:[{id:'unique',title:'Alternate',artists:[],album:'',durationSeconds:3}], nextCursor:null}));
)JS");
        if (alternate.isEmpty()) return;
        expect (api.setEnabled (alternate, true).wasOk());
        api.globalSearch ("Another");
        if (! await (arrived)) return;
        expect (std::none_of (search.results.begin(), search.results.end(), [] (const auto& hit) { return hit.provider == "a"; }));
        expect (api.selectCatalogue ("a", alternate).wasOk());
        api.globalSearch ("Another");
        if (! await (arrived)) return;
        expect (std::count_if (search.results.begin(), search.results.end(), [&] (const auto& hit)
            { return hit.sourceId == alternate && hit.track.source.itemId == "unique"; }) == 1);
        expect (api.setEnabled (alternate, false).wasOk());
        expect (std::none_of (search.results.begin(), search.results.end(),
            [&] (const auto& hit) { return hit.sourceId == alternate; }));
        api.cancelGlobalSearch();
        expect (search.results.empty() && search.sources.empty() && search.query.isEmpty());

        beginTest ("Playback reclaims a helper from two stalled catalogues and later providers still finish");
        expect (api.setEnabled (source, false).wasOk());
        LoopbackHttp first (LoopbackHttp::reply ("200 OK", "ready")), second (LoopbackHttp::reply ("200 OK", "ready"));
        LoopbackHttp foreground (LoopbackHttp::reply ("200 OK", "ready"));
        WavServer playback, lxPlayback, signals (128);
        const auto blocked = install (juce::String (R"JS(
moonwake.register({name:'Mixed response times', providers:['s1','s2','s3','s4','s5','s6','s7','s8'].map(id =>
    ({id, name:id, actions:['search', ['s1','s4'].includes(id) ? 'details' : 'resolve']}))}, async ({provider, action, params}) => {
    if (action === 'resolve') return {url:'PLAYBACK_URL'};
    if (action === 'details') return {items:params.ids.map(id =>
        ({id, title:id, artists:[], album:'', durationSeconds:16, publicMusicInfo:{songmid:id}}))};
    if (params.query.startsWith('LX wait') && ['s1','s2'].includes(provider)) {
        await new Promise((resolve,reject) => moonwake.request('SIGNAL_URL', {}, error => error ? reject(error) : resolve()));
        return new Promise(() => {});
    }
    if (params.query === 'Blocked' && ['s1','s2'].includes(provider)) {
        await new Promise((resolve,reject) => moonwake.request(provider === 's1' ? 'FIRST_URL' : 'SECOND_URL',
            {}, error => error ? reject(error) : resolve()));
        return new Promise(() => {});
    }
    if (params.query === 'Foreground')
        await new Promise((resolve,reject) => moonwake.request('FOREGROUND_URL', {}, error => error ? reject(error) : resolve()));
    if (params.query === 'All stalled' || params.query === 'Foreground') return new Promise(() => {});
    return {items:[{id:provider,title:params.query,artists:[],album:'',durationSeconds:16}],nextCursor:null};
});
)JS").replace ("PLAYBACK_URL", playback.resource().url.toString (true))
       .replace ("SIGNAL_URL", signals.resource().url.toString (true))
       .replace ("FOREGROUND_URL", foreground.address())
       .replace ("FIRST_URL", first.address()).replace ("SECOND_URL", second.address()));
        if (blocked.isEmpty()) return;
        expect (api.setEnabled (blocked, true).wasOk());
        api.search (blocked, "s3", "Play this");
        if (! await ([&] { return ! online.busy; })) return;
        api.globalSearch ("Blocked");
        expect (first.waitForRequest().isNotEmpty() && second.waitForRequest().isNotEmpty());
        expect (api.useTracks ({ 0 }, CatalogTrackAction::play).wasOk());
        if (! await ([&] { return playback.requests > 0 && ! player.getViewState().loading; })) return;
        expect (player.isPlaying() && (search.sources.at (0).loading || search.sources.at (1).loading));
        if (! await (arrived)) return;
        expect (search.sources.size() == 8 && search.results.size() == 6
            && search.sources[0].error.isNotEmpty() && search.sources[1].error.isNotEmpty());
        player.clearPlaylist();

        beginTest ("LX playback details reclaim an occupied helper and the same provider's catalogue gate");
        const auto lx = install (juce::String (R"JS(/**
 * @name Playback details
 */
lx.on(lx.EVENT_NAMES.request, async ({source, info}) => {
    if (info.musicInfo.songmid !== source) throw Error('Missing playback details');
    return 'LX_URL?provider=' + source;
});
const options = {type:'music',name:'Audio',actions:['musicUrl'],qualitys:['320k']};
lx.send(lx.EVENT_NAMES.inited, {sources:{s1:options,s4:options}});
)JS").replace ("LX_URL", lxPlayback.resource().url.toString (true)));
        if (lx.isEmpty()) return;
        expect (api.setEnabled (lx, true).wasOk());
        for (const auto& provider : juce::StringArray { "s4", "s1" })
        {
            api.search (blocked, provider, "Play through LX");
            if (! await ([&] { return ! online.busy; })) return;
            const auto started = signals.requests.load();
            api.globalSearch ("LX wait " + provider);
            if (! await ([&] { return signals.requests >= started + 2; })) return;
            const auto before = lxPlayback.requests.load();
            const auto requested = std::chrono::steady_clock::now();
            expect (api.useTracks ({ 0 }, CatalogTrackAction::play).wasOk());
            if (! await ([&] { return ! player.getViewState().loading; })) return;
            expect (player.isPlaying() && lxPlayback.requests > before, player.getViewState().remotePlaybackError);
            expect (std::chrono::steady_clock::now() - requested < std::chrono::seconds (2), provider);
            api.cancelGlobalSearch();
            player.clearPlaylist();
        }

        beginTest ("Search deadlines include the foreground catalogue gate, helper wait and later batches");
        using Clock = std::chrono::steady_clock;
        api.search (blocked, "s1", "Foreground");
        expect (foreground.waitForRequest().isNotEmpty());
        const auto start = Clock::now();
        api.globalSearch ("All stalled");
        if (! await ([&] { return ! search.sources.at (0).loading && ! search.sources.at (1).loading; })) return;
        const auto firstPair = Clock::now() - start;
        expect (firstPair >= sourceScriptLimits::searchProviderTimeout - std::chrono::milliseconds (50)
            && firstPair < sourceScriptLimits::searchProviderTimeout + std::chrono::seconds (1));
        if (! await (arrived)) return;
        const auto elapsed = Clock::now() - start;
        expect (elapsed >= sourceScriptLimits::searchTimeout - std::chrono::milliseconds (50)
            && elapsed < sourceScriptLimits::searchTimeout + std::chrono::seconds (1));
        expect (online.busy && search.results.empty() && std::all_of (search.sources.begin(), search.sources.end(),
            [] (const auto& item) { return item.error.isNotEmpty(); }));
        api.cancel();
    }
};

static GlobalSearchTests globalSearchTests;
}
#endif
