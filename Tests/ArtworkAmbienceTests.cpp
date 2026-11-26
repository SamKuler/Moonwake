#include "ui/CurrentArtwork.h"
#include "library/ArtworkStore.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/LyricsComponent.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/SkinLayoutHost.h"
#include "fixtures/SkinTestControl.h"

#include <atomic>

namespace
{
bool awaitArtwork (const std::function<bool()>& predicate)
{
    const auto until = juce::Time::getMillisecondCounterHiRes() + 3000;
    while (! predicate() && juce::Time::getMillisecondCounterHiRes() < until)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return predicate();
}

juce::Image coverImage (juce::Colour first, juce::Colour second)
{
    juce::Image image (juce::Image::RGB, 160, 120, true, juce::SoftwareImageType());
    juce::Graphics g (image);
    g.fillAll (first);
    g.setColour (second);
    g.fillEllipse (32, -12, 145, 125);
    g.fillRect (0, 85, 82, 35);
    return image;
}

double contrast (juce::Colour text, juce::Colour background)
{
    const auto linear = [] (juce::Colour c)
    {
        const auto channel = [] (double v)
        { return v <= 0.04045 ? v / 12.92 : std::pow ((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * channel (c.getFloatRed()) + 0.7152 * channel (c.getFloatGreen()) + 0.0722 * channel (c.getFloatBlue());
    };
    const auto a = linear (background.overlaidWith (text)), b = linear (background);
    return (std::max (a, b) + 0.05) / (std::min (a, b) + 0.05);
}
class ArtworkAmbienceTests final : public juce::UnitTest
{
public:
    ArtworkAmbienceTests() : UnitTest ("ArtworkAmbience", "skin") {}
    void runTest() override
    {
        preparation();
        pageRendering();
    }
private:
    void preparation()
    {
        beginTest ("File preparation coalesces pending covers and rejects out-of-order completion");
        juce::WaitableEvent entered, unblock;
        std::atomic_int loads { 0 };
        const auto cover = coverImage (juce::Colours::red, juce::Colours::blue);
        CurrentArtwork source ([&] (const juce::File& file, bool&)
        {
            ++loads;
            if (file.getFileName() == "A") { entered.signal(); unblock.wait (3000); }
            return cover;
        });
        juce::StringArray delivered;
        PreparedArtwork display;
        source.onChange = [&] (const juce::String& id, const juce::String&, const PreparedArtwork& image)
        {
            display = image;
            if (image.ambience.isValid()) delivered.add (id);
        };
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory);
        source.setFile ("A", "First", root.getChildFile ("A"));
        expect (entered.wait (3000));
        source.setFile ("B", "Second", root.getChildFile ("B"));
        source.setFile ("C", "Third", root.getChildFile ("C"));
        unblock.signal();
        expect (awaitArtwork ([&] { return display.ambience.isValid(); }));
        expectEquals (loads.load(), 2);
        expect (delivered == juce::StringArray { "C" });
        const auto cached = display;
        source.setFile ("C", "Renamed", root.getChildFile ("C"));
        source.setFile ("C", "Renamed", root.getChildFile ("C"));
        expect (display.ambience == cached.ambience && display.cover == cached.cover && loads.load() == 2);

        beginTest ("System artwork can arrive after its track and clears on a confirmed empty input");
        source.setImage ("system", "Now playing", {});
        expect (display.cover.isNull() && display.ambience.isNull());
        source.setImage ("system", "Now playing", cover);
        expect (awaitArtwork ([&] { return display.cover == cover && display.ambience.isValid(); }));
        expect (std::max (display.ambience.getWidth(), display.ambience.getHeight()) <= 64);
        expect (display.cover.getPixelAt (10, 10) == juce::Colours::red);
        source.setImage ({}, {}, {});
        expect (display.ambience.isNull() && display.cover.isNull());

        beginTest ("Queued results cannot notify a destroyed window owner");
        int completions = 0;
        {
            juce::WaitableEvent read;
            CurrentArtwork transient ([&] (const juce::File&, bool&) { read.signal(); return cover; });
            transient.onChange = [&] (const auto&, const auto&, const PreparedArtwork& result)
                { if (result.ambience.isValid()) ++completions; };
            transient.setFile ("last", {}, root.getChildFile ("last"));
            expect (read.wait (3000));
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        expectEquals (completions, 0);
    }
    void pageRendering()
    {
        beginTest ("Listening and immersive lyrics fill the native page through its navigation and transport");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temp.getFile(), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        const auto skin = session->compiledSkin();
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), &session->animations(),
                                                       session.get(), false, session.get() };
        }, renderer);
        juce::Component window;
        window.setLookAndFeel (&adapter);
        SkinComponentBindings bindings;
        double progress = 0;
        std::vector<std::unique_ptr<juce::Component>> controls;
        LyricsComponent lyrics;
        AlbumArtworkComponent cover, thumbnail, backdrop (AlbumArtworkComponent::Display::ambience);
        for (const auto& d : PlayerComponentCatalog::descriptors())
        {
            juce::Component* child = nullptr;
            if (d.id == "artwork.cover") child = &cover;
            else if (d.id == "artwork.ambience") child = &backdrop;
            else if (d.id == "transport.artwork") child = &thumbnail;
            else if (d.id == "lyrics.view") child = &lyrics;
            else { controls.push_back (makeSkinTestControl (d.kind, progress)); child = controls.back().get(); }
            window.addAndMakeVisible (child);
            expect (bindings.bind (d.id, *child, report), report.toText());
        }
        for (const auto& [id, text] : { std::pair { "nowPlaying.title", "After the Rain" },
                                        std::pair { "nowPlaying.artist", "Moonwake Sessions" } })
            dynamic_cast<juce::Label*> (bindings.find (id))->setText (text, juce::dontSendNotification);
        for (const auto& [id, text] : { std::pair { "deck", "Deck" }, { "artwork", "Artwork" }, { "lyrics", "Lyrics" }, { "visualizer", "Visualizer" } })
            dynamic_cast<juce::Button*> (bindings.find ("player.view." + juce::String (id)))->setButtonText (text);
        auto document = std::make_shared<LyricsDocument>();
        document->lines = { { 0, "A lantern swings above the street" }, { 4, "The last blue tram rolls by" },
            { 8, "We count the rain in broken light" }, { 12, "Your window holds the sky" },
            { 16, "The river turns below our feet" }, { 20, "And leaves the morning wide" } };
        lyrics.setDocument (document);
        SkinLayoutHost host (manager, bindings);
        window.addToDesktop (0);
        window.setVisible (true);
        const auto art = coverImage (juce::Colour (0xff275d95), juce::Colour (0xffeaa178));
        const auto black = coverImage (juce::Colours::black, juce::Colours::black);
        const auto white = coverImage (juce::Colours::white, juce::Colours::white);
        juce::Image portrait (juce::Image::RGB, 76, 160, true, juce::SoftwareImageType());
        portrait.clear (portrait.getBounds(), juce::Colour (0xff594c84));
        portrait.clear ({ 0, 85, 76, 75 }, juce::Colour (0xff5bba9e));
        juce::TemporaryFile portraitFile (".png");
        {
            auto stream = portraitFile.getFile().createOutputStream();
            expect (stream && juce::PNGImageFormat().writeImageToStream (portrait, *stream));
        }
        juce::Image lastBlur;
        CurrentArtwork current ([&] (const juce::File& file, bool& invalid)
            { return ArtworkStore (temp.getFile()).loadImage (file, &invalid); });
        current.onChange = [&] (const juce::String& id, const juce::String& title, const PreparedArtwork& images)
        {
            lastBlur = images.ambience;
            for (auto* view : { &cover, &thumbnail, &backdrop }) view->setImage (id, title, images.cover, images.ambience);
        };
        double minimumActive = 100, minimumNormal = 100, minimumNavigation = 100;
        const auto shot = [&] { return window.createComponentSnapshot (window.getLocalBounds()); };
        for (const bool dark : { false, true })
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
        {
            SkinLayoutState state;
            state.listeningView = ListeningView::lyrics;
            state.darkAppearance = dark;
            state.fullscreen = entry == SkinLayoutEntry::immersive;
            window.setSize (size.x, size.y);
            expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
            bindings.find ("app.status")->setVisible (false);
            dynamic_cast<juce::Button*> (bindings.find ("player.view.lyrics"))->setToggleState (true, juce::dontSendNotification);
            expect (backdrop.isShowing() && window.getLocalArea (&backdrop, backdrop.getLocalBounds()) == window.getLocalBounds());
            expect (! backdrop.hitTest (10, 10) && ! backdrop.getWantsKeyboardFocus());
            lyrics.setPlaybackPosition (8.5);
            current.setImage ({}, {}, {});
            const auto blank = shot();
            for (const auto& input : { black, white, portrait, art })
            {
                if (input == portrait) current.setFile ("file", "After the Rain", portraitFile.getFile());
                else current.setImage ("system", "After the Rain", input);
                expect (awaitArtwork ([&] { return lastBlur.isValid(); }));
                const auto image = shot();
                for (const auto point : { juce::Point<int> (size.x / 3, 22), juce::Point<int> (size.x / 3, size.y - 34) })
                    if (input == art)
                    {
                        const auto tinted = image.getPixelAt (point.x, point.y), neutral = blank.getPixelAt (point.x, point.y);
                        const auto delta = std::abs (tinted.getRed() - neutral.getRed()) + std::abs (tinted.getGreen() - neutral.getGreen())
                                         + std::abs (tinted.getBlue() - neutral.getBlue());
                        expect (delta >= 15, "Perceptible album colour must reach navigation and transport");
                    }
                if (input == art || input == portrait)
                {
                    const auto frame = window.getLocalArea (&cover, cover.getLocalBounds());
                    const auto fitted = juce::RectanglePlacement (juce::RectanglePlacement::centred)
                        .appliedTo (input.getBounds().toFloat(), frame.toFloat());
                    cover.setVisible (false);
                    const auto behind = shot();
                    cover.setVisible (true);
                    bool clearMargins = true;
                    for (int y = frame.getY(); y < frame.getBottom(); y += 3)
                        for (int x = frame.getX(); x < frame.getRight(); x += 3)
                            if (! fitted.expanded (1).contains (static_cast<float> (x), static_cast<float> (y))
                                && image.getPixelAt (x, y) != behind.getPixelAt (x, y)) clearMargins = false;
                    expect (clearMargins, "Every pixel outside the fitted album must reveal the page without a sleeve or shadow");
                    for (bool right : { false, true })
                        for (bool bottom : { false, true })
                        {
                            const auto x = juce::roundToInt (right ? fitted.getRight() - 3 : fitted.getX() + 2);
                            const auto y = juce::roundToInt (bottom ? fitted.getBottom() - 3 : fitted.getY() + 2);
                            const auto original = input.getPixelAt (right ? input.getWidth() - 2 : 1, bottom ? input.getHeight() - 2 : 1);
                            expect (image.getPixelAt (x, y) == original, "Uncropped square corners must retain the album pixels");
                        }
                }
                // Render the actual background beneath the text, including the theme's veil.
                const auto bg = backdrop.createComponentSnapshot (backdrop.getLocalBounds());
                for (const bool selected : { false, true })
                {
                    SkinRenderContext ctx;
                    ctx.bounds = ctx.contentBounds = lyrics.getLocalBounds().toFloat();
                    ctx.state.selected = selected;
                    ctx.primaryText = "Lyric";
                    const auto style = adapter.slotTextStyleFor (lyrics, SkinRenderTarget::lyrics, "line.text", ctx);
                    expect (style.has_value());
                    if (! style) continue;
                    auto textArea = window.getLocalArea (&lyrics, lyrics.getLocalBounds());
                    double worst = 100;
                    for (int y = textArea.getY() + 8; y < textArea.getBottom(); y += 12)
                        for (int x = textArea.getX() + 8; x < textArea.getRight(); x += 12)
                            worst = std::min (worst, contrast (style->colour, bg.getPixelAt (x, y)));
                    auto& minimum = selected ? minimumActive : minimumNormal;
                    minimum = std::min (minimum, worst);
                    expect (worst >= 4.5, "Lyric contrast " + juce::String (worst, 2));
                }
                auto* deck = bindings.find ("player.view.deck");
                SkinRenderContext nav;
                nav.bounds = nav.contentBounds = deck->getLocalBounds().toFloat();
                nav.primaryText = "Deck";
                const auto ink = adapter.textStyleFor (*deck, SkinRenderTarget::textButton, nav);
                expect (ink.has_value());
                if (ink)
                {
                    const auto centre = window.getLocalArea (deck, deck->getLocalBounds()).getCentre();
                    const auto value = contrast (ink->colour, bg.getPixelAt (centre.x, centre.y));
                    minimumNavigation = std::min (minimumNavigation, value);
                    expect (value >= 4.5, "Navigation contrast " + juce::String (value, 2));
                }
                const auto directory = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
                if ((input == art || (input == portrait && size.x == 1040 && ! state.fullscreen)) && directory.isNotEmpty())
                {
                    const auto name = juce::String (input == portrait ? "lyrics-local-portrait-" : "lyrics-") + juce::String (dark ? "dark-" : "light-") + juce::String (size.x)
                                      + (state.fullscreen ? "-immersive.png" : ".png");
                    auto stream = juce::File (directory).getChildFile (name).createOutputStream();
                    expect (stream && stream->setPosition (0) && stream->truncate().wasOk()
                            && juce::PNGImageFormat().writeImageToStream (image, *stream));
                }
            }
        }
        logMessage ("Minimum contrast, active " + juce::String (minimumActive, 2) + ", normal " + juce::String (minimumNormal, 2)
                    + ", navigation " + juce::String (minimumNavigation, 2));
        beginTest ("Album transitions interpolate at normal motion and finish immediately with reduced motion");
        const auto uniformA = coverImage (juce::Colours::red, juce::Colours::red);
        const auto uniformB = coverImage (juce::Colours::blue, juce::Colours::blue);
        backdrop.setImage ("A", {}, {}, uniformA);
        const auto pixel = [&] { return shot().getPixelAt (window.getWidth() / 2, window.getHeight() / 2); };
        const auto before = pixel();
        backdrop.setImage ("B", {}, {}, uniformB);
        const auto expected = pixel();
        backdrop.setImage ("A", {}, {}, uniformA);
        session->animations().setReduceMotionEnabled (false);
        backdrop.setImage ("B", {}, {}, uniformB);
        const auto beginning = pixel();
        expect (awaitArtwork ([&] { const auto colour = pixel(); return colour != before && colour != expected; }),
                "Normal motion must draw an intermediate album blend");
        expect (awaitArtwork ([&] { return pixel() == expected; }));
        const auto after = pixel();
        expect (beginning != after && before != after, "Crossfade must display the previous album before reaching the next");
        session->animations().setReduceMotionEnabled (true);
        backdrop.setImage ("A", {}, {}, uniformA);
        expect (pixel() == before);
        backdrop.setImage ({}, {}, {}, {});
        expect (pixel() != before);
        SkinLayoutState legacy;
        legacy.listeningView = ListeningView::lyrics;
        expect (manager.activate ({ "builtin.classic", "1.0.0" }, false, report), report.toText());
        const auto classic = manager.activeSession()->compiledSkin();
        const auto old = SkinLayoutEngine::resolve (classic->layouts.at (SkinLayoutEntry::listening), window.getLocalBounds().toFloat(),
            1, report, WorkspaceMode::listening, classic.get(), legacy);
        expect (old && old->component ("artwork.ambience") == nullptr);
        host.clear();
        window.removeFromDesktop();
        window.setLookAndFeel (nullptr);
    }
};
static ArtworkAmbienceTests artworkAmbienceTests;
}
