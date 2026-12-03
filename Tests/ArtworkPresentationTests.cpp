#include "app/PlayerViewMode.h"
#include "state/AppStateStore.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/CurrentArtwork.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/SkinLayoutHost.h"
#include "ui/SkinInputScope.h"
#include "ui/MusicLibraryPanel.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/SkinTestControl.h"
#include "fixtures/TestComponentPeer.h"

class AlbumArtworkTestAccess
{
public:
    static void position (AlbumArtworkComponent& view, juce::String id, double seconds, double duration, double now)
    {
        view.setPlaybackPositionAt (std::move (id), seconds, duration, now);
        view.stopTimer();
    }
    static void advance (AlbumArtworkComponent& view, double now) { view.updatePlaybackMotion (now); }
    static juce::Point<float> needle (const AlbumArtworkComponent& view)
    { return AlbumArtworkComponent::needlePosition (view.tonearmAngle, view.tonearmLift); }
    static float lift (const AlbumArtworkComponent& view) { return view.tonearmLift; }
    static float angle (const AlbumArtworkComponent& view) { return view.tonearmAngle; }
    static bool moving (const AlbumArtworkComponent& view) { return view.playbackMove.has_value(); }
    static void stopClock (AlbumArtworkComponent& view) { view.stopTimer(); }
    static TapeMachineArtwork::Frame tape (const AlbumArtworkComponent& view) { return view.tapeFrame(); }
    static bool ticking (const AlbumArtworkComponent& view) { return view.isTimerRunning(); }

};

namespace
{
bool awaitArtworkPresentation (const std::function<bool()>& ready);

class TapeMechanismGeometryTests final : public juce::UnitTest
{
public:
    TapeMechanismGeometryTests() : UnitTest ("Tape mechanism geometry", "skin") {}
    void runTest() override
    {
        TapeMachineArtwork artwork;
        const auto render = [&] (double progress, double angle, bool native, float engagement = 1.0f)
        {
            const auto type = native ? std::unique_ptr<juce::ImageType> (new juce::NativeImageType())
                                     : std::unique_ptr<juce::ImageType> (new juce::SoftwareImageType());
            juce::Image image (juce::Image::ARGB, 1000, 450, true, *type);
            juce::Graphics graphics (image);
            TapeMachineArtwork::Frame frame;
            frame.progress = progress;
            frame.supplyAngle = angle;
            frame.takeupAngle = angle + 0.4;
            frame.engagement = engagement;
            artwork.draw (graphics, image.getBounds().toFloat(), frame);
            return image;
        };
        beginTest ("Cold tape artwork renders its current mechanical pose before full resources are ready");
        const auto alreadyReady = artwork.isReady();
        const auto startup = render (0.2, 0.7, false, 0.25f);
        const auto movedStartup = render (0.8, 1.9, false, 0.75f);
        int visible = 0, moved = 0;
        for (int y = 0; y < startup.getHeight(); ++y)
            for (int x = 0; x < startup.getWidth(); ++x)
            {
                if (startup.getPixelAt (x, y).getAlpha() > 128) ++visible;
                if (startup.getPixelAt (x, y) != movedStartup.getPixelAt (x, y)) ++moved;
            }
        expect (visible > 100000, "The first paint includes the machine instead of an empty surface");
        expect (moved > 10000, "The startup atlas follows reel position and head engagement");
        expect (artwork.isReady() == alreadyReady, "First paint does not synchronously prepare the full atlas");

        beginTest ("Full resources replace startup detail at the same pose on the message thread");
        bool notifiedOnMessageThread = false;
        artwork.onReady = [&]
        { notifiedOnMessageThread = juce::MessageManager::getInstance()->isThisTheMessageThread(); };
        artwork.prepare();
        expect (awaitArtworkPresentation ([&] { return artwork.isReady(); }));
        if (! artwork.isReady()) return;
        if (! alreadyReady) expect (awaitArtworkPresentation ([&] { return notifiedOnMessageThread; }));
        const auto detailed = render (0.2, 0.7, false, 0.25f).rescaled (125, 56);
        const auto compact = startup.rescaled (125, 56);
        double error = 0;
        for (int y = 0; y < compact.getHeight(); ++y)
            for (int x = 0; x < compact.getWidth(); ++x)
            {
                const auto a = compact.getPixelAt (x, y), b = detailed.getPixelAt (x, y);
                error += std::abs (int (a.getRed()) - int (b.getRed()))
                       + std::abs (int (a.getGreen()) - int (b.getGreen()))
                       + std::abs (int (a.getBlue()) - int (b.getBlue()))
                       + std::abs (int (a.getAlpha()) - int (b.getAlpha()));
            }
        expect (error / (125 * 56 * 4) < 12.0, "Resource refinement preserves the projected geometry and pose");
        TapeMachineArtwork anotherView;
        expect (anotherView.isReady(), "Other views reuse the prepared images without another load");

        beginTest ("Complete reel revolutions preserve the atlas phase in either direction and renderer");
        for (const auto native : { false, true })
        {
            const auto first = render (0.5, 0.12, native);
            for (const auto turns : { -4, -1, 1, 7 })
            {
                const auto wrapped = render (0.5, 0.12 + turns * juce::MathConstants<double>::twoPi, native);
                int changed = 0;
                for (int y = 0; y < first.getHeight(); ++y)
                    for (int x = 0; x < first.getWidth(); ++x)
                        if (first.getPixelAt (x, y) != wrapped.getPixelAt (x, y)) ++changed;
                expectEquals (changed, 0, "Phase wrapping must preserve shared lighting and the full mechanism");
            }
        }

        beginTest ("Animated reels remain inside their fixed physical envelope");
        for (const auto native : { false, true })
        {
            const auto first = render (0.5, 0, native);
            int movingFrames = 0;
            for (int step = 1; step < 36; ++step)
            {
                const auto image = render (0.5, juce::MathConstants<double>::twoPi * step / 36.0, native);
                int outsideChanges = 0, movingPixels = 0;
                const juce::Rectangle<int> leftReel (34, 144, 439, 158), rightReel (527, 144, 439, 158);
                for (int y = 0; y < image.getHeight(); ++y)
                    for (int x = 0; x < image.getWidth(); ++x)
                        if (image.getPixelAt (x, y) != first.getPixelAt (x, y))
                        {
                            if (leftReel.contains (x, y) || rightReel.contains (x, y)) ++movingPixels;
                            else ++outsideChanges;
                        }
                expectEquals (outsideChanges, 0, "Changing angle must leave the fixed deck and front assembly intact");
                if (movingPixels > 100) ++movingFrames;
            }
            expect (movingFrames >= 32, "The rendered apertures and physical spindle grip must rotate");
        }

        beginTest ("The fixed front mechanism retains its S-shaped tape and metal surfaces as both packs empty");
        for (const auto native : { false, true })
        {
            const auto first = render (0.5, 0, native);
            for (const auto progress : { 0.0, 0.25, 0.75, 1.0 })
            {
                const auto image = render (progress, 1.7, native);
                int changed = 0;
                for (int y = 350; y < 425; ++y)
                    for (int x = 70; x < 930; ++x)
                        if (image.getPixelAt (x, y) != first.getPixelAt (x, y)) ++changed;
                expectEquals (changed, 0, "Pack size must not alter the fixed front contact path or head cover");
            }
        }

        beginTest ("Playback engagement moves the slotted carriages without resizing the machine");
        for (const auto native : { false, true })
        {
            auto previous = render (0.5, 0.7, native, 0.0f);
            for (const auto engagement : { 0.5f, 1.0f })
            {
                const auto image = render (0.5, 0.7, native, engagement);
                int movingPixels = 0, envelopeChanges = 0;
                for (int y = 0; y < image.getHeight(); ++y)
                    for (int x = 0; x < image.getWidth(); ++x)
                    {
                        const auto before = previous.getPixelAt (x, y), after = image.getPixelAt (x, y);
                        if (before != after) ++movingPixels;
                        if ((before.getAlpha() > 8) != (after.getAlpha() > 8)) ++envelopeChanges;
                    }
                expect (movingPixels > 200, "The released, moving and engaged mechanisms have distinct rendered positions");
                expectEquals (envelopeChanges, 0, "The deck and console attachment must stay fixed during engagement");
                previous = image;
            }
        }
    }
} tapeMechanismGeometryTests;

class TapeSeekContinuityTests final : public juce::UnitTest
{
public:
    TapeSeekContinuityTests() : UnitTest ("Tape seek continuity", "skin") {}
    void runTest() override
    {
        beginTest ("Create a visible mechanical artwork presentation");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temp.getFile(), report), report.toText());
        const auto session = manager.activeSession();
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
        window.setSize (1000, 500);
        window.addToDesktop (0);
        window.setVisible (true);
        for (const auto destination : { 180.0, 30.0 })
        {
            beginTest (destination > 90 ? "Forward winding joins continuing playback without a dwell"
                                       : "Rewinding joins continuing playback without a dwell");
            AlbumArtworkComponent cover;
            window.addAndMakeVisible (cover);
            cover.setBounds (window.getLocalBounds());
            session->animations().setReduceMotionEnabled (true);
            cover.setArtworkStyle (ArtworkStyle::tapeMachine);
            AlbumArtworkTestAccess::position (cover, "continuity", 90.0, 300.0, 1000.0);
            session->animations().setReduceMotionEnabled (false);
            cover.setPlaybackActive (true);
            AlbumArtworkTestAccess::position (cover, "continuity", destination, 300.0, 1200.0);
            auto previous = AlbumArtworkTestAccess::tape (cover);
            int windingDwellFrames = 0, playbackDwellFrames = 0;
            for (int tick = 1; tick <= 72; ++tick)
            {
                const auto elapsed = tick * 1000.0 / 60.0;
                const auto now = 1200.0 + elapsed;
                // The main transport publishes at 5 Hz; artwork renders at 60 Hz.
                if (tick % 12 == 0)
                    AlbumArtworkTestAccess::position (cover, "continuity", destination + elapsed / 1000.0, 300.0, now);
                AlbumArtworkTestAccess::advance (cover, now);
                const auto frame = AlbumArtworkTestAccess::tape (cover);
                const auto speed = (frame.positionSeconds - previous.positionSeconds) * 60.0;
                if (elapsed >= 550.0 && elapsed <= 700.0 && std::abs (speed) < 0.1)
                    ++windingDwellFrames;
                if (elapsed >= 750.0 && speed < 0.25)
                    ++playbackDwellFrames;
                previous = frame;
            }
            expectEquals (windingDwellFrames, 0, "The winding motion must not inherit the vinyl arm's landing hold");
            expectEquals (playbackDwellFrames, 0, "Both reels must continue forward through the transition back to playback");
            expect (! AlbumArtworkTestAccess::moving (cover));
            expectWithinAbsoluteError (previous.progress, previous.positionSeconds / 300.0, 0.00001);
        }
        window.setLookAndFeel (nullptr);
    }
} tapeSeekContinuityTests;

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
        beginTest ("Vinyl stylus follows the real groove radius and lifts for seek and track changes");
        const auto captureNeedle = [&] (const juce::String& name)
        {
            if (captureRoot.isEmpty()) return;
            const auto file = juce::File (captureRoot).getChildFile (name + ".png");
            auto stream = file.createOutputStream();
            expect (stream != nullptr && stream->setPosition (0) && stream->truncate().wasOk()
                && juce::PNGImageFormat().writeImageToStream (snapshot(), *stream));
        };
        cover.setPlaybackActive (false);
        session->animations().setReduceMotionEnabled (true);
        const juce::Point<float> discCentre { 0.5f, 0.5f };
        for (const auto fraction : { 0.0, 0.5, 1.0 })
        {
            AlbumArtworkTestAccess::position (cover, "groove", fraction * 240.0, 240.0, 1000.0 + fraction * 1000.0);
            const auto needle = AlbumArtworkTestAccess::needle (cover);
            expectWithinAbsoluteError (needle.getDistanceFrom (discCentre), static_cast<float> (0.46 - 0.185 * fraction), 0.0001f);
            expectWithinAbsoluteError (needle.getDistanceFrom ({ 0.89f, 0.11f }), 0.6091813f, 0.0001f);
            expect (! AlbumArtworkTestAccess::moving (cover));
            expectWithinAbsoluteError (AlbumArtworkTestAccess::lift (cover), 0.0f, 0.0001f);
            captureNeedle ("vinyl-progress-" + juce::String (juce::roundToInt (fraction * 100)));
        }
        session->animations().setReduceMotionEnabled (false);
        const auto beforeSeek = AlbumArtworkTestAccess::angle (cover);
        AlbumArtworkTestAccess::position (cover, "groove", 60.0, 240.0, 3000.0);
        expect (AlbumArtworkTestAccess::moving (cover));
        AlbumArtworkTestAccess::advance (cover, 3072.0);
        expect (AlbumArtworkTestAccess::lift (cover) > 0.0f && AlbumArtworkTestAccess::lift (cover) < 1.0f);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::angle (cover), beforeSeek, 0.0001f, "The needle lifts before turning");
        captureNeedle ("vinyl-seek-lifting");
        AlbumArtworkTestAccess::advance (cover, 3360.0);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::lift (cover), 1.0f, 0.0001f);
        expect (AlbumArtworkTestAccess::angle (cover) < beforeSeek);
        captureNeedle ("vinyl-seek-moving");
        AlbumArtworkTestAccess::advance (cover, 3648.0);
        expect (AlbumArtworkTestAccess::lift (cover) > 0.0f && AlbumArtworkTestAccess::lift (cover) < 1.0f);
        captureNeedle ("vinyl-seek-lowering");
        AlbumArtworkTestAccess::advance (cover, 3720.0);
        expect (! AlbumArtworkTestAccess::moving (cover));
        expectWithinAbsoluteError (AlbumArtworkTestAccess::needle (cover).getDistanceFrom (discCentre), 0.41375f, 0.0001f);
        captureNeedle ("vinyl-seek-complete");

        AlbumArtworkTestAccess::position (cover, "next-track", 0.0, 180.0, 4000.0);
        AlbumArtworkTestAccess::advance (cover, 4396.0);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::lift (cover), 1.0f, 0.0001f);
        captureNeedle ("vinyl-track-change-lifted");
        AlbumArtworkTestAccess::advance (cover, 4720.0);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::needle (cover).getDistanceFrom (discCentre), 0.46f, 0.0001f);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::lift (cover), 0.0f, 0.0001f);

        cover.setPlaybackActive (true);
        AlbumArtworkTestAccess::position (cover, "next-track", 0.75, 180.0, 4750.0);
        expect (! AlbumArtworkTestAccess::moving (cover), "Regular transport updates track without lifting the arm");
        AlbumArtworkTestAccess::advance (cover, 4900.0);
        const auto tracking = AlbumArtworkTestAccess::angle (cover);
        cover.setPlaybackActive (false);
        AlbumArtworkTestAccess::position (cover, "next-track", 0.75, 180.0, 5000.0);
        expect (! AlbumArtworkTestAccess::moving (cover), "Pausing or buffering keeps the needle on its groove");
        expect (AlbumArtworkTestAccess::angle (cover) >= tracking);
        session->animations().setReduceMotionEnabled (true);
        AlbumArtworkTestAccess::position (cover, "unknown-duration", 50.0, 0.0, 5500.0);
        expect (! AlbumArtworkTestAccess::moving (cover));
        expect (AlbumArtworkTestAccess::needle (cover).getDistanceFrom (discCentre) > 0.49f,
                "Unknown duration keeps the needle parked outside the record");
        captureNeedle ("vinyl-unknown-duration");

        beginTest ("Vinyl keeps its platter and moving tonearm while the next cover loads asynchronously");
        const auto incomingCover = presentationCover();
        cover.setImage ("async-A", "First recording", incomingCover);
        AlbumArtworkTestAccess::position (cover, "async-A", 180.0, 240.0, 6000.0);
        const auto beforeTrackChange = snapshot();
        session->animations().setReduceMotionEnabled (false);
        juce::WaitableEvent readingCover, releaseCover;
        CurrentArtwork pendingArtwork ([&] (const juce::File&, bool&)
        {
            readingCover.signal();
            releaseCover.wait (3000);
            return incomingCover;
        });
        juce::ScopeGuard unblockCover ([&] { releaseCover.signal(); });
        bool coverArrived = false;
        pendingArtwork.onChange = [&] (const auto& id, const auto& name, const PreparedArtwork& images)
        {
            cover.setImage (id, name, images.cover, images.ambience);
            AlbumArtworkTestAccess::stopClock (cover);
            coverArrived = images.cover.isValid();
        };
        const auto changeStarted = juce::Time::getMillisecondCounterHiRes();
        AlbumArtworkTestAccess::position (cover, "async-B", 0.0, 240.0, changeStarted);
        pendingArtwork.setFile ("async-B", "Next recording", {});
        expect (AlbumArtworkTestAccess::moving (cover), "Clearing the old cover preserves the track-change motion");
        cover.setVisible (false);
        expect (AlbumArtworkTestAccess::moving (cover), "A temporary layout detachment preserves the motion timeline");
        cover.setVisible (true);
        AlbumArtworkTestAccess::stopClock (cover);
        const auto withoutCover = snapshot();
        const auto discDiameter = std::min (withoutCover.getWidth(), withoutCover.getHeight());
        const auto discBounds = withoutCover.getBounds().withSizeKeepingCentre (discDiameter, discDiameter);
        const auto groovePoint = discBounds.getTopLeft() + juce::Point<int> (discDiameter / 10, discDiameter / 2);
        const auto corner = discBounds.getTopLeft() + juce::Point<int> (discDiameter / 10, discDiameter / 10);
        expect (withoutCover.getPixelAt (groovePoint.x, groovePoint.y) == beforeTrackChange.getPixelAt (groovePoint.x, groovePoint.y),
                "The record grooves remain visible while artwork is missing");
        expect (withoutCover.getPixelAt (corner.x, corner.y).isTransparent(), "Missing Vinyl artwork keeps a circular silhouette");
        captureNeedle ("vinyl-next-cover-pending");
        pendingArtwork.setFile ("async-B", "Next recording", temp.getFile().getChildFile ("next-cover.png"));
        expect (readingCover.wait (1000));
        AlbumArtworkTestAccess::advance (cover, changeStarted + 100.0);
        expect (AlbumArtworkTestAccess::lift (cover) > 0.0f);
        const auto liftedAngle = AlbumArtworkTestAccess::angle (cover);
        const auto liftedHeight = AlbumArtworkTestAccess::lift (cover);
        const auto liftedWithoutArt = snapshot();
        captureNeedle ("vinyl-next-cover-lifting");
        releaseCover.signal();
        expect (awaitArtworkPresentation ([&] { return coverArrived; }));
        expect (AlbumArtworkTestAccess::moving (cover));
        expectWithinAbsoluteError (AlbumArtworkTestAccess::angle (cover), liftedAngle, 0.0001f);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::lift (cover), liftedHeight, 0.0001f,
                                   "Cover arrival preserves the lifted needle pose");
        const auto liftedWithArt = snapshot();
        int changedHardwarePixels = 0;
        for (int y = 0; y < liftedWithArt.getHeight(); y += 2)
            for (int x = 0; x < liftedWithArt.getWidth(); x += 2)
                if (juce::Point<float> (static_cast<float> (x), static_cast<float> (y))
                        .getDistanceFrom (discBounds.toFloat().getCentre()) > static_cast<float> (discDiameter) * 0.26f
                    && liftedWithArt.getPixelAt (x, y) != liftedWithoutArt.getPixelAt (x, y))
                    ++changedHardwarePixels;
        expectEquals (changedHardwarePixels, 0, "Only the record label changes when downloaded artwork arrives");
        captureNeedle ("vinyl-next-cover-arrived");
        AlbumArtworkTestAccess::advance (cover, changeStarted + 400.0);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::lift (cover), 1.0f, 0.0001f);
        captureNeedle ("vinyl-next-cover-moving");
        AlbumArtworkTestAccess::advance (cover, changeStarted + 720.0);
        expect (! AlbumArtworkTestAccess::moving (cover));
        expectWithinAbsoluteError (AlbumArtworkTestAccess::needle (cover).getDistanceFrom (discCentre), 0.46f, 0.0001f);
        captureNeedle ("vinyl-next-cover-complete");

        session->animations().setReduceMotionEnabled (true);
        cover.setImage ("without-art", "Recording without artwork", {});
        AlbumArtworkTestAccess::position (cover, "without-art", 90.0, 180.0, changeStarted + 2000.0);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::needle (cover).getDistanceFrom (discCentre), 0.3675f, 0.0001f);
        const auto noArtVinyl = snapshot();
        captureNeedle ("vinyl-recording-without-art");
        cover.setArtworkStyle (ArtworkStyle::cover);
        expect (artworkPixelChanges (noArtVinyl, snapshot()) > 500, "The Cover and Vinyl placeholders retain their respective presentations");
        cover.setArtworkStyle (ArtworkStyle::vinyl);
        cover.setImage ("presentation-fixture", "After the Rain", incomingCover);

        beginTest ("Tape reels conserve tape area and follow playback, seeking and reduced motion");
        cover.setArtworkStyle (ArtworkStyle::tapeMachine);
        expect (awaitArtworkPresentation ([&] { return cover.isTapeArtworkReady(); }));
        for (const auto fraction : { 0.0, 0.5, 1.0 })
        {
            AlbumArtworkTestAccess::position (cover, "tape", fraction * 240.0, 240.0, 1000.0 + fraction * 1000.0);
            const auto frame = AlbumArtworkTestAccess::tape (cover);
            expectWithinAbsoluteError (frame.progress, fraction, 0.00001);
            const auto supply = TapeMachineArtwork::tapeRadius (frame.progress, true);
            const auto takeup = TapeMachineArtwork::tapeRadius (frame.progress, false);
            expectWithinAbsoluteError (supply * supply + takeup * takeup, 0.183 * 0.183 + 0.070 * 0.070, 0.00001);
            captureNeedle ("tape-progress-" + juce::String (juce::roundToInt (fraction * 100)));
        }
        AlbumArtworkTestAccess::position (cover, "tape", 0.0, 240.0, 8000.0);
        session->animations().setReduceMotionEnabled (false);
        cover.setPlaybackActive (true);
        AlbumArtworkTestAccess::position (cover, "tape", 0.0, 240.0, 8000.0);
        AlbumArtworkTestAccess::advance (cover, 8200.0);
        expect (AlbumArtworkTestAccess::tape (cover).engagement > 0.8f);
        AlbumArtworkTestAccess::position (cover, "tape", 1.0, 240.0, 9000.0);
        AlbumArtworkTestAccess::advance (cover, 9600.0);
        const auto runningTape = AlbumArtworkTestAccess::tape (cover);
        expect (runningTape.supplyAngle > 0.0 && runningTape.takeupAngle > runningTape.supplyAngle,
                "Both reels turn forward and the smaller take-up reel turns faster");
        expectWithinAbsoluteError (runningTape.travel, runningTape.positionSeconds * 0.24, 0.00001);
        expect (! AlbumArtworkTestAccess::moving (cover));
        captureNeedle ("tape-playing");
        cover.setPlaybackActive (false);
        for (int tick = 1; tick <= 24; ++tick)
            AlbumArtworkTestAccess::position (cover, "tape", 1.0, 240.0, 9600.0 + tick * 100.0 / 3.0);
        AlbumArtworkTestAccess::advance (cover, 10400.0);
        const auto stoppedTape = AlbumArtworkTestAccess::tape (cover);
        expect (stoppedTape.engagement < 0.001f && ! stoppedTape.playing);
        for (int tick = 1; tick <= 15; ++tick)
            AlbumArtworkTestAccess::position (cover, "tape", 1.0, 240.0, 10400.0 + tick * 100.0 / 3.0);
        const auto settledTape = AlbumArtworkTestAccess::tape (cover);
        expect (juce::exactlyEqual (settledTape.positionSeconds, stoppedTape.positionSeconds)
            && juce::exactlyEqual (settledTape.supplyAngle, stoppedTape.supplyAngle)
            && juce::exactlyEqual (settledTape.takeupAngle, stoppedTape.takeupAngle)
            && juce::exactlyEqual (settledTape.travel, stoppedTape.travel)
            && juce::exactlyEqual (settledTape.progress, stoppedTape.progress)
            && juce::exactlyEqual (settledTape.engagement, stoppedTape.engagement),
                "Repeated paused transport samples settle to an identical frame after braking");
        captureNeedle ("tape-paused");
        AlbumArtworkTestAccess::position (cover, "tape", 180.0, 240.0, 11000.0);
        AlbumArtworkTestAccess::advance (cover, 11360.0);
        expect (AlbumArtworkTestAccess::moving (cover));
        expect (AlbumArtworkTestAccess::tape (cover).progress > stoppedTape.progress
            && AlbumArtworkTestAccess::tape (cover).progress < 0.75);
        captureNeedle ("tape-fast-forward");
        AlbumArtworkTestAccess::advance (cover, 11720.0);
        const auto forwardTape = AlbumArtworkTestAccess::tape (cover);
        expectWithinAbsoluteError (forwardTape.progress, 0.75, 0.00001);
        expectWithinAbsoluteError (forwardTape.positionSeconds, 180.0, 0.00001);
        AlbumArtworkTestAccess::position (cover, "tape", 30.0, 240.0, 12000.0);
        AlbumArtworkTestAccess::advance (cover, 12360.0);
        expect (AlbumArtworkTestAccess::tape (cover).supplyAngle < forwardTape.supplyAngle
            && AlbumArtworkTestAccess::tape (cover).takeupAngle < forwardTape.takeupAngle,
                "Both reels reverse together when seeking backwards");
        captureNeedle ("tape-rewind");
        AlbumArtworkTestAccess::advance (cover, 12720.0);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::tape (cover).progress, 0.125, 0.00001);
        session->animations().setReduceMotionEnabled (true);
        const auto reducedTape = AlbumArtworkTestAccess::tape (cover);
        AlbumArtworkTestAccess::position (cover, "tape", 80.0, 240.0, 13000.0);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::tape (cover).progress, 1.0 / 3.0, 0.00001);
        expectWithinAbsoluteError (AlbumArtworkTestAccess::tape (cover).supplyAngle, reducedTape.supplyAngle, 0.00001);
        cover.setImage ("tape-no-art", "Recording", {});
        AlbumArtworkTestAccess::position (cover, "tape-no-art", 0.0, 0.0, 14000.0);
        expect (! AlbumArtworkTestAccess::tape (cover).hasPosition && ! AlbumArtworkTestAccess::ticking (cover));
        captureNeedle ("tape-unknown-duration");
        cover.setArtworkStyle (ArtworkStyle::vinyl);
        cover.setImage ("presentation-fixture", "After the Rain", incomingCover);
        beginTest ("The page owns the intermediate fade when switching between Cover and Vinyl");
        cover.setPlaybackActive (false);
        state.artworkStyle = ArtworkStyle::vinyl;
        expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
        session->animations().setReduceMotionEnabled (false);
        const auto* duration = skin->tokens.find<int64_t> ("durations.pageChange");
        expect (duration != nullptr && *duration > 0);
        if (duration != nullptr && *duration > 0)
        {
            const auto initial = window.createComponentSnapshot (window.getLocalBounds());
            state.artworkStyle = ArtworkStyle::cover;
            expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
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

class ArtworkNavigationTests final : public juce::UnitTest
{
public:
    ArtworkNavigationTests() : UnitTest ("Artwork navigation", "skin") {}
    void runTest() override
    {
        beginTest ("Optional cover action accepts mouse, keyboard and accessibility activation with placeholder artwork");
        const auto temporary = juce::File ("/tmp").getChildFile ("moonwake-artwork-navigation-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { temporary.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temporary.getChildFile ("skin"), report), report.toText());
        const auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        PlayerController controller (std::make_unique<LibraryAudioBackend>(), {}, temporary.getChildFile ("artwork"),
            temporary.getChildFile ("cache"), MusicSourceStore (temporary.getChildFile ("sources.xml")));
        MusicLibraryPanel library (controller, adapter);
        TestUiRoot root;
        root.setLookAndFeel (&adapter);
        SkinInputScope inputScope (root);
        library.addTo (root);
        AlbumArtworkComponent cover, decorative, ambience (AlbumArtworkComponent::Display::ambience);
        root.addAndMakeVisible (cover);
        root.setSize (400, 300);
        cover.setBounds (20, 20, 48, 48);
        cover.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.mini");
        cover.setImage ("placeholder", "Current track", {});
        root.addToDesktop (0);
        root.setVisible (true);
        auto* button = [&]() -> juce::Button*
        {
            for (auto* child : cover.getChildren()) if (auto* action = dynamic_cast<juce::Button*> (child)) return action;
            return nullptr;
        }();
        expect (button != nullptr);
        if (! button) return;
        expect (! button->isVisible() && ! button->isEnabled());
        int actions = 0, routes = 0;
        library.onPageChanged = [&] { ++routes; };
        const auto action = [&] { ++actions; library.showPlayer(); };
        const auto before = cover.createComponentSnapshot (cover.getLocalBounds());
        cover.setOpenAction (action);
        expectEquals (artworkPixelChanges (before, cover.createComponentSnapshot (cover.getLocalBounds())), 0);
        expect (button->getWantsKeyboardFocus() && button->getMouseCursor() == juce::MouseCursor::PointingHandCursor);
        SkinComponentBindings bindings;
        expect (bindings.bind ("transport.artwork", cover, report), report.toText());
        SkinLayoutHost layout (manager, bindings);
        const auto stops = layout.createKeyboardFocusTraverser()->getAllComponents (&root);
        expect (std::find (stops.begin(), stops.end(), button) != stops.end());
        const auto click = [&] (juce::Point<int> local)
        {
            const auto point = root.getLocalPoint (&cover, local).toFloat();
            const auto time = juce::Time::currentTimeMillis();
            auto* peer = root.getPeer();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point,
                juce::ModifierKeys::leftButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time + 2);
        };
        for (const auto size : { juce::Point<int> { 48, 48 }, juce::Point<int> { 84, 60 }, juce::Point<int> { 220, 140 } })
        {
            cover.setSize (size.x, size.y);
            expect (button->getBounds() == cover.getLocalBounds());
            library.showOnline();
            const auto actionCount = actions, routeCount = routes;
            click ({ size.x - 2, size.y - 2 });
            expect (awaitArtworkPresentation ([&] { return actions > actionCount; }));
            expectEquals (actions, actionCount + 1);
            expectEquals (routes, routeCount + 1);
            expect (library.page() == MusicLibraryPanel::Page::player);
        }
        library.showLibrary();
        const auto placeholderBeforeFocus = cover.createComponentSnapshot (cover.getLocalBounds());
        button->grabKeyboardFocus();
        const auto beforeKey = actions;
        expect (button->hasKeyboardFocus (false));
        expect (root.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        expect (awaitArtworkPresentation ([&] { return actions > beforeKey; }));
        expectEquals (actions, beforeKey + 1);
        expect (library.page() == MusicLibraryPanel::Page::player);
        expect (artworkPixelChanges (placeholderBeforeFocus, cover.createComponentSnapshot (cover.getLocalBounds())) > 0);
        library.showOnline();
        // Synthetic peers have no native window handle; use the button's actual handler directly.
        auto accessible = static_cast<juce::Component*> (button)->createAccessibilityHandler();
        expect (accessible != nullptr);
        if (accessible)
        {
            expect (accessible->getRole() == juce::AccessibilityRole::button);
            expectEquals (accessible->getTitle(), juce::String ("Show now playing"));
            const auto beforePress = actions;
            expect (accessible->getActions().invoke (juce::AccessibilityActionType::press));
            expect (awaitArtworkPresentation ([&] { return actions > beforePress; }));
            expectEquals (actions, beforePress + 1);
            expect (library.page() == MusicLibraryPanel::Page::player);
        }

        beginTest ("Action binding preserves artwork pixels and unbinding cancels a queued activation");
        cover.setOpenAction ({});
        cover.setImage ("cover", "Current track", presentationCover());
        const auto image = cover.createComponentSnapshot (cover.getLocalBounds());
        cover.setOpenAction (action);
        expectEquals (artworkPixelChanges (image, cover.createComponentSnapshot (cover.getLocalBounds())), 0);
        button->grabKeyboardFocus();
        root.getProperties().set (JuceSkinAdapter::focusVisibleProperty, true);
        const auto focusedImage = cover.createComponentSnapshot (cover.getLocalBounds());
        expect (artworkPixelChanges (image, focusedImage) > 0);
        const auto centre = image.getBounds().reduced (8);
        expectEquals (artworkPixelChanges (image.getClippedImage (centre), focusedImage.getClippedImage (centre)), 0);
        click (cover.getLocalBounds().getCentre());
        expectEquals (artworkPixelChanges (image, cover.createComponentSnapshot (cover.getLocalBounds())), 0);
        const auto beforeUnbind = actions;
        button->triggerClick();
        cover.setOpenAction ({});
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        expectEquals (actions, beforeUnbind);
        expect (! button->isVisible() && ! button->isEnabled());
        const auto unboundStops = layout.createKeyboardFocusTraverser()->getAllComponents (&root);
        expect (std::find (unboundStops.begin(), unboundStops.end(), button) == unboundStops.end());
        expect (cover.getComponentAt (10, 10) == &cover);
        expect (cover.getMouseCursor() == juce::MouseCursor::NormalCursor);
        expectEquals (artworkPixelChanges (image, cover.createComponentSnapshot (cover.getLocalBounds())), 0);
        ambience.setOpenAction (action);
        for (auto* item : { &decorative, &ambience })
            for (auto* child : item->getChildren())
                if (auto* control = dynamic_cast<juce::Button*> (child)) expect (! control->isVisible() && ! control->isEnabled());
        beginTest ("Returning through the deck and catalogue preserves the chosen playback view across restart");
        expect (controller.getPreferredListeningView() == ListeningView::deck);
        const auto defaultRevision = controller.getStateRevision();
        controller.rememberListeningView (ListeningView::deck);
        expectEquals (controller.getStateRevision(), defaultRevision);
        const auto stateFile = temporary.getChildFile ("state.xml");
        const auto pluginsFile = temporary.getChildFile ("plugins.xml");
        for (const auto view : { ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer })
        {
            controller.rememberListeningView (view);
            const auto revision = controller.getStateRevision();
            controller.rememberListeningView (ListeningView::deck);
            expect (controller.getPreferredListeningView() == view);
            expectEquals (controller.getStateRevision(), revision);
            library.showOnline();
            library.showLibrary();
            controller.setWorkspaceMode (WorkspaceMode::studio);
            expect (controller.getPreferredListeningView() == view);
            expect (controller.saveState (stateFile, pluginsFile), controller.getLastStatusMessage());
            PlayerController reopened (std::make_unique<LibraryAudioBackend>(), {}, temporary.getChildFile ("reopened-artwork"),
                temporary.getChildFile ("reopened-cache"), MusicSourceStore (temporary.getChildFile ("reopened-sources.xml")));
            expect (reopened.loadState (stateFile, pluginsFile), reopened.getLastStatusMessage());
            expect (reopened.getPreferredListeningView() == view);
            reopened.rememberListeningView (ListeningView::deck);
            expect (reopened.getPreferredListeningView() == view);
        }
        root.removeFromDesktop();
        root.setLookAndFeel (nullptr);
    }
} artworkNavigationTests;

class PageNavigationTests final : public juce::UnitTest
{
public:
    PageNavigationTests() : UnitTest ("Page navigation", "skin") {}
    void runTest() override
    {
        beginTest ("Back follows visited pages and repeated navigation does not create duplicate history");
        const auto temporary = juce::File ("/tmp").getChildFile ("moonwake-page-navigation-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { temporary.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (temporary.getChildFile ("skin"), report)) { expect (false, report.toText()); return; }
        const auto session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        PlayerController controller (std::make_unique<LibraryAudioBackend>(), {}, temporary.getChildFile ("artwork"),
            temporary.getChildFile ("cache"), MusicSourceStore (temporary.getChildFile ("sources.xml")));
        MusicLibraryPanel library (controller, adapter);
        expect (! library.canGoBack());
        library.showPlayer(); library.showOnline(); library.showOnline(); library.selectCollection ("favourites");
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::online);
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::player);
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::overview && ! library.canGoBack());
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::overview && ! library.canGoBack());
        const auto playlist = controller.createSavedPlaylist ("Navigation fixture");
        library.selectCollection ("playlist:" + playlist);
        library.setQuery ("saved query");
        library.showOnline(); library.selectCollection ("favourites");
        library.goBack(); library.goBack();
        expect (library.page() == MusicLibraryPanel::Page::collection);
        expectEquals (controller.getLibraryCollectionId(), "playlist:" + playlist);
        expectEquals (controller.getLibrarySearchQuery(), juce::String ("saved query"));
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::overview && ! library.canGoBack());

        beginTest ("Main page headers share one back position and reclaim it when history is empty");
        TestUiRoot window;
        window.setLookAndFeel (&adapter); library.addTo (window);
        SkinComponentBindings bindings;
        library.bind (bindings, report);
        double progress = 0;
        std::vector<std::unique_ptr<juce::Component>> controls;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            if (bindings.find (descriptor.id)) continue;
            controls.push_back (makeSkinTestControl (descriptor.kind, progress));
            window.addAndMakeVisible (*controls.back());
            expect (bindings.bind (descriptor.id, *controls.back(), report), report.toText());
        }
        for (const auto& [id, text] : { std::pair { "nowPlaying.eyebrow", "Now Playing" },
                                       { "app.brand.title", "Moonwake" }, { "app.brand.eyebrow", "by Sam Kuler" } })
            dynamic_cast<juce::Label*> (bindings.find (id))->setText (text, juce::dontSendNotification);
        SkinLayoutHost host (manager, bindings);
        window.addToDesktop (0); window.setVisible (true);
        auto* back = dynamic_cast<juce::Button*> (bindings.find ("library.back"));
        expect (back != nullptr && window.getPeer()->getNativeHandle() == nullptr);
        if (! back) return;
        const auto apply = [&] (SkinLayoutEntry entry, bool dark)
        {
            SkinLayoutState state; state.darkAppearance = dark; state.navigationCanGoBack = library.canGoBack();
            expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
            library.updateNavigation (true);
        };
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_NAVIGATION_CAPTURES", {});
        for (bool dark : { false, true })
        for (const auto width : { 1040, 1240 })
        {
            while (library.canGoBack()) library.goBack();
            window.setSize (width, 800);
            apply (SkinLayoutEntry::library, dark);
            expect (! back->isShowing() && ! back->isEnabled());
            const auto baseline = window.getLocalArea (bindings.find ("library.breadcrumb"), bindings.find ("library.breadcrumb")->getLocalBounds());
            juce::Rectangle<int> backBounds;
            std::vector<juce::Image> backImages;
            int titleX = -1;
            for (int page = 0; page < 4; ++page)
            {
                auto entry = SkinLayoutEntry::listening;
                if (page == 0) library.showPlayer();
                if (page == 1) { library.showOnline(); entry = SkinLayoutEntry::online; }
                if (page == 2) { library.selectCollection ("favourites"); entry = SkinLayoutEntry::collection; }
                if (page == 3) { library.showLibrary(); entry = SkinLayoutEntry::library; }
                apply (entry, dark);
                expect (back->isShowing() && back->isEnabled());
                backImages.push_back (back->createComponentSnapshot (back->getLocalBounds()));
                const auto bounds = window.getLocalArea (back, back->getLocalBounds());
                auto* title = bindings.find (page == 0 ? "nowPlaying.eyebrow" : "library.breadcrumb");
                const auto heading = window.getLocalArea (title, title->getLocalBounds());
                if (page == 0) { backBounds = bounds; titleX = heading.getX(); }
                expect (bounds == backBounds && heading.getX() == titleX && heading.getX() > baseline.getX());
                expect (bounds.getWidth() == 32 && bounds.getHeight() == 32 && ! bounds.intersects (heading));
                if (page == 2) expectEquals (dynamic_cast<juce::Label*> (title)->getText(), juce::String ("Favourites"));
                if (captures.isNotEmpty())
                {
                    const auto directory = juce::File (captures); directory.createDirectory();
                    auto output = directory.getChildFile ((dark ? "dark-" : "light-") + juce::String (width)
                        + "-page-" + juce::String (page) + ".png").createOutputStream();
                    expect (output && output->setPosition (0) && output->truncate().wasOk()
                        && juce::PNGImageFormat().writeImageToStream (window.createComponentSnapshot (window.getLocalBounds()), *output));
                }
            }
            for (const auto& image : backImages)
                expectEquals (artworkPixelChanges (image, backImages[2]), 0,
                    "Every page uses the same back icon contrast in the current theme");
            back->onClick();
            expect (library.page() == MusicLibraryPanel::Page::collection && controller.getLibraryCollectionId() == "favourites");
        }
        window.removeFromDesktop(); window.setLookAndFeel (nullptr);
    }
} pageNavigationTests;
}
