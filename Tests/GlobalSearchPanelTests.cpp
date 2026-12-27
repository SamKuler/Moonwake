#include "ui/GlobalSearchPanel.h"
#include "app/PlayerController.h"
#include "fixtures/FlacArtwork.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestComponentPeer.h"
#include "skin/SkinManager.h"

namespace
{
class GlobalSearchPanelTests final : public juce::UnitTest
{
public:
    GlobalSearchPanelTests() : UnitTest ("Global music search panel", "ui") {}

    void runTest() override
    {
        beginTest ("Local matches respond to keys while the catalogue search is still pending");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });

        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        MusicSourceRuntime runtime;
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        runtime = MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH));
       #endif
        PlayerController player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"),
            root.getChildFile ("audio"), MusicSourceStore (root.getChildFile ("sources.xml")), runtime, {}, nullptr);
        auto& sources = player.musicSources();
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        const auto script = root.getChildFile ("search.js");
        expect (script.replaceWithText (R"JS(
            moonwake.register({name:'Archive',providers:[
                {id:'collection',name:'Archive',actions:['search','resolve'],qualities:['lossless']},
                {id:'offline',name:'Field recordings',actions:['search']}
            ]}, async ({provider, params}) => {
                if (provider === 'offline') throw new Error('Temporarily offline');
                if (params.query === 'Isla') return {items:[
                    {id:'copy',title:'Reef',artists:['Isla'],album:'Harbour',durationSeconds:88}
                ],nextCursor:null};
                return {items:[
                    {id:'studio',title:'Sea',artists:['Isla'],album:'Harbour',durationSeconds:88},
                    {id:'remaster',title:'Sea (Remastered)',artists:['Isla'],album:'Harbour',durationSeconds:88}
                ],nextCursor:null};
            });
        )JS"));
        sources.inspect (script);
        expect (waitFor ([&] { return ! sources.view().busy; }) && sources.view().inspected.has_value(), sources.view().error);
        if (! sources.view().inspected) return;
        expect (sources.acceptInspected().wasOk());
        if (sources.view().configuration.importedSources.empty()) return;
        const auto id = sources.view().configuration.importedSources.front().id;
        expect (sources.setEnabled (id, true).wasOk());
       #endif
        std::vector<TrackMetadataResult> tracks;
        for (const auto& name : { "Sea", "Sea (Live)" })
        {
            auto& item = tracks.emplace_back();
            item.track = TrackItem (root.getChildFile (juce::String (name) + ".flac"), name, 88);
            item.ok = flacArtworkFixture::write (item.track.file, {});
            item.track.artist = "Isla";
            item.track.album = "Harbour";
            item.track.formatName = "FLAC";
            item.track.sampleRate = 48000;
            item.track.bitDepth = 16;
            item.track.channelCount = 2;
        }
        player.importPreparedTracks (tracks, "all");
        const auto& library = player.getLibrary();
        expect (library.getTracks().size() == 2);
        if (library.getTracks().size() != 2) return;
        const auto original = library.getTracks()[0].id, live = library.getTracks()[1].id;

        SkinManager skins;
        SkinValidationReport report;
        expect (skins.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = skins.activeSession();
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
        GlobalSearchPanel panel (player, adapter);
        host.addAndMakeVisible (panel);
        host.setSize (660, 450);
        host.addToDesktop (0);
        host.setVisible (true);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog.listening");
        panel.setBounds (host.getLocalBounds());
        int changes = 0, closed = 0;
        panel.onChanged = [&] { ++changes; };
        panel.onBack = [&] { ++closed; };
        panel.focusSearch();
        const auto press = [&] (int code, int modifier = 0)
        {
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (code, modifier, 0)));
        };
        auto* query = dynamic_cast<SearchHistoryEditor*> (juce::Component::getCurrentlyFocusedComponent());
        juce::ListBox* list = nullptr;
        juce::Button* favourite = nullptr;
        for (auto* child : panel.getChildren())
        {
            if (auto* box = dynamic_cast<juce::ListBox*> (child)) list = box;
            if (child->getTitle() == "Add to favourites") favourite = dynamic_cast<juce::Button*> (child);
        }
        expect (query && list && favourite);
        if (! query || ! list || ! favourite) return;
        auto* model = list->getListBoxModel();
        query->setText ("Sea");
        press (juce::KeyPress::downKey);
        expectEquals (model->getNumRows(), 2);
        expectEquals (list->getSelectedRow(), 1);
        expect (sources.globalSearchView().sources.empty());
        const auto listBounds = list->getBounds();
        press (juce::KeyPress::returnKey, juce::ModifierKeys::commandModifier);
        expect (player.getPlaylist().size() == 1 && player.getPlaylist().getTracks().front().libraryId == live);
        expect (changes == 1 && closed == 0 && query->hasKeyboardFocus (false));

       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        beginTest ("Late results merge the studio version while preserving the live selection and result bounds");
        const auto& view = sources.globalSearchView();
        const auto ready = waitFor ([&]
        {
            return view.sources.size() == 2 && ! view.sources[0].loading && ! view.sources[1].loading
                && model->getNumRows() == 3;
        });
        expect (ready, sources.view().error);
        if (! ready) return;
        expect (view.sources[1].error.isNotEmpty() && view.results.size() == 4);
        expect (list->getSelectedRow() == 1 && list->getBounds() == listBounds);
        press (juce::KeyPress::returnKey, juce::ModifierKeys::shiftModifier);
        expect (player.getPlaylist().size() == 2 && player.getPlaylist().getTracks().back().libraryId == live);
        press (juce::KeyPress::upKey);
        query->setCaretPosition (query->getTotalNumChars());
        press (juce::KeyPress::rightKey);
        expectEquals (model->getNumRows(), 4);
        press (juce::KeyPress::downKey);
        capture (panel, "expanded");
        press (juce::KeyPress::leftKey);
        expectEquals (model->getNumRows(), 3);
        expectEquals (list->getSelectedRow(), 0);
        favourite->onClick();
        expect (library.isFavourite (original) && ! library.isFavourite (live));
        const auto& saved = library.getFavouriteTrackIds();
        expect (saved.size() == 1 && library.getTrack (saved.front())->source.itemId == "studio");
        expect (changes == 3 && closed == 0);
        player.setDarkAppearance (true);
        panel.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog.studio");
        host.setSize (800, 570);
        panel.setBounds (host.getLocalBounds());
        capture (panel, "chosen");

        beginTest ("A playable alternative arriving later keeps the selected search-only version actionable");
        TrackMetadataResult reference;
        reference.ok = true;
        reference.track = TrackItem ({}, "Reef", 88);
        reference.track.artist = "Isla";
        reference.track.album = "Harbour";
        reference.track.source.kind = TrackSource::Kind::catalog;
        reference.track.source.provider = "offline";
        reference.track.source.itemId = "rare";
        player.importPreparedTracks ({ reference }, "all");
        const auto* indexed = library.findTrackBySource (reference.track.source);
        expect (indexed != nullptr);
        if (! indexed) return;
        const auto indexedId = indexed->id;
        query->setText ("Isla");
        press (juce::KeyPress::downKey);
        press (juce::KeyPress::downKey);
        expect (view.sources.empty() && model->getNumRows() == 3 && list->getSelectedRow() == 2);
        expect (waitFor ([&] { return view.results.size() == 5 && model->getNumRows() == 4; }));
        expect (list->getSelectedRow() == 2 && favourite->isEnabled());
        favourite->onClick();
        expect (saved.size() == 2 && saved.back() == indexedId);
       #endif
        beginTest ("A pending edit cannot activate the previous song, and Escape cancels before submission");
        const auto queueSize = player.getPlaylist().size();
        query->setText ("Unmatched");
        press (juce::KeyPress::returnKey);
        expect (player.getPlaylist().size() == queueSize && closed == 0);
        query->setText ("Sea");
        press (juce::KeyPress::escapeKey);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (310);
        expect (closed == 0 && query->isEmpty() && model->getNumRows() > 0);
        press (juce::KeyPress::escapeKey);
        expectEquals (closed, 1);
        expect (sources.globalSearchView().query.isEmpty() && sources.globalSearchView().sources.empty());
        beginTest ("Recent searches replay and remove individual queries without changing other search scopes");
        auto& storage = sources.searchHistory();
        const auto last = storage.entries().front();
        press (juce::KeyPress::downKey);
        press (juce::KeyPress::returnKey);
        expect (query->getText() == last.query && player.getPlaylist().size() == queueSize);
        press (juce::KeyPress::escapeKey);
        expect (storage.remember ({ "queue", {}, {}, last.query, {} }).wasOk());
        auto* row = list->getComponentForRowNumber (0);
        auto* remove = row ? dynamic_cast<juce::Button*> (row->getChildComponent (0)) : nullptr;
        expect (remove && remove->isShowing());
        if (remove) remove->onClick();
        expect (std::ranges::find (storage.entries(), last) == storage.entries().end());
        auto* clearAll = dynamic_cast<juce::Button*> (panel.findChildWithID ("search.clearHistory"));
        expect (clearAll && clearAll->isShowing());
        if (clearAll) clearAll->onClick();
        expect (model->getNumRows() == 0 && ! list->isVisible());
        expect (storage.entries().size() == 1 && storage.entries().front().scope == "queue");
        expect (! session->runtimeReport().hasErrors(), session->runtimeReport().toText());
    }

private:
    static bool waitFor (const std::function<bool()>& done)
    {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 8000;
        while (! done() && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        return done();
    }

    void capture (GlobalSearchPanel& panel, const juce::String& name)
    {
        const auto path = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_GLOBAL_SEARCH_CAPTURE_DIR", {});
        if (path.isEmpty()) return;
        auto folder = juce::File (path);
        expect (folder.createDirectory().wasOk());
        const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), true, 2.f);
        juce::FileOutputStream stream (folder.getChildFile (name + ".png"));
        expect (stream.openedOk() && stream.setPosition (0) && stream.truncate().wasOk()
                && juce::PNGImageFormat().writeImageToStream (image, stream));
    }
};

static GlobalSearchPanelTests globalSearchPanelTests;
}
