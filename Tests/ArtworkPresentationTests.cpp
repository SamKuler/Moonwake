#include "app/PlayerViewMode.h"
#include "state/AppStateStore.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/CurrentArtwork.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/SkinLayoutHost.h"
#include "fixtures/SkinTestControl.h"
#include "fixtures/TestComponentPeer.h"

namespace
{
bool awaitArtworkPresentation (const std::function<bool()>& ready)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
    while (! ready() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return ready();
}

int artworkPixelChanges (const juce::Image& first, const juce::Image& second)
{
    if (first.getBounds() != second.getBounds()) return -1;
    int changed = 0;
    for (int y = 0; y < first.getHeight(); y += 3)
        for (int x = 0; x < first.getWidth(); x += 3)
            if (first.getPixelAt (x, y) != second.getPixelAt (x, y)) ++changed;
    return changed;
}

juce::Image presentationCover()
{
    juce::Image image (juce::Image::RGB, 420, 420, true, juce::SoftwareImageType());
    juce::Graphics g (image);
    g.fillAll (juce::Colour (0xff1b4666));
    g.setColour (juce::Colour (0xfff0b077));
    g.fillEllipse (88, 42, 268, 268);
    g.setColour (juce::Colour (0xff85bbb2));
    g.fillRect (0, 282, 186, 138);
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (34.0f));
    g.drawText ("AFTER THE RAIN", 28, 346, 370, 46, juce::Justification::left);
    return image;
}

class ArtworkPresentationTests final : public juce::UnitTest
{
public:
    ArtworkPresentationTests() : UnitTest ("ArtworkPresentation", "skin") {}
    void runTest() override
    {
        beginTest ("Artwork selection survives application state round trips and older states use Cover");
        PlayerAppState stored;
        stored.artworkStyle = ArtworkStyle::vinyl;
        auto tree = AppStateStore::toValueTree (stored);
        expect (AppStateStore::fromValueTree (tree).artworkStyle == ArtworkStyle::vinyl);
        tree.removeProperty ("artworkStyle", nullptr);
        expect (AppStateStore::fromValueTree (tree).artworkStyle == ArtworkStyle::cover);

        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temp.getFile(), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        const auto skin = session->compiledSkin();
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), &session->animations(),
                                                     session.get(), false, session.get() };
        }, renderer);
        TestUiRoot window;
        window.setLookAndFeel (&adapter);
        SkinComponentBindings bindings;
        double progress = 0.0;
        std::vector<std::unique_ptr<juce::Component>> controls;
        AlbumArtworkComponent cover, thumbnail, backdrop (AlbumArtworkComponent::Display::ambience);
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            juce::Component* child = nullptr;
            if (descriptor.id == "artwork.cover") child = &cover;
            else if (descriptor.id == "artwork.ambience") child = &backdrop;
            else if (descriptor.id == "transport.artwork") child = &thumbnail;
            else
            {
                controls.push_back (makeSkinTestControl (descriptor.kind, progress));
                child = controls.back().get();
            }
            window.addAndMakeVisible (child);
            expect (bindings.bind (descriptor.id, *child, report), report.toText());
        }
        for (const auto& [id, text] : { std::pair { "nowPlaying.title", "After the Rain" },
                                       std::pair { "nowPlaying.artist", "Moonwake Sessions" },
                                       std::pair { "nowPlaying.album", "Night Windows" } })
            dynamic_cast<juce::Label*> (bindings.find (id))->setText (text, juce::dontSendNotification);
        for (const auto& [id, text] : { std::pair { "deck", "Player" }, { "artwork", "Artwork" },
                                       { "lyrics", "Lyrics" }, { "visualizer", "Visualizer" } })
            dynamic_cast<juce::Button*> (bindings.find ("player.view." + juce::String (id)))->setButtonText (text);
        SkinLayoutHost host (manager, bindings);
        window.addToDesktop (0);
        window.setVisible (true);
        session->animations().setReduceMotionEnabled (true);
        juce::Image preparedBlur;
        CurrentArtwork current ([] (const juce::File&, bool&) { return juce::Image {}; });
        current.onChange = [&] (const auto& id, const auto& title, const PreparedArtwork& images)
        {
            preparedBlur = images.ambience;
            for (auto* component : { &cover, &thumbnail, &backdrop })
                component->setImage (id, title, images.cover, images.ambience);
        };
        current.setImage ("presentation-fixture", "After the Rain", presentationCover());
        expect (awaitArtworkPresentation ([&] { return preparedBlur.isValid(); }));
        const auto captureRoot = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_ARTWORK_CAPTURE_DIR", {});
        beginTest ("Focused artwork fills the page, expands with its viewport and keeps controls stable");
        for (bool dark : { false, true })
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
        {
            SkinLayoutState state;
            state.listeningView = ListeningView::artwork;
            state.darkAppearance = dark;
            state.fullscreen = entry == SkinLayoutEntry::immersive;
            window.setSize (size.x, size.y);
            expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
            bindings.find ("app.status")->setVisible (false);
            const auto coverBounds = window.getLocalArea (&cover, cover.getLocalBounds());
            expect (std::min (coverBounds.getWidth(), coverBounds.getHeight()) > 355,
                    "Focused cover uses the available content height: " + coverBounds.toString());
            expect (backdrop.isShowing() && window.getLocalArea (&backdrop, backdrop.getLocalBounds()) == window.getLocalBounds());
            expect (bindings.find ("artwork.actions")->isShowing());
            expect (! backdrop.hitTest (10, 10));
            thumbnail.setSize (48, 48);
            thumbnail.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.mini");
            const auto thumbnails = thumbnail.createComponentSnapshot (thumbnail.getLocalBounds());
            expect (thumbnails.isValid());
            cover.setArtworkStyle (ArtworkStyle::cover);
            const auto coverImage = cover.createComponentSnapshot (cover.getLocalBounds());
            for (const auto style : { ArtworkStyle::cover, ArtworkStyle::vinyl })
            {
                cover.setArtworkStyle (style);
                expect (window.getLocalArea (&cover, cover.getLocalBounds()) == coverBounds);
                expectEquals (artworkPixelChanges (thumbnails, thumbnail.createComponentSnapshot (thumbnail.getLocalBounds())), 0);
                if (style == ArtworkStyle::vinyl)
                    expect (artworkPixelChanges (coverImage, cover.createComponentSnapshot (cover.getLocalBounds())) > 500);
                if (captureRoot.isNotEmpty())
                {
                    const auto name = juce::String (entry == SkinLayoutEntry::immersive ? "immersive-" : "listening-")
                        + (dark ? "dark-" : "light-") + juce::String (size.x) + "x" + juce::String (size.y)
                        + (style == ArtworkStyle::vinyl ? "-vinyl.png" : "-cover.png");
                    const auto file = juce::File (captureRoot).getChildFile (name);
                    file.getParentDirectory().createDirectory();
                    file.deleteFile();
                    auto stream = file.createOutputStream();
                    expect (stream != nullptr && juce::PNGImageFormat().writeImageToStream (
                        window.createComponentSnapshot (window.getLocalBounds()), *stream));
                }
            }
            auto lyricsState = state;
            lyricsState.listeningView = ListeningView::lyrics;
            const auto* artworkTab = bindings.find ("player.view.artwork");
            const auto tabBounds = window.getLocalArea (artworkTab, artworkTab->getLocalBounds());
            expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, lyricsState), report.toText());
            expect (window.getLocalArea (artworkTab, artworkTab->getLocalBounds()) == tabBounds);
        }
        beginTest ("Vinyl advances only during visible playback and honours reduced motion");
        SkinLayoutState state;
        state.listeningView = ListeningView::artwork;
        expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
        cover.setArtworkStyle (ArtworkStyle::vinyl);
        const auto snapshot = [&] { return cover.createComponentSnapshot (cover.getLocalBounds()); };
        session->animations().setReduceMotionEnabled (false);
        cover.setPlaybackActive (true);
        auto before = snapshot();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
        const auto advanced = snapshot();
        expect (artworkPixelChanges (before, advanced) > 10);
        int changedLabelPixels = 0, changedSurfacePixels = 0;
        const auto centre = before.getBounds().getCentre().toFloat();
        const auto diameter = static_cast<float> (std::min (before.getWidth(), before.getHeight()));
        for (int y = 0; y < before.getHeight(); y += 3)
            for (int x = 0; x < before.getWidth(); x += 3)
            {
                const auto distance = juce::Point<float> (static_cast<float> (x), static_cast<float> (y)).getDistanceFrom (centre);
                if (before.getPixelAt (x, y) == advanced.getPixelAt (x, y)) continue;
                if (distance < diameter * 0.23f) ++changedLabelPixels;
                if (distance > diameter * 0.28f && distance < diameter * 0.47f) ++changedSurfacePixels;
            }
        expect (changedLabelPixels > 10, "The album label advances with the record");
        expectEquals (changedSurfacePixels, 0, "Disc illumination and tonearm stay fixed while the label rotates");
        if (captureRoot.isNotEmpty())
            for (const auto& [name, image] : { std::pair { "vinyl-playing-start.png", before },
                                             std::pair { "vinyl-playing-advanced.png", advanced } })
            {
                const auto file = juce::File (captureRoot).getChildFile (name);
                file.getParentDirectory().createDirectory();
                file.deleteFile();
                auto stream = file.createOutputStream();
                expect (stream != nullptr && juce::PNGImageFormat().writeImageToStream (image, *stream));
            }
        cover.setPlaybackActive (false);
        before = snapshot();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        expectEquals (artworkPixelChanges (before, snapshot()), 0);
        cover.setPlaybackActive (true);
        cover.setVisible (false);
        before = snapshot();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        expectEquals (artworkPixelChanges (before, snapshot()), 0);
        session->animations().setReduceMotionEnabled (true);
        cover.setVisible (true);
        cover.setPlaybackActive (true);
        before = snapshot();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        expectEquals (artworkPixelChanges (before, snapshot()), 0);
        beginTest ("Cover and Vinyl replace the same content area with a real intermediate fade");
        cover.setPlaybackActive (false);
        session->animations().setReduceMotionEnabled (false);
        const auto* duration = skin->tokens.find<int64_t> ("durations.pageChange");
        expect (duration != nullptr && *duration > 0);
        if (duration != nullptr && *duration > 0)
        {
            const auto initial = window.createComponentSnapshot (window.getLocalBounds());
            cover.setArtworkStyle (ArtworkStyle::cover);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (static_cast<int> (*duration / 2));
            const auto intermediate = window.createComponentSnapshot (window.getLocalBounds());
            juce::MessageManager::getInstance()->runDispatchLoopUntil (static_cast<int> (*duration + 30));
            const auto completed = window.createComponentSnapshot (window.getLocalBounds());
            expect (artworkPixelChanges (initial, intermediate) > 10);
            expect (artworkPixelChanges (intermediate, completed) > 10);
        }
        window.setLookAndFeel (nullptr);
    }
};
ArtworkPresentationTests artworkPresentationTests;
}
