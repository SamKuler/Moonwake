#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinManager.h"
#include "ui/DesktopLyricsWindow.h"
#include "ui/HelpPanel.h"
#include "ui/settings/LyricsAppearancePanel.h"

class SkinReadingStyleTests final : public juce::UnitTest
{
public:
    SkinReadingStyleTests() : UnitTest ("SkinReadingStyle", "skin") {}

    void runTest() override
    {
        beginTest ("A layout-selected reading style and a separate desktop style compile together");
        SkinValidationReport report;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        expect (package.has_value(), report.toText());
        if (! package) return;
        const auto legacySettings = juce::File (MOONWAKE_SOURCE_DIR)
            .getChildFile ("Tests/fixtures/skins/third-party-complete/layouts/settings.json");
        const std::map<juce::String, juce::String> files {
            { "manifest.json", R"({
                "skinApi":1, "id":"test.reading", "name":"Reading", "version":"1.0.0", "author":{"name":"Tests"},
                "minAppVersion":"0.14.0", "extends":"builtin.foundation", "capabilities":["tokens","renderers","layouts"],
                "entrypoints":{"tokens":"tokens.json","components":"components/index.json",
                    "layouts":{"listening":"listening.json","settings":"settings.json"}}
            })" },
            { "tokens.json", R"({
                "metrics":{"lyrics.annotationGapRatio":0.75,"lyrics.wordLift":6,"lyrics.wordPendingOpacity":0.2,
                    "lyrics.line.wordLift":3,"lyrics.desktop.margin":9,"lyrics.desktop.wordPendingOpacity":0.4,
                    "help.windowWidth":930,"help.sidebarWidth":260,"help.padding":16,"help.actionWidth":272,
                    "help.bodySize":24,"help.paragraphGap":16,"help.rowHeight":48},
                "colors":{"help.sidebar":"#FF00FF","help.background":"#00FF00","help.studio.background":"#0000FF"}
            })" },
            { "components/index.json", R"({
                "lyrics":{
                    "reading":{"renderer":"reading.json","slots":{
                        "line.text":"label.reading","line.translation":"label.lyricsAnnotation",
                        "empty.title":"label.lyricsEmptyTitle","empty.detail":"label.lyricsEmptyDetail"}},
                    "desktop":{"renderer":"caption.json","slots":{
                        "line.text":"label.desktopOriginal","empty.title":"label.desktopDetail","empty.detail":"label.desktopDetail",
                        "desktop.content":"lyrics.overlay","desktop.surface":"surface.plate"}},
                    "overlay":{"renderer":"caption.json","slots":{
                        "line.text":"label.lyricsDocumentLine","empty.title":"label.desktopDetail","empty.detail":"label.desktopDetail"}}
                },
                "label":{"reading":"line.json"},"surface":{"plate":"plate.json"}
            })" },
            { "reading.json", R"({"apiVersion":1,"target":"lyrics","layers":[],
                "controlStyle":{"lineGap":{"$expr":"12 * scaleFactor"},"padding":8,
                    "followAnchor":0.3,"followDurationMs":0,"inactiveBlurRadius":2}})" },
            { "line.json", R"({"apiVersion":1,"target":"label",
                "layers":[{"id":"label","type":"text","frame":{"anchor":"contentBounds"},
                    "text":{"$context":"text.primary"},"font":{"$ref":"fonts.body"},"fontSize":18,
                    "color":"#333333","align":"left","maxLines":32,"overflow":"clip"}],
                "variants":{"selected":{"label.fontSize":{"$expr":"24 * scaleFactor + line.index * 2 + line.timeSeconds"}},
                            "focused":{"label.color":"#0000FF"}}})" },
            { "caption.json", R"({"apiVersion":1,"target":"lyrics","layers":[],
                "controlStyle":{"lineGap":5,"padding":4,"followAnchor":0.5,"followDurationMs":0}})" },
            { "plate.json", R"({"apiVersion":1,"target":"surface",
                "layers":[{"id":"plate","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF00FF"},
                          {"id":"active","type":"rect","frame":{"anchor":"bounds"},"fill":"#00FFFF",
                           "visible":{"$context":"lyrics.hasText"}}]})" },
            { "listening.json", package->readText ("layouts/listening.json", report).replace ("lyrics.document", "lyrics.reading") },
            { "settings.json", legacySettings.loadFileAsString().replace ("surface.card", "surface.default")
                .replace ("textButton.neutral", "textButton.default").replace ("textButton.primary", "textButton.default") }
        };
        juce::TemporaryFile temp;
        const auto source = temp.getFile().getChildFile ("reading");
        expect (source.getChildFile ("components").createDirectory().wasOk());
        for (const auto& [path, text] : files)
            expect (source.getChildFile (path).replaceWithText (text), path);
        SkinManager manager;
        const auto ready = manager.initialise (temp.getFile().getChildFile ("installed"), report)
            && manager.restoreDeveloperDirectory (source, report) && manager.reloadDeveloperSkin (report);
        expect (ready, report.toText());
        if (! ready) return;
        const auto customSession = manager.activeSession();
        auto session = customSession;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, name),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);

        beginTest ("Mixed-script annotations use the effective line gap and word emphasis follows the playback clock");
        LyricsComponent view;
        view.setLookAndFeel (&adapter);
        view.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.reading");
        view.getProperties().set (JuceSkinAdapter::scaleFactorProperty, 1.0f);
        view.setSize (440, 320);
        auto document = std::make_shared<LyricsDocument>();
        document->lines.push_back ({ 0.0, juce::String::fromUTF8 ("Audio 音频"), {}, "Audio samples", false, { { { 0, 5 }, 0, 2 } } });
        view.setDocument (document, {}, 1.0);
        expect (view.rows.size() == 1 && view.rows.front().parts.size() == 2);
        if (view.rows.size() != 1 || view.rows.front().parts.size() != 2) return;
        const auto gap = [&] { return view.rows[0].parts[1].y - view.rows[0].parts[0].height; };
        expectWithinAbsoluteError (gap(), 9.0f, 0.01f);
        const auto emphasis = [&]
        {
            auto context = view.contextFor (0, view.getLocalBounds().toFloat(), 0);
            view.applyWordAnimation (context, 0);
            return context.primaryGlyphStyle ? context.primaryGlyphStyle (1) : SkinRenderContext::GlyphStyle {};
        };
        session->animations().setReduceMotionEnabled (false);
        expectWithinAbsoluteError (emphasis().rise, 6.0f, 0.01f);
        expectWithinAbsoluteError (emphasis().pendingOpacity, 0.2f, 0.01f);
        view.getProperties().set (JuceSkinAdapter::presentationProperty, "line");
        view.resized();
        expectWithinAbsoluteError (emphasis().rise, 3.0f, 0.01f);
        session->animations().setReduceMotionEnabled (true);
        expectWithinAbsoluteError (emphasis().rise, 0.0f, 0.01f);
        expectWithinAbsoluteError (emphasis().progress, 0.5f, 0.01f);
        view.getProperties().remove (JuceSkinAdapter::presentationProperty);
        view.setAppearance ({ {}, 1, 1, 48.0f, 20.0f, LyricsAppearance::Blur::off });
        expectWithinAbsoluteError (gap(), 15.0f, 0.01f);
        expectWithinAbsoluteError (view.inactiveBlurRadius, 0.0f, 0.01f);
        auto plain = std::make_shared<LyricsDocument>();
        plain->plainText = juce::String::repeatedString (juce::String::fromUTF8 ("Audio 音频 "), 150);
        view.setDocument (plain);
        expect (view.maximumScroll() > 0 && view.rows.front().parts.front().requiresBatches);
        expect (! view.seekToLine (0));

        beginTest ("A Foundation Settings fallback measures the playback skin, layout scale and cue without changing diagnostics");
        SkinLayoutState state;
        state.settingsSection = SettingsSection::lyrics;
        const juce::Rectangle<float> bounds { 0, 0, 1040, 700 };
        const auto settings = manager.resolvePage (SkinLayoutEntry::settings, bounds, WorkspaceMode::listening, state, true);
        manager.pageApplied (settings);
        session = settings.session;
        expect (session != customSession && settings.source.appliedSkinId == "builtin.foundation");
        const auto fallbacks = manager.pageFallbacks();
        auto timed = std::make_shared<LyricsDocument>();
        timed->lines = { { 0.0, "First cue" }, { 3.0, "Second cue" } };
        view.setDocument (timed, "track", 0.0, 10.0);
        view.suspendPlaybackUpdates();
        view.setSize (0, 0);
        view.getProperties().remove (JuceSkinAdapter::styleProperty);
        view.getProperties().set (JuceSkinAdapter::scaleFactorProperty, 2.0f);
        const auto playerAppearance = view.getAppearance();
        double playbackTime = 0.5;
        juce::Component host;
        host.setLookAndFeel (&adapter);
        LyricsAppearancePanel editor (adapter);
        editor.addTo (host);
        auto* preview = dynamic_cast<LyricsComponent*> (host.findChildWithID ("settings.appearance.lyrics.preview"));
        if (! preview) { expect (false); return; }
        preview->setSize (360, 280);
        editor.playbackDefaults = [&]
        {
            return LyricsAppearancePanel::playerDefaults (view, manager, bounds, WorkspaceMode::listening,
                                                           state, true, playbackTime);
        };
        const auto checkMetrics = [&] (const LyricsComponent& target, float size, float lineGap)
        {
            const auto values = target.getAppearanceMetrics();
            expect (values.has_value());
            if (! values) return;
            expectWithinAbsoluteError (values->textSizePoints, size, 0.01f);
            expectWithinAbsoluteError (values->lineGapPoints, lineGap, 0.01f);
        };
        editor.refresh();
        checkMetrics (*preview, 24, 12);
        playbackTime = 4.0;
        editor.refresh();
        checkMetrics (*preview, 29, 12);
        expect (view.activeLine == 0 && view.playbackSuspended && view.getAppearance() == playerAppearance);
        expectWithinAbsoluteError (JuceSkinAdapter::renderingScaleFactorFor (view), 2.0f, 0.01f);
        editor.setAppearance ({ {}, 1, 1, 42.0f, {} });
        checkMetrics (*preview, 42, 12);
        state.fullscreen = true;
        editor.setAppearance ({ {}, 1, 1, {}, 6.0f });
        checkMetrics (*preview, 40, 6);
        editor.setAppearance ({});
        checkMetrics (*preview, 40, 28);
        expect (manager.currentPageSource() == settings.source && manager.pageFallbacks() == fallbacks);
        expect (manager.activeSession() == customSession && ! manager.lastFailedSession());

        beginTest ("Desktop style changes preserve placement, user opacity and the window's independent content binding");
        session = customSession;
        DesktopLyricsWindow desktop (adapter);
        desktop.setBounds (10, 20, 600, 160);
        const auto placement = desktop.getBounds();
        const auto opacity = desktop.getAlpha();
        desktop.refreshSkin();
        desktop.refreshSkin();
        auto& content = *static_cast<LyricsComponent*> (desktop.getContentComponent());
        checkMetrics (content, 34, 5);
        expectEquals (content.getX(), desktop.getBorderThickness().getLeft() + 9);
        expect (desktop.createComponentSnapshot (desktop.getLocalBounds()).getPixelAt (4, 4) == juce::Colours::magenta);
        content.setAppearance ({ {}, 1, 1, 50.0f, 8.0f });
        checkMetrics (content, 50, 8);
        const auto desktopDefaults = desktop.appearanceDefaults();
        expect (desktopDefaults && juce::approximatelyEqual (desktopDefaults->textSizePoints, 34.0f)
                                && juce::approximatelyEqual (desktopDefaults->lineGapPoints, 5.0f));
        session = settings.session;
        desktop.refreshSkin();
        checkMetrics (content, 50, 8);
        content.setAppearance ({});
        checkMetrics (content, 26, 2);
        expectEquals (content.getX(), desktop.getBorderThickness().getLeft());
        expect (desktop.getBounds() == placement && juce::approximatelyEqual (desktop.getAlpha(), opacity));

        beginTest ("Desktop lyric changes repaint the entire plate including its margins");
        struct DirtyRegion final : juce::CachedComponentImage
        {
            bool dirty = false, full = false;
            void paint (juce::Graphics&) override {}
            bool invalidate (const juce::Rectangle<int>&) override { return dirty = true; }
            bool invalidateAll() override { return full = dirty = true; }
            void releaseResources() override {}
        };
        session = customSession;
        desktop.refreshSkin();
        host.addAndMakeVisible (desktop);
        auto* plate = new DirtyRegion;
        desktop.setCachedComponentImage (plate);
        plate->full = false;
        desktop.project (timed, "track", 0.0, 10.0, {}, {});
        expect (plate->full);
        plate->full = false;
        desktop.project (timed, "track", 4.0, 10.0, {}, {});
        expect (! plate->full);
        desktop.setCachedComponentImage (nullptr);
        expect (desktop.createComponentSnapshot (desktop.getLocalBounds()).getPixelAt (4, 4) == juce::Colours::cyan);
        plate = new DirtyRegion;
        desktop.setCachedComponentImage (plate);
        plate->full = false;
        desktop.project ({}, "other", 0.0, 10.0, "Loading", {});
        expect (plate->full);
        plate->full = false;
        desktop.project ({}, "other", 0.0, 10.0, "Unavailable", {});
        expect (plate->full);
        desktop.setCachedComponentImage (nullptr);
        expect (desktop.createComponentSnapshot (desktop.getLocalBounds()).getPixelAt (4, 4) == juce::Colours::magenta);

        beginTest ("Reduce Motion stops desktop panning and its clock repaints while timed words keep filling");
        const auto samePixels = [] (const juce::Image& before, const juce::Image& after)
        {
            if (before.getBounds() != after.getBounds()) return false;
            const juce::Image::BitmapData a (before, juce::Image::BitmapData::readOnly);
            const juce::Image::BitmapData b (after, juce::Image::BitmapData::readOnly);
            for (int y = 0; y < a.height; ++y)
                for (int x = 0; x < a.width; ++x)
                    if (a.getPixelColour (x, y) != b.getPixelColour (x, y)) return false;
            return true;
        };
        const auto checkCaption = [&] (int length, bool reduced, bool timedWords)
        {
            session->animations().setReduceMotionEnabled (reduced);
            auto caption = std::make_shared<LyricsDocument>();
            caption->lines.push_back ({ 0.0, juce::String::repeatedString ("Sample ", length) });
            if (timedWords) caption->lines.front().words.push_back ({ { 0, 6 }, 0.0, 8.0 });
            desktop.project (caption, "track", 0.0, 10.0, {}, {});
            const auto first = content.createComponentSnapshot (content.getLocalBounds());
            expect (first.isValid());
            auto* dirty = new DirtyRegion;
            content.setCachedComponentImage (dirty);
            dirty->dirty = false;
            desktop.project (caption, "track", 4.0, 10.0, {}, {});
            const bool changes = timedWords || (length > 1 && ! reduced);
            expect (dirty->dirty == changes);
            dirty->dirty = false;
            desktop.project (caption, "track", 4.0, 10.0, {}, {});
            expect (! dirty->dirty);
            content.setCachedComponentImage (nullptr);
            expect (samePixels (first, content.createComponentSnapshot (content.getLocalBounds())) == ! changes);
        };
        checkCaption (1, false, false);
        checkCaption (40, false, false);
        checkCaption (40, true, false);
        checkCaption (40, true, true);

        beginTest ("Reader navigation, actions, scrolling and empty results remain separate at minimum size");
        HelpPanel help (adapter, HelpPanel::Section::guide, [] (auto) {});
        help.setLookAndFeel (&adapter);
        help.setSize (720, 460);
        help.applySkin (session, false);
        help.open (HelpTopics::Id::gettingStarted, false);
        auto* topics = dynamic_cast<juce::Viewport*> (help.findChildWithID ("help.topics"));
        auto* reading = dynamic_cast<juce::Viewport*> (help.findChildWithID ("help.article"));
        auto* search = dynamic_cast<juce::TextEditor*> (help.findChildWithID ("help.search"));
        auto* primary = help.findChildWithID ("help.primary");
        auto* secondary = help.findChildWithID ("help.secondary");
        if (! topics || ! reading || ! search || ! primary || ! secondary) { expect (false); return; }
        expectEquals (help.preferredSize().x, 930);
        expectEquals (topics->getWidth(), 260 - 2 * 16);
        expect (! topics->getBounds().intersects (reading->getBounds()));
        expect (primary->isVisible() && secondary->isVisible() && ! primary->getBounds().intersects (secondary->getBounds()));
        expect (help.getLocalBounds().contains (secondary->getBounds()) && ! reading->getBounds().intersects (primary->getBounds()));
        const auto image = help.createComponentSnapshot (help.getLocalBounds());
        expect (image.getPixelAt (2, 2) == juce::Colours::magenta && image.getPixelAt (718, 2) == juce::Colours::lime);
        help.applySkin (session, true);
        expect (help.createComponentSnapshot (help.getLocalBounds()).getPixelAt (718, 2) == juce::Colours::blue);
        search->setText ("No matching topic 029472", false);
        search->onTextChange();
        expect (! reading->isVisible() && ! primary->isVisible() && ! secondary->isVisible());
        HelpPanel privacy (adapter, HelpPanel::Section::privacy, [] (auto) {});
        privacy.setSize (720, 460);
        privacy.applySkin (session, false);
        privacy.open ({}, false);
        auto* text = dynamic_cast<juce::Viewport*> (privacy.findChildWithID ("help.article"));
        if (! text) { expect (false); return; }
        text->setViewPosition (0, text->getViewedComponent()->getHeight());
        expect (text->getViewPositionY() > 0);
        expectEquals (text->getViewArea().getBottom(), text->getViewedComponent()->getHeight());
        help.setLookAndFeel (nullptr);
        host.setLookAndFeel (nullptr);
        view.setLookAndFeel (nullptr);
    }
};

static SkinReadingStyleTests skinReadingStyleTests;
