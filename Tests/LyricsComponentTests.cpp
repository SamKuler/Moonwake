#include "ui/LyricsComponent.h"
#include "i18n/TranslationManager.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/JuceSkinAdapter.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/PlayerComponentCatalog.h"
#include "fixtures/TestComponentPeer.h"

class LyricsComponentTests final : public juce::UnitTest
{
public:
    LyricsComponentTests() : UnitTest ("LyricsComponent", "lyrics") {}

    void runTest() override
    {
        beginTest ("Stored lyrics failures follow language changes and preserve file names and provider data");
        {
            const juce::ScopeGuard reset { [language = I18n::currentLanguage()] { I18n::setLanguage (language); } };
            I18n::setLanguage (I18n::Language::english);
            LyricsComponent view;
            view.setTranslatedStatus ("player.lyricsUnavailable", [detail = I18n::tr ("help.document.empty")]
            {
                return I18n::lyricsError (detail);
            });
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            expectEquals (view.getStatusTitle(), I18n::tr ("player.lyricsUnavailable"));
            expectEquals (view.getStatusDetail(), I18n::tr ("help.document.empty"));
            const auto filename = juce::String::fromUTF8 ("青空 {code}.lrc");
            const auto readError = I18n::format ("help.provider.file", {{ "file", filename }});
            const auto httpError = I18n::format ("help.provider.http", {{ "code", "429" }});
            view.setTranslatedStatus ("player.lyricsUnavailable", [readError] { return I18n::lyricsError (readError); });
            I18n::setLanguage (I18n::Language::french);
            expectEquals (view.getStatusDetail(), I18n::format ("help.provider.file", {{ "file", filename }}));
            expectEquals (I18n::lyricsError (httpError), I18n::format ("help.provider.http", {{ "code", "429" }}));
            expectEquals (I18n::lyricsError ("Vendor detail {code}"), juce::String ("Vendor detail {code}"));
        }

        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto defaultPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = defaultPackage && foundation ? SkinCompiler::compile (*defaultPackage, foundation, report) : nullptr;
        beginTest ("built-in presentations compile with their skin-owned minimum and preferred geometry");
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive, SkinLayoutEntry::mini })
            for (const auto small : { false, true })
            {
                const auto mini = entry == SkinLayoutEntry::mini;
                const juce::Rectangle<float> bounds (0, 0, mini ? (small ? 380.0f : 420.0f) : (small ? 1040.0f : 1240.0f),
                                                           mini ? 120.0f : (small ? 700.0f : 800.0f));
                SkinValidationReport geometry;
                const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry), bounds, 1, geometry,
                    WorkspaceMode::listening, skin.get(), { false, false, mini ? ListeningView::deck : ListeningView::lyrics,
                        SettingsSection::audio, false, false, entry == SkinLayoutEntry::immersive });
                expect (layout.has_value(), geometry.toText());
                if (! layout) continue;
                for (const auto& id : { mini ? "artwork.cover" : "lyrics.view", "transport.playPause", "app.status" })
                {
                    const auto* node = layout->component (id);
                    expect (node != nullptr && node->visible && ! node->bounds.isEmpty(), id);
                    if (node) expect (bounds.contains (node->bounds), id);
                }
                if (mini)
                {
                    expect (skin->layouts.at (entry).preferredSize == juce::Point<float> (420, 120));
                    const auto* notice = layout->component ("app.status");
                    expect (notice != nullptr && notice->bounds.getHeight() < bounds.getHeight() / 2,
                            "Mini notifications must remain a compact overlay");
                    const auto* close = layout->component ("app.statusActions");
                    expect (notice && close && close->visible && notice->bounds.contains (close->bounds),
                            "The Mini close button fits inside the notification");
                    for (const auto& id : { "player.restore", "player.mini.options", "transport.playPause", "transport.previous", "transport.next", "transport.seek", "transport.volume" })
                        if (const auto* control = layout->component (id); notice && control)
                            expect (! notice->bounds.intersects (control->bounds),
                                    "Mini notification must preserve " + juce::String (id));
                }
            }

        beginTest ("all player presentations preserve real artwork pixels above their frame slots");
        std::vector<std::shared_ptr<const CompiledSkin>> artworkSkins { foundation, skin };
        {
            const auto source = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("docs/skin-api/examples/CompleteThirdParty");
            std::vector<SkinPackage::EmbeddedFile> files;
            for (const auto& file : source.findChildFiles (juce::File::findFiles, true))
            {
                juce::MemoryBlock data;
                expect (file.loadFileAsData (data));
                files.push_back ({ file.getRelativePathFrom (source).replaceCharacter ('\\', '/'), std::move (data) });
            }
            SkinValidationReport exampleReport;
            const auto package = SkinPackage::fromEmbedded ("artwork-example", std::move (files), exampleReport);
            const auto example = package ? SkinCompiler::compile (*package, foundation, exampleReport) : nullptr;
            expect (example != nullptr, exampleReport.toText());
            if (example) artworkSkins.push_back (example);
        }
        const juce::Colour imageColour (0xfff1279d);
        juce::Image sourceImage (juce::Image::ARGB, 64, 64, true);
        sourceImage.clear (sourceImage.getBounds(), imageColour);
        for (const auto& artworkSkin : artworkSkins)
            for (const auto entry : { SkinLayoutEntry::mini, SkinLayoutEntry::immersive })
            {
                SkinValidationReport layoutReport;
                const auto bounds = entry == SkinLayoutEntry::mini ? juce::Rectangle<float> (0, 0, 380, 170)
                                                                  : juce::Rectangle<float> (0, 0, 1040, 700);
                const auto layout = SkinLayoutEngine::resolve (artworkSkin->layouts.at (entry), bounds, 1, layoutReport,
                    WorkspaceMode::listening, artworkSkin.get());
                expect (layout.has_value(), layoutReport.toText());
                if (! layout) continue;
                const auto* node = layout->component ("artwork.cover");
                expect (node != nullptr);
                if (! node) continue;
                SkinRenderer artworkRenderer;
                JuceSkinAdapter artworkAdapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& requested)
                {
                    const auto name = requested.containsChar ('.') ? requested : skinRenderTargetName (target) + "." + requested;
                    return JuceSkinAdapter::RuntimeBinding { artworkSkin->resolveStyle (target, name), nullptr, nullptr, false };
                }, artworkRenderer);
                AlbumArtworkComponent artwork;
                artwork.getProperties().set (JuceSkinAdapter::styleProperty, node->style);
                artwork.getProperties().set (JuceSkinAdapter::presentationProperty, node->presentation);
                artwork.setLookAndFeel (&artworkAdapter);
                artwork.setSize (juce::roundToInt (node->bounds.getWidth()), juce::roundToInt (node->bounds.getHeight()));
                artwork.setImage ("pixel-probe", "Pixel probe", sourceImage);
                const auto imageStyle = artworkAdapter.artworkImageStyleFor (artwork, {});
                expect (imageStyle.has_value());
                if (imageStyle)
                {
                    const auto centre = imageStyle->bounds.getCentre().roundToInt();
                    for (const auto enabled : { true, false })
                    {
                        artwork.setEnabled (enabled);
                        const auto rendered = artwork.createComponentSnapshot (artwork.getLocalBounds());
                        expect (rendered.getPixelAt (centre.x, centre.y) == imageColour,
                                artworkSkin->manifest.id + " / " + skinLayoutEntryName (entry)
                                    + ": frame overlays must preserve actual image pixels");
                    }
                    artwork.setImage ("empty-probe", "No cover", {});
                    const auto empty = artwork.createComponentSnapshot (artwork.getLocalBounds());
                    expect (empty.getPixelAt (centre.x, centre.y) != imageColour,
                            "An absent cover must not retain the previous image");
                }
                artwork.setLookAndFeel (nullptr);
            }

        beginTest ("Listening player actions keep their anchors when lyrics open and close");
        for (const auto& playerSkin : artworkSkins)
            for (const auto bounds : { juce::Rectangle<float> (0, 0, 1040, 700),
                                       juce::Rectangle<float> (0, 0, 1240, 800) })
            {
                SkinValidationReport layoutReport;
                const auto& listening = playerSkin->layouts.at (SkinLayoutEntry::listening);
                const auto closed = SkinLayoutEngine::resolve (listening, bounds, 1, layoutReport,
                    WorkspaceMode::listening, playerSkin.get(), { false, false });
                const auto open = SkinLayoutEngine::resolve (listening, bounds, 1, layoutReport,
                    WorkspaceMode::listening, playerSkin.get(), { false, true });
                expect (closed.has_value() && open.has_value(), layoutReport.toText());
                if (! closed || ! open) continue;
                for (const auto* id : { std::find (listening.listeningViews.begin(), listening.listeningViews.end(), ListeningView::lyrics)
                        != listening.listeningViews.end() ? "player.view.lyrics" : "lyrics.toggle", "player.fullscreen", "player.mini" })
                {
                    const auto* before = closed->component (id);
                    const auto* after = open->component (id);
                    expect (before && after, id);
                    if (before && after)
                        expect (before->bounds == after->bounds, playerSkin->manifest.id + ": " + id);
                }
            }

        SkinRenderer renderer;
        SkinAnimationEngine animation;
        animation.setReduceMotionEnabled (true);
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& requested)
        {
            const auto name = requested.containsChar ('.') ? requested : skinRenderTargetName (target) + "." + requested;
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, name), &animation, nullptr, false };
        }, renderer);
        LyricsComponent component;
        component.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.document");
        component.setLookAndFeel (&adapter);
        component.setSize (320, 400);
        const auto saveCapture = [&] (const juce::String& name, const juce::Image& image)
        {
            const auto destination = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_LYRICS_CAPTURE_DIR", {});
            if (destination.isEmpty()) return;
            const juce::File directory (destination);
            expect (directory.createDirectory().wasOk());
            juce::FileOutputStream stream (directory.getChildFile (name + ".png"));
            stream.setPosition (0); stream.truncate();
            expect (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream));
        };
        auto document = std::make_shared<LyricsDocument>();
        document->lines = { { 1, "First line" }, { 4, juce::String::fromUTF8 ("风经过漫长的街道，我们仍然听见远方的声音。风经过漫长的街道，我们仍然听见远方的声音。") },
                            { 9, "A line after the long Unicode paragraph" }, { 14, "Last line" } };
        component.setDocument (document);
        component.setPlaybackPosition (4);

        beginTest ("Unicode wrapping retains font size and stable row geometry when the active line changes");
        expectEquals (static_cast<int> (component.rows.size()), 4);
        expect (component.rows[1].height > component.rows[0].height * 2);
        const auto lineHeight = component.rows[1].height;
        component.setPlaybackPosition (9);
        expectWithinAbsoluteError (component.rows[1].height, lineHeight, 0.01f);
        expect (! component.isTimerRunning(), "Reduced motion must snap without starting follow animation");
        const auto current = component.rows[2];
        expectEquals (component.rowAt ({ 20, current.y - component.scrollPosition + current.height / 2 }), 2);
        expectEquals (component.rowAt ({ 20, current.y - component.scrollPosition + current.height + component.lineGap / 2 }), -1);
        const auto image = component.createComponentSnapshot (component.getLocalBounds());
        expect (image.isValid());
        component.setPlaybackPosition (0);
        expectEquals (component.activeLine, -1);
        expectWithinAbsoluteError (component.scrollPosition, 0.0f, 0.01f);
        component.setPlaybackPosition (9);

        beginTest ("Playback timestamps belong to the displayed lyric document");
        {
            component.setDocument (document, "song-a", 9.0);
            const auto previousScroll = component.scrollPosition;
            expect (previousScroll > 0.0f);
            expectEquals (component.activeLine, 2);
            component.setPlaybackPosition (0.0, "song-b");
            expectEquals (component.activeLine, 2);
            expectWithinAbsoluteError (component.playbackPosition, 9.0, 0.001);
            expectWithinAbsoluteError (component.scrollPosition, previousScroll, 0.01f);
            expectWithinAbsoluteError (component.targetScroll, previousScroll, 0.01f);

            component.setDocument ({});
            expect (component.rows.empty());
            expectEquals (component.activeLine, -1);
            component.setDocument (document, "song-b", 4.25);
            expectEquals (component.activeLine, 1);
            expectWithinAbsoluteError (component.playbackPosition, 4.25, 0.001);
            component.setPlaybackPosition (14.0, "song-a");
            expectEquals (component.activeLine, 1);
            expectWithinAbsoluteError (component.playbackPosition, 4.25, 0.001);

            component.setPlaybackPosition (0.0, "song-b");
            expectEquals (component.activeLine, -1);
            expectWithinAbsoluteError (component.scrollPosition, 0.0f, 0.01f);
            component.setPlaybackPosition (4.25, "song-b");
            expectEquals (component.activeLine, 1);
            component.setPlaybackPosition (3.75, "song-b");
            expectEquals (component.activeLine, 0);

            component.setDocument (document, "song-c", 14.0);
            component.setPlaybackPosition (0.0, "song-b");
            expectEquals (component.activeLine, 3);
            component.setPlaybackPosition (0.0, "song-c");
            expectEquals (component.activeLine, -1);
            component.setDocument (document, {}, 9.0);
        }

        beginTest ("Resuming lyric updates aligns the first frame and animates the next cue");
        {
            animation.setReduceMotionEnabled (false);
            component.setDocument (document, "song", 1.0);
            const auto anchor = static_cast<float> (component.getHeight()) * component.followAnchor;
            const auto expectAligned = [&] (int line)
            {
                expectEquals (component.activeLine, line);
                expectWithinAbsoluteError (component.rows[static_cast<size_t> (line)].y - component.scrollPosition, anchor, 0.01f);
                expectWithinAbsoluteError (component.focusActivation, 1.0f, 0.001f);
                expect (! component.isTimerRunning());
            };
            component.suspendPlaybackUpdates();
            component.setPlaybackPosition (4.0, "other-song");
            component.setPlaybackPosition (9.5, "song");
            expectAligned (2);

            const auto previous = component.scrollPosition;
            component.setPlaybackPosition (14.0, "song");
            expect (component.isTimerRunning());
            expect (component.targetScroll > previous);
            expectWithinAbsoluteError (component.scrollPosition, previous, 0.01f);
            component.suspendPlaybackUpdates();
            expect (! component.isTimerRunning());
            component.setPlaybackPosition (14.0, "song");
            expectAligned (3);

            beginTest ("A hidden lyric view preserves browsing until its original idle deadline");
            expect (component.keyPressed (juce::KeyPress (juce::KeyPress::upKey)));
            const auto browsed = component.scrollPosition;
            const auto deadline = component.followResumeTime;
            component.suspendPlaybackUpdates();
            component.setPlaybackPosition (1.0, "song");
            expect (! component.isFollowing() && component.isTimerRunning());
            expectEquals (component.keyboardLine, 2);
            expectWithinAbsoluteError (component.scrollPosition, browsed, 0.01f);
            expectWithinAbsoluteError (component.followResumeTime, deadline, 0.001);

            component.suspendPlaybackUpdates();
            component.followResumeTime = juce::Time::getMillisecondCounterHiRes() - 1;
            component.timerCallback();
            expect (component.isFollowing() && ! component.isTimerRunning());
            component.setPlaybackPosition (14.0, "song");
            expectAligned (3);
            animation.setReduceMotionEnabled (true);
            component.setDocument (document, {}, 9.0);
        }

        beginTest ("A stationary pointer follows the row beneath it when lyrics scroll");
        {
            component.onSeek = [] (double) { return true; };
            component.setPlaybackPosition (1);
            const juce::Point<float> point (30, component.rows[0].y - component.scrollPosition + component.rows[0].height / 2);
            const auto source = juce::Desktop::getInstance().getMainMouseSource();
            const juce::MouseEvent event (source, point, {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                &component, &component, juce::Time::getCurrentTime(), point, juce::Time::getCurrentTime(), 0, false);
            component.mouseMove (event);
            expectEquals (component.hoveredLine, 0);
            component.setPlaybackPosition (4);
            expectEquals (component.hoveredLine, component.rowAt (point));
            expect (component.hoveredLine != 0);
            animation.setReduceMotionEnabled (false);
            component.setPlaybackPosition (9);
            component.lastAnimationTime -= 80;
            component.timerCallback();
            expectEquals (component.hoveredLine, component.rowAt (point));
            component.scrollTo (0);
            expectEquals (component.hoveredLine, component.rowAt (point));
            component.mouseExit (event);
            animation.setReduceMotionEnabled (true);
            component.setFollowing (true);
            component.setPlaybackPosition (9);
            expectEquals (component.hoveredLine, -1);
            component.onSeek = {};
        }

        beginTest ("Empty lyric messages share the chosen text size");
        {
            component.setDocument ({});
            component.setStatus ("Searching online", "Choose a recording");
            const auto bounds = component.getLocalBounds().toFloat();
            const auto before = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics,
                "empty.title", component.contextFor (-1, bounds));
            component.setAppearance ({ {}, 1.6f, 2.0f });
            const auto after = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics,
                "empty.title", component.contextFor (-1, bounds));
            expect (before && after);
            if (before && after) expectWithinAbsoluteError (after->font.getHeight(), before->font.getHeight() * 1.6f, 0.01f);
            saveCapture ("status-large", component.createComponentSnapshot (component.getLocalBounds()));
            const auto families = juce::Font::findAllTypefaceNames();
            if (families.contains ("Georgia"))
            {
                component.setFontFamily ("Georgia");
                const auto context = component.contextFor (-1, bounds);
                for (const auto* slot : { "empty.title", "empty.detail" })
                {
                    const auto style = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, slot, context);
                    expect (style && style->font.getTypefaceName() == "Georgia");
                }
                saveCapture ("status-custom-font", component.createComponentSnapshot (component.getLocalBounds()));
            }
            component.setAppearance ({});
            component.setDocument (document);
            component.setPlaybackPosition (9);
        }

        beginTest ("Word timing changes glyph brightness and lift without changing text layout");
        {
            auto timed = std::make_shared<LyricsDocument>();
            expect (parseLyrics (juce::String::fromUTF8 (
                "[00:01]<00:01>Hello <00:02>世界<00:03>\n[00:04]Next"), *timed).wasOk());
            component.setDocument (timed);
            component.setPlaybackPosition (1);
            const auto height = component.rows.front().height;
            const auto bounds = juce::Rectangle<float> (10, 10, 280, height);
            animation.setReduceMotionEnabled (false);
            auto context = component.contextFor (0, bounds);
            component.applyWordAnimation (context, 0);
            expect (static_cast<bool> (context.primaryGlyphStyle));
            if (context.primaryGlyphStyle)
            {
                const auto unsung = context.primaryGlyphStyle (0);
                component.setPlaybackPosition (1.5);
                const auto singing = context.primaryGlyphStyle (0);
                expect (singing.progress > unsung.progress && singing.rise > 0);
                expectWithinAbsoluteError (context.primaryGlyphStyle (6).progress, unsung.progress, 0.001f);
                component.setPlaybackPosition (2.5);
                expectWithinAbsoluteError (context.primaryGlyphStyle (0).progress, 1.0f, 0.001f);
                expect (context.primaryGlyphStyle (6).rise > 0);
                animation.setReduceMotionEnabled (true);
                component.applyWordAnimation (context, 0);
                expectWithinAbsoluteError (context.primaryGlyphStyle (6).rise, 0.0f, 0.001f);
                expect (context.primaryGlyphStyle (6).progress > unsung.progress);
            }
            const auto render = [&] (double time)
            {
                component.setPlaybackPosition (time);
                juce::Image capture (juce::Image::ARGB, 320, 160, true);
                juce::Graphics graphics (capture);
                component.drawPart (graphics, 0, 0, bounds);
                return capture;
            };
            const auto before = render (1), after = render (3);
            saveCapture ("words-before", before);
            saveCapture ("words-complete", after);
            animation.setReduceMotionEnabled (false);
            saveCapture ("words-middle", render (2.5));
            animation.setReduceMotionEnabled (true);
            int changedPixels = 0;
            for (int y = 0; y < before.getHeight(); ++y)
                for (int x = 0; x < before.getWidth(); ++x)
                    if (before.getPixelAt (x, y) != after.getPixelAt (x, y)) ++changedPixels;
            expect (changedPixels > 100, "Playback within one line updates the painted glyphs");
            expectWithinAbsoluteError (component.rows.front().height, height, 0.001f);
            component.setDocument (document);
            component.setPlaybackPosition (9);
        }

        beginTest ("The timed colour boundary travels through a single glyph and a whole phrase");
        {
            LyricsComponent reader;
            reader.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.document");
            reader.setLookAndFeel (&adapter);
            reader.setSize (640, 380);
            reader.setAppearance ({ {}, 1, 1, 60.0f, 14.0f });
            for (auto sample : { "田", "Wiiiiide", "山海" })
            {
                auto timed = std::make_shared<LyricsDocument>();
                expect (parseLyrics ("[00:01]<00:01>" + juce::String::fromUTF8 (sample) + "<00:03>\n[00:04]Next", *timed).wasOk());
                reader.setDocument (timed, {}, 1);
                for (bool native : { true, false })
                {
                    const auto draw = [&] (double time)
                    {
                        reader.setPlaybackPosition (time);
                        auto frame = native ? juce::Image (juce::Image::ARGB, 540, 110, true)
                                            : juce::Image (juce::Image::ARGB, 540, 110, true, juce::SoftwareImageType {});
                        juce::Graphics g (frame);
                        reader.drawPart (g, 0, 0, { 8, 8, 520, 90 });
                        return frame;
                    };
                    const auto before = draw (1), after = draw (3), middle = draw (2);
                    int left = before.getWidth(), right = 0;
                    for (int y = 0; y < before.getHeight(); ++y)
                        for (int x = 0; x < before.getWidth(); ++x)
                            if (after.getPixelAt (x, y).getAlpha() - before.getPixelAt (x, y).getAlpha() > 60)
                            {
                                left = juce::jmin (left, x);
                                right = juce::jmax (right, x);
                            }
                    int sung = 0, pending = 0, mismatch = 0;
                    for (int y = 0; y < before.getHeight(); ++y)
                        for (int x = left; x <= right; ++x)
                        {
                            const int start = before.getPixelAt (x, y).getAlpha(), end = after.getPixelAt (x, y).getAlpha();
                            if (end - start < 60) continue;
                            const auto sampleAlpha = middle.getPixelAt (x, y).getAlpha();
                            if (x < left + (right - left) / 3) { ++sung; mismatch += std::abs (sampleAlpha - end) > 8; }
                            if (x > right - (right - left) / 3) { ++pending; mismatch += std::abs (sampleAlpha - start) > 8; }
                        }
                    expect (sung > 10 && pending > 10 && mismatch < (sung + pending) / 20,
                            juce::String::fromUTF8 (sample) + (native ? " native" : " software") + " mismatch "
                                + juce::String (mismatch) + "/" + juce::String (sung + pending));
                }
            }

            beginTest ("Line cues change together at the timestamp without a speculative word sweep");
            auto lines = std::make_shared<LyricsDocument>();
            expect (parseLyrics ("[00:01]A line with no word tags\n[00:05]End of the song", *lines).wasOk());
            reader.setDocument (lines, "clock", 4);
            const auto checkLine = [&] (double seconds, int expected, double endTime = 0.0)
            {
                reader.setPlaybackPosition (seconds, "clock", endTime);
                expectEquals (reader.activeLine, expected);
                for (int i = 0; i < 2; ++i)
                {
                    auto context = reader.contextFor (i, reader.getLocalBounds().toFloat());
                    reader.applyWordAnimation (context, i);
                    expect (context.state.selected == (i == expected));
                    expect (! context.primaryGlyphStyle);
                }
            };
            for (const int displayed : { 0, 2 })
            {
                reader.setDisplayedCueCount (displayed);
                checkLine (0.9, -1);
                checkLine (1, 0);
                checkLine (4.999, 0);
                checkLine (5, 1);
                checkLine (6, 1, 9);
                checkLine (9, 2, 9);
                checkLine (2, 0);
            }
            reader.setDisplayedCueCount (0);

            beginTest ("Blur levels preserve the playback position and the focused row");
            reader.setPlaybackPosition (2, "clock");
            const auto anchor = reader.scrollPosition;
            for (auto level : { LyricsAppearance::Blur::off, LyricsAppearance::Blur::subtle,
                                LyricsAppearance::Blur::standard, LyricsAppearance::Blur::deep })
            {
                auto settings = reader.getAppearance();
                settings.blur = level;
                reader.setAppearance (settings);
                reader.createComponentSnapshot (reader.getLocalBounds());
                expectEquals (reader.activeLine, 0);
                expectWithinAbsoluteError (reader.scrollPosition, anchor, 0.001f);
                expect (reader.rows[0].parts[0].blurredText.isNull());
                expect (reader.rows[1].parts[0].blurredText.isValid() == (level != LyricsAppearance::Blur::off));
            }
            reader.setLookAndFeel (nullptr);
        }

        beginTest ("The first lyric scrolls from below the empty focus row with stable type metrics");
        {
            component.setPlaybackPosition (0);
            const auto initialHeight = component.rows.front().height;
            const auto anchor = static_cast<float> (component.getHeight()) * component.followAnchor;
            expectWithinAbsoluteError (component.rows.front().y - anchor,
                                       initialHeight + component.lineGap, 0.01f);
            expectEquals (component.rowAt ({ component.padding + 10, anchor + initialHeight / 2 }), -1);
            saveCapture ("intro-before", component.createComponentSnapshot (component.getLocalBounds()));
            auto ordinary = component.contextFor (0, { 0, 0, 280, 120 });
            ordinary.state.selected = false;
            auto selected = ordinary;
            selected.state.selected = true;
            const auto ordinaryText = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, "line.text", ordinary);
            const auto selectedText = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, "line.text", selected);
            expect (ordinaryText && selectedText && ordinaryText->font == selectedText->font,
                    "Activating a lyric preserves its font, size and shaping");
            animation.setReduceMotionEnabled (false);
            component.setPlaybackPosition (1);
            expect (component.isTimerRunning());
            expect (component.targetScroll > component.scrollPosition);
            expectWithinAbsoluteError (component.focusActivation, 0.0f, 0.001f);
            component.lastAnimationTime -= 35;
            component.timerCallback();
            expect (component.focusActivation > 0.0f && component.focusActivation < 1.0f);
            expect (component.scrollPosition > 0.0f && component.scrollPosition < component.targetScroll);
            expect (component.rows.front().y - component.scrollPosition > anchor);
            saveCapture ("intro-entering", component.createComponentSnapshot (component.getLocalBounds()));
            component.createComponentSnapshot (component.getLocalBounds());
            const auto cached = component.rows.front().parts.front().blurredText.getPixelData();
            expect (cached != nullptr, "The first cue blends from its cached soft image");
            component.createComponentSnapshot (component.getLocalBounds());
            expect (cached == component.rows.front().parts.front().blurredText.getPixelData(),
                    "Consecutive animation frames reuse the visible line cache");
            if (cached != nullptr)
            {
                const auto& part = component.rows.front().parts.front();
                juce::Image sharp (juce::Image::ARGB, part.blurredText.getWidth(), part.blurredText.getHeight(), true);
                {
                    juce::Graphics graphics (sharp);
                    const auto inset = std::ceil (component.inactiveBlurRadius * 3.0f);
                    component.drawPart (graphics, 0, 0,
                        { inset, inset, static_cast<float> (component.getWidth()) - 2 * component.padding, part.height }, true);
                }
                const auto edgeEnergy = [] (const juce::Image& renderedImage)
                {
                    juce::Image::BitmapData pixels (renderedImage, juce::Image::BitmapData::readOnly);
                    double total = 0;
                    for (int y = 1; y < pixels.height; ++y)
                        for (int x = 1; x < pixels.width; ++x)
                        {
                            const auto alpha = pixels.getPixelColour (x, y).getAlpha();
                            total += std::abs (alpha - pixels.getPixelColour (x - 1, y).getAlpha())
                                   + std::abs (alpha - pixels.getPixelColour (x, y - 1).getAlpha());
                        }
                    return total;
                };
                expect (edgeEnergy (sharp) > 0);
                expect (edgeEnergy (part.blurredText) < edgeEnergy (sharp) * 0.75,
                        "Inactive cached glyphs have softer edges than the sharp source");
                const auto& cjk = component.rows[1].parts.front().blurredText;
                expect (cjk.isValid() && edgeEnergy (cjk) > 0,
                        "Inactive CJK lyrics retain their native font fallback glyphs");
            }
            component.lastAnimationTime -= 10000;
            component.timerCallback();
            expectWithinAbsoluteError (component.rows.front().y - component.scrollPosition, anchor, 0.01f);
            saveCapture ("intro-active", component.createComponentSnapshot (component.getLocalBounds()));
            component.setPlaybackPosition (4);
            const auto start = component.scrollPosition;
            component.lastAnimationTime -= 35;
            component.timerCallback();
            expect (component.scrollPosition > start && component.scrollPosition < component.targetScroll);
            expectWithinAbsoluteError (component.rows.front().height, initialHeight, 0.001f);
            animation.setReduceMotionEnabled (true);
            component.setPlaybackPosition (9);
            expect (! component.isTimerRunning());
            expectWithinAbsoluteError (component.focusActivation, 1.0f, 0.001f);
        }

        beginTest ("Intro spacing follows typography across lyric presentations and wrapped groups");
        {
            auto wrapped = std::make_shared<LyricsDocument>();
            wrapped->lines = { { 2, "A long opening lyric that wraps across multiple lines in a narrow viewport",
                                "Opening pronunciation", "Opening translation" } };
            for (const auto* style : { "lyrics.document", "lyrics.immersive", "lyrics.darkDocument" })
                for (const auto scale : { 1.0f, 1.5f })
                {
                    component.getProperties().set (JuceSkinAdapter::styleProperty, style);
                    component.setAppearance ({ {}, scale, scale });
                    component.setDocument (wrapped, {}, 0.0);
                    const auto anchor = static_cast<float> (component.getHeight()) * component.followAnchor;
                    const auto text = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, "line.text",
                        component.contextFor (-1, { 0, 0, 280, 1 }));
                    expect (text.has_value());
                    if (text)
                        expectWithinAbsoluteError (component.rows.front().y - anchor,
                            std::ceil (text->font.getHeight()) + component.lineGap, 0.01f);
                    component.setPlaybackPosition (2);
                    expectWithinAbsoluteError (component.rows.front().y - component.scrollPosition, anchor, 0.01f);
                    component.setPlaybackPosition (0);
                    expectWithinAbsoluteError (component.scrollPosition, 0.0f, 0.01f);
                }
            component.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.document");
            component.setAppearance ({});
            component.setDocument (document, {}, 9.0);
        }

        beginTest ("The final lyric scrolls into an empty focus row at its known end and can be replayed");
        {
            auto ending = std::make_shared<LyricsDocument>();
            ending->lines = { { 1, "Final lyric", {}, {}, false, { { { 0, 11 }, 1, 3 } } } };
            component.setDocument (ending, "ending", 2.9, 20.0);
            const auto lastScroll = component.scrollPosition;
            const auto anchor = static_cast<float> (component.getHeight()) * component.followAnchor;
            animation.setReduceMotionEnabled (false);
            component.setPlaybackPosition (3, "ending", 20.0);
            expectEquals (component.activeLine, 1);
            expect (! component.contextFor (0, component.getLocalBounds().toFloat()).state.selected);
            expectWithinAbsoluteError (component.targetScroll - lastScroll,
                                       component.rows.back().height + component.lineGap, 0.01f);
            component.lastAnimationTime -= 35;
            component.timerCallback();
            expect (component.scrollPosition > lastScroll && component.scrollPosition < component.targetScroll);
            saveCapture ("outro-leaving", component.createComponentSnapshot (component.getLocalBounds()));
            component.lastAnimationTime -= 10000;
            component.timerCallback();
            expect (component.rows.back().y + component.rows.back().height - component.scrollPosition < anchor);
            expectEquals (component.rowAt ({ component.padding + 10, anchor + 1 }), -1);
            saveCapture ("outro-complete", component.createComponentSnapshot (component.getLocalBounds()));
            animation.setReduceMotionEnabled (true);
            component.setPlaybackPosition (2, "ending", 20.0);
            expectEquals (component.activeLine, 0);
            expectWithinAbsoluteError (component.scrollPosition, lastScroll, 0.01f);

            ending = std::make_shared<LyricsDocument>();
            expect (parseLyrics ("[00:01.00]Final lyric\n[00:03.00]", *ending).wasOk());
            component.setDocument (ending, {}, 2.0);
            component.setPlaybackPosition (3);
            expectEquals (component.activeLine, 1);
            expect (component.rows[0].y + component.rows[0].height - component.scrollPosition < anchor);
            const auto blankScroll = component.scrollPosition;
            component.setPlaybackPosition (10, {}, 10.0);
            expectWithinAbsoluteError (component.scrollPosition, blankScroll, 0.01f);

            ending = std::make_shared<LyricsDocument>();
            expect (parseLyrics ("[00:00.00]\n[00:02.00]First lyric", *ending).wasOk());
            component.setDocument (ending, {}, 0.0);
            expect (component.rows[1].y - component.scrollPosition > anchor);
            component.setPlaybackPosition (2);
            expectWithinAbsoluteError (component.rows[1].y - component.scrollPosition, anchor, 0.01f);

            ending = std::make_shared<LyricsDocument>();
            ending->lines = { { 1, "Final lyric" } };
            component.setDocument (ending, "line-timed", 9.9, 10.0);
            expectEquals (component.activeLine, 0);
            component.setPlaybackPosition (10, "other-track", 10.0);
            expectEquals (component.activeLine, 0);
            component.setPlaybackPosition (10, "line-timed", 10.0);
            expectEquals (component.activeLine, 1);
            expect (! component.isTimerRunning());
            auto auxiliary = std::make_shared<LyricsDocument> (*ending);
            auxiliary->plainTranslation = "Untimed translation";
            component.setDocument (auxiliary, {}, 10.0, 10.0);
            expectEquals (component.rowAt ({ component.padding + 10, anchor + 1 }), -1);
            expect (! component.contextFor (1, component.getLocalBounds().toFloat()).state.selected);
            component.setDocument (ending, "unknown-end", 100.0);
            expectEquals (component.activeLine, 0);
            component.setDocument (document, {}, 9.0);
        }

        beginTest ("A chosen system font controls measurement, painting and fallback, and resets to the skin");
        {
            const auto available = juce::Font::findAllTypefaceNames();
            juce::String chosen;
            for (const auto* name : { "Georgia", "Times New Roman", "DejaVu Serif" })
                if (available.contains (name)) { chosen = name; break; }
            if (chosen.isEmpty() && ! available.isEmpty()) chosen = available[0];
            expect (chosen.isNotEmpty());
            if (chosen.isNotEmpty())
            {
                const auto bounds = juce::Rectangle<float> (0, 0, 280, 400);
                const auto original = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics,
                    "line.text", component.contextFor (0, bounds));
                component.setFontFamily (chosen);
                const auto customContext = component.contextFor (0, bounds);
                const auto custom = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, "line.text", customContext);
                expect (custom && customContext.textFont);
                if (custom) expectEquals (custom->font.getTypefaceName(), chosen);
                expect (component.rows.front().parts.front().blurredText.isNull());
                const auto capture = component.createComponentSnapshot (component.getLocalBounds());
                expect (capture.isValid() && ! component.fontFaces.empty());
                juce::Image cjk (juce::Image::ARGB, 320, 400, true);
                {
                    juce::Graphics graphics (cjk);
                    component.drawPart (graphics, 1, 0, bounds);
                }
                int ink = 0;
                for (int y = 0; y < cjk.getHeight(); ++y)
                    for (int x = 0; x < cjk.getWidth(); ++x)
                        if (cjk.getPixelAt (x, y).getAlpha() > 0) ++ink;
                expect (ink > 100, "CJK glyphs remain visible with a Latin font selection");
                component.setFontFamily ({});
                const auto restoredContext = component.contextFor (0, bounds);
                const auto restored = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, "line.text", restoredContext);
                expect (! restoredContext.textFont && restored && original && restored->font == original->font);
                component.setFontFamily ("Moonwake unavailable font fixture");
                expect (component.getFontFamily().isEmpty());
            }
        }

        beginTest ("Text size and line spacing preserve the document and scale all lyric roles consistently");
        {
            auto annotated = std::make_shared<LyricsDocument>();
            annotated->lines = { { 1, "Original", "Reading", "Translation" }, { 4, "Next line" } };
            component.setDocument (annotated);
            component.setPlaybackPosition (1);
            const auto baseGap = component.lineGap;
            std::array<float, 3> baseSizes {};
            for (int part = 0; part < 3; ++part)
            {
                const auto context = component.contextFor (0, { 0, 0, 280, 100 }, part);
                const auto style = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics,
                    component.slotFor (component.rows[0].parts[static_cast<size_t> (part)].role), context);
                expect (style.has_value());
                if (style) baseSizes[static_cast<size_t> (part)] = style->font.getHeight();
            }
            component.setAppearance ({ {}, 1.5f, 1.8f });
            expect (component.document == annotated);
            expectEquals (component.activeLine, 0);
            expectWithinAbsoluteError (component.lineGap, baseGap * 1.8f, 0.01f);
            for (int part = 0; part < 3; ++part)
            {
                const auto context = component.contextFor (0, { 0, 0, 280, 100 }, part);
                const auto style = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics,
                    component.slotFor (component.rows[0].parts[static_cast<size_t> (part)].role), context);
                expect (style.has_value());
                if (style) expectWithinAbsoluteError (style->font.getHeight(), baseSizes[static_cast<size_t> (part)] * 1.5f, 0.01f);
                expect (component.rows[0].parts[static_cast<size_t> (part)].blurredText.isNull());
            }
            const auto& parts = component.rows[0].parts;
            expectWithinAbsoluteError (parts[1].y - parts[0].height, component.lineGap * 0.25f, 0.01f);
            expectWithinAbsoluteError (component.rows[1].y - component.rows[0].y - component.rows[0].height, component.lineGap, 0.01f);
            expect (component.createComponentSnapshot (component.getLocalBounds()).isValid());
            component.setAppearance ({ {}, 1.5f, 1.8f, 32.0f, 12.0f });
            expectWithinAbsoluteError (component.lineGap, 12.0f, 0.01f);
            for (int part = 0; part < 3; ++part)
            {
                const auto context = component.contextFor (0, { 0, 0, 280, 100 }, part);
                const auto style = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics,
                    component.slotFor (component.rows[0].parts[static_cast<size_t> (part)].role), context);
                expect (style.has_value());
                if (style) expectWithinAbsoluteError (style->font.getHeight(), 32.0f * baseSizes[static_cast<size_t> (part)] / baseSizes[0], 0.01f);
            }
            const auto previousStyle = component.getProperties()[JuceSkinAdapter::styleProperty];
            for (const auto* presentation : { "lyrics.document", "lyrics.immersive", "lyrics.desktop" })
            {
                component.getProperties().set (JuceSkinAdapter::styleProperty, presentation);
                component.lookAndFeelChanged();
                const auto metrics = component.getAppearanceMetrics();
                expect (metrics.has_value(), presentation);
                if (metrics)
                {
                    expectWithinAbsoluteError (metrics->textSizePoints, 32.0f, 0.01f);
                    expectWithinAbsoluteError (metrics->lineGapPoints, 12.0f, 0.01f);
                }
            }
            component.getProperties().set (JuceSkinAdapter::styleProperty, previousStyle);
            component.lookAndFeelChanged();
            component.setAppearance ({});
            expectWithinAbsoluteError (component.lineGap, baseGap, 0.01f);
            component.setDocument (document);
            component.setPlaybackPosition (9);
        }

        beginTest ("keyboard focus belongs to one lyric or the empty title without changing text geometry");
        {
            TestUiRoot root;
            root.setBounds (0, 0, 320, 400);
            root.addAndMakeVisible (component);
            root.setVisible (true);
            root.addToDesktop (0);
            root.toFront (true);
            component.getProperties().set (JuceSkinAdapter::focusVisibleProperty, true);
            component.grabKeyboardFocus();
            expect (component.hasKeyboardFocus (false));
            const auto bounds = component.getLocalBounds().toFloat();
            auto focused = component.contextFor (2, bounds);
            expect (focused.state.focused, "Tab focus starts on the current lyric");
            expect (! component.contextFor (0, bounds).state.focused);
            auto unfocused = focused;
            unfocused.state.focused = false;
            const auto focusedStyle = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, "line.text", focused);
            const auto unfocusedStyle = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, "line.text", unfocused);
            expect (focusedStyle && unfocusedStyle);
            if (focusedStyle && unfocusedStyle)
            {
                expect (focusedStyle->font == unfocusedStyle->font, "Focus must preserve wrapping metrics");
                expect (focusedStyle->colour == unfocusedStyle->colour, "Keyboard focus preserves the current lyric colour");
                auto hovered = unfocused;
                hovered.state.hover = true;
                const auto hoveredStyle = adapter.slotTextStyleFor (component, SkinRenderTarget::lyrics, "line.text", hovered);
                expect (hoveredStyle && hoveredStyle->colour == unfocusedStyle->colour,
                        "Hover preserves the current lyric colour");
                const auto renderLine = [&] (SkinRenderContext context)
                {
                    juce::Image lineImage (juce::Image::ARGB, 320, 400, true);
                    juce::Graphics graphics (lineImage);
                    adapter.drawCustomSlot (graphics, component, SkinRenderTarget::lyrics,
                                            "line.text", SkinRenderTarget::label, std::move (context));
                    return lineImage;
                };
                expect (renderLine (focused).getPixelAt (12, 399)
                    != renderLine (unfocused).getPixelAt (12, 399),
                    "Keyboard focus remains visible through its underline");
            }
            component.setPlaybackPosition (0);
            expect (component.contextFor (0, bounds).state.focused, "Before playback, focus starts on the first lyric");
            expect (component.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
            expect (component.contextFor (1, bounds).state.focused);
            expect (! component.contextFor (0, bounds).state.focused);
            component.setDocument ({});
            expect (component.contextFor (-1, bounds).state.focused, "An empty document focuses the status title");
            root.removeChildComponent (&component);
            root.removeFromDesktop();
            component.setDocument (document);
            component.setPlaybackPosition (9);
        }

        beginTest ("keyboard browsing pauses following, Enter seeks the original timestamp, and Home resumes");
        int followingChanges = 0;
        double seek = -1;
        component.onFollowingChanged = [&] (bool) { ++followingChanges; };
        component.onSeek = [&] (double time) { seek = time; return true; };
        expect (component.keyPressed (juce::KeyPress (juce::KeyPress::upKey)));
        expect (! component.isFollowing());
        expectEquals (component.keyboardLine, 1);
        const auto browsedPosition = component.scrollPosition;
        component.setPlaybackPosition (14);
        expectWithinAbsoluteError (component.scrollPosition, browsedPosition, 0.01f);
        expect (component.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expectWithinAbsoluteError (seek, 4.0, 0.001);
        expect (component.isFollowing());
        expect (followingChanges >= 2);
        component.setFollowing (false);
        expect (component.keyPressed (juce::KeyPress (juce::KeyPress::homeKey)));
        expect (component.isFollowing());

        beginTest ("wheel browsing and pointer selection use the same wrapped rows");
        const auto now = juce::Time::getCurrentTime();
        const auto pointer = [&] (juce::Point<float> position, juce::ModifierKeys mods)
        {
            return juce::MouseEvent { juce::Desktop::getInstance().getMainMouseSource(), position, mods,
                0, 0, 0, 0, 0, &component, &component, now, position, now, 1, false };
        };
        juce::MouseWheelDetails wheel;
        wheel.deltaY = 0.2f;
        component.mouseWheelMove (pointer ({ 20, 20 }, {}), wheel);
        expect (! component.isFollowing());
        component.scrollPosition = component.rows[1].y;
        seek = -1;
        component.mouseDown (pointer ({ 20, component.rows[1].height / 2 }, juce::ModifierKeys::leftButtonModifier));
        expectWithinAbsoluteError (seek, 4.0, 0.001);
        expect (component.isFollowing());

        beginTest ("rejected lyric seeking preserves browsing and accepted seeking highlights immediately");
        component.scrollTo (component.rows[0].y);
        const auto rejectedScroll = component.scrollPosition;
        component.onSeek = [] (double) { return false; };
        expect (! component.seekToLine (2));
        expect (! component.isFollowing());
        expectWithinAbsoluteError (component.scrollPosition, rejectedScroll, 0.01f);
        int seekRequests = 0;
        component.onSeek = [&] (double time) { ++seekRequests; seek = time; return true; };
        component.setSeekEnabled (false);
        expect (! component.seekToLine (2));
        expectEquals (seekRequests, 0);
        component.setSeekEnabled (true);
        expect (component.seekToLine (2));
        expectEquals (component.activeLine, 2);
        expect (component.isFollowing());

        beginTest ("lyric viewport edges fade through alpha while its middle remains opaque");
        expect (component.topEdgeMask.isValid() && component.bottomEdgeMask.isValid());
        expect (component.topEdgeMask.getPixelAt (0, 0).getAlpha()
            < component.topEdgeMask.getPixelAt (0, 48).getAlpha());
        expectEquals (static_cast<int> (component.topEdgeMask.getPixelAt (0, 200).getAlpha()), 255);
        expect (component.bottomEdgeMask.getPixelAt (0, 399).getAlpha()
            < component.bottomEdgeMask.getPixelAt (0, 350).getAlpha());

        beginTest ("Sharp and blurred lyric pixels fade at both viewport edges on each graphics backend");
        {
            LyricsComponent edgeLyrics;
            edgeLyrics.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.document");
            edgeLyrics.setLookAndFeel (&adapter);
            edgeLyrics.setSize (480, 400);
            edgeLyrics.setAppearance ({ "Lato", 1.55f, 2.0f });
            auto edgeDocument = std::make_shared<LyricsDocument>();
            for (int i = 0; i < 16; ++i)
                edgeDocument->lines.push_back ({ static_cast<double> (i), "Moonlight" });
            edgeLyrics.setDocument (edgeDocument, {}, 8.0);
            edgeLyrics.focusActivation = 0;
            const auto topMask = edgeLyrics.topEdgeMask, bottomMask = edgeLyrics.bottomEdgeMask;
            juce::Image opaqueMask (juce::Image::SingleChannel, 1, edgeLyrics.getHeight(), true);
            opaqueMask.clear (opaqueMask.getBounds(), juce::Colours::white);
            const auto render = [&] (bool native, int scale)
            {
                const std::unique_ptr<juce::ImageType> type = native
                    ? std::unique_ptr<juce::ImageType> (std::make_unique<juce::NativeImageType>())
                    : std::unique_ptr<juce::ImageType> (std::make_unique<juce::SoftwareImageType>());
                juce::Image frame (juce::Image::ARGB, 480 * scale, 400 * scale, true, *type);
                juce::Graphics graphics (frame);
                graphics.addTransform (juce::AffineTransform::scale (static_cast<float> (scale)));
                edgeLyrics.paint (graphics);
                return frame;
            };
            const auto alphaInBand = [] (const juce::Image& frame, int y, int height)
            {
                double alpha = 0;
                for (int row = y; row < y + height; ++row)
                    for (int x = 0; x < frame.getWidth(); ++x)
                        alpha += frame.getPixelAt (x, row).getAlpha();
                return alpha;
            };
            for (const bool native : { false, true })
                for (const int scale : { 1, 2 })
                    for (const float blur : { 0.0f, 3.0f })
                        for (const bool top : { true, false })
                        {
                            edgeLyrics.inactiveBlurRadius = blur;
                            for (auto& row : edgeLyrics.rows)
                                for (auto& part : row.parts) part.blurredText = {};
                            const auto& row = edgeLyrics.rows[8];
                            edgeLyrics.scrollPosition = row.y + row.height * 0.5f - (top ? 0.0f : 400.0f);
                            edgeLyrics.topEdgeMask = edgeLyrics.bottomEdgeMask = opaqueMask;
                            const auto reference = render (native, scale);
                            edgeLyrics.topEdgeMask = topMask;
                            edgeLyrics.bottomEdgeMask = bottomMask;
                            const auto faded = render (native, scale);
                            if (native && scale == 2 && blur > 0)
                            {
                                saveCapture (top ? "edge-top-reference" : "edge-bottom-reference", reference);
                                saveCapture (top ? "edge-top-faded" : "edge-bottom-faded", faded);
                            }
                            const auto y = top ? 0 : 388 * scale;
                            const auto referenceAlpha = alphaInBand (reference, y, 12 * scale);
                            const auto fadedAlpha = alphaInBand (faded, y, 12 * scale);
                            const auto description = juce::String (native ? "Native" : "Software")
                                + " / scale " + juce::String (scale) + " / blur " + juce::String (blur)
                                + (top ? " / top" : " / bottom");
                            expect (referenceAlpha > 100, description + ": the probe must contain actual glyph pixels");
                            expect (fadedAlpha < referenceAlpha * 0.08,
                                    description + ": partially visible glyphs must fade before crossing the viewport");
                            expectWithinAbsoluteError (alphaInBand (faded, 100 * scale, 200 * scale),
                                alphaInBand (reference, 100 * scale, 200 * scale), 1.0, description);
                        }
            edgeLyrics.setLookAndFeel (nullptr);
        }

        beginTest ("browsing returns to the current lyric after an idle interval");
        component.mouseWheelMove (pointer ({ 20, 20 }, {}), wheel);
        expect (! component.isFollowing());
        expect (component.isTimerRunning());
        component.timerCallback();
        expect (! component.isFollowing(), "Browsing remains in place before the idle deadline");
        component.followResumeTime = juce::Time::getMillisecondCounterHiRes() - 1;
        component.keyPressed (juce::KeyPress (juce::KeyPress::downKey));
        component.timerCallback();
        expect (! component.isFollowing(), "Every browsing action restarts the idle interval");
        component.followResumeTime = juce::Time::getMillisecondCounterHiRes() - 1;
        component.timerCallback();
        expect (component.isFollowing());
        expectEquals (component.keyboardLine, -1);
        component.mouseWheelMove (pointer ({ 20, 20 }, {}), wheel);
        expect (component.isTimerRunning());

        beginTest ("plain lyrics remain readable and never expose a seek action");
        auto plain = std::make_shared<LyricsDocument>();
        plain->plainText = "A plain first paragraph\n\nAn unsynchronized second paragraph";
        component.setDocument (plain);
        expect (! component.isTimerRunning(), "Changing documents cancels the previous browse deadline");
        expectWithinAbsoluteError (component.followResumeTime, 0.0, 0.001);
        seek = -1;
        component.mouseDown (pointer ({ 20, 20 }, juce::ModifierKeys::leftButtonModifier));
        expect (! component.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expectWithinAbsoluteError (seek, -1.0, 0.001);
        expectEquals (static_cast<int> (component.rows.size()), 3);
        component.scrollTo (10);
        expect (! component.isTimerRunning(), "Plain lyrics remain available for manual reading");

        beginTest ("long paragraphs remain visible beyond the renderer's per-draw line limit");
        auto longText = std::make_shared<LyricsDocument>();
        for (int i = 0; i < 100; ++i) longText->plainText += juce::String::fromUTF8 ("风穿过城市和远方的山川，");
        component.setDocument (longText);
        expect (component.rows.front().height > 1500.0f);
        component.scrollTo (1200);
        const auto lowerParagraph = component.createComponentSnapshot (component.getLocalBounds());
        int visibleTextPixels = 0;
        for (int y = 10; y < lowerParagraph.getHeight() - 10; ++y)
            for (int x = 10; x < lowerParagraph.getWidth() - 10; ++x)
                if (lowerParagraph.getPixelAt (x, y).getAlpha() > 0) ++visibleTextPixels;
        expect (visibleTextPixels > 100, "Wrapped content after line 32 must paint visible glyphs");

        beginTest ("mini presents the current line without document scrolling");
        component.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.line");
        component.getProperties().set (JuceSkinAdapter::presentationProperty, "line");
        component.setSize (350, 26);
        component.setDocument (document);
        component.setPlaybackPosition (9);
        expect (component.compact());
        expectEquals (component.rowAt ({ 10, 10 }), 2);
        component.mouseWheelMove (pointer ({ 10, 10 }, {}), wheel);
        expect (component.isFollowing());
        expect (! component.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
        seek = -1;
        expect (component.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expectWithinAbsoluteError (seek, document->lines[2].timeSeconds, 0.001);
        expect (component.createComponentSnapshot (component.getLocalBounds()).isValid());
        beginTest ("a compact lyric opens the document even when lyrics have not been found");
        int opened = 0;
        component.onOpenDocument = [&] { ++opened; return true; };
        component.setDocument ({});
        expect (component.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (opened, 1);
        component.mouseDown (pointer ({ 10, 10 }, juce::ModifierKeys::leftButtonModifier));
        expectEquals (opened, 2);
        component.setLookAndFeel (nullptr);
    }
};

static LyricsComponentTests lyricsComponentTests;

class ListeningViewTabsLayoutTests final : public juce::UnitTest
{
public:
    ListeningViewTabsLayoutTests() : UnitTest ("ListeningViewTabsLayout", "skin") {}

    void runTest() override
    {
        beginTest ("compile the built-in listening layouts");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto defaultPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = defaultPackage && foundation ? SkinCompiler::compile (*defaultPackage, foundation, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;

        struct InputState
        {
            const char* name;
            bool live, system, media;
        };
        const InputState inputs[] {
            { "local", false, false, false },
            { "live input", true, false, false },
            { "system audio", true, true, false },
            { "system media", true, true, true }
        };

        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
            for (const auto small : { true, false })
                for (const auto dark : { false, true })
                    for (const auto& input : inputs)
                    {
                        const auto immersive = entry == SkinLayoutEntry::immersive;
                        beginTest (juce::String (immersive ? "immersive" : "listening")
                            + (small ? " 1040x700 " : " 1240x800 ")
                            + (dark ? "dark " : "light ") + input.name);
                        const juce::Rectangle<float> bounds (0, 0, small ? 1040.0f : 1240.0f,
                                                                  small ? 700.0f : 800.0f);
                        SkinLayoutState state;
                        state.fullscreen = immersive;
                        state.darkAppearance = dark;
                        state.liveInput = input.live;
                        state.systemAudio = input.system;
                        state.systemMediaAvailable = input.media;
                        std::map<juce::String, juce::Rectangle<float>> referenceBounds;
                        juce::Rectangle<float> lyricsActionBounds;

                        for (const auto view : { ListeningView::lyrics, ListeningView::artwork, ListeningView::visualizer })
                        {
                            state.listeningView = view;
                            state.controlsVisible = true;
                            SkinValidationReport geometry;
                            const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry), bounds, 1,
                                geometry, WorkspaceMode::listening, skin.get(), state);
                            expect (layout.has_value(), geometry.toText());
                            if (! layout) continue;

                            std::vector<juce::Rectangle<float>> occupiedBounds;
                            for (const auto* id : { "player.view.deck", "player.view.artwork", "player.view.lyrics",
                                                  "player.view.visualizer", immersive ? "player.restore" : "player.fullscreen",
                                                  "player.mini", "player.appearance" })
                            {
                                const auto* node = layout->component (id);
                                expect (node != nullptr, id);
                                if (! node) continue;
                                expect (node->visible && node->bounds.getWidth() >= 28 && node->bounds.getHeight() >= 28, id);
                                expect (bounds.contains (node->bounds) && node->clipBounds.contains (node->bounds),
                                        juce::String (id) + " remains inside its visible viewport");
                                const auto [reference, inserted] = referenceBounds.emplace (id, node->bounds);
                                if (! inserted)
                                    expect (node->bounds == reference->second,
                                            juce::String (id) + " keeps its bounds when the listening view changes");
                                for (const auto& occupied : occupiedBounds)
                                    expect (! occupied.intersects (node->bounds), juce::String (id) + " has a separate hit target");
                                occupiedBounds.push_back (node->bounds);
                            }

                            if (view == ListeningView::lyrics)
                            {
                                const auto* actions = layout->component ("lyrics.actions");
                                expect (actions != nullptr);
                                if (actions)
                                {
                                    lyricsActionBounds = actions->bounds;
                                    expect (actions->visible && actions->focusOrder > 0);
                                    expect (bounds.contains (actions->bounds) && actions->clipBounds.contains (actions->bounds));
                                    for (const auto& occupied : occupiedBounds)
                                        expect (! occupied.intersects (actions->bounds), "More has a separate hit target");
                                }
                            }
                            else
                            {
                                expect (layout->component ("lyrics.actions") == nullptr,
                                        "Artwork and Visualizer omit the lyrics action from the resolved focus tree");
                                if (view == ListeningView::artwork)
                                {
                                    const auto* artworkActions = layout->component ("artwork.actions");
                                    expect (artworkActions && artworkActions->visible && artworkActions->focusOrder > 0);
                                    if (artworkActions && ! lyricsActionBounds.isEmpty())
                                        expect (artworkActions->bounds == lyricsActionBounds,
                                                "Artwork options use the same reserved action area");
                                }
                                else if (! lyricsActionBounds.isEmpty())
                                    expect (! hasInteractiveTargetAt (layout->root, lyricsActionBounds.getCentre()),
                                            "The unused action area has no hidden hit target");
                            }

                            if (view == ListeningView::visualizer)
                            {
                                const auto* toolbar = layout->component ("visualizer.toolbar");
                                expect (toolbar != nullptr);
                                if (toolbar)
                                {
                                    expect (toolbar->bounds.getWidth() >= 350,
                                            "The visualizer toolbar retains its declared minimum width");
                                    expect (toolbar->clipBounds.contains (toolbar->bounds));
                                    for (const auto& occupied : occupiedBounds)
                                        expect (! occupied.intersects (toolbar->bounds), "The visualizer toolbar fits beside navigation");
                                }
                            }

                            state.controlsVisible = false;
                            SkinValidationReport hiddenReport;
                            const auto hidden = SkinLayoutEngine::resolve (skin->layouts.at (entry), bounds, 1,
                                hiddenReport, WorkspaceMode::listening, skin.get(), state);
                            expect (hidden.has_value(), hiddenReport.toText());
                            if (hidden)
                                for (const auto* id : { "player.view.artwork", "player.view.lyrics", "player.view.visualizer", "lyrics.actions" })
                                    expect (hidden->component (id) == nullptr,
                                            juce::String (id) + " leaves the focus tree when controls are hidden");
                        }
                    }
    }

private:
    static bool hasInteractiveTargetAt (const SkinResolvedNode& node, juce::Point<float> point)
    {
        if (! node.visible || ! node.clipBounds.contains (point)) return false;
        if (node.bounds.contains (point))
        {
            if (node.blocksPointer) return true;
            if (const auto* descriptor = PlayerComponentCatalog::find (node.componentId);
                descriptor != nullptr && descriptor->interactive)
                return true;
        }
        for (const auto& child : node.children)
            if (hasInteractiveTargetAt (child, point)) return true;
        return false;
    }
};

static ListeningViewTabsLayoutTests listeningViewTabsLayoutTests;


class ListeningQueueAndViewActionsLayoutTests final : public juce::UnitTest
{
public:
    ListeningQueueAndViewActionsLayoutTests() : UnitTest ("ListeningQueueAndViewActionsLayout", "skin") {}

    void runTest() override
    {
        beginTest ("compile queue presentations and the complete third-party example");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        expect (foundation != nullptr, report.toText());
        if (! foundation) return;
        std::vector<std::shared_ptr<const CompiledSkin>> skins { foundation };
        std::shared_ptr<const CompiledSkin> defaultSkin;
        {
            const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect (skin != nullptr, report.toText());
            if (skin) skins.push_back (skin);
            defaultSkin = skin;
        }
        const auto source = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("docs/skin-api/examples/CompleteThirdParty");
        std::vector<SkinPackage::EmbeddedFile> files;
        for (const auto& file : source.findChildFiles (juce::File::findFiles, true))
        {
            juce::MemoryBlock data;
            expect (file.loadFileAsData (data));
            files.push_back ({ file.getRelativePathFrom (source).replaceCharacter ('\\', '/'), std::move (data) });
        }
        const auto examplePackage = SkinPackage::fromEmbedded ("queue-layout-example", std::move (files), report);
        const auto example = examplePackage ? SkinCompiler::compile (*examplePackage, foundation, report) : nullptr;
        expect (example != nullptr, report.toText());
        if (example) skins.push_back (example);

        for (const auto& skin : skins)
        {
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& requested)
            {
                return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, requested), nullptr, nullptr, false };
            }, renderer);
            int visibleQueueHeaders = 0;
            for (const auto& [entry, definition] : skin->layouts)
            {
                if (entry == SkinLayoutEntry::mini) continue;
                beginTest (skin->manifest.id + " " + skinLayoutEntryName (entry) + " queue header text and geometry");
                for (const auto workspace : { WorkspaceMode::listening, WorkspaceMode::studio })
                    for (const auto small : { true, false })
                        for (const auto dark : { false, true })
                            for (const auto input : { 0, 1, 2 })
                            {
                                const juce::Rectangle<float> bounds (0, 0, small ? 1040.0f : 1240.0f,
                                                                          small ? 700.0f : 800.0f);
                                SkinLayoutState state;
                                state.queueOpen = true;
                                state.fullscreen = entry == SkinLayoutEntry::immersive;
                                state.darkAppearance = dark;
                                state.liveInput = input > 0;
                                state.systemAudio = input == 2;
                                state.systemMediaAvailable = input == 2;
                                SkinValidationReport geometry;
                                const auto layout = SkinLayoutEngine::resolve (definition, bounds, 1,
                                    geometry, workspace, skin.get(), state);
                                expect (layout.has_value(), geometry.toText());
                                if (! layout) continue;
                                const auto* count = layout->component ("queue.count");
                                if (count == nullptr) continue;
                                ++visibleQueueHeaders;
                                const auto* title = layout->component ("queue.title");
                                expect (title != nullptr);
                                if (! title) continue;
                                expect (bounds.contains (count->bounds) && count->clipBounds.contains (count->bounds));
                                expect (bounds.contains (title->bounds) && title->clipBounds.contains (title->bounds));
                                expect (! title->bounds.intersects (count->bounds));
                                expectTextFits (adapter, *title, "Play Queue");
                                for (const auto* value : { "0 tracks", "1 track", "1389 tracks", "100000 tracks",
                                                         "924 / 1389", "99999 / 100000" })
                                    expectTextFits (adapter, *count, value);
                                if (const auto* action = layout->component ("queue.actions"))
                                {
                                    expect (! count->bounds.intersects (action->bounds));
                                    expect (! title->bounds.intersects (action->bounds));
                                    expect (bounds.contains (action->bounds) && action->clipBounds.contains (action->bounds));
                                }
                                if (const auto* search = layout->component ("library.search");
                                    search != nullptr && search->bounds.intersects (count->bounds.withWidth (bounds.getWidth())))
                                    expect (! count->bounds.intersects (search->bounds));
                            }
            }
            expect (visibleQueueHeaders > 0, skin->manifest.id + " exposes a queue header");
        }

        if (! defaultSkin) return;
        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
            for (const auto small : { true, false })
                for (const auto dark : { false, true })
                {
                    beginTest (skinLayoutEntryName (entry) + (small ? " 1040x700 " : " 1240x800 ")
                        + (dark ? "dark " : "light ") + "deck view and queue actions");
                    const juce::Rectangle<float> bounds (0, 0, small ? 1040.0f : 1240.0f,
                                                              small ? 700.0f : 800.0f);
                    std::map<juce::String, juce::Rectangle<float>> referenceBounds;
                    for (const auto input : { 0, 1, 2 })
                    {
                        SkinLayoutState state;
                        state.fullscreen = entry == SkinLayoutEntry::immersive;
                        state.darkAppearance = dark;
                        state.liveInput = input > 0;
                        state.systemAudio = input == 2;
                        state.systemMediaAvailable = input == 2;
                        SkinValidationReport geometry;
                        const auto layout = SkinLayoutEngine::resolve (defaultSkin->layouts.at (entry), bounds, 1,
                            geometry, WorkspaceMode::listening, defaultSkin.get(), state);
                        expect (layout.has_value(), geometry.toText());
                        if (! layout) continue;
                        const SkinResolvedNode* previous = nullptr;
                        float viewGap = 0;
                        for (const auto* id : { "player.view.artwork", "player.view.lyrics", "player.view.visualizer" })
                        {
                            const auto* node = layout->component (id);
                            expect (node != nullptr, id);
                            if (! node) continue;
                            expect (bounds.contains (node->bounds) && node->clipBounds.contains (node->bounds));
                            if (previous)
                            {
                                expect (previous->bounds.getRight() <= node->bounds.getX(), "View actions follow their visual order");
                                expect (previous->focusOrder < node->focusOrder, "Focus follows Artwork, Lyrics, Visualizer");
                                viewGap = node->bounds.getX() - previous->bounds.getRight();
                            }
                            const auto [reference, inserted] = referenceBounds.emplace (id, node->bounds);
                            if (! inserted)
                                expect (reference->second == node->bounds, juce::String (id) + " keeps its bounds with live input");
                            previous = node;
                        }
                        const auto* queue = layout->component ("queue.open");
                        if (state.liveInput)
                            expect (queue == nullptr, "Live input omits the local queue action");
                        else
                        {
                            expect (queue != nullptr);
                            if (queue && previous)
                            {
                                expect (queue->bounds.getX() - previous->bounds.getRight() > viewGap,
                                        "The queue action has extra separation from view navigation");
                                expect (queue->focusOrder > previous->focusOrder);
                                expect (bounds.contains (queue->bounds) && queue->clipBounds.contains (queue->bounds));
                            }
                        }
                    }
                }
    }

private:
    void expectTextFits (JuceSkinAdapter& adapter, const SkinResolvedNode& node, const juce::String& text)
    {
        juce::Label label;
        label.setSize (juce::roundToInt (node.bounds.getWidth()), juce::roundToInt (node.bounds.getHeight()));
        SkinRenderContext context;
        context.bounds = context.contentBounds = label.getLocalBounds().toFloat();
        context.primaryText = text;
        const auto style = adapter.textStyleFor (label, SkinRenderTarget::label, context, node.style);
        expect (style.has_value(), node.style);
        if (! style) return;
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (style->font, text, 0, 0);
        const auto requiredWidth = glyphs.getBoundingBox (0, -1, true).getWidth();
        expect (requiredWidth <= style->bounds.getWidth(),
                node.componentId + " displays " + text + " in full: " + juce::String (requiredWidth, 2)
                    + " required, " + juce::String (style->bounds.getWidth(), 2) + " available");
    }
};

static ListeningQueueAndViewActionsLayoutTests listeningQueueAndViewActionsLayoutTests;

class GlobalOnlineNavigationTests final : public juce::UnitTest
{
public:
    GlobalOnlineNavigationTests() : UnitTest ("Global online navigation", "skin") {}
    void runTest() override
    {
        beginTest ("Online remains reachable across pages, workspaces, appearances and input sources");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = foundation && package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::studio, SkinLayoutEntry::effects,
                                 SkinLayoutEntry::library, SkinLayoutEntry::collection, SkinLayoutEntry::settings,
                                 SkinLayoutEntry::online })
            for (const auto workspace : { WorkspaceMode::listening, WorkspaceMode::studio })
                for (const bool dark : { false, true })
                    for (const int width : { 1040, 1240 })
                        for (const int input : { 0, 1, 2 })
                        {
                            SkinLayoutState state;
                            state.darkAppearance = dark;
                            state.liveInput = input > 0;
                            state.systemAudio = state.systemMediaAvailable = input == 2;
                            const juce::Rectangle<float> bounds (0, 0, static_cast<float> (width), width == 1040 ? 700.f : 800.f);
                            SkinValidationReport geometry;
                            const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry), bounds, 1,
                                geometry, workspace, skin.get(), state);
                            expect (layout.has_value(), geometry.toText());
                            if (! layout) continue;
                            const auto* online = layout->component ("library.online");
                            const auto* favourite = layout->component ("library.browseFavourites");
                            expect (online && favourite, skinLayoutEntryName (entry));
                            if (! online || ! favourite) continue;
                            expect (bounds.contains (online->bounds) && online->clipBounds.contains (online->bounds));
                            expect (online->bounds.getWidth() >= 28 && online->bounds.getHeight() >= 28);
                            expect (online->bounds.getBottom() <= favourite->bounds.getY());
                            expect (juce::exactlyEqual (online->bounds.getX(), favourite->bounds.getX())
                                    && juce::exactlyEqual (online->bounds.getWidth(), favourite->bounds.getWidth()));
                            expect (online->focusOrder < favourite->focusOrder);
                        }
    }
};
static GlobalOnlineNavigationTests globalOnlineNavigationTests;
