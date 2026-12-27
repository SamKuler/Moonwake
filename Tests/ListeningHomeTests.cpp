#include "app/PlayerController.h"
#include "app/PlayerMusicSources.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "library/LibraryProjection.h"
#include "skin/SkinManager.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/ListeningHomePanel.h"

namespace
{
class ListeningHomeTests final : public juce::UnitTest
{
public:
    ListeningHomeTests() : UnitTest ("Listening home", "ui") {}

    void runTest() override
    {
        beginTest ("Empty home offers search and import without creating a queue");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getNonexistentChildFile ("moonwake-home", {});
        expect (root.createDirectory());
        const juce::ScopeGuard cleanup ([&] { expect (deleteTestDirectory (root)); });
        SkinManager manager;
        SkinValidationReport report;
        const auto ready = manager.initialise (root.getChildFile ("skins"), report);
        expect (ready, report.toText());
        if (! ready) return;
        auto session = manager.activeSession();
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        int nativeOpens = 0;
        PlayerController player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("art"),
            root.getChildFile ("audio"), MusicSourceStore (root.getChildFile ("sources.xml")), {}, {},
            [&] { ++nativeOpens; return std::unique_ptr<SystemPlaybackBackend>{}; });
        ListeningHomePanel home (player, adapter);
        home.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog.listening");
        home.setLookAndFeel (&adapter);
        home.setSize (810, 440);
        home.setVisible (true);
        const auto press = [&] (const juce::String& action)
        {
            auto* button = dynamic_cast<juce::Button*> (home.findChildWithID ("home." + action));
            const auto clickable = button && button->isVisible() && button->isEnabled() && button->onClick;
            expect (clickable, action);
            if (clickable) button->onClick();
        };
        int imports = 0, searches = 0, libraryVisits = 0, playerVisits = 0;
        juce::String collection;
        home.onAddFiles = [&] { ++imports; };
        home.onSearch = [&] { ++searches; };
        home.onOpenLibrary = [&] { ++libraryVisits; };
        home.onOpenCollection = [&] (const juce::String& id) { collection = id; };
        home.onShowPlayer = [&] { ++playerVisits; };
        press ("search");
        press ("add");
        expect (imports == 1 && searches == 1 && player.getPlaylist().isEmpty());

        beginTest ("Continue resumes the selected duplicate at its paused position with the same queue");
        TrackMetadataReader reader;
        std::vector<TrackMetadataResult> tracks;
        for (const auto* name : { "Tidal pools", "Night crossing", "Drift", "First light", "Shore", "Daybreak", "Mist", "Equinox" })
        {
            const auto file = root.getChildFile (juce::String (name) + ".wav");
            std::unique_ptr<juce::OutputStream> output = file.createOutputStream();
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor (output, juce::AudioFormatWriterOptions()
                .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
            juce::AudioBuffer<float> samples (2, 48000);
            samples.clear();
            const auto written = writer && writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
            expect (written);
            if (! written) return;
            writer.reset();
            auto track = reader.read (file);
            track.track.artist = "North Harbour";
            juce::Image image (juce::Image::RGB, 72, 72, true);
            juce::Graphics (image).fillAll (juce::Colour::fromHSV (.05f + .11f * static_cast<float> (tracks.size()), .6f, .8f, 1.f));
            juce::MemoryOutputStream png;
            expect (juce::PNGImageFormat().writeImageToStream (image, png));
            track.artworkData = png.getMemoryBlock();
            tracks.push_back (std::move (track));
        }
        player.importPreparedTracks (std::move (tracks), "all");
        std::vector<juce::String> ids;
        for (const auto& track : player.getLibrary().getTracks()) ids.push_back (track.id);
        expectEquals (static_cast<int> (ids.size()), 8);
        if (ids.size() != 8) return;
        const auto first = player.createSavedPlaylist ("Collection one");
        const auto favourite = player.createSavedPlaylist ("Evening walks");
        expect (player.addTracksToSavedPlaylist (first, ids));
        expect (player.addTracksToSavedPlaylist (favourite, { ids[0], ids[1], ids[0] }));
        expect (player.setTrackFavourites ({ ids[0] }, true));
        for (size_t i = 1; i < ids.size(); ++i)
            expect (player.playLibraryTracks (ids, static_cast<int> (i)));
        expect (player.playLibraryTracks ({ ids[0], ids[1], ids[0] }, 2, "playlist:" + favourite));
        expect (player.setPlaying (false));
        expect (player.seekToSeconds (.4));
        const auto occurrence = player.getLoadedTrackId();
        const auto position = player.getCurrentPositionSeconds();
        expect (position > .3);
        home.updatePlayback();
        press ("resume");
        expect (player.isPlaying() && playerVisits == 1);
        expectEquals (player.getPlaylist().getSelectedIndex(), 2);
        expectEquals (player.getPlaylist().size(), 3);
        expectEquals (player.getLoadedTrackId(), occurrence);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, .002);

        beginTest ("Playlist shortcuts prefer actual playback origin over shared tracks, then follow deletion");
        press ("library");
        expectEquals (libraryVisits, 1);
        press ("playlist.0");
        expectEquals (collection, "playlist:" + favourite);
        press ("seeAll");
        expectEquals (collection, juce::String ("history"));
        press ("openMix");
        expectEquals (collection, juce::String ("daily"));
        expectEquals (player.getLoadedTrackId(), occurrence);

        beginTest ("Compact and default sizes render covers and keep skinned controls separate");
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_HOME_CAPTURE_DIR", {});
        for (const auto& style : { "onlineCatalog.listening", "onlineCatalog.studio", "onlineCatalog.default" })
        {
            const bool foundation = juce::String (style).endsWith ("default");
            if (foundation) { manager.restoreFoundation(); session = manager.activeSession(); }
            session->animations().setReduceMotionEnabled (true);
            home.getProperties().set (JuceSkinAdapter::styleProperty, style);
            for (const auto size : { juce::Point<int> (720, 390), juce::Point<int> (810, 440), juce::Point<int> (1050, 590), juce::Point<int> (1800, 390) })
            {
                home.setSize (size.x, size.y);
                home.refresh();
                std::vector<juce::Rectangle<int>> occupied;
                for (auto* child : home.getChildren())
                {
                    if (! child->isVisible()) continue;
                    const auto bounds = child->getBounds();
                    expect (! bounds.isEmpty() && home.getLocalBounds().contains (bounds), child->getTitle());
                    for (const auto& other : occupied) expect (! bounds.intersects (other), child->getTitle());
                    occupied.push_back (bounds);
                }
                juce::Image rendered;
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2500;
                const auto coversLoaded = [&]
                {
                    rendered = home.createComponentSnapshot (home.getLocalBounds());
                    const auto resume = home.findChildWithID ("home.resume")->getBounds();
                    const auto left = home.findChildWithID ("home.recent.0")->getX();
                    const auto lead = rendered.getPixelAt ((left + resume.getX()) / 2, resume.getCentreY());
                    if (lead.getAlpha() != 255 || lead.getSaturation() < .5f) return false;
                    int visible = 0;
                    for (auto* tile : home.getChildren())
                    {
                        if (! tile->isVisible() || ! tile->getComponentID().startsWith ("home.recent.")) continue;
                        ++visible;
                        if (rendered.getPixelAt (tile->getBounds().getCentreX(),
                                                tile->getY() + tile->getHeight() / 4).getSaturation() < .5f) return false;
                    }
                    return visible > 0;
                };
                while (! coversLoaded() && juce::Time::getMillisecondCounterHiRes() < deadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                expect (coversLoaded());
                expect (! session->runtimeReport().hasErrors(), session->runtimeReport().toText());
                if (captures.isEmpty()) continue;
                juce::Image image (juce::Image::RGB, size.x, size.y, true);
                juce::Graphics g (image);
                const auto background = foundation ? "colors.background" : juce::String (style).endsWith ("studio")
                    ? "colors.studio.background" : "colors.listening.background";
                g.fillAll (adapter.colourTokenFor (home, SkinRenderTarget::onlineCatalog, background, juce::Colours::white));
                g.drawImageAt (rendered, 0, 0);
                auto file = juce::File (captures).getChildFile (juce::String (style) + "-" + juce::String (size.x) + ".png");
                expect (file.getParentDirectory().createDirectory());
                auto out = file.createOutputStream();
                expect (out && out->setPosition (0) && out->truncate().wasOk()
                    && juce::PNGImageFormat().writeImageToStream (image, *out));
            }
        }
        expect (player.deleteSavedPlaylist (favourite));
        home.refresh();
        press ("playlist.0");
        expect (collection != "playlist:" + favourite);

        beginTest ("Empty queue restarts the latest listen, and recent tiles play their specific recording");
        player.clearPlaylist();
        home.refresh();
        press ("resume");
        const auto selectedId = [&]
        {
            const auto* track = player.getPlaylist().getSelectedTrack();
            return track ? track->libraryId : juce::String{};
        };
        expectEquals (selectedId(), ids[0]);
        press ("recent.1");
        expectEquals (selectedId(), ids.back());

        beginTest ("Daily Mix plays the same projected sequence as the library");
        const auto mix = libraryTracks (player.getLibrary(), player.getPlaylist(), "daily",
            juce::Time::currentTimeMillis(), &player.musicSources().view().configuration, player.isSystemPlaybackEnabled());
        press ("playMix");
        expectEquals (player.getPlaylist().size(), static_cast<int> (mix.size()));
        if (player.getPlaylist().size() == static_cast<int> (mix.size()))
            for (size_t i = 0; i < mix.size(); ++i)
                expectEquals (player.getPlaylist().getTracks()[i].libraryId, mix[i].libraryId);

        beginTest ("A stale CUE shortcut cannot replace the queue or fall through to a different song in System Playback");
        auto cue = reader.read (root.getChildFile ("Tidal pools.wav"));
        cue.track.cueRange = AudioTrackRange { 4800, 32000, 48000 };
        cue.track.durationSeconds = cue.track.cueRange->durationSeconds();
        const auto cueId = cue.track.id;
        player.importPreparedTracks ({ cue }, "all");
        expect (player.playLibraryTracks ({ cueId }));
        player.clearPlaylist();
        home.refresh();
        bool rejected = false;
        home.onStatus = [&] (const auto&, bool error) { rejected = error; };
        expect (player.setSystemPlaybackEnabled (true));
        press ("recent.0");
        expect (rejected && player.getPlaylist().isEmpty() && nativeOpens == 0);
        expect (player.enqueueLibraryTracks ({ cueId, ids[0] }, false));
        home.refresh();
        rejected = false;
        press ("resume");
        expect (rejected && selectedId() == cueId && nativeOpens == 0);
        expect (player.setSystemPlaybackEnabled (false));
        home.updatePlayback();
        press ("recent.0");
        expectEquals (selectedId(), cueId);
        home.setLookAndFeel (nullptr);
    }
};

ListeningHomeTests listeningHomeTests;
}
