#include "fixtures/TestComponentPeer.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinSession.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/VinylArm.h"

namespace
{
juce::MemoryBlock artworkBytes (const juce::String& text)
{
    return { text.toRawUTF8(), text.getNumBytesAsUTF8() };
}

juce::Image artworkSnapshot (AlbumArtworkComponent& view)
{
    juce::Image image (juce::Image::ARGB, view.getWidth(), view.getHeight(), true, juce::SoftwareImageType());
    juce::Graphics g (image);
    view.paint (g);
    return image;
}

int artworkPixels (const juce::Image& image, juce::Colour colour, int tolerance = 0)
{
    int count = 0;
    const juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < pixels.height; ++y)
        for (int x = 0; x < pixels.width; ++x)
        {
            const auto sample = pixels.getPixelColour (x, y);
            if (std::abs (sample.getRed() - colour.getRed()) <= tolerance
                && std::abs (sample.getGreen() - colour.getGreen()) <= tolerance
                && std::abs (sample.getBlue() - colour.getBlue()) <= tolerance)
                ++count;
        }
    return count;
}

juce::Colour sampled (const juce::Image& image, juce::Point<float> at)
{
    const auto pixel = at.roundToInt();
    return image.getPixelAt (pixel.x, pixel.y);
}
}

class SkinArtworkStyleTests final : public juce::UnitTest
{
public:
    SkinArtworkStyleTests() : UnitTest ("SkinArtworkStyle", "skin") {}

    void runTest() override
    {
        using Part = ArtworkScene::Part;
        using Point = juce::Point<float>;
        beginTest ("Device surfaces compile through the package asset and composite context checks");
        SkinValidationReport report;
        const auto builtIn = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto base = builtIn ? SkinCompiler::compile (*builtIn, {}, report) : nullptr;
        expect (base != nullptr, report.toText());
        if (! base) return;
        const juce::Colour lifted (0xfffe6b01), engaged (0xffef00fe);
        juce::Image strip (juce::Image::RGB, 32, 8, true, juce::SoftwareImageType());
        strip.clear ({ 0, 0, 16, 8 }, lifted);
        strip.clear ({ 16, 0, 16, 8 }, engaged);
        juce::MemoryOutputStream png;
        expect (juce::PNGImageFormat().writeImageToStream (strip, png));
        std::vector<SkinPackage::EmbeddedFile> files {
            { "manifest.json", artworkBytes (R"({
                "skinApi":1,"id":"com.example.artwork","version":"1.0.0","name":"Artwork",
                "author":{"name":"Tests"},"minAppVersion":"0.14.0","extends":"builtin.foundation",
                "capabilities":["tokens","renderers"],
                "entrypoints":{"tokens":"tokens.json","components":"components/index.json"}
            })") },
            { "tokens.json", artworkBytes (R"({
                "colors":{"artwork.paper":"#1C353B","artwork.ink":"#ED00F3",
                          "artwork.reflection":"#FFFFFF00","artwork.shadow":"#00000000"},
                "metrics":{"artwork.ambienceDrift":0},
                "durations":{"artwork.armMove":200,"artwork.tapeEngage":0},
                "strings":{"artwork.armEasing":"linear"}
            })") },
            { "components/index.json", artworkBytes (R"({
                "artwork":{"rounded":{"renderer":"components/rounded.json","slots":{
                    "frame.background":"surface.artworkOverlay","frame.overlay":"surface.artworkOverlay",
                    "tape.control":"surface.key"
                }},"device":{"renderer":"components/artwork.json","slots":{
                    "frame.background":"surface.default","frame.overlay":"surface.artworkOverlay",
                    "vinyl.record":"surface.record","vinyl.arm":"surface.arm",
                    "vinyl.labelRim":"surface.trim","vinyl.armBase":"surface.trim",
                    "vinyl.lampGlow":"surface.trim","vinyl.readout":"label.readout",
                    "tape.head":"surface.head","tape.reel":"surface.reel","tape.control":"surface.key"
                }}},
                "label":{"readout":"components/readout.json"},
                "surface":{"record":"components/record.json","arm":"components/arm.json",
                           "trim":"components/trim.json",
                           "head":"components/head.json","reel":"components/reel.json","key":"components/key.json"}
            })") },
            { "components/artwork.json", builtIn->readBinary ("components/artwork.json", report) },
            { "components/rounded.json", artworkBytes (R"({
                "apiVersion":1,"target":"artwork","layers":[
                    {"id":"image-clip","type":"roundedRect","frame":{"anchor":"bounds"},
                     "radius":287,"clip":true,"fill":"#00000000"}
                ]
            })") },
            { "components/trim.json", artworkBytes (R"({
                "apiVersion":1,"target":"surface","layers":[
                    {"id":"rim","type":"ellipse","frame":{"anchor":"bounds"},"fill":"#ED00F3",
                     "visible":{"$expr":"artwork.part == 'labelRim'"}},
                    {"id":"base","type":"ellipse","frame":{"anchor":"bounds"},"fill":"#36E5FA",
                     "visible":{"$expr":"artwork.part == 'armBase'"}},
                    {"id":"glow","type":"ellipse","frame":{"anchor":"bounds"},"fill":"#6D20EF",
                     "visible":{"$expr":"artwork.part == 'lampGlow' and state.selected and value.normalized > 0.5"}}
                ]
            })") },
            { "components/readout.json", artworkBytes (R"({
                "apiVersion":1,"target":"label","layers":[
                    {"id":"box","type":"rect","frame":{"anchor":"bounds"},"fill":"#D10D46",
                     "visible":{"$expr":"artwork.part == 'record' and state.hover"}},
                    {"id":"time","type":"text","frame":{"anchor":"bounds"},"text":{"$context":"text.primary"},
                     "font":{"$ref":"fonts.body"},"fontSize":16,"color":"#57FF12","align":{"$context":"text.align"}}
                ]
            })") },
            { "components/record.json", artworkBytes (R"({
                "apiVersion":1,"target":"surface","layers":[
                    {"id":"disc","type":"rect","frame":{"anchor":"bounds"},"fill":"#04F573"},
                    {"id":"tilted","type":"rect","frame":{"anchor":"bounds"},"fill":"#36E5FA",
                     "visible":{"$context":"artwork.physical"}}
                ]
            })") },
            { "components/arm.json", artworkBytes (R"({
                "apiVersion":1,"target":"surface","layers":[
                    {"id":"tip","type":"ellipse","frame":{"x":76,"y":933,"width":48,"height":48},"fill":"#ED00F3"}
                ]
            })") },
            { "components/head.json", artworkBytes (R"json({
                "apiVersion":1,"target":"surface","layers":[
                    {"id":"strip","type":"image","source":"assets/head.png","fit":"fill",
                     "frame":{"x":{"$expr":"0 - round(value.normalized) * bounds.width"},"y":0,
                              "width":{"$expr":"2 * bounds.width"},"height":{"$expr":"bounds.height"}}}
                ]
            })json") },
            { "components/reel.json", artworkBytes (R"({
                "apiVersion":1,"target":"surface","layers":[
                    {"id":"base","type":"rect","frame":{"anchor":"bounds"},"fill":"#36E5FA"},
                    {"id":"stripe","type":"rect","visible":{"$expr":"artwork.part == 'supply'"},
                     "frame":{"x":0,"y":0,"width":{"$expr":"bounds.width * 0.5"},"height":{"$expr":"bounds.height"}},
                     "fill":"#04F573"}
                ]
            })") },
            { "components/key.json", artworkBytes (R"({
                "apiVersion":1,"target":"surface","layers":[
                    {"id":"cap","type":"rect","frame":{"anchor":"bounds"},"fill":"#36E5FA"},
                    {"id":"pressed","type":"rect","frame":{"anchor":"bounds"},"fill":"#04F573",
                     "visible":{"$context":"state.pressed"}}
                ]
            })") }
        };
        SkinValidationReport missing;
        const auto incomplete = SkinPackage::fromEmbedded ("incomplete-artwork", files, missing);
        expect (incomplete && ! SkinCompiler::compile (*incomplete, base, missing) && missing.hasCode ("ASSET001"),
                missing.toText());
        files.push_back ({ "assets/head.png", png.getMemoryBlock() });
        const auto package = SkinPackage::fromEmbedded ("device-artwork", std::move (files), report);
        const auto compiled = package ? SkinCompiler::compile (*package, base, report) : nullptr;
        expect (compiled != nullptr, report.toText());
        if (! compiled) return;

        SkinSession foundation (base, false), custom (compiled, true);
        auto* session = &custom;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                                                     &session->animations(), session, false, session };
        }, renderer);
        TestUiRoot host;
        host.setSize (800, 480);
        host.setLookAndFeel (&adapter);
        host.addToDesktop (0);
        host.setVisible (true);
        juce::TextButton play;
        juce::Slider seek, volume, reference;
        seek.setRange (0., 1.);
        volume.setRange (0., 1.);
        reference.setRange (0., 2., 1.);
        int plays = 0;
        play.onClick = [&] { ++plays; };
        AlbumArtworkComponent view;
        host.addAndMakeVisible (view);
        view.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.device");
        AlbumArtworkComponent::Transport controls { nullptr, &play, nullptr, &seek, &volume };
        controls.reference = &reference;
        view.setTransport (controls);
        view.setBounds (host.getLocalBounds());
        juce::Image cover (juce::Image::RGB, 40, 40, true);
        cover.clear (cover.getBounds(), juce::Colours::orange);
        view.setImage ("song", "Night Flight", cover);
        custom.animations().setReduceMotionEnabled (true);
        foundation.animations().setReduceMotionEnabled (true);
        const juce::Colour pink (0xffed00f3), green (0xff04f573), cyan (0xff36e5fa);
        beginTest ("Preview and cancel refresh cached sleeve printing without replacing the actual cover");
        view.setArtworkStyle (ArtworkStyle::cover, { true, false });
        expect (artworkPixels (artworkSnapshot (view), juce::Colours::orange) > 5000);
        view.scene.sleevePose = { juce::MathConstants<float>::pi, 0 };
        // Printed ink is composited at 94% opacity before perspective sampling.
        expect (artworkPixels (artworkSnapshot (view), pink, 20) > 30);
        session = &foundation;
        expectEquals (artworkPixels (artworkSnapshot (view), pink, 20), 0);
        session = &custom;
        expect (artworkPixels (artworkSnapshot (view), pink, 20) > 30);

        for (const bool physical : { false, true })
        {
            beginTest (physical ? "Projected disc and pickup share the needle anchor" : "Flat disc and pickup share the needle anchor");
            view.setArtworkStyle (ArtworkStyle::vinyl, { physical, false });
            view.setPlaybackPosition ("song", 20, 100);
            view.setPlaybackActive (true);
            const auto vinyl = artworkSnapshot (view);
            const auto& geometry = view.scene.geometry;
            const auto groove = Point (-.8f, 0).transformedBy (geometry.record);
            expect (sampled (vinyl, groove) == (physical ? cyan : green));
            expect (geometry.partAt (groove) == Part::record);
            expect (sampled (vinyl, geometry.stylus) == pink);
            expect (geometry.partAt (geometry.stylus) == Part::pickup);
            if (! physical)
            {
                beginTest ("The label rim and stationary arm base use independent surfaces");
                expect (sampled (vinyl, Point (-.415f, 0).transformedBy (geometry.record)) == pink);
                expect (sampled (vinyl, Point (-.3f, 0).transformedBy (geometry.record)) == juce::Colours::orange);
                const auto pivot = VinylArm::pivot / (VinylArm::diameter * .5f);
                expect (sampled (vinyl, pivot.transformedBy (geometry.record)) == cyan);
            }
            else
            {
                beginTest ("The lamp illuminates its skin surface and the record readout paints the current time");
                const juce::Colour glow (0xff6d20ef), box (0xffd10d46), text (0xff57ff12);
                const auto lamp = geometry.lamp.getCentre();
                view.press (lamp);
                view.release (lamp);
                view.hover (geometry.partAt (groove));
                const auto lit = artworkSnapshot (view);
                expect (artworkPixels (lit, glow) > 1000);
                expect (artworkPixels (lit, box) > 500);
                expect (artworkPixels (lit, text, 30) > 10);
                view.press (lamp);
                view.release (lamp);
                const auto unlit = artworkSnapshot (view);
                expectEquals (artworkPixels (unlit, glow), 0);
                expectEquals (artworkPixels (unlit, box), 0);
            }

            beginTest (physical ? "Projected tape layers follow both winding directions" : "Flat tape layers follow both winding directions");
            view.setArtworkStyle (ArtworkStyle::tapeMachine, { physical, false });
            view.setSize (physical ? 790 : 675, 450);
            view.setPlaybackActive (false);
            seek.setValue (.2, juce::dontSendNotification);
            const auto stopped = artworkSnapshot (view);
            expect (artworkPixels (stopped, lifted) > 1000);
            expectEquals (artworkPixels (stopped, engaged), 0);
            view.setPlaybackActive (true);
            const auto moving = artworkSnapshot (view);
            expect (artworkPixels (moving, engaged) > 1000);
            expectEquals (artworkPixels (moving, lifted), 0);
            const auto from = Point (-.78f, 0).transformedBy (geometry.reels[0]);
            const auto to = Point (.39f, -.6755f).transformedBy (geometry.reels[0]);
            expect (sampled (moving, from) == green && sampled (moving, to) == cyan);
            expect (sampled (moving, Point (-.78f, 0).transformedBy (geometry.reels[1])) == cyan);
            expect (geometry.partAt (from) == Part::supply);
            view.press (from);
            view.drag (to, false);
            expect (sampled (artworkSnapshot (view), to) == green);
            expect (view.tapeFrame().progress < .2);
            view.drag (from, false);
            expectWithinAbsoluteError (view.tapeFrame().progress, .2, .0001);
            view.release (from);
            const auto button = geometry.play.getCentre();
            const auto keyEdge = button.translated (geometry.play.getWidth() * .27f, 0);
            expect (sampled (moving, keyEdge) == cyan);
            view.press (button);
            expect (sampled (artworkSnapshot (view), keyEdge) == green);
            const auto before = plays;
            view.release (button);
            expectEquals (plays, before + 1);
        }
        beginTest ("A rounded tape panel rejects hidden clicks and wheel events while captured drags continue");
        const auto pointer = [&] (Point at, int modifiers = 0)
        {
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at,
                                     juce::ModifierKeys (modifiers), 0, 0, 0, 0, 0, &view, &view, now, at, now, 1, false);
        };
        constexpr int left = juce::ModifierKeys::leftButtonModifier;
        const auto& geometry = view.scene.geometry;
        view.setArtworkStyle (ArtworkStyle::tapeMachine, { false, false });
        host.setSize (1000, 575);
        view.setBounds (host.getLocalBounds());
        const Point corner (943, 488);
        reference.setValue (2., juce::dontSendNotification);
        expect (sampled (artworkSnapshot (view), corner) == cyan);
        view.mouseDown (pointer (corner, left));
        view.mouseUp (pointer (corner));
        expectEquals (reference.getValue(), 0.);
        view.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.rounded");
        reference.setValue (2., juce::dontSendNotification);
        const auto rounded = artworkSnapshot (view);
        expect (geometry.reference.contains (corner) && sampled (rounded, corner).isTransparent());
        expect (host.getComponentAt (corner) != &view);
        view.mouseMove (pointer (corner));
        view.mouseDown (pointer (corner, left));
        expect (view.scene.panel.hover == Part::none && view.scene.panel.pressed == Part::none);
        view.mouseUp (pointer (corner));
        expectEquals (reference.getValue(), 2.);
        const auto visible = geometry.reference.getRelativePoint (.1f, .5f);
        expect (host.getComponentAt (visible) == &view && ! sampled (rounded, visible).isTransparent());
        view.mouseDown (pointer (visible, left));
        expectEquals (reference.getValue(), 1.);
        view.mouseDrag (pointer (corner, left));
        view.mouseUp (pointer (corner));
        expectEquals (reference.getValue(), 0.);
        expect (view.scene.panel.hover == Part::none && view.scene.panel.pressed == Part::none);
        const auto hiddenDial = geometry.volume.getRelativePoint (.03f, .97f);
        const juce::MouseWheelDetails wheel { 0.f, 1.f, false, false, false };
        volume.setValue (.5, juce::dontSendNotification);
        view.mouseWheelMove (pointer (hiddenDial), wheel);
        expectEquals (volume.getValue(), .5);
        view.mouseWheelMove (pointer (geometry.volume.getCentre()), wheel);
        expectWithinAbsoluteError (volume.getValue(), .525, .0001);

        beginTest ("The sleeve clip gates release activation and Alt-click reset");
        int toggles = 0;
        view.onToggleTapeSleeve = [&] { ++toggles; };
        view.setSize (1000, 365);
        view.setArtworkStyle (ArtworkStyle::tapeMachine, { false, true });
        const auto tape = artworkSnapshot (view);
        const auto sleeve = geometry.sleeve.getBounds();
        const auto foldedCorner = sleeve.getTopLeft().translated (6, 6);
        expect (geometry.sleeve.contains (foldedCorner) && sampled (tape, foldedCorner).isTransparent());
        view.mouseDown (pointer (sleeve.getCentre(), left));
        view.mouseUp (pointer (foldedCorner));
        expectEquals (toggles, 0);
        view.mouseDown (pointer (sleeve.getCentre(), left));
        view.mouseUp (pointer (sleeve.getCentre()));
        expectEquals (toggles, 1);
        view.setSize (500, 500);
        view.setArtworkStyle (ArtworkStyle::cover, { true, false });
        const Point faceOn (-.32f, .14f), hiddenCover (67, 67);
        view.scene.sleevePose = faceOn;
        const auto projected = artworkSnapshot (view);
        expect (geometry.sleeve.contains (hiddenCover) && sampled (projected, hiddenCover).isTransparent());
        view.mouseDown (pointer (hiddenCover, left | juce::ModifierKeys::altModifier));
        expect (view.scene.sleevePose == faceOn);
        view.mouseDown (pointer (geometry.sleeve.getBounds().getCentre(), left | juce::ModifierKeys::altModifier));
        expect (view.scene.sleevePose == Point());
        view.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.device");

        beginTest ("Cue timing is independent of record speed and yields to reduced motion");
        view.setArtworkStyle (ArtworkStyle::vinyl, { false, false });
        view.setPlaybackPositionAt ("song", 20, 100, 1000);
        custom.animations().setReduceMotionEnabled (false);
        view.setPlaybackPositionAt ("song", 80, 100, 1200);
        view.updatePlaybackMotion (1210);
        expectWithinAbsoluteError (view.tonearmLift, .25f, .001f);
        view.updatePlaybackMotion (1400);
        expect (! view.playbackMove && juce::approximatelyEqual (view.visualProgress, .8));
        const auto rotation = view.rotation;
        view.updatePlatter (view.lastRotationTick + 450);
        expectWithinAbsoluteError (view.rotation - rotation, juce::MathConstants<double>::halfPi, .0001);
        custom.animations().setReduceMotionEnabled (true);
        view.setPlaybackPositionAt ("song", 10, 100, 1600);
        expect (! view.playbackMove && ! view.isTimerRunning() && juce::approximatelyEqual (view.visualProgress, .1));

        beginTest ("A static ambience avoids scheduling decorative frames");
        custom.animations().setReduceMotionEnabled (false);
        AlbumArtworkComponent ambience (AlbumArtworkComponent::Display::ambience);
        host.addAndMakeVisible (ambience);
        ambience.setBounds (host.getLocalBounds());
        ambience.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.ambience");
        ambience.setImage ("song", "Night Flight", cover, cover);
        ambience.setPlaybackActive (true);
        expect (! ambience.isTimerRunning());
        session = &foundation;
        foundation.animations().setReduceMotionEnabled (false);
        ambience.sendLookAndFeelChange();
        expect (ambience.isTimerRunning());
        expect (custom.runtimeReport().getDiagnostics().empty(), custom.runtimeReport().toText());
        host.removeFromDesktop();
        host.setLookAndFeel (nullptr);
    }
};

static SkinArtworkStyleTests skinArtworkStyleTests;
