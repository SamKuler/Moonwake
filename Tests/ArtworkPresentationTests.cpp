#include "app/PlayerViewMode.h"
#include "state/AppStateStore.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/VinylArm.h"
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
    static void position (AlbumArtworkComponent& view, juce::String id, double seconds, double duration, double now,
                          uint64_t selection = 0)
    {
        view.setPlaybackPositionAt (std::move (id), seconds, duration, now, selection);
        view.stopTimer();
    }
    static void advance (AlbumArtworkComponent& view, double now) { view.updatePlaybackMotion (now); }
    static juce::Point<float> needle (const AlbumArtworkComponent& view)
    { return AlbumArtworkComponent::needlePosition (view.tonearmAngle); }
    static float lift (const AlbumArtworkComponent& view) { return view.tonearmLift; }
    static float angle (const AlbumArtworkComponent& view) { return view.tonearmAngle; }
    static float arm (const AlbumArtworkComponent& view) { return view.displayedAngle(); }
    static float height (const AlbumArtworkComponent& view) { return view.displayedLift(); }
    static juce::Colour background (const AlbumArtworkComponent& view)
    {
        return view.blendedAmbience ({ 32.f, 32.f }).getPixelAt (16, 16);
    }
    static bool moving (const AlbumArtworkComponent& view) { return view.playbackMove.has_value(); }
    static void stopClock (AlbumArtworkComponent& view) { view.stopTimer(); }
    static TapeMachineArtwork::Frame tape (const AlbumArtworkComponent& view) { return view.tapeFrame(); }
    static float turn (AlbumArtworkComponent& view, double ms)
    {
        view.updatePlatter (view.lastRotationTick + ms);
        return view.displayedRotation();
    }
    static const ArtworkScene::Geometry& geometry (const AlbumArtworkComponent& view) { return view.scene.geometry; }
    static void clickRuler (AlbumArtworkComponent& view, float ratio)
    {
        const auto at = view.scene.geometry.ruler.getRelativePoint (ratio, .5f);
        view.press (at);
        view.release (at);
    }
    static void dragRuler (AlbumArtworkComponent& view, float from, float to)
    {
        const auto ruler = view.scene.geometry.ruler;
        view.press (ruler.getRelativePoint (from, .5f));
        view.drag (ruler.getRelativePoint (to, .5f), false);
        view.release (ruler.getRelativePoint (to, .5f));
    }
    static bool ticking (const AlbumArtworkComponent& view) { return view.isTimerRunning(); }

};

namespace
{
bool awaitArtworkPresentation (const std::function<bool()>& ready, double timeoutMs = 3000.);
// Full-resolution atlases decode on a low-priority worker. Their readiness
// gates pixel comparisons independently of the message-thread gesture deadline.
constexpr double tapeAtlasTimeoutMs = 30000.;
int artworkPixelChanges (const juce::Image&, const juce::Image&);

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
        ArtworkScene scene;
        const auto renderControls = [&] (bool pressed)
        {
            juce::Image image (juce::Image::ARGB, 1000, 571, true, juce::SoftwareImageType());
            juce::Graphics g (image);
            scene.geometry = {};
            scene.panel.hover = scene.panel.repeatOne ? ArtworkScene::Part::repeat : ArtworkScene::Part::play;
            scene.panel.pressed = pressed ? scene.panel.hover : ArtworkScene::Part::none;
            scene.drawTape (g, image.getBounds().toFloat(), artwork, {}, {}, true);
            return image;
        };
        const auto firstPanel = renderControls (false);
        const auto initialControls = scene.geometry;
        const auto playCentre = initialControls.play.getCentre().roundToInt();
        expect (firstPanel.getPixelAt (playCentre.x, playCentre.y).isOpaque());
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
        expect (awaitArtworkPresentation ([&] { return artwork.isReady(); }, tapeAtlasTimeoutMs));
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

        beginTest ("The refined face preserves hit regions and moving one key leaves both neighbours at rest");
        const auto atRest = renderControls (false);
        expect (scene.geometry.play == initialControls.play && scene.geometry.ruler == initialControls.ruler
                && scene.geometry.volume == initialControls.volume && scene.geometry.reference == initialControls.reference);
        const auto pressed = renderControls (true);
        const auto changedIn = [&] (juce::Rectangle<float> key)
        {
            const auto area = key.reduced (3).toNearestInt();
            return artworkPixelChanges (atRest.getClippedImage (area), pressed.getClippedImage (area));
        };
        expect (changedIn (scene.geometry.play) > 100);
        expectEquals (changedIn (scene.geometry.previous), 0);
        expectEquals (changedIn (scene.geometry.next), 0);

        beginTest ("Pressing repeat leaves the brushed metal below its socket untouched");
        scene.panel.repeatOne = true;
        const auto repeatOne = renderControls (true);
        const auto repeat = scene.geometry.repeat;
        const auto metal = repeat.withY (repeat.getBottom() + 5).withHeight (7).toNearestInt();
        expectEquals (artworkPixelChanges (atRest.getClippedImage (metal), repeatOne.getClippedImage (metal)), 0);
        expect (artworkPixelChanges (atRest.getClippedImage (repeat.toNearestInt()),
                                     repeatOne.getClippedImage (repeat.toNearestInt())) > 8);

        beginTest ("Complete reel revolutions preserve the atlas phase in either direction and renderer");
        for (const auto native : { false, true })
        {
            const auto rest = render (0.5, 0.0, native);
            const auto nudge = render (0.5, 0.008, native);
            const juce::Rectangle<int> supply (72, 86, 402, 185);
            expect (artworkPixelChanges (rest.getClippedImage (supply), nudge.getClippedImage (supply)) > 100,
                    "A small finger movement must turn the reel between baked angles");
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

        beginTest ("Slow winding crosses the midpoint between baked poses without a flash");
        for (bool native : { false, true })
        {
            const auto step = [&] (double degrees)
            {
                return render (.5, juce::degreesToRadians (degrees), native);
            };
            const auto difference = [] (const juce::Image& a, const juce::Image& b)
            {
                int sum = 0;
                for (int y = 98; y < 255; ++y)
                    for (int x = 78; x < 470; ++x)
                        sum += std::abs (int (a.getPixelAt (x, y).getGreen()) - int (b.getPixelAt (x, y).getGreen()));
                return sum;
            };
            const auto a = step (.60), b = step (.70), c = step (.80), d = step (.90);
            const auto adjacent = difference (a, b) + difference (c, d);
            expect (adjacent > 0 && difference (b, c) < adjacent,
                    "An equal angular step changed more pixels than both neighbouring steps together");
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
                const juce::Rectangle<int> leftReel (72, 86, 402, 185), rightReel (526, 86, 402, 185);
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
        beginTest ("Between clock reports reel speed stays steady and changing tracks never rewinds the previous song");
        {
            AlbumArtworkComponent cover;
            window.addAndMakeVisible (cover);
            cover.setBounds (window.getLocalBounds());
            cover.setArtworkStyle (ArtworkStyle::tapeMachine);
            session->animations().setReduceMotionEnabled (true);
            AlbumArtworkTestAccess::position (cover, "first", 210, 300, 1000);
            session->animations().setReduceMotionEnabled (false);
            cover.setPlaybackActive (true);
            auto previous = AlbumArtworkTestAccess::tape (cover);
            int irregular = 0;
            for (int tick = 1; tick <= 72; ++tick)
            {
                const auto elapsed = tick / 60.0;
                const auto now = 1000 + elapsed * 1000;
                if (tick % 12 == 0)
                    AlbumArtworkTestAccess::position (cover, "first", 210 + elapsed, 300, now);
                AlbumArtworkTestAccess::advance (cover, now);
                const auto frame = AlbumArtworkTestAccess::tape (cover);
                const double speed = (frame.positionSeconds - previous.positionSeconds) * 60;
                if (tick > 36 && (speed < .8 || speed > 1.2)) ++irregular;
                previous = frame;
            }
            expectEquals (irregular, 0);
            beginTest ("Redundant transport notifications do not restart the motor clock");
            for (int tick = 1; tick <= 60; ++tick)
            {
                const auto elapsed = tick / 60.0;
                const auto now = 2200 + elapsed * 1000;
                if (tick % 12 == 0 || tick % 12 == 1)
                {
                    const auto sample = 211.2 + (tick / 12) * .2;
                    AlbumArtworkTestAccess::position (cover, "first", sample, 300, now);
                }
                AlbumArtworkTestAccess::advance (cover, now);
                const auto frame = AlbumArtworkTestAccess::tape (cover);
                const auto speed = (frame.positionSeconds - previous.positionSeconds) * 60;
                if (speed < .75 || speed > 1.25) ++irregular;
                previous = frame;
            }
            expectEquals (irregular, 0);
            AlbumArtworkTestAccess::position (cover, "second", 0, 195, 3200);
            AlbumArtworkTestAccess::advance (cover, 3310);
            const auto next = AlbumArtworkTestAccess::tape (cover);
            expect (next.positionSeconds < .25 && next.progress < .002);
            expect (std::abs (previous.supplyAngle - next.supplyAngle) < 1.0);
        }
        for (const bool physical : { false, true })
        {
            beginTest (physical ? "Selecting another song rewinds both physical reels with the new clock"
                                : "Selecting another song rewinds both flat reels with the new clock");
            using Probe = AlbumArtworkTestAccess;
            juce::Slider seek;
            seek.setRange (0, 1);
            AlbumArtworkComponent deck;
            window.addAndMakeVisible (deck);
            deck.setBounds (window.getLocalBounds());
            deck.setArtworkStyle (ArtworkStyle::tapeMachine, { physical, false });
            deck.setTransport ({ nullptr, nullptr, nullptr, &seek });
            Probe::position (deck, "first", 156, 240, 1000, 1);
            Probe::position (deck, "selected", 0, 120, 1100, 2);
            const auto initial = Probe::tape (deck);
            const auto start = deck.createComponentSnapshot (deck.getLocalBounds());
            Probe::advance (deck, 1410);
            const auto winding = Probe::tape (deck);
            const auto middle = deck.createComponentSnapshot (deck.getLocalBounds());
            expectWithinAbsoluteError (winding.positionSeconds, 0., .001);
            expect (winding.supplyAngle < initial.supplyAngle - 1. && winding.takeupAngle < initial.takeupAngle - 1.,
                    "Manual selection must reverse both reels, including during paused playback");
            for (const auto& plane : Probe::geometry (deck).reels)
            {
                const auto centre = juce::Point<float>().transformedBy (plane);
                const auto hub = juce::Rectangle<int> (64, 64).withCentre (centre.roundToInt());
                expect (artworkPixelChanges (start.getClippedImage (hub), middle.getClippedImage (hub)) > 30,
                        "The hub must rotate independently of the guides and changing tape pack");
            }
            Probe::advance (deck, 2000);
            expect (! Probe::moving (deck));
            expectWithinAbsoluteError (Probe::tape (deck).progress, 0., .001);

            beginTest (physical ? "A click on the physical ruler runs the reels" : "A click on the flat ruler runs the reels");
            const auto before = Probe::tape (deck);
            seek.onValueChange = [&] { Probe::position (deck, "selected", seek.getValue() * 120, 120, 2100, 2); };
            Probe::clickRuler (deck, .75f);
            expectWithinAbsoluteError (seek.getValue(), .75, .001);
            Probe::advance (deck, 2460);
            const auto fast = Probe::tape (deck);
            expect (fast.supplyAngle > before.supplyAngle + 1. && fast.takeupAngle > before.takeupAngle + 1.,
                    "A single click must produce visible forward winding on both reels");
            Probe::advance (deck, 3000);
            expectWithinAbsoluteError (Probe::tape (deck).positionSeconds, 90., .01);
            seek.onValueChange = [&] { Probe::position (deck, "selected", seek.getValue() * 120, 120, 3100, 2); };
            Probe::dragRuler (deck, .75f, .25f);
            expectWithinAbsoluteError (Probe::tape (deck).positionSeconds, 30., .01,
                                       "Releasing a drag must retain its preview without winding the same distance twice");
        }
        beginTest ("Repeated selections keep the reels winding while remote durations arrive");
        {
            using Probe = AlbumArtworkTestAccess;
            AlbumArtworkComponent deck;
            window.addAndMakeVisible (deck);
            deck.setArtworkStyle (ArtworkStyle::tapeMachine, { false, false });
            deck.setPlaybackActive (true);
            Probe::position (deck, "first", 105, 180, 1000, 1);
            Probe::position (deck, "pending", 0, 0, 1100, 2);
            Probe::position (deck, "latest", 0, 0, 1260, 3);
            const auto before = Probe::tape (deck);
            Probe::position (deck, "latest", 0, 200, 1360, 3);
            for (int i = 1; i <= 36; ++i)
            {
                const auto elapsed = i / 30.;
                Probe::position (deck, "latest", elapsed, 200, 1360 + elapsed * 1000, 3);
                if (i == 9)
                {
                    const auto during = Probe::tape (deck);
                    expect (during.supplyAngle < before.supplyAngle - 1. && during.takeupAngle < before.takeupAngle - 1.);
                    expect (during.positionSeconds > 0 && during.positionSeconds < .4);
                }
            }
            const auto settled = Probe::tape (deck);
            Probe::advance (deck, 2600);
            const auto running = Probe::tape (deck);
            expect (running.supplyAngle > settled.supplyAngle && running.takeupAngle > settled.takeupAngle);
            expectWithinAbsoluteError (running.positionSeconds, 1.24, .16);
        }
        beginTest ("The tape head and pickup follow the consumed mix without starting a second track change");
        for (const auto style : { ArtworkStyle::tapeMachine, ArtworkStyle::vinyl })
        {
            AlbumArtworkComponent deck;
            window.addAndMakeVisible (deck);
            deck.setBounds (window.getLocalBounds());
            deck.setArtworkStyle (style, { false, false });
            deck.setPlaybackActive (true);
            using Probe = AlbumArtworkTestAccess;
            session->animations().setReduceMotionEnabled (true);
            Probe::position (deck, "a", 97, 100, 1000);
            session->animations().setReduceMotionEnabled (false);
            deck.setOverlap (.25, {}, {}, 1);
            const auto raised = Probe::height (deck);
            if (style == ArtworkStyle::vinyl) expect (raised > 0 && raised < 1);
            else expectWithinAbsoluteError (Probe::tape (deck).engagement, .5f, .01f);
            deck.setOverlap (.5, {}, {}, 1);
            Probe::position (deck, "b", 2.07, 180, 2000);
            expect (! Probe::moving (deck));
            expectWithinAbsoluteError (Probe::tape (deck).positionSeconds, 2.07, .001);
            if (style == ArtworkStyle::vinyl)
                expect (Probe::height (deck) > .99f && std::abs (Probe::arm (deck)) < .001f);
            else expect (Probe::tape (deck).engagement < .01f);
            deck.setOverlap (0, {}, {}, 1);
            Probe::position (deck, "b", 4.1, 180, 4000);
            expect (! Probe::moving (deck));
            if (style == ArtworkStyle::vinyl) expect (Probe::height (deck) < .01f && std::abs (Probe::arm (deck)) > .01f);
            else expect (Probe::tape (deck).engagement > .99f);
            session->animations().setReduceMotionEnabled (true);
            deck.setOverlap (.5, {}, {}, 1);
            expect (Probe::height (deck) < .01f);
            session->animations().setReduceMotionEnabled (false);
        }
        window.setLookAndFeel (nullptr);
    }
} tapeSeekContinuityTests;

bool awaitArtworkPresentation (const std::function<bool()>& ready, double timeoutMs)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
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

class CurrentArtworkTests final : public juce::UnitTest
{
public:
    CurrentArtworkTests() : UnitTest ("CurrentArtwork", "skin") {}
    void runTest() override
    {
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory);
        const auto file = root.getChildFile ("cover.png");
        const auto obsolete = root.getChildFile ("obsolete.png");
        juce::Image thumbnail (juce::Image::RGB, 12, 12, true, juce::SoftwareImageType());
        juce::Image full (juce::Image::RGB, 48, 48, true, juce::SoftwareImageType());
        juce::Image other (juce::Image::RGB, 24, 24, true, juce::SoftwareImageType());
        thumbnail.clear (thumbnail.getBounds(), juce::Colours::blue);
        full.clear (full.getBounds(), juce::Colours::blue);
        other.clear (other.getBounds(), juce::Colours::orange);
        std::atomic_int loads { 0 };
        juce::WaitableEvent reading, resume;
        CurrentArtwork source ([&] (const juce::File& path, bool&)
        {
            ++loads;
            reading.signal();
            resume.wait (3000);
            return path == obsolete ? other : full;
        });
        juce::ScopeGuard release ([&] { resume.signal(); });
        PreparedArtwork shown;
        juce::String occurrence;
        bool stale = false;
        const auto show = [&] (const auto& id, const auto&, const PreparedArtwork& value)
        {
            occurrence = id;
            shown = value;
            stale |= value.cover == other;
        };
        source.onPreview = show;
        source.onChange = show;

        beginTest ("The visible row paints before source verification and stays visible during file decoding");
        source.setFile ("first", "Song", {}, thumbnail);
        expect (shown.cover == thumbnail);
        source.setFile ("first", "Song", file, thumbnail);
        expect (reading.wait (3000));
        expect (shown.cover == thumbnail);
        source.setFile ("second", "Song", file);
        expect (occurrence == "second" && shown.cover == thumbnail);
        resume.signal();
        expect (awaitArtworkPresentation ([&] { return shown.cover == full && shown.ambience.isValid(); }));
        expectEquals (loads.load(), 1);
        const auto ambience = shown.ambience;
        source.setFile ("third", "Song", file, thumbnail);
        expect (occurrence == "third" && shown.cover == full && shown.ambience == ambience);

        beginTest ("A cold selection drops the old cover and a superseded read cannot replace a new preview");
        source.setFile ("slow", "Old", obsolete);
        expect (reading.wait (3000));
        expect (shown.cover.isNull() && shown.ambience.isNull());
        source.setFile ("new", "New", {}, thumbnail);
        expect (shown.cover == thumbnail && occurrence == "new");
        resume.signal();
        expect (awaitArtworkPresentation ([&] { return shown.ambience.isValid(); }));
        expect (! stale && shown.cover == thumbnail && occurrence == "new");
        expectEquals (loads.load(), 2);

        beginTest ("Preloading prepares the full cover and backdrop without publishing a selection");
        source.preload ({file});
        expect (reading.wait (3000));
        resume.signal();
        expect (awaitArtworkPresentation ([&] { return source.prepared (file).ambience.isValid(); }));
        const auto ready = source.prepared (file);
        expect (occurrence == "new" && shown.cover == thumbnail);
        source.setFile ("next", "Song", file);
        expect (occurrence == "next" && shown.cover == full && shown.ambience == ready.ambience);
        expectEquals (loads.load(), 3);
        source.preload ({file, obsolete});
        expect (reading.wait (3000));
        source.preload ({file});
        resume.signal();
        const auto replacement = root.getChildFile ("replacement.png");
        source.preload ({file, replacement});
        expect (reading.wait (3000));
        expect (source.prepared (obsolete).cover.isNull());
        source.setFile ("replacement", "New song", replacement);
        resume.signal();
        expect (awaitArtworkPresentation ([&] { return shown.ambience.isValid() && occurrence == "replacement"; }));
        expectEquals (loads.load(), 5);
        source.preload ({});
        expect (source.prepared (file).cover.isNull());

        beginTest ("The prepared backdrop blends continuously across the metadata handoff");
        AlbumArtworkComponent backdrop (AlbumArtworkComponent::Display::ambience);
        backdrop.setImage ("first", {}, full, full);
        backdrop.setOverlap (.5, other, other, 1.f);
        const auto half = AlbumArtworkTestAccess::background (backdrop);
        expectWithinAbsoluteError (static_cast<int> (half.getRed()), 128, 2);
        expectWithinAbsoluteError (static_cast<int> (half.getBlue()), 128, 2);
        backdrop.setOverlap (.5, full, full, 1.f);
        backdrop.setImage ("next", {}, other, other);
        expectWithinAbsoluteError (static_cast<int> (AlbumArtworkTestAccess::background (backdrop).getBlue()), 128, 2);
        backdrop.setOverlap (0, {}, {}, 1.f);
        expect (AlbumArtworkTestAccess::background (backdrop) == juce::Colours::orange);
    }
} currentArtworkTests;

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
        beginTest ("Each source retains its controls across a state round trip; older links resolve to one deck");
        expect (! AppStateStore::fromValueTree (tree).sourceEffects.enabled);
        tree.removeChild (tree.getChildWithName ("SourceEffects"), nullptr);
        tree.setProperty ("artworkStyle", "tapeMachine", nullptr);
        tree.setProperty ("artworkVinylApplySpeed", true, nullptr);
        tree.setProperty ("artworkTapeApplySpeed", true, nullptr);
        expect (AppStateStore::fromValueTree (tree).sourceEffects.active (SourceDeck::tape));
        stored.sourceEffects.vinyl = { true, true, -3.25f };
        stored.sourceEffects.tape.speed = 6.15f;
        stored.sourceEffects.toggle (SourceDeck::tape);
        for (const auto bypass : { false, true })
        {
            stored.sourceEffects.enabled = ! bypass;
            const auto xml = AppStateStore::toValueTree (stored).createXml();
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*xml));
            expect (restored.sourceEffects == stored.sourceEffects);
            expectWithinAbsoluteError (restored.sourceEffects.playbackRate(), bypass ? 1. : 1.0615, .00001);
        }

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
        const auto capture = [&] (const juce::String& name, const juce::Image& image)
        {
            if (captureRoot.isEmpty()) return;
            const auto file = juce::File (captureRoot).getChildFile (name);
            file.getParentDirectory().createDirectory();
            auto stream = file.createOutputStream();
            expect (stream != nullptr && stream->setPosition (0) && stream->truncate().wasOk()
                && juce::PNGImageFormat().writeImageToStream (image, *stream));
        };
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
            hideTestNotification (bindings);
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
                    capture (name, window.createComponentSnapshot (window.getLocalBounds()));
                }
            }
            auto lyricsState = state;
            lyricsState.listeningView = ListeningView::lyrics;
            const auto* artworkTab = bindings.find ("player.view.artwork");
            const auto tabBounds = window.getLocalArea (artworkTab, artworkTab->getLocalBounds());
            expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, lyricsState), report.toText());
            expect (window.getLocalArea (artworkTab, artworkTab->getLocalBounds()) == tabBounds);
        }
        beginTest ("All Artwork presentations fit the focused view and preserve the playback position");
        {
            SkinLayoutState view;
            view.listeningView = ListeningView::artwork;
            window.setSize (1040, 700);
            cover.setCredits ("Night Windows", "Moonwake Sessions");
            AlbumArtworkTestAccess::position (cover, "presentation-fixture", 96, 240, 1000);
            for (const auto style : { ArtworkStyle::cover, ArtworkStyle::vinyl, ArtworkStyle::tapeMachine })
            {
                view.artworkStyle = style;
                for (const bool paired : { false, true })
                {
                    if (paired && style == ArtworkStyle::cover) continue;
                    expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report,
                                        WorkspaceMode::listening, view), report.toText());
                    juce::Image flat;
                    for (const bool physical : { false, true })
                    {
                        cover.setArtworkStyle (style, { physical, paired });
                        const auto frame = cover.createComponentSnapshot (cover.getLocalBounds());
                        expect (frame.isValid());
                        if (physical) expect (artworkPixelChanges (flat, frame) > 500);
                        else flat = frame;
                        expectWithinAbsoluteError (AlbumArtworkTestAccess::tape (cover).progress, .4, .001);
                    }
                }
            }
        }
        beginTest ("The page shows around the flat record and tints the flat tape casing");
        for (const auto style : { ArtworkStyle::vinyl, ArtworkStyle::tapeMachine })
        {
            SkinLayoutState view;
            view.listeningView = ListeningView::artwork;
            view.artworkStyle = style;
            cover.setArtworkStyle (style, { false, false });
            for (const bool dark : { true, false })
            {
                view.darkAppearance = dark;
                expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report,
                                    WorkspaceMode::listening, view), report.toText());
                cover.setDarkAppearance (dark);
                const auto image = cover.createComponentSnapshot (cover.getLocalBounds());
                const auto& shape = AlbumArtworkTestAccess::geometry (cover);
                if (style == ArtworkStyle::vinyl)
                {
                    for (const auto offset : { juce::Point<float> (-.85f, .85f), juce::Point<float> (-1.04f, 0) })
                    {
                        const auto edge = offset.transformedBy (shape.record);
                        expect (image.getPixelAt (juce::roundToInt (edge.x), juce::roundToInt (edge.y)).isTransparent());
                        expect (shape.partAt (edge) == ArtworkScene::Part::none);
                    }
                    continue;
                }
                const auto point = juce::Point<float> (1.5f, 0).transformedBy (shape.reels[0]);
                const auto casing = image.getPixelAt (juce::roundToInt (point.x), juce::roundToInt (point.y));
                const auto warm = juce::Colour (dark ? 0xff392526 : 0xffead7d3).overlaidWith (casing);
                const auto cool = juce::Colour (dark ? 0xff252639 : 0xffd3d7ea).overlaidWith (casing);
                expect (dark ? warm.getPerceivedBrightness() < .4f : warm.getPerceivedBrightness() > .6f);
                expect (warm.getRed() > cool.getRed() && cool.getBlue() > warm.getBlue());
            }
        }
        beginTest ("Deck switches follow the bound transport and cancel on drag-out or source change");
        {
            juce::TextButton previous, start, next;
            juce::Slider seek, volume;
            seek.setRange (0, 1);
            volume.setRange (0, 1, .01);
            volume.setValue (.5, juce::dontSendNotification);
            int actions = 0, seeks = 0;
            start.onClick = [&] { ++actions; };
            seek.onValueChange = [&] { ++seeks; };
            cover.setTransport ({ &previous, &start, &next, &seek, &volume });
            using Point = juce::Point<float>;
            const auto renderDeck = [&] (ArtworkStyle style, bool physical, bool paired)
            {
                SkinLayoutState view;
                view.listeningView = ListeningView::artwork;
                view.artworkStyle = style;
                expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1,
                                    report, WorkspaceMode::listening, view), report.toText());
                cover.setArtworkStyle (style, { physical, paired });
                cover.setPlaybackPosition ("disc", 96, 240);
                seek.setValue (.4, juce::dontSendNotification);
                return cover.createComponentSnapshot (cover.getLocalBounds());
            };
            auto time = juce::Time::currentTimeMillis();
            const auto mouse = [&] (Point local, bool down)
            {
                window.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse,
                    window.getLocalPoint (&cover, local), down ? juce::ModifierKeys::leftButtonModifier : 0,
                    0, 0, time += 20);
            };
            const auto press = [&] (Point p) { mouse (p, false); mouse (p, true); };
            const auto& geometry = AlbumArtworkTestAccess::geometry (cover);
            window.setSize (1040, 700);
            const auto up = renderDeck (ArtworkStyle::tapeMachine, true, true);
            const auto key = geometry.play.getCentre();
            press (key);
            expect (artworkPixelChanges (up, cover.createComponentSnapshot (cover.getLocalBounds())) > 10);
            expectEquals (actions, 0);
            mouse (key, false);
            expectEquals (actions, 1);
            press (key);
            mouse (geometry.next.getCentre(), true);
            mouse (geometry.next.getCentre(), false);
            start.setEnabled (false);
            press (key);
            mouse (key, false);
            start.setEnabled (true);
            press (key);
            cover.setPlaybackPosition ("replacement", 72, 240);
            mouse (key, false);
            expectEquals (actions, 1);
            const auto dial = geometry.volume.getCentre();
            press (dial);
            mouse (dial.translated (0, -40), true);
            mouse (dial.translated (0, -40), false);
            expectWithinAbsoluteError (volume.getValue(), .75, .001);

            beginTest ("The machine operates the same commands when the player dock is absent");
            renderDeck (ArtworkStyle::tapeMachine, true, false);
            expect (cover.getWantsKeyboardFocus() && ! bindings.find ("transport.playPause")->isShowing());
            cover.grabKeyboardFocus();
            window.getProperties().set (JuceSkinAdapter::focusVisibleProperty, false);
            const auto pointer = cover.createComponentSnapshot (cover.getLocalBounds());
            window.getProperties().set (JuceSkinAdapter::focusVisibleProperty, true);
            const auto keyboard = cover.createComponentSnapshot (cover.getLocalBounds());
            const auto pad = geometry.play.expanded (3.f).getSmallestIntegerContainer();
            juce::Rectangle<int> feedback;
            for (int y = 0; y < keyboard.getHeight(); ++y)
                for (int x = 0; x < keyboard.getWidth(); ++x)
                    if (keyboard.getPixelAt (x, y) != pointer.getPixelAt (x, y))
                        feedback = feedback.getUnion ({ x, y, 1, 1 });
            expect (! feedback.isEmpty() && pad.contains (feedback),
                    "Focus " + feedback.toString() + " expected on play key " + pad.toString());
            window.getProperties().set (JuceSkinAdapter::focusVisibleProperty, false);
            expect (cover.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
            expectEquals (actions, 2);
            start.setEnabled (false);
            expect (! cover.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
            expectEquals (actions, 2);
            start.setEnabled (true);
            expect (cover.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
            expectWithinAbsoluteError (seek.getValue() * 240, 101.0, .001);
            expect (cover.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
            expectWithinAbsoluteError (volume.getValue(), .73, .001);
            beginTest ("The album moves between the front panel and the sleeve without changing the transport");
            bool expanded = false;
            cover.onToggleTapeSleeve = [&]
            {
                expanded = ! expanded;
                cover.setArtworkStyle (ArtworkStyle::tapeMachine, { true, expanded });
            };
            const auto compact = renderDeck (ArtworkStyle::tapeMachine, true, false);
            const auto thumbnailBounds = geometry.sleeve.getBounds();
            expect (! thumbnailBounds.isEmpty() && thumbnailBounds.getRight() < geometry.ruler.getX());
            const auto countBeforeCover = seeks;
            press (thumbnailBounds.getCentre());
            mouse (thumbnailBounds.getCentre(), false);
            const auto enlarged = cover.createComponentSnapshot (cover.getLocalBounds());
            const auto sleeveBounds = geometry.sleeve.getBounds();
            expect (expanded && sleeveBounds.getWidth() > 2 * thumbnailBounds.getWidth());
            expect (sleeveBounds.getRight() < geometry.volume.getX());
            expect (artworkPixelChanges (compact, enlarged) > 500);
            const auto dragSleeve = sleeveBounds.getCentre().translated (sleeveBounds.getWidth() * .28f, -15);
            press (sleeveBounds.getCentre());
            mouse (dragSleeve, true);
            mouse (dragSleeve, false);
            const auto turned = cover.createComponentSnapshot (cover.getLocalBounds());
            expect (expanded && artworkPixelChanges (enlarged, turned) > 500,
                    "Turning a sleeve inside its silhouette must not collapse it on release");
            expect (geometry.sleeve.getBounds().getWidth() < sleeveBounds.getWidth() * .94f);
            press (sleeveBounds.getCentre());
            mouse (sleeveBounds.getCentre(), false);
            expect (! expanded);
            expectEquals (seeks, countBeforeCover);
            expectEquals (actions, 2);
            cover.onToggleTapeSleeve = nullptr;

            beginTest ("A tilted 3D sleeve fits the artwork viewport when turning through its edge");
            {
                juce::Image image (juce::Image::ARGB, 980, 498, true);
                juce::Graphics g (image);
                ArtworkScene artwork;
                artwork.sleevePose = { 1.17f, .91f };
                auto canvas = artwork.compose (g, image.getBounds().toFloat(), ArtworkStyle::cover, { true, false });
                artwork.drawSleeve (g, canvas, ArtworkStyle::cover, true);
                const auto extent = artwork.geometry.sleeve.getBounds();
                expect (image.getBounds().toFloat().contains (extent) && extent.getHeight() > 300);
            }

            beginTest ("A perspective sleeve keeps the near edge larger and its contact shadow outside the hit target");
            for (const float direction : { -1.f, 1.f })
            {
                ArtworkScene scene;
                juce::Image image (juce::Image::ARGB, 512, 512, true);
                juce::Graphics g (image);
                scene.sleevePose = { direction * 1.0f - .32f, .14f };
                scene.drawSleeve (g, image.getBounds().toFloat(), ArtworkStyle::cover, true);
                const auto& shape = scene.geometry.sleeve;
                const auto extents = shape.getBounds();
                const auto height = [&] (float x)
                {
                    int count = 0;
                    for (int y = 0; y < image.getHeight(); ++y)
                        if (shape.contains (x, static_cast<float> (y))) ++count;
                    return count;
                };
                const auto left = height (extents.getX() + 10), right = height (extents.getRight() - 10);
                expect (direction * static_cast<float> (left - right) > 40);
                const int x = juce::roundToInt (direction > 0 ? extents.getX() + 10 : extents.getRight() - 10);
                const int y = juce::roundToInt (extents.getBottom()) + 2;
                expect (image.getPixelAt (x, y).getAlpha() > 0);
                expect (scene.geometry.partAt ({ static_cast<float> (x), static_cast<float> (y) }) == ArtworkScene::Part::none);
            }

            beginTest ("A case has one closed, selectable profile while rotating past edge-on");
            for (auto style : { ArtworkStyle::cover, ArtworkStyle::vinyl, ArtworkStyle::tapeMachine })
            {
                ArtworkScene scene;
                for (const float delta : { -.15f, -.015f, 0.f, .015f, .15f })
                {
                    juce::Image image (juce::Image::ARGB, 300, 300, true);
                    juce::Graphics g (image);
                    scene.sleevePose = { juce::MathConstants<float>::halfPi + delta - (style == ArtworkStyle::vinyl ? .19f : .32f), .7f };
                    scene.drawSleeve (g, image.getBounds().toFloat(), style, true);
                    const auto bounds = scene.geometry.sleeve.getBounds().getSmallestIntegerContainer();
                    bool solid = true;
                    for (int y = 50; y < 250 && solid; ++y)
                    {
                        const auto hit = [&] (int x)
                        {
                            return scene.geometry.partAt ({ static_cast<float> (x) + .5f, static_cast<float> (y) + .5f })
                                   == ArtworkScene::Part::sleeve;
                        };
                        int first = bounds.getX(), last = bounds.getRight() - 1;
                        while (first < last && ! hit (first)) ++first;
                        while (last > first && ! hit (last)) --last;
                        solid = last - first >= 3;
                        for (int x = first + 1; x < last; ++x)
                            solid &= hit (x) && image.getPixelAt (x, y).getAlpha() > 245;
                    }
                    expect (solid, "Continuous spine through edge-on rotation");
                }
            }

            beginTest ("An open artwork queue leaves the complete machine visible in both appearances");
            for (const bool dark : { false, true })
            {
                SkinLayoutState view;
                view.listeningView = ListeningView::artwork;
                view.artworkStyle = ArtworkStyle::tapeMachine;
                view.darkAppearance = dark;
                view.queueOpen = true;
                expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report,
                                    WorkspaceMode::listening, view), report.toText());
                auto* list = bindings.find ("queue.table");
                const auto listArea = window.getLocalArea (list, list->getLocalBounds());
                expect (list->isShowing() && listArea.getWidth() > 200);
                expect (! window.getLocalArea (&cover, cover.getLocalBounds()).intersects (listArea));
            }

            beginTest ("Machine keys keep shuffle, repeat, queue and the three VU positions reachable");
            juce::ToggleButton shuffle;
            juce::TextButton repeat, queue, processing;
            juce::Slider reference;
            reference.setRange (0, 2, 1);
            int shuffles = 0, repeats = 0, queues = 0, processingClicks = 0;
            shuffle.onClick = [&] { ++shuffles; };
            repeat.onClick = [&] { ++repeats; };
            queue.onClick = [&] { ++queues; };
            processing.onClick = [&] { ++processingClicks; };
            cover.setTransport ({ &previous, &start, &next, &seek, &volume, &shuffle, &repeat, &queue, nullptr, &reference });
            const auto click = [&] (Point p)
            {
                press (p);
                mouse (p, false);
            };
            for (const bool physical : { true, false })
            {
                renderDeck (ArtworkStyle::tapeMachine, physical, ! physical);
                const auto before = shuffles;
                click (geometry.shuffle.getCentre());
                expect (awaitArtworkPresentation ([&] { return shuffles == before + 1; }));
                expect (shuffle.getToggleState() == physical);
                click (geometry.repeat.getCentre());
                click (geometry.queue.getCentre());
                expectEquals (repeats, before + 1);
                expectEquals (queues, before + 1);
                expectEquals (actions, 2);
                const auto lever = geometry.reference;
                press (lever.getRelativePoint (.5f, .08f));
                expectWithinAbsoluteError (reference.getValue(), 2.0, .001);
                mouse (lever.getCentre(), true);
                expectWithinAbsoluteError (reference.getValue(), 1.0, .001);
                mouse (lever.getRelativePoint (.5f, .92f), true);
                mouse (lever.getRelativePoint (.5f, .92f), false);
                expectWithinAbsoluteError (reference.getValue(), 0.0, .001);
            }

            beginTest ("The system deck separates source playback and processing and honours unavailable controls");
            cover.setTransport ({ &previous, &start, &next, &seek, &volume, &shuffle, &repeat, nullptr, &processing, &reference });
            renderDeck (ArtworkStyle::tapeMachine, true, false);
            expect (geometry.queue.isEmpty() && ! geometry.processing.isEmpty());
            click (geometry.processing.getCentre());
            expectEquals (processingClicks, 1);
            expectEquals (queues, 2);
            expectEquals (actions, 2);
            repeat.setEnabled (false);
            reference.setEnabled (false);
            click (geometry.repeat.getCentre());
            click (geometry.reference.getRelativePoint (.5f, .08f));
            expectEquals (repeats, 2);
            expectWithinAbsoluteError (reference.getValue(), 0.0, .001);
            cover.setTransport ({ &previous, &start, &next, &seek, &volume });

            beginTest ("Tape ruler previews one position and seeks on release without pressing a transport key");
            for (bool physical : { true, false })
            {
                renderDeck (ArtworkStyle::tapeMachine, physical, physical);
                const auto count = seeks;
                const auto point = [&] (float fraction)
                {
                    return geometry.ruler.getRelativePoint (fraction, .75f);
                };
                press (point (.20f));
                expectWithinAbsoluteError (AlbumArtworkTestAccess::tape (cover).progress, .20, .01);
                mouse (point (.75f), true);
                expectWithinAbsoluteError (AlbumArtworkTestAccess::tape (cover).progress, .75, .01);
                expectEquals (seeks, count);
                mouse (point (.75f), false);
                expectEquals (seeks, count + 1);
                expectWithinAbsoluteError (seek.getValue(), .75, .01);
                expectEquals (actions, 2);
                seek.setEnabled (false);
                press (point (.20f));
                mouse (point (.20f), false);
                expectEquals (seeks, count + 1);
                seek.setEnabled (true);
            }

            beginTest ("Turning either reel previews winding across the angle seam and commits one seek on release");
            for (bool physical : { true, false })
            {
                renderDeck (ArtworkStyle::tapeMachine, physical, physical);
                for (const auto& reel : geometry.reels)
                {
                    const auto count = seeks;
                    const auto point = [&] (float a) { return Point (-.7f, a).transformedBy (reel); };
                    const auto origin = AlbumArtworkTestAccess::tape (cover);
                    press (point (-.35f));
                    mouse (point (0), true);
                    mouse (point (.35f), true);
                    const auto wound = AlbumArtworkTestAccess::tape (cover);
                    expect (wound.supplyAngle > origin.supplyAngle && wound.takeupAngle > origin.takeupAngle);
                    expect (wound.positionSeconds > origin.positionSeconds && wound.positionSeconds < origin.positionSeconds + 1);
                    expectEquals (seeks, count);
                    mouse (point (.35f), false);
                    expectEquals (seeks, count + 1);
                    expectWithinAbsoluteError (seek.getValue(), wound.progress, .00001);
                }
            }

            beginTest ("The cartridge takes precedence over the platter and an interrupted seek stays local");
            const auto tapeTravel = AlbumArtworkTestAccess::tape (cover).travel;
            window.setSize (1240, 800);
            for (bool physical : { true, false })
            {
                renderDeck (ArtworkStyle::vinyl, physical, ! physical);
                const auto beforeStart = actions;
                if (! physical)
                {
                    const auto spindle = Point().transformedBy (geometry.record);
                    expect (geometry.partAt (spindle) == ArtworkScene::Part::play);
                    press (spindle);
                    const auto groove = Point (-.75f, 0).transformedBy (geometry.record);
                    mouse (groove, true);
                    mouse (groove, false);
                    expectEquals (actions, beforeStart);
                }
                expect (geometry.partAt (geometry.play.getCentre()) == ArtworkScene::Part::play);
                press (geometry.play.getCentre());
                mouse (geometry.play.getCentre(), false);
                expectEquals (actions, beforeStart + 1);
                const auto at = [&] (float x, float y) { return Point (x, y).transformedBy (geometry.record); };
                const auto count = seeks;
                press (at (-.75f, 0));
                mouse (at (0, -.75f), true);
                mouse (at (0, -.75f), false);
                expectWithinAbsoluteError (seek.getValue() * 240, 96.45, .015);
                const auto handle = geometry.stylus;
                const auto inward = handle + (at (0, 0) - handle) * .20f;
                press (handle);
                mouse (inward, true);
                expectEquals (seeks, count + 1);
                mouse (inward, false);
                expect (seek.getValue() > .6 && seek.getValue() < .95);
                press (at (-.75f, 0));
                mouse (at (0, .75f), true);
                cover.setPlaybackPosition ("another", 12, 120);
                mouse (at (0, .75f), false);
                expectEquals (seeks, count + 2);
            }
            expectWithinAbsoluteError (AlbumArtworkTestAccess::tape (cover).travel, tapeTravel, .00001);

            beginTest ("Turntable controls are operable in preview mode and audio speed requires an explicit link");
            SourceEffects fx;
            int edits = 0;
            cover.onSourceEffectsChange = [&] (SourceEffects value) { fx = value; ++edits; };
            cover.setSourceEffects (fx, true);
            renderDeck (ArtworkStyle::vinyl, true, true);
            click (geometry.rpm.getCentre());
            expect (fx.vinyl.fast);
            expectWithinAbsoluteError (fx.playbackRate(), 1., .00001);
            fx.toggle (SourceDeck::vinyl);
            cover.setSourceEffects (fx, true);
            cover.createComponentSnapshot (cover.getLocalBounds());
            expectWithinAbsoluteError (fx.playbackRate(), 1.35, .00001);
            const auto cap = geometry.carriage.getCentre();
            press (cap);
            const auto high = cap.translated (0, -geometry.pitch.getHeight() * .48f);
            mouse (high, true);
            mouse (high, false);
            expectWithinAbsoluteError (fx.playbackRate(), 1.458, .00001);
            click (geometry.lock.getCentre());
            expectWithinAbsoluteError (fx.playbackRate(), 1.35, .00001);
            click (geometry.lock.getCentre());
            expectWithinAbsoluteError (fx.playbackRate(), 1.458, .00001);
            const auto beforeNavigation = edits;
            cover.setSourceEffects (fx, false);
            cover.setArtworkStyle (ArtworkStyle::cover);
            cover.setSourceEffects (fx, true);
            cover.setArtworkStyle (ArtworkStyle::tapeMachine);
            renderDeck (ArtworkStyle::vinyl, true, true);
            expectEquals (edits, beforeNavigation);
            expectWithinAbsoluteError (fx.playbackRate(), 1.458, .00001);
            const auto lampOff = cover.createComponentSnapshot (cover.getLocalBounds());
            click (geometry.lamp.getCentre());
            const auto lampOn = cover.createComponentSnapshot (cover.getLocalBounds());
            expect (artworkPixelChanges (lampOff, lampOn) > 100);
            const auto plays = actions;
            click (geometry.cue.getCentre());
            expectEquals (actions, plays + 1);
            const auto level = geometry.volume.getCentre();
            const auto oldGain = volume.getValue();
            press (level);
            mouse (level.translated (0, 32), true);
            mouse (level.translated (0, 32), false);
            expectWithinAbsoluteError (volume.getValue(), oldGain - .2, .001);
            fx.tape.speed = -8;
            fx.toggle (SourceDeck::tape);
            cover.setSourceEffects (fx, true);
            click (geometry.rpm.getCentre());
            expect (! fx.vinyl.fast);
            expectWithinAbsoluteError (fx.playbackRate(), .92, .00001);
            cover.onSourceEffectsChange = {};
            cover.setSourceEffects ({}, true);

            beginTest ("The raised and retracted cue light stay inside the curved front lip of the socket");
            ArtworkScene turntable;
            for (int step = 0; step <= 2; ++step)
            {
                turntable.deck.lamp = .5f * static_cast<float> (step);
                juce::Image detail (juce::Image::RGB, 240, 200, true, juce::SoftwareImageType());
                {
                    juce::Graphics g (detail);
                    const auto origin = Point (84, 104) - VinylDeck::lamp * 4;
                    turntable.drawTurntable (g, juce::Rectangle<float> (2000, 1680).withCentre (origin), 0, 0, 0);
                }
                capture ("cue-light-" + juce::String (step) + ".png", detail);
                // At four pixels per mm the seal is exposed on both sides of the barrel's front arc.
                const auto lens = detail.getPixelAt (84, 99 - step * 26).getBrightness();
                expect (lens > .5f);
                for (int x : { 62, 105 })
                    expect (detail.getPixelAt (x, 120).getBrightness() < lens * .4f);
            }
            beginTest ("Both vinyl views share the parked S bend and leave its empty chord clear");
            for (const bool physical : { false, true })
            {
                renderDeck (ArtworkStyle::vinyl, physical, true);
                cover.setPlaybackPosition ("disc", 0, 240);
                cover.createComponentSnapshot (cover.getLocalBounds());
                const auto bend = Point (1.375f, .22f).transformedBy (geometry.record);
                const auto chord = Point (1.211f, .22f).transformedBy (geometry.record);
                expect (geometry.partAt (bend) == ArtworkScene::Part::pickup);
                expect (geometry.partAt (chord) == ArtworkScene::Part::none);
                expect (cover.getLocalBounds().toFloat().contains (geometry.pickup.getBounds()));
            }
            beginTest ("The physical pickup leaves its cradle and moves independently of the motor");
            renderDeck (ArtworkStyle::vinyl, true, true);
            cover.setPlaybackPosition ("disc", 0, 240);
            cover.createComponentSnapshot (cover.getLocalBounds());
            const auto atRest = geometry.stylus;
            expect (geometry.onDisc (ArtworkScene::Part::pickup, atRest).getDistanceFromOrigin() > 1.0f);
            press (atRest);
            cover.createComponentSnapshot (cover.getLocalBounds());
            expect (geometry.stylus.getDistanceFrom (atRest) < 1.0f);
            mouse (atRest, false);
            session->animations().setReduceMotionEnabled (false);
            cover.setPlaybackActive (true);
            AlbumArtworkTestAccess::advance (cover, juce::Time::getMillisecondCounterHiRes() + 850);
            cover.createComponentSnapshot (cover.getLocalBounds());
            expect (geometry.onDisc (ArtworkScene::Part::pickup, geometry.stylus).getDistanceFromOrigin() < 1.0f);
            expectWithinAbsoluteError (geometry.onDisc (ArtworkScene::Part::pickup, geometry.stylus).getDistanceFromOrigin(),
                                       .92f, .004f, "The stylus must meet the actual lead-in");
            press (geometry.stylus);
            const auto initial = AlbumArtworkTestAccess::turn (cover, 0);
            const auto quarter = AlbumArtworkTestAccess::turn (cover, 450);
            expectWithinAbsoluteError (std::remainder (quarter - initial, juce::MathConstants<float>::twoPi),
                                       juce::MathConstants<float>::halfPi, .0001f);
            mouse (geometry.stylus, false);
            const auto edge = Point (-.75f, 0).transformedBy (geometry.record);
            press (edge);
            expectWithinAbsoluteError (AlbumArtworkTestAccess::turn (cover, 450), quarter, .0001f);
            mouse (edge, false);
            beginTest ("Changing vinyl clears the record before the pickup returns to the lead-in");
            const auto switchTime = juce::Time::getMillisecondCounterHiRes() + 2000;
            AlbumArtworkTestAccess::position (cover, "next-record", 0, 210, switchTime);
            AlbumArtworkTestAccess::advance (cover, switchTime + 360);
            cover.createComponentSnapshot (cover.getLocalBounds());
            expect (geometry.onDisc (ArtworkScene::Part::pickup, geometry.stylus).getDistanceFromOrigin() > 1.0f);
            AlbumArtworkTestAccess::advance (cover, switchTime + 850);
            cover.createComponentSnapshot (cover.getLocalBounds());
            expectWithinAbsoluteError (geometry.onDisc (ArtworkScene::Part::pickup, geometry.stylus).getDistanceFromOrigin(),
                                       .92f, .004f);
            cover.setPlaybackActive (false);
            beginTest ("An unknown duration parks the cartridge clear of a spinning record");
            cover.setPlaybackActive (true);
            cover.setPlaybackPosition ("stream", 0, 0);
            AlbumArtworkTestAccess::advance (cover, juce::Time::getMillisecondCounterHiRes() + 1500);
            cover.createComponentSnapshot (cover.getLocalBounds());
            expect (geometry.onDisc (ArtworkScene::Part::pickup, geometry.stylus).getDistanceFromOrigin() > 1);
            cover.setPlaybackActive (false);
            session->animations().setReduceMotionEnabled (true);
            cover.setTransport ({});
            cover.setPlaybackPosition ("presentation-fixture", 96, 240);
        }
        beginTest ("The folded metal face stays continuous across the deck and control panel");
        TapeMachineArtwork coverMachine;
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800),
                                 juce::Point<int> (1600, 700), juce::Point<int> (1600, 1000) })
        {
            SkinLayoutState tape;
            tape.listeningView = ListeningView::artwork;
            tape.artworkStyle = ArtworkStyle::tapeMachine;
            window.setSize (size.x, size.y);
            cover.setArtworkStyle (tape.artworkStyle);
            expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report,
                                WorkspaceMode::listening, tape), report.toText());
            expect (awaitArtworkPresentation ([&] { return cover.isTapeArtworkReady(); }, tapeAtlasTimeoutMs));
            if (! cover.isTapeArtworkReady()) break;
            ArtworkScene composition;
            const auto available = cover.getLocalBounds().toFloat();
            for (const bool paired : { false, true })
                for (int scale : { 1, 2 })
                {
                    juce::Image image (juce::Image::ARGB, cover.getWidth() * scale, cover.getHeight() * scale, true);
                    juce::Graphics g (image);
                    g.addTransform (juce::AffineTransform::scale (static_cast<float> (scale)));
                    const auto device = composition.compose (g, available, ArtworkStyle::tapeMachine, { true, paired });
                    composition.drawTape (g, device, coverMachine, AlbumArtworkTestAccess::tape (cover), {}, true);
                    const auto face = device * static_cast<float> (scale);
                    const int y = juce::roundToInt (face.getBottom() - face.getWidth() * TapeMachineArtwork::panelHeight / 1000);
                    const int band = juce::roundToInt (face.getWidth() * 0.015f);
                    int weakestHighlight = 255, largestStep = 0;
                    for (int column = 1; column < 40; ++column)
                    {
                        const int x = juce::roundToInt (face.getX() + face.getWidth() * static_cast<float> (column) / 40);
                        int peak = 0;
                        for (int row = y - band * 2; row < y - band; ++row)
                            peak = std::max<int> (peak, image.getPixelAt (x, row).getGreen());
                        weakestHighlight = std::min (weakestHighlight, peak - image.getPixelAt (x, y - band).getGreen());
                        for (int row = y - band / 3; row <= y + 1; ++row)
                            largestStep = std::max (largestStep, std::abs (image.getPixelAt (x, row).getGreen()
                                                                       - image.getPixelAt (x, row - 1).getGreen()));
                    }
                    expect (weakestHighlight >= 10, "Fold contrast " + juce::String (weakestHighlight));
                    expect (largestStep < 24, "Flat aluminium joint step " + juce::String (largestStep));
                }
        }
        window.setSize (1240, 800);
        beginTest ("Vinyl rotates steadily after cueing, coasts to rest and honours reduced motion");
        SkinLayoutState state;
        state.listeningView = ListeningView::artwork;
        expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
        cover.setArtworkStyle (ArtworkStyle::vinyl);
        const auto snapshot = [&] { return cover.createComponentSnapshot (cover.getLocalBounds()); };
        session->animations().setReduceMotionEnabled (false);
        cover.setPlaybackActive (true);
        AlbumArtworkTestAccess::advance (cover, juce::Time::getMillisecondCounterHiRes() + 850);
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
        capture ("vinyl-playing-start.png", before);
        capture ("vinyl-playing-advanced.png", advanced);
        cover.setPlaybackActive (false);
        const auto stopTime = juce::Time::getMillisecondCounterHiRes();
        AlbumArtworkTestAccess::advance (cover, stopTime + 120);
        const auto coasting = AlbumArtworkTestAccess::turn (cover, 0);
        const auto coastStep = std::remainder (AlbumArtworkTestAccess::turn (cover, 60) - coasting,
                                               juce::MathConstants<float>::twoPi);
        expectWithinAbsoluteError (coastStep, juce::MathConstants<float>::pi / 30.f, .001f);
        AlbumArtworkTestAccess::advance (cover, stopTime + 300);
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
            capture (name + ".png", snapshot());
        };
        cover.setPlaybackActive (true);
        session->animations().setReduceMotionEnabled (true);
        const juce::Point<float> discCentre { 0.5f, 0.5f };
        for (const auto fraction : { 0.0, 0.5, 1.0 })
        {
            AlbumArtworkTestAccess::position (cover, "groove", fraction * 240.0, 240.0, 1000.0 + fraction * 1000.0);
            const auto needle = AlbumArtworkTestAccess::needle (cover);
            expectWithinAbsoluteError (needle.getDistanceFrom (discCentre), static_cast<float> (0.46 - 0.185 * fraction), 0.0001f);
            snapshot();
            const auto& deck = AlbumArtworkTestAccess::geometry (cover);
            const auto tip = deck.onDisc (ArtworkScene::Part::pickup, deck.stylus) * .5f + discCentre;
            expectWithinAbsoluteError (tip.getDistanceFrom (needle), 0.f, .0001f,
                                       "The drag anchor rests on the needle at every groove");
            expect (deck.partAt (deck.stylus) == ArtworkScene::Part::pickup);
            const auto pivot = discCentre + VinylArm::pivot / VinylArm::diameter;
            expectWithinAbsoluteError (needle.getDistanceFrom (pivot) / pivot.getDistanceFrom (discCentre),
                                       230.f / 215.f, .0001f);
            cover.setArtworkStyle (ArtworkStyle::vinyl, { true, false });
            snapshot();
            const auto physicalTip = deck.onDisc (ArtworkScene::Part::pickup, deck.stylus) * .5f + discCentre;
            expectWithinAbsoluteError (physicalTip.getDistanceFrom (tip), 0.f, .0001f,
                                       "Changing projection preserves the stylus position on the record");
            expect (deck.partAt (deck.stylus) == ArtworkScene::Part::pickup);
            cover.setArtworkStyle (ArtworkStyle::vinyl, { false, false });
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
        expect (withoutCover.getPixelAt (corner.x, corner.y).isTransparent()
                && withoutCover.getPixelAt (groovePoint.x, groovePoint.y).isOpaque(),
                "The circular record keeps its silhouette while the cover loads");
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
        expect (awaitArtworkPresentation ([&] { return cover.isTapeArtworkReady(); }, tapeAtlasTimeoutMs));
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
        const auto initialTape = AlbumArtworkTestAccess::tape (cover);
        AlbumArtworkTestAccess::advance (cover, 8200.0);
        expect (AlbumArtworkTestAccess::tape (cover).engagement > 0.8f);
        AlbumArtworkTestAccess::position (cover, "tape", 1.0, 240.0, 9000.0);
        AlbumArtworkTestAccess::advance (cover, 9600.0);
        const auto runningTape = AlbumArtworkTestAccess::tape (cover);
        const auto supplyTurn = runningTape.supplyAngle - initialTape.supplyAngle;
        const auto takeupTurn = runningTape.takeupAngle - initialTape.takeupAngle;
        expect (supplyTurn > 0.0 && takeupTurn > supplyTurn,
                "Both reels turn forward and the smaller take-up reel turns faster");
        expectWithinAbsoluteError (runningTape.travel - initialTape.travel,
                                   (runningTape.positionSeconds - initialTape.positionSeconds) * 0.24, 0.00001);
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

        beginTest ("Main page headers reserve both directions at every history position");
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
        auto* forward = dynamic_cast<juce::Button*> (bindings.find ("library.forward"));
        expect (back && forward && window.getPeer()->getNativeHandle() == nullptr);
        if (! back || ! forward) return;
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
            expect (back->isShowing() && ! back->isEnabled() && forward->isShowing() && forward->isEnabled());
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
                auto* title = bindings.find (page == 0 ? "nowPlaying.eyebrow" : page == 1 ? "library.online.toolbar" : "library.breadcrumb");
                const auto heading = window.getLocalArea (title, title->getLocalBounds());
                if (page == 0) { backBounds = bounds; titleX = heading.getX(); }
                const auto next = window.getLocalArea (forward, forward->getLocalBounds());
                expect (bounds == backBounds && heading.getX() == titleX && heading.getX() == baseline.getX());
                expect (! forward->isEnabled() && next == bounds.translated (40, 0) && next.getRight() + 8 == titleX);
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
