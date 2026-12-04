#include "ui/DesktopLyricsWindow.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include <juce_core/juce_core.h>

class DesktopLyricsPreferencesTests final : public juce::UnitTest
{
public:
    DesktopLyricsPreferencesTests() : UnitTest ("Desktop lyrics preferences", "lyrics") {}
    void runTest() override
    {
        beginTest ("A saved desktop layout survives XML serialization");
        DesktopLyricsPreferences prior;
        prior.open = prior.locked = true;
        prior.pinned = prior.translation = false;
        prior.romanization = true;
        prior.lines = 3;
        prior.opacity = 0.5f;
        prior.appearance = { "Arial", 1.4f, 1.6f, 32.0f, 12.5f };
        prior.bounds = { -960, 70, 550, 120 };
        juce::TemporaryFile temporary (".xml");
        auto xml = prior.toTree().createXml();
        expect (xml != nullptr && xml->writeTo (temporary.getFile()));
        auto parsed = juce::XmlDocument::parse (temporary.getFile());
        expect (parsed != nullptr);
        if (! parsed) return;
        auto stored = juce::ValueTree::fromXml (*parsed);
        const auto next = DesktopLyricsPreferences::fromTree (stored);
        expect (next.open && next.locked && next.romanization && ! next.clickThrough);
        stored.removeProperty ("clickThrough", nullptr);
        expect (DesktopLyricsPreferences::fromTree (stored).clickThrough);
        prior.locked = false;
        prior.clickThrough = true;
        const auto passOnly = DesktopLyricsPreferences::fromTree (prior.toTree());
        expect (! passOnly.locked && passOnly.clickThrough);
        expect (! next.pinned && ! next.translation);
        expectEquals (next.lines, 3);
        expectWithinAbsoluteError (next.opacity, prior.opacity, 0.001f);
        expectWithinAbsoluteError (next.appearance.textScale, prior.appearance.textScale, 0.001f);
        expectEquals (next.appearance.fontFamily, prior.appearance.fontFamily);
        expect (next.appearance == prior.appearance);
        expect (next.bounds == prior.bounds);

        beginTest ("Attached displays retain placement and removed or smaller displays recover fully");
        expect (next.restoredBounds ({ -1200, 0, 1200, 900 }) == prior.bounds);
        expect (next.restoredBounds ({ 0, 24, 900, 700 }) == juce::Rectangle<int> (0, 70, 550, 120));
        expect (next.restoredBounds ({ 0, 0, 400, 90 }) == juce::Rectangle<int> (0, 0, 400, 90));

        beginTest ("Older application state defaults to a hidden unlocked window");
        const auto defaults = DesktopLyricsPreferences::fromTree ({});
        expect (! defaults.open && ! defaults.locked && defaults.pinned);
        expectEquals (defaults.lines, 2);
        expect (! defaults.appearance.textSizePoints && ! defaults.appearance.lineGapPoints);
        auto legacy = prior.toTree();
        legacy.removeProperty ("textSizePoints", nullptr);
        legacy.removeProperty ("lineGapPoints", nullptr);
        legacy.removeProperty ("lineSpacing", nullptr);
        const auto legacyPreferences = DesktopLyricsPreferences::fromTree (legacy);
        expectWithinAbsoluteError (legacyPreferences.appearance.textScale, 1.4f, 0.001f);
        expectWithinAbsoluteError (legacyPreferences.appearance.lineSpacingScale, 1.0f, 0.001f);
        expect (! legacyPreferences.appearance.textSizePoints && ! legacyPreferences.appearance.lineGapPoints);


    }
};

static DesktopLyricsPreferencesTests desktopLyricsPreferencesTests;

class DesktopLyricsTests final : public juce::UnitTest
{
public:
    DesktopLyricsTests() : UnitTest ("DesktopLyrics", "lyrics") {}

    void runTest() override
    {
        beginTest ("Desktop lyrics follow the shared track clock across seeks and track switches");
        SkinValidationReport report;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto skin = package ? SkinCompiler::compile (*package, {}, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        beginTest ("Default desktop lyrics follow the original and annotation fonts of the lyric document");
        {
            const auto defaultPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
            const auto defaultSkin = defaultPackage ? SkinCompiler::compile (*defaultPackage, skin, report) : nullptr;
            expect (defaultSkin != nullptr, report.toText());
            if (defaultSkin)
            {
                SkinRenderer fontRenderer;
                JuceSkinAdapter fontAdapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
                {
                    return JuceSkinAdapter::RuntimeBinding { defaultSkin->resolveStyle (target, style), nullptr, nullptr, false };
                }, fontRenderer);
                DesktopLyricsWindow desktopWindow (fontAdapter);
                desktopWindow.refreshSkin();
                LyricsComponent documentView;
                documentView.setLookAndFeel (&fontAdapter);
                documentView.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.document");
                SkinRenderContext context;
                context.bounds = context.contentBounds = { 0, 0, 400, 120 };
                context.primaryText = "Moonlight by the window";
                for (const auto* slot : { "line.text", "line.translation", "line.romanization" })
                {
                    const auto desktopText = fontAdapter.slotTextStyleFor (*desktopWindow.getContentComponent(), SkinRenderTarget::lyrics, slot, context);
                    const auto documentText = fontAdapter.slotTextStyleFor (documentView, SkinRenderTarget::lyrics, slot, context);
                    expect (desktopText && documentText, slot);
                    if (desktopText && documentText)
                        expect (desktopText->font.withHeight (24) == documentText->font.withHeight (24),
                                juce::String (slot) + ": desktop and document use the same skin font face and weight");
                }
                documentView.setLookAndFeel (nullptr);
            }
        }
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), nullptr, nullptr, false };
        }, renderer);
        DesktopLyricsWindow window (adapter);
        window.setBounds (0, 0, 600, 160);
        window.refreshSkin();
        auto* lyrics = window.getContentComponent();
        auto handler = static_cast<LyricsComponent*> (lyrics)->createAccessibilityHandler();
        auto value = [&] { return handler->getValueInterface()->getCurrentValueAsString(); };
        auto doc = std::make_shared<LyricsDocument>();
        doc->lines = { { 1.0, "First" }, { 6.0, "Second" } };
        window.project (doc, "track-a", 7.0, 12.0, {}, {});
        expectEquals (value(), juce::String ("Second"));
        window.project (doc, "track-a", 2.0, 12.0, {}, {});
        expectEquals (value(), juce::String ("First"));
        window.project (doc, "track-b", 0.0, 12.0, {}, {});
        expectEquals (value(), juce::String ("Lyrics have not started"));
        window.project (doc, "track-b", 12.0, 12.0, {}, {});
        expect (value().isEmpty());
        beginTest ("Long captions pan with track time and retain their pixels while paused");
        window.setContentComponentSize (240, 64);
        auto snapshot = [&] { return lyrics->createComponentSnapshot (lyrics->getLocalBounds()); };
        const auto samePixels = [] (const juce::Image& a, const juce::Image& b)
        {
            if (a.getBounds() != b.getBounds()) return false;
            for (int y = 0; y < a.getHeight(); ++y)
                for (int x = 0; x < a.getWidth(); ++x)
                    if (a.getPixelAt (x, y) != b.getPixelAt (x, y)) return false;
            return true;
        };
        auto longLine = std::make_shared<LyricsDocument>();
        longLine->lines = { { 0.0, "Through the open window the morning light reaches the distant shore" } };
        window.project (longLine, "shore", 0.0, 10.0, {}, {});
        const auto startFrame = snapshot();
        window.project (longLine, "shore", 7.0, 10.0, {}, {});
        const auto pausedFrame = snapshot();
        expect (! samePixels (startFrame, pausedFrame));
        window.project (longLine, "shore", 7.0, 10.0, {}, {});
        expect (samePixels (pausedFrame, snapshot()));

        beginTest ("Zero-duration word timing preserves track-duration panning");
        auto untimedTail = std::make_shared<LyricsDocument> (*longLine);
        untimedTail->lines.front().words.push_back ({ { 0, 7 }, 0.0, 0.0 });
        auto timedTail = std::make_shared<LyricsDocument> (*untimedTail);
        timedTail->lines.front().words.back() = { { 0, 7 }, 9.0, 10.0 };
        untimedTail = std::make_shared<LyricsDocument> (*timedTail);
        untimedTail->lines.front().words.back().endSeconds = 9.0;
        window.project (timedTail, "shore", 7.0, 10.0, {}, {});
        const auto expectedPan = snapshot();
        window.project (untimedTail, "shore", 7.0, 10.0, {}, {});
        expect (samePixels (expectedPan, snapshot()));

        beginTest ("A translation-only cue keeps its place ahead of upcoming original lyrics");
        auto translation = std::make_shared<LyricsDocument>();
        translation->lines = { { 0.0, {}, {}, "Current translation" } };
        window.project (translation, "translated", 1.0, 10.0, {}, {});
        const auto translationFrame = snapshot();
        auto withNext = std::make_shared<LyricsDocument> (*translation);
        withNext->lines.push_back ({ 5.0, "Upcoming original" });
        window.project (withNext, "translated", 1.0, 10.0, {}, {});
        expect (samePixels (translationFrame, snapshot()));

        beginTest ("Current translation takes priority over the next original in a short window");
        window.setContentComponentSize (320, 88);
        auto bilingual = std::make_shared<LyricsDocument>();
        bilingual->lines = { { 0.0, "Morning", {}, "Le matin" }, { 5.0, "By the sea" } };
        window.project (bilingual, "morning", 1.0, 10.0, {}, {});
        auto* overlay = static_cast<LyricsComponent*> (lyrics);
        overlay->setDisplayedCueCount (1);
        const auto currentWithTranslation = snapshot();
        overlay->setDisplayedCueCount (2);
        expect (samePixels (currentWithTranslation, snapshot()));
        overlay->setAnnotationsVisible (false, false);
        expect (! samePixels (currentWithTranslation, snapshot()));
        overlay->setAnnotationsVisible (true, false);
        window.setContentComponentSize (240, 64);

        beginTest ("A short caption retains its ink height when the overlay grows");
        const auto inkHeight = [] (const juce::Image& image)
        {
            int first = image.getHeight(), last = -1;
            for (int y = 0; y < image.getHeight(); ++y)
                for (int x = 0; x < image.getWidth(); ++x)
                    if (image.getPixelAt (x, y).getAlpha() > 64)
                    {
                        first = std::min (first, y);
                        last = y;
                        break;
                    }
            return std::max (0, last - first + 1);
        };
        auto shortLine = std::make_shared<LyricsDocument>();
        shortLine->lines = { { 0.0, "Morning" } };
        window.project (shortLine, "morning", 2.0, 10.0, {}, {});
        const auto compactInk = inkHeight (snapshot());
        window.setContentComponentSize (240, 128);
        expect (compactInk > 0);
        expectEquals (inkHeight (snapshot()), compactInk);
        beginTest ("Native positioning and click-through remain independently reversible");
        int changes = 0;
        window.onPreferencesChanged = [&] { ++changes; };
        window.setOpen (true);
        const auto placement = window.getBounds();
        const auto ignoresClicks = [&]
        {
            return window.getPeer() && (window.getPeer()->getStyleFlags() & juce::ComponentPeer::windowIgnoresMouseClicks) != 0;
        };
        expect (window.isShowing() && ! ignoresClicks());
        window.setLocked (true);
        expect (window.isShowing() && ! ignoresClicks() && ! window.isResizable());
        window.setClickThrough (true);
        expect (ignoresClicks() && window.preferences().locked);
        window.setClickThrough (false);
        expect (! ignoresClicks() && ! window.isResizable());
        window.setLocked (false);
        window.setClickThrough (true);
        expect (ignoresClicks() && ! window.preferences().locked);
        window.setLocked (false);
        expect (! ignoresClicks() && window.isResizable() && window.getBounds() == placement);
        window.setOpen (false);
        expect (! window.isShowing() && ! window.preferences().open && changes >= 4);
        beginTest ("Clearing the shared document publishes lookup status");
        window.project ({}, "track-c", 0.0, 0.0, "Searching", "Online");
        expectEquals (value(), juce::String ("Searching. Online"));
        const auto destination = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_DESKTOP_LYRICS_CAPTURES", {});
        if (destination.isNotEmpty()) capture (window, juce::File (destination));
    }

private:
    void capture (DesktopLyricsWindow& window, const juce::File& directory)
    {
        beginTest ("Export timed desktop captions over light and dark wallpapers");
        const auto result = directory.createDirectory();
        expect (result.wasOk(), result.getErrorMessage());
        if (result.failed()) return;
        auto prefs = window.preferences();
        prefs.open = prefs.translation = prefs.romanization = true;
        window.restore (prefs);
        window.refreshSkin();
        expect (window.getPeer() && window.isShowing());
        auto doc = std::make_shared<LyricsDocument>();
        doc->lines = { { 1, juce::String::fromUTF8 ("月光落在海面"), "Yue guang luo zai hai mian", "Moonlight falls on the sea",
                         false, { { { 0, 2 }, 1, 2 }, { { 2, 4 }, 2, 3 }, { { 4, 6 }, 3, 4 } } },
                       { 5, juce::String::fromUTF8 ("潮声渐远"), "Chao sheng jian yuan", "The tide grows quiet" } };
        for (const auto size : { juce::Point<int> { 640, 176 }, juce::Point<int> { 1040, 200 } })
        {
            window.setContentComponentSize (size.x, size.y);
            const auto save = [&] (juce::String state)
            {
                auto* content = window.getContentComponent();
                auto layer = content->createComponentSnapshot (content->getLocalBounds());
                expectEquals (layer.getWidth(), size.x);
                expectEquals (layer.getHeight(), size.y);
                for (const bool dark : { false, true })
                {
                    juce::Image image (juce::Image::RGB, size.x, size.y, true);
                    juce::Graphics g (image);
                    g.fillAll (dark ? juce::Colours::black : juce::Colours::white);
                    g.setOpacity (window.getAlpha());
                    g.drawImageAt (layer, 0, 0);
                    const auto name = juce::String (dark ? "dark-" : "light-") + state + "-"
                        + juce::String (size.x) + "x" + juce::String (size.y) + ".png";
                    juce::FileOutputStream file (directory.getChildFile (name));
                    file.setPosition (0);
                    file.truncate();
                    expect (file.openedOk() && juce::PNGImageFormat().writeImageToStream (image, file));
                }
            };
            window.project (doc, "sea", 1.4, 8.0, {}, {});
            save ("two-cues");
            window.project (doc, "sea", 3.5, 8.0, {}, {});
            window.project (doc, "sea", 3.5, 8.0, {}, {});
            save ("paused");
            window.project ({}, "other", 0, 0, "Lyrics unavailable", {});
            save ("empty");
        }
    }

};

static DesktopLyricsTests desktopLyricsTests;
