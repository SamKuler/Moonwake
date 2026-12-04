#include "ui/CurrentArtwork.h"
#include "library/ArtworkStore.h"
#include "skin/SkinSchemaValidator.h"
#include "skin/SkinRenderCompiler.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/LyricsComponent.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/SkinLayoutHost.h"
#include "fixtures/SkinTestControl.h"
#include "fixtures/TestComponentPeer.h"

#include <atomic>

class ArtworkAmbienceTestAccess
{
public:
    static double phase (const AlbumArtworkComponent& component) { return component.ambienceMotionSeconds; }
    static bool ticking (const AlbumArtworkComponent& component) { return component.isTimerRunning(); }
};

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

juce::Result writeArtworkCapture (const juce::File& directory, const juce::String& name, const juce::Image& image)
{
    const auto target = directory.getChildFile (name);
    const auto failure = [&] (const juce::String& reason)
        { return juce::Result::fail ("Artwork capture " + target.getFullPathName() + ": " + reason); };
    if (const auto created = directory.createDirectory(); created.failed())
        return failure (created.getErrorMessage());
    auto stream = target.createOutputStream();
    if (! stream) return failure ("Could not open output stream");
    if (stream->getStatus().failed()) return failure (stream->getStatus().getErrorMessage());
    if (! stream->setPosition (0)) return failure ("Could not seek to the start of the file");
    if (const auto truncated = stream->truncate(); truncated.failed())
        return failure (truncated.getErrorMessage());
    if (! juce::PNGImageFormat().writeImageToStream (image, *stream))
        return failure ("Could not encode or write PNG image: " + stream->getStatus().getErrorMessage());
    stream->flush();
    if (stream->getStatus().failed()) return failure (stream->getStatus().getErrorMessage());
    return juce::Result::ok();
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
        source.setImage ("system", "Now Playing", {});
        expect (display.cover.isNull() && display.ambience.isNull());
        source.setImage ("system", "Now Playing", cover);
        expect (awaitArtwork ([&] { return display.cover == cover && display.ambience.isValid(); }));
        expect (std::max (display.ambience.getWidth(), display.ambience.getHeight()) <= 192);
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
        beginTest ("Listening and immersive lyrics fill the page through its navigation and transport");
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
        TestUiRoot window;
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
        for (const auto& [id, text] : { std::pair { "deck", "Player" }, { "artwork", "Artwork" }, { "lyrics", "Lyrics" }, { "visualizer", "Visualizer" } })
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
        float lastBrightness = 1.0f;
        CurrentArtwork current ([&] (const juce::File& file, bool& invalid)
            { return ArtworkStore (temp.getFile()).loadImage (file, &invalid); });
        current.onChange = [&] (const juce::String& id, const juce::String& title, const PreparedArtwork& images)
        {
            lastBlur = images.ambience;
            lastBrightness = images.ambienceBrightness;
            for (auto* view : { &cover, &thumbnail, &backdrop }) view->setImage (id, title, images.cover, images.ambience, images.ambienceBrightness);
        };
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
            const auto emptyCover = cover.createComponentSnapshot (cover.getLocalBounds());
            const auto sleeve = emptyCover.getPixelAt (24, 24);
            int contrastingPixels = 0;
            for (int y = 0; y < emptyCover.getHeight(); y += 2)
                for (int x = 0; x < emptyCover.getWidth(); x += 2)
                    if (contrast (emptyCover.getPixelAt (x, y), sleeve) >= 3) ++contrastingPixels;
            expect (sleeve.isOpaque() && contrastingPixels > 50, "Missing artwork shows a visible mark on the sleeve");
            for (const auto& input : { black, white, portrait, art })
            {
                const auto previousBlur = lastBlur;
                if (input == portrait) current.setFile ("file", "After the Rain", portraitFile.getFile());
                else current.setImage ("system", "After the Rain", input);
                expect (awaitArtwork ([&] { return lastBlur.isValid() && lastBlur != previousBlur; }));
                const auto image = shot();
                for (const auto point : { juce::Point<int> (40, juce::roundToInt (size.y * 0.30)) })
                    if (input == art)
                    {
                        const auto tinted = image.getPixelAt (point.x, point.y), neutral = blank.getPixelAt (point.x, point.y);
                        const auto delta = std::abs (tinted.getRed() - neutral.getRed()) + std::abs (tinted.getGreen() - neutral.getGreen())
                                         + std::abs (tinted.getBlue() - neutral.getBlue());
                        expect (delta >= 15, "Exposed ambience must retain perceptible album colour");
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
                const auto bg = backdrop.createComponentSnapshot (backdrop.getLocalBounds());
                struct ReferenceBackdrop final : juce::Component
                {
                    juce::Image image;
                    float opacity = 1.0f;
                    std::function<void (juce::Graphics&)> background;
                    void paint (juce::Graphics& graphics) override
                    {
                        background (graphics);
                        graphics.setOpacity (opacity);
                        graphics.drawImageTransformed (image, juce::RectanglePlacement (juce::RectanglePlacement::fillDestination)
                            .getTransformToFit (image.getBounds().toFloat(), getLocalBounds().toFloat())
                                .followedBy (juce::AffineTransform::scale (1.18f, 1.18f,
                                    static_cast<float> (getWidth()) * 0.5f, static_cast<float> (getHeight()) * 0.5f)), false);
                    }
                } referenceBackdrop;
                referenceBackdrop.image = lastBlur;
                referenceBackdrop.setSize (bg.getWidth(), bg.getHeight());
                SkinRenderContext backgroundContext;
                backgroundContext.bounds = backgroundContext.contentBounds = bg.getBounds().toFloat();
                backgroundContext.extraLookup = [lastBrightness] (std::string_view path) -> std::optional<SkinExpressionValue>
                {
                    if (path == "artwork.ambienceBrightness") return static_cast<double> (lastBrightness);
                    return std::nullopt;
                };
                const auto backgroundStyle = adapter.artworkAmbienceStyleFor (backdrop, backgroundContext);
                expect (backgroundStyle.has_value());
                referenceBackdrop.opacity = backgroundStyle ? backgroundStyle->opacity : 1.0f;
                referenceBackdrop.background = [&] (juce::Graphics& graphics)
                {
                    adapter.drawCustomSlot (graphics, backdrop, SkinRenderTarget::artwork, "frame.background",
                                            SkinRenderTarget::surface, backgroundContext);
                };
                const auto expected = referenceBackdrop.createComponentSnapshot (referenceBackdrop.getLocalBounds());
                int maximumDifference = 0;
                for (int y = 0; y < bg.getHeight(); y += 19)
                    for (int x = 0; x < bg.getWidth(); x += 19)
                    {
                        const auto actual = bg.getPixelAt (x, y), reference = expected.getPixelAt (x, y);
                        maximumDifference = std::max ({ maximumDifference,
                            std::abs (actual.getRed() - reference.getRed()), std::abs (actual.getGreen() - reference.getGreen()),
                            std::abs (actual.getBlue() - reference.getBlue()), std::abs (actual.getAlpha() - reference.getAlpha()) });
                    }
                expect (maximumDifference == 0, "The complete backdrop must match the fitted album; maximum channel difference: "
                    + juce::String (maximumDifference));
                for (const auto point : { juce::Point<int> { 0, 0 }, { size.x - 1, 0 },
                                          { 0, size.y - 1 }, { size.x - 1, size.y - 1 } })
                    expect (image.getPixelAt (point.x, point.y) == bg.getPixelAt (point.x, point.y),
                            "Page chrome must preserve the full-cover background at every edge.");
                for (const bool selected : { false, true })
                {
                    SkinRenderContext context;
                    context.bounds = context.contentBounds = lyrics.getLocalBounds().toFloat();
                    context.state.selected = selected;
                    context.primaryText = "Clear lyrics across the album";
                    const auto textStyle = adapter.slotTextStyleFor (lyrics, SkinRenderTarget::lyrics, "line.text", context);
                    expect (textStyle.has_value());
                    if (textStyle)
                    {
                        const auto area = window.getLocalArea (&lyrics, lyrics.getLocalBounds());
                        double minimum = 100;
                        for (int y = area.getY() + 8; y < area.getBottom(); y += 12)
                            for (int x = area.getX() + 8; x < area.getRight(); x += 12)
                                minimum = std::min (minimum, contrast (textStyle->colour, bg.getPixelAt (x, y)));
                        expect (minimum >= 4.5, "Lyrics retain contrast without relying on a glyph shadow: " + juce::String (minimum, 2));
                    }
                }
                if (input == art)
                    for (const auto* id : { "transport.previous", "transport.next", "transport.shuffle",
                                            "transport.repeatCycle", "player.fullscreen", "player.mini", "lyrics.actions" })
                    {
                        auto* control = bindings.find (id);
                        if (! control->isShowing()) continue;
                        const auto icon = control->createComponentSnapshot (control->getLocalBounds());
                        const auto location = window.getLocalArea (control, control->getLocalBounds()).getCentre();
                        for (const auto background : { bg.getPixelAt (location.x, location.y) })
                        {
                            int legiblePixels = 0;
                            for (int y = 0; y < icon.getHeight(); ++y)
                                for (int x = 0; x < icon.getWidth(); ++x)
                                    if (contrast (icon.getPixelAt (x, y), background) >= 3.0) ++legiblePixels;
                            expect (legiblePixels >= 8, juce::String (id) + " must retain a visible glyph on light and dark covers; pixels: "
                                + juce::String (legiblePixels));
                        }
                    }
                const auto directory = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
                if ((input == art || (input == portrait && size.x == 1040 && ! state.fullscreen)) && directory.isNotEmpty())
                {
                    const auto name = juce::String (input == portrait ? "lyrics-local-portrait-" : "lyrics-") + juce::String (dark ? "dark-" : "light-") + juce::String (size.x)
                                      + (state.fullscreen ? "-immersive.png" : ".png");
                    const auto written = writeArtworkCapture (juce::File (directory), name, image);
                    expect (written.wasOk(), written.getErrorMessage());
                    if (input == art && ! state.fullscreen)
                    {
                        state.listeningView = ListeningView::artwork;
                        expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
                        bindings.find ("app.status")->setVisible (false);
                        dynamic_cast<juce::Button*> (bindings.find ("player.view.lyrics"))->setToggleState (false, juce::dontSendNotification);
                        dynamic_cast<juce::Button*> (bindings.find ("player.view.artwork"))->setToggleState (true, juce::dontSendNotification);
                        const auto artworkName = juce::String ("artwork-") + (dark ? "dark-" : "light-") + juce::String (size.x) + ".png";
                        const auto artworkCapture = writeArtworkCapture (juce::File (directory), artworkName, shot());
                        expect (artworkCapture.wasOk(), artworkCapture.getErrorMessage());
                        state.listeningView = ListeningView::lyrics;
                        expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
                        bindings.find ("app.status")->setVisible (false);
                        dynamic_cast<juce::Button*> (bindings.find ("player.view.artwork"))->setToggleState (false, juce::dontSendNotification);
                        dynamic_cast<juce::Button*> (bindings.find ("player.view.lyrics"))->setToggleState (true, juce::dontSendNotification);
                    }
                }
            }
        }
        const auto preview = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_ARTWORK", {});
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
        if (preview.isNotEmpty() && captures.isNotEmpty())
        {
            const auto previous = lastBlur;
            current.setFile ("preview", "Artwork preview", juce::File (preview));
            expect (awaitArtwork ([&] { return lastBlur.isValid() && lastBlur != previous; }));
            dynamic_cast<juce::Label*> (bindings.find ("nowPlaying.title"))->setText ("Artwork preview", juce::dontSendNotification);
            dynamic_cast<juce::Label*> (bindings.find ("nowPlaying.artist"))->setText ("Moonwake", juce::dontSendNotification);
            for (const bool dark : { false, true })
            {
                SkinLayoutState state;
                state.listeningView = ListeningView::lyrics;
                state.darkAppearance = dark;
                window.setSize (1240, 800);
                expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
                bindings.find ("app.status")->setVisible (false);
                const auto written = writeArtworkCapture (juce::File (captures), dark ? "lyrics-real-dark.png" : "lyrics-real-light.png", shot());
                expect (written.wasOk(), written.getErrorMessage());
            }
        }
        handoff (session, backdrop);
        aspectContext (skin, renderer, report, portrait, art);
        SkinLayoutState legacy;
        legacy.listeningView = ListeningView::lyrics;
        legacy.lyricsOpen = true;
        const auto imported = manager.importSkin (juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/skins/continuous-settings"));
        expect (! imported.hasErrors(), imported.toText());
        expect (manager.activate ({ "com.example.continuous-settings", "1.0.0" }, false, report), report.toText());
        const auto legacySkin = manager.activeSession()->compiledSkin();
        const auto old = SkinLayoutEngine::resolve (legacySkin->layouts.at (SkinLayoutEntry::listening), window.getLocalBounds().toFloat(),
            1, report, WorkspaceMode::listening, legacySkin.get(), legacy);
        expect (old && old->component ("lyrics.view") != nullptr
                && old->component ("artwork.ambience") == nullptr);
        host.clear();
        window.removeFromDesktop();
        window.setLookAndFeel (nullptr);
    }
    void handoff (const std::shared_ptr<SkinSession>& session, AlbumArtworkComponent& backdrop)
    {
        beginTest ("Known replacements hold A while loading, then interpolate premultiplied RGBA to B");
        const auto opaque = coverImage (juce::Colours::red, juce::Colours::red);
        juce::Image alpha (juce::Image::ARGB, 128, 96, true, juce::SoftwareImageType());
        alpha.clear ({ 64, 0, 64, 96 }, juce::Colours::blue.withAlpha (0.5f));
        const auto third = coverImage (juce::Colours::green.withAlpha (1.0f), juce::Colours::green);
        juce::Image sharp;
        float publishedBrightness = 1.0f;
        juce::String committed;
        juce::WaitableEvent entered, gate;
        CurrentArtwork flow ([&] (const juce::File& file, bool&)
        {
            entered.signal();
            gate.wait (4000);
            return file.getFileName() == "missing" ? juce::Image {} : alpha;
        });
        using Pixels = std::array<juce::Colour, 2>;
        const auto pixels = [&]
        {
            const auto image = backdrop.createComponentSnapshot (backdrop.getLocalBounds());
            return Pixels { image.getPixelAt (image.getWidth() / 10, image.getHeight() / 2),
                            image.getPixelAt (image.getWidth() * 9 / 10, image.getHeight() / 2) };
        };
        std::optional<Pixels> beforeInterrupt, afterInterrupt;
        flow.onChange = [&] (const juce::String& id, const juce::String& title, const PreparedArtwork& images)
        {
            if (id == "interrupt") beforeInterrupt = pixels();
            backdrop.setImage (id, title, images.cover, images.ambience, images.ambienceBrightness);
            if (id == "interrupt") afterInterrupt = pixels();
            sharp = images.cover;
            publishedBrightness = images.ambienceBrightness;
            committed = id;
        };
        const auto distance = [] (juce::Colour a, juce::Colour b)
            { return std::abs (a.getRed() - b.getRed()) + std::abs (a.getGreen() - b.getGreen()) + std::abs (a.getBlue() - b.getBlue()); };
        session->animations().setReduceMotionEnabled (true);
        flow.setImage ("target", {}, alpha);
        expect (awaitArtwork ([&] { return committed == "target" && sharp == alpha; }));
        const auto bPixels = pixels();
        flow.setImage ({}, {}, {});
        const auto blank = pixels();
        expect (bPixels != blank);

        for (bool reduced : { true, false })
        {
            session->animations().setReduceMotionEnabled (true);
            flow.setImage ("A", {}, opaque);
            expect (awaitArtwork ([&] { return committed == "A" && sharp == opaque; }));
            const auto aPixels = pixels();
            session->animations().setReduceMotionEnabled (reduced);
            const auto path = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("B");
            flow.setFile ("B", "Reading", path);
            expect (entered.wait (3000));
            flow.setFile ("B", "Corrected while reading", path);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (250);
            expect (sharp == opaque && pixels() == aPixels, "A must remain visible throughout a slow read");
            gate.signal();
            expect (awaitArtwork ([&] { return committed == "B" && sharp == alpha; }));
            if (reduced) expect (pixels() == bPixels, "Reduced motion changes directly to B");
            else
            {
                expect (awaitArtwork ([&]
                {
                    const auto sample = pixels();
                    const auto progress = [&] (size_t i)
                        { return static_cast<float> (distance (aPixels[i], sample[i])) / static_cast<float> (std::max (1, distance (aPixels[i], bPixels[i]))); };
                    const auto transparent = progress (0), translucent = progress (1);
                    return transparent > 0.12f && transparent < 0.88f && std::abs (transparent - translucent) < 0.10f;
                }), "Different translucent regions progress together before the outgoing image is released");
                flow.setImage ("interrupt", {}, third);
                expect (awaitArtwork ([&] { return beforeInterrupt && afterInterrupt; }));
                if (beforeInterrupt && afterInterrupt)
                    for (size_t i = 0; i < 2; ++i)
                        expect (distance ((*beforeInterrupt)[i], (*afterInterrupt)[i]) <= 6, "Interrupted RGBA fade must preserve its current composite");
                juce::MessageManager::getInstance()->runDispatchLoopUntil (250);
            }
            flow.setImage ({}, {}, {});
            expect (sharp.isNull());
            if (reduced) expect (pixels() == blank);
            else expect (awaitArtwork ([&] { return pixels() == blank; }));
        }
        session->animations().setReduceMotionEnabled (true);
        flow.setImage ("memory", {}, opaque);
        expect (awaitArtwork ([&] { return sharp == opaque; }));
        flow.setFile ("missing", {}, juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("missing"));
        expect (entered.wait (3000));
        expect (sharp == opaque);
        gate.signal();
        expect (awaitArtwork ([&] { return committed == "missing" && pixels() == blank && sharp.isNull(); }));
        expectEquals (publishedBrightness, 1.0f);
    }

    void aspectContext (const std::shared_ptr<const CompiledSkin>& skin, SkinRenderer& renderer, SkinValidationReport& report,
                        const juce::Image& portrait, const juce::Image& landscape)
    {
        beginTest ("Ambience renderers receive the original non-square artwork proportions");
        const auto raw = juce::JSON::parse (R"({
            "apiVersion":1,"target":"artwork","layers":[
                {"id":"portrait","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF0000FF",
                 "visible":{"$expr":"artwork.aspectRatio > 0.4749 and artwork.aspectRatio < 0.4751"}},
                {"id":"landscape","type":"rect","frame":{"anchor":"bounds"},"fill":"#0000FFFF",
                 "visible":{"$expr":"artwork.aspectRatio > 1.3332 and artwork.aspectRatio < 1.3335"}}
            ]})");
        const auto valid = SkinSchemaValidator::validate (SkinSchemaDocument::render, raw, "aspect.json", report);
        const auto program = valid ? SkinRenderCompiler::compileProgram (*valid, skin->tokens, report) : std::nullopt;
        expect (program.has_value(), report.toText());
        if (! program) return;
        SkinRenderStyleEntry probe;
        probe.renderer = *program;
        const auto* transparent = skin->resolveStyle (SkinRenderTarget::surface, "surface.artworkOverlay");
        JuceSkinAdapter adapter ([&] (const auto&, SkinRenderTarget t, const auto&)
            { return JuceSkinAdapter::RuntimeBinding { t == SkinRenderTarget::artwork ? &probe : transparent }; }, renderer);
        AlbumArtworkComponent view (AlbumArtworkComponent::Display::ambience);
        view.setSize (70, 70);
        view.setLookAndFeel (&adapter);
        const juce::Image commonBlur (juce::Image::ARGB, 32, 32, true);
        view.setImage ("same", {}, portrait, commonBlur);
        expect (view.createComponentSnapshot (view.getLocalBounds()).getPixelAt (35, 35) == juce::Colours::red);
        view.setImage ("same", {}, landscape, commonBlur);
        expect (view.createComponentSnapshot (view.getLocalBounds()).getPixelAt (35, 35) == juce::Colours::blue);
        view.setLookAndFeel (nullptr);
    }

};
static ArtworkAmbienceTests artworkAmbienceTests;

class ArtworkAmbienceDetailTests final : public juce::UnitTest
{
public:
    ArtworkAmbienceDetailTests() : UnitTest ("ArtworkAmbienceDetail", "skin") {}

    void runTest() override
    {
        beginTest ("Prepared ambience preserves colour variation while softening fine texture");
        PreparedArtwork prepared;
        CurrentArtwork source ([] (const juce::File&, bool&) { return juce::Image {}; });
        source.onChange = [&] (const auto&, const auto&, const PreparedArtwork& value) { prepared = value; };
        for (const int size : { 160, 640 })
            for (const int cycles : { 1, 4, 32 })
            {
                juce::Image input (juce::Image::RGB, size, size, true, juce::SoftwareImageType());
                for (int x = 0; x < size; ++x)
                {
                    const auto value = static_cast<juce::uint8> (juce::roundToInt (128.0 + 90.0
                        * std::sin (juce::MathConstants<double>::twoPi * cycles * (x + 0.5) / size)));
                    input.clear ({ x, 0, 1, size }, juce::Colour (value, value, value));
                }
                const auto started = juce::Time::getMillisecondCounterHiRes();
                source.setImage (juce::String (size) + "-" + juce::String (cycles), {}, input);
                expect (awaitArtwork ([&] { return prepared.cover == input; }));
                logMessage ("Ambience preparation " + juce::String (size) + "px / " + juce::String (cycles)
                    + " cycles: " + juce::String (juce::Time::getMillisecondCounterHiRes() - started, 1) + " ms (worker + delivery)");
                if (prepared.ambience.isNull()) continue;
               #if JUCE_MAC
                expectEquals (prepared.ambience.getWidth(), 192);
                expectEquals (prepared.ambience.getHeight(), 192);
               #endif
                int minimum = 255, maximum = 0;
                const auto& blurred = prepared.ambience;
                for (int y = blurred.getHeight() / 4; y < blurred.getHeight() * 3 / 4; y += 3)
                for (int x = blurred.getWidth() / 4; x < blurred.getWidth() * 3 / 4; ++x)
                {
                    const auto pixel = blurred.getPixelAt (x, y);
                    minimum = std::min (minimum, static_cast<int> (pixel.getRed()));
                    maximum = std::max (maximum, static_cast<int> (pixel.getRed()));
                    expect (pixel.isOpaque());
                }
                if (cycles == 1) expect (maximum - minimum >= 35, "The album retains a varied colour field");
                else if (cycles == 4) expect (maximum - minimum <= 100, "Layered contours retain soft transitions");
                else expect (maximum - minimum <= 15, "Fine texture is smoothed before page upscaling");
                expect (blurred.getPixelAt (0, 0).isOpaque() && blurred.getPixelAt (blurred.getWidth() - 1,
                    blurred.getHeight() - 1).isOpaque(), "Edge extension keeps the prepared album opaque");
            }

        beginTest ("Constant artwork keeps its colour and transparency through background preparation");
        for (const auto colour : { juce::Colour (0xff315d94), juce::Colours::blue.withAlpha (0.5f), juce::Colours::transparentBlack })
        {
            juce::Image input (juce::Image::ARGB, 31, 17, true, juce::SoftwareImageType());
            input.clear (input.getBounds(), colour);
            source.setImage (colour.toString(), {}, input);
            expect (awaitArtwork ([&] { return prepared.cover == input; }));
            if (colour.isTransparent()) expectEquals (prepared.ambienceBrightness, 0.0f);
            for (const auto point : { juce::Point<int> { 0, 0 }, { 96, 96 }, { 191, 191 } })
            {
                const auto pixel = prepared.ambience.getPixelAt (point.x * (prepared.ambience.getWidth() - 1) / 191,
                                                                point.y * (prepared.ambience.getHeight() - 1) / 191);
                expectWithinAbsoluteError (static_cast<int> (pixel.getAlpha()), static_cast<int> (colour.getAlpha()), 2);
                if (! colour.isTransparent())
                {
                    expectWithinAbsoluteError (static_cast<int> (pixel.getRed()), static_cast<int> (colour.getRed()), 2);
                    expectWithinAbsoluteError (static_cast<int> (pixel.getGreen()), static_cast<int> (colour.getGreen()), 2);
                    expectWithinAbsoluteError (static_cast<int> (pixel.getBlue()), static_cast<int> (colour.getBlue()), 2);
                }
            }
        }

        beginTest ("Deck covers keep a single frame independently of the prepared ambience cache");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temp.getFile(), report), report.toText());
        const auto session = manager.activeSession();
        if (! session) return;
        const auto skin = session->compiledSkin();
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), &session->animations(),
                                                     session.get(), false, session.get() };
        }, renderer);
        const auto sharp = coverImage (juce::Colour (0xff315d94), juce::Colour (0xff315d94));
        const auto redAmbience = coverImage (juce::Colours::red, juce::Colours::red);
        const auto blueAmbience = coverImage (juce::Colours::blue, juce::Colours::blue);
        for (const auto* style : { "artwork.listening", "artwork.darkListening" })
            for (const auto size : { juce::Point<int> (308, 308), juce::Point<int> (240, 308) })
            {
                AlbumArtworkComponent cover;
                cover.setLookAndFeel (&adapter);
                cover.getProperties().set (JuceSkinAdapter::styleProperty, style);
                cover.setSize (size.x, size.y);
                cover.setImage ("cover", {}, sharp, redAmbience);
                const auto first = cover.createComponentSnapshot (cover.getLocalBounds());
                cover.setImage ("cover", {}, sharp, blueAmbience);
                const auto second = cover.createComponentSnapshot (cover.getLocalBounds());
                int changed = 0;
                for (int y = 0; y < size.y; ++y)
                    for (int x = 0; x < size.x; ++x)
                        if (first.getPixelAt (x, y) != second.getPixelAt (x, y)) ++changed;
                expectEquals (changed, 0, juce::String (style) + " must not expose a second tinted frame around the cover");
                expect (first.getPixelAt (size.x / 2, size.y / 2) == sharp.getPixelAt (80, 60),
                        "The sharp cover remains visible");
                cover.setLookAndFeel (nullptr);
            }

        beginTest ("Every backdrop region preserves the prepared artwork without theme panels");
        AlbumArtworkComponent backdrop (AlbumArtworkComponent::Display::ambience);
        backdrop.setLookAndFeel (&adapter);
        backdrop.setSize (1240, 832);
        const auto capture = [&] (const juce::String& name, const juce::Image& image)
        {
            const auto directory = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
            if (directory.isEmpty()) return;
            const auto written = writeArtworkCapture (juce::File (directory), name + ".png", image);
            expect (written.wasOk(), written.getErrorMessage());
        };
        for (const bool dark : { false, true })
        for (const bool reader : { false, true })
        {
            backdrop.getProperties().set (JuceSkinAdapter::styleProperty,
                juce::String (dark ? "artwork.studioLyrics" : "artwork.listeningLyrics") + (reader ? "ReaderAmbience" : "Ambience"));
            const auto render = [&] (juce::Colour colour)
            {
                const auto image = coverImage (colour, colour);
                backdrop.setImage (colour.toString(), {}, image, image, colour == juce::Colours::black ? 0.0f : 1.0f);
                return backdrop.createComponentSnapshot (backdrop.getLocalBounds());
            };
            const auto black = render (juce::Colours::black), white = render (juce::Colours::white);
            for (const auto point : { juce::Point<int> { 20, 20 }, { 930, 280 }, { 930, 520 }, { 80, 520 }, { 1200, 810 } })
            {
                expect (black.getPixelAt (point.x, point.y) == black.getPixelAt (20, 20));
                expect (white.getPixelAt (point.x, point.y) == white.getPixelAt (20, 20),
                        "Uniform artwork stays uniform through the reading area and both chrome edges.");
            }
            const auto input = coverImage (juce::Colour (0xff275d95), juce::Colour (0xffeaa178));
            source.setImage ("capture", {}, input);
            expect (awaitArtwork ([&] { return prepared.cover == input; }));
            backdrop.setImage ("capture", {}, prepared.cover, prepared.ambience, prepared.ambienceBrightness);
            capture (juce::String (dark ? "ambience-detail-dark" : "ambience-detail-light") + (reader ? "-reader-retina" : "-retina"),
                backdrop.createComponentSnapshot (backdrop.getLocalBounds(), true, 2.0f));
            capture ("ambience-detail-source", input);
            capture ("ambience-detail-prepared", prepared.ambience);
        }
        beginTest ("Ambient motion pauses, hides and respects reduced motion without resetting its phase");
        {
            TestUiRoot host;
            host.setSize (1240, 832);
            host.addAndMakeVisible (backdrop);
            host.addToDesktop (0);
            host.setVisible (true);
            session->animations().setReduceMotionEnabled (false);
            backdrop.setPlaybackActive (true);
            expect (ArtworkAmbienceTestAccess::ticking (backdrop));
            expect (awaitArtwork ([&] { return ArtworkAmbienceTestAccess::phase (backdrop) > 0.12; }));
            backdrop.setPlaybackActive (false);
            const auto paused = ArtworkAmbienceTestAccess::phase (backdrop);
            const auto pausedImage = backdrop.createComponentSnapshot (backdrop.getLocalBounds());
            juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
            expect (! ArtworkAmbienceTestAccess::ticking (backdrop));
            expectEquals (ArtworkAmbienceTestAccess::phase (backdrop), paused);
            const auto heldImage = backdrop.createComponentSnapshot (backdrop.getLocalBounds());
            expect (pausedImage.getPixelAt (320, 200) == heldImage.getPixelAt (320, 200));
            backdrop.setPlaybackActive (true);
            backdrop.setVisible (false);
            const auto hidden = ArtworkAmbienceTestAccess::phase (backdrop);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
            expect (! ArtworkAmbienceTestAccess::ticking (backdrop));
            expectEquals (ArtworkAmbienceTestAccess::phase (backdrop), hidden);
            backdrop.setVisible (true);
            expect (awaitArtwork ([&] { return ArtworkAmbienceTestAccess::phase (backdrop) > hidden; }));
            expect (ArtworkAmbienceTestAccess::phase (backdrop) - hidden <= 0.2);
            session->animations().setReduceMotionEnabled (true);
            backdrop.lookAndFeelChanged();
            const auto reduced = ArtworkAmbienceTestAccess::phase (backdrop);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
            expect (! ArtworkAmbienceTestAccess::ticking (backdrop));
            expectEquals (ArtworkAmbienceTestAccess::phase (backdrop), reduced);
            session->animations().setReduceMotionEnabled (false);
            backdrop.lookAndFeelChanged();
            backdrop.setImage ({}, {}, {});
            expect (! ArtworkAmbienceTestAccess::ticking (backdrop));
            backdrop.setPlaybackActive (false);
            host.removeChildComponent (&backdrop);
            host.removeFromDesktop();
        }
        backdrop.setLookAndFeel (nullptr);
    }
};
static ArtworkAmbienceDetailTests artworkAmbienceDetailTests;
}
