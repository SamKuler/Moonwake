#include "lyrics/ExternalLyricsLookup.h"
#include <future>

#if JUCE_MAC
#include "app/PlayerController.h"
#include "library/LibraryProjection.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/LoopbackHttp.h"
#include <juce_events/juce_events.h>

class ExternalLyricsLookupTests final : public juce::UnitTest
{
public:
    ExternalLyricsLookupTests() : UnitTest ("ExternalLyricsLookup", "lyrics") {}
    void runTest() override
    {
        beginTest ("External metadata uses the chosen catalogue and preserves its typed lyric lookup context");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getNonexistentChildFile ("moonwake-lyrics-source", "");
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto script = root.getChildFile ("source.js");
        expect (script.replaceWithText (R"JS(
moonwake.register({name:'Lyrics fixture',version:'1',providers:[
  {id:'fixture',name:'Fixture recordings',actions:['search','lyrics'],qualities:[]}
]}, async ({action,params}) => {
  if (action === 'search') {
    const title = params.query.replace(/ Artist$/, '');
    const row = id => ({id,title,artists:['Artist'],album:'Album',durationSeconds:120,
      publicMusicInfo:{record:id,marker:42}});
    return {items: title === 'Ambiguous' ? [row('one'),row('two')] : [row('one')],nextCursor:null};
  }
  if (params.publicMusicInfo?.record !== params.id || params.publicMusicInfo?.marker !== 42)
    throw Error('Lost catalogue metadata');
  return {lyric:'[00:01]<00:01>Word <00:02>timing<00:03>'};
});
)JS"));
        std::atomic_bool cancelled { false };
        MusicSourceRuntime runtime { juce::File (MOONWAKE_RUNNER_PATH) };
        auto inspected = std::async (std::launch::async, [&] { return runtime.inspect (script, cancelled); }).get();
        expect (inspected.status.wasOk(), inspected.status.getErrorMessage());
        if (inspected.status.failed()) return;
        auto source = inspected.value;
        source.id = "fixture-source"; source.enabled = true;
        MusicSourceConfiguration config;
        config.importedSources.push_back (source);
        config.preferences["fixture"].catalog = source.id;
        config.preferences["fixture"].lyrics = source.id;
        TrackItem track;
        track.title = "Song"; track.artist = "Artist"; track.album = "Album"; track.durationSeconds = 120;
        OnlineMusicCatalog catalogue (runtime);
        LyricsBundle bundle;
        const auto find = [&] (const MusicSourceConfiguration& configuration)
        {
            return std::async (std::launch::async, [&]
                { return findExternalSourceLyrics (configuration, catalogue, track, cancelled, bundle); }).get();
        };
        auto found = find (config);
        expect (found.wasOk(), found.getErrorMessage());
        LyricsDocument document;
        expect (parseLyricsBundle (bundle, document).wasOk());
        if (! document.lines.empty()) expectEquals (static_cast<int> (document.lines[0].words.size()), 2);

        beginTest ("Conflicting recording IDs are left for another source instead of selecting the first hit");
        track.title = "Ambiguous";
        expect (find (config).wasOk());
        expect (bundle.lyric.isEmpty());

        beginTest ("Source preferences and updates invalidate the external lyric identity");
        const auto identity = externalLyricsCacheIdentity (config);
        auto changed = config;
        changed.importedSources.front().digest += "updated";
        expect (identity != externalLyricsCacheIdentity (changed));
        changed = config;
        changed.preferences["fixture"].lyrics = MusicSourcePreference::lrclib;
        expect (identity != externalLyricsCacheIdentity (changed));
        beginTest ("Catalogue and lyric HTTP permissions independently invalidate external lookup caches");
        auto split = config;
        auto lyricSource = source;
        lyricSource.id = "separate-lyrics";
        lyricSource.providers.at ("fixture").actions = { "lyrics" };
        split.importedSources.front().providers.at ("fixture").actions = { "search" };
        split.importedSources.push_back (lyricSource);
        split.preferences["fixture"].lyrics = lyricSource.id;
        const auto splitIdentity = externalLyricsCacheIdentity (split);
        for (size_t i = 0; i < split.importedSources.size(); ++i)
        {
            auto permissions = split;
            permissions.importedSources[i].allowInsecureHttp = true;
            expect (splitIdentity != externalLyricsCacheIdentity (permissions));
            permissions.importedSources[i].allowInsecureHttp = false;
            expectEquals (externalLyricsCacheIdentity (permissions), splitIdentity);
        }
        beginTest ("A separate lyrics extension can be disabled and re-enabled without changing the catalogue");
        track.title = "Song";
        split.importedSources.back().enabled = false;
        expect (find (split).wasOk() && bundle.lyric.isEmpty());
        split.importedSources.back().enabled = true;
        const auto restored = find (split);
        expect (restored.wasOk(), restored.getErrorMessage());
        LyricsDocument restoredDocument;
        expect (parseLyricsBundle (bundle, restoredDocument).wasOk() && restoredDocument.isSynced());
        if (restoredDocument.isSynced()) expectEquals (static_cast<int> (restoredDocument.lines.front().words.size()), 2);
        expect (find (changed).wasOk());
        expect (bundle.lyric.isEmpty());
        beginTest ("The bundled example lists daily picks and a playlist and matches lyrics offline");
        const auto example = juce::File::getSpecialLocation (juce::File::currentApplicationFile)
            .getChildFile ("Contents/Resources/ExtensionGuide/MoonwakeLyrics.js");
        auto demo = std::async (std::launch::async, [&] { return runtime.inspect (example, cancelled); }).get();
        expect (demo.status.wasOk(), demo.status.getErrorMessage());
        if (demo.status.wasOk())
        {
            auto& extension = demo.value;
            extension.id = "offline-example";
            extension.enabled = true;
            const auto provider = extension.providers.begin()->first;
            CatalogCollectionPage lists;
            auto result = std::async (std::launch::async, [&]
                { return catalogue.collections (extension, provider, {}, cancelled, lists); }).get();
            expect (result.wasOk(), result.getErrorMessage());
            expectEquals (static_cast<int> (lists.items.size()), 2);
            for (const auto& list : lists.items)
            {
                CatalogPage page;
                result = std::async (std::launch::async, [&]
                    { return catalogue.page (extension, provider, "playlist", list.id, {}, cancelled, page); }).get();
                expect (result.wasOk(), result.getErrorMessage());
                expect (page.playlistId == list.id && page.nextCursor.isEmpty());
                expectEquals (static_cast<int> (page.items.size()), list.id == "today" ? 2 : 3);
            }
            MusicSourceConfiguration offline;
            offline.importedSources.push_back (extension);
            MusicLibrary library;
            PlaylistModel queue;
            CatalogPage songs;
            result = std::async (std::launch::async, [&]
                { return catalogue.page (extension, provider, "playlist", "coast", {}, cancelled, songs); }).get();
            expect (result.wasOk() && ! songs.items.empty());
            for (const auto& item : songs.items) library.upsertTrack (item.track);
            expect (libraryTracks (library, queue, "daily", 1000000000, &offline).empty());
            auto withAudio = offline;
            withAudio.importedSources.front().providers.at (provider).actions.add ("resolve");
            expectEquals (static_cast<int> (libraryTracks (library, queue, "daily", 1000000000, &withAudio).size()), 3);
            track.title = "Daybreak"; track.artist = "Example Ensemble"; track.album = "First Light";
            result = find (offline);
            expect (result.wasOk(), result.getErrorMessage());
            LyricsDocument synced;
            expect (bundle.tlyric.isNotEmpty() && parseLyricsBundle (bundle, synced).wasOk());
            expect (synced.isSynced() && ! synced.lines.front().words.empty());
        }
        cancelled = true;
        expect (find (config).wasOk());
        expect (bundle.lyric.isEmpty());
    }
};
static ExternalLyricsLookupTests externalLyricsLookupTests;

class ExternalLyricsHttpPolicyTests final : public juce::UnitTest
{
    class OfflinePlayer final : public PlayerController
    {
    public:
        using PlayerController::PlayerController;
        std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
    };
public:
    ExternalLyricsHttpPolicyTests() : UnitTest ("External lyrics HTTP permission", "lyrics") {}
    void runTest() override
    {
        for (const bool changeCatalogue : { true, false })
        {
            beginTest (changeCatalogue ? "Revoking catalogue HTTP cancels pending external lookup before lyrics"
                                       : "Revoking lyric HTTP cancels pending external lookup before lyrics");
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            expect (root.createDirectory().wasOk());
            juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
            juce::WaitableEvent searchStarted, releaseSearch;
            std::atomic_int lyricRequests {}, fallbackRequests {};
            LoopbackHttp search ([&] (juce::StreamingSocket& socket)
            {
                searchStarted.signal(); releaseSearch.wait (5000);
                LoopbackHttp::reply ("200 OK", "ready") (socket);
            });
            LoopbackHttp lyric ([&] (juce::StreamingSocket& socket)
            {
                ++lyricRequests;
                LoopbackHttp::reply ("200 OK", "ready") (socket);
            });
            const auto script = root.getChildFile ("source.js");
            expect (script.replaceWithText (juce::String (R"JS(
moonwake.register({name:'External permission',providers:[
    {id:'fixture',name:'Fixture',actions:['search','lyrics']}]}, async ({action}) => {
    await new Promise((resolve,reject) => moonwake.request(action === 'search' ? 'SEARCH_URL' : 'LYRIC_URL', {},
        error => error ? reject(error) : resolve()));
    if (action === 'search') return {items:[{id:'song',title:'Song',artists:['Artist'],album:'Album',durationSeconds:120}],nextCursor:null};
    return {lyric:'[00:01]Old permission lyric'};
});
)JS").replace ("SEARCH_URL", search.address()).replace ("LYRIC_URL", lyric.address())));
            MusicSourceRuntime runtime { juce::File (MOONWAKE_RUNNER_PATH) };
            std::atomic_bool cancelled {};
            auto inspected = std::async (std::launch::async, [&] { return runtime.inspect (script, cancelled); }).get();
            expect (inspected.status.wasOk(), inspected.status.getErrorMessage());
            if (inspected.status.failed()) continue;
            MusicSourceConfiguration configuration;
            auto catalogue = inspected.value;
            catalogue.id = "catalogue"; catalogue.enabled = true; catalogue.allowInsecureHttp = true;
            catalogue.providers.at ("fixture").actions = { "search" };
            auto lyrics = inspected.value;
            lyrics.id = "lyrics"; lyrics.enabled = true; lyrics.allowInsecureHttp = true;
            lyrics.providers.at ("fixture").actions = { "lyrics" };
            configuration.importedSources = { catalogue, lyrics };
            configuration.preferences["fixture"].catalog = catalogue.id;
            configuration.preferences["fixture"].lyrics = lyrics.id;
            MusicSourceStore store (root.getChildFile ("sources.xml"));
            expect (store.save (configuration).wasOk());
            OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"),
                                  root.getChildFile ("audio"), store, runtime);
            LyricsService service (root.getChildFile ("lyrics"), [&] (const juce::URL&, const LyricsService::Cancelled&)
            {
                ++fallbackRequests;
                return LyricsService::HttpResponse { 404, {}, {} };
            });
            TrackItem track;
            track.id = track.fileIdentity = "system:fixture|song";
            track.title = "Song"; track.artist = "Artist"; track.album = "Album"; track.durationSeconds = 120;
            auto& sources = player.musicSources();
            const auto originalKey = sources.externalLyricsKey();
            bool completed = false;
            sources.loadExternalLyrics (service, track, [&] (auto) { completed = true; });
            expect (searchStarted.wait (5000));
            expect (sources.setAllowInsecureHttp (changeCatalogue ? catalogue.id : lyrics.id, false).wasOk());
            expect (sources.externalLyricsKey() != originalKey);
            releaseSearch.signal();
            bool drained = false;
            service.setTimingOffset (track, 0, [&] (auto status) { expect (status.wasOk()); drained = true; });
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 6000;
            while (! drained && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (drained, "The serialized offset write must run after the pending source lookup.");
            expect (! completed);
            expectEquals (lyricRequests.load(), 0);
            expectEquals (fallbackRequests.load(), 0);
            expect (sources.setAllowInsecureHttp (changeCatalogue ? catalogue.id : lyrics.id, true).wasOk());
            expectEquals (sources.externalLyricsKey(), originalKey);
        }
    }
};
static ExternalLyricsHttpPolicyTests externalLyricsHttpPolicyTests;

#endif
