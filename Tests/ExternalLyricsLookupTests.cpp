#include "lyrics/ExternalLyricsLookup.h"
#include <future>

#if JUCE_MAC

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
        track.title = "Song";
        expect (find (changed).wasOk());
        expect (bundle.lyric.isEmpty());
        cancelled = true;
        expect (find (config).wasOk());
        expect (bundle.lyric.isEmpty());
    }
};
static ExternalLyricsLookupTests externalLyricsLookupTests;
#endif
