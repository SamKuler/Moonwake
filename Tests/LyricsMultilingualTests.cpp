#include "ui/LyricsComponent.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/UiMotionImage.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinSession.h"
#include "fixtures/TestComponentPeer.h"

namespace
{
class LyricsTestRoot final : public juce::Component
{
public:
    juce::Colour background { 0xfff4f4f4 };
    void paint (juce::Graphics& graphics) override { graphics.fillAll (background); }
private:
    juce::ComponentPeer* createNewPeer (const juce::DesktopWindowOptions& options) override { return new TestComponentPeer (*this, options); }
};

double lyricImageDifference (const juce::Image& first, const juce::Image& second)
{
    if (first.getBounds() != second.getBounds()) return 1.0;
    double value = 0;
    for (int y = 0; y < first.getHeight(); ++y)
        for (int x = 0; x < first.getWidth(); ++x)
        {
            const auto a = first.getPixelAt (x, y), b = second.getPixelAt (x, y);
            value += std::abs (a.getRed() - b.getRed()) + std::abs (a.getGreen() - b.getGreen()) + std::abs (a.getBlue() - b.getBlue());
        }
    return value / (first.getWidth() * static_cast<double> (first.getHeight()) * 255.0 * 3.0);
}
}

class LyricsMultilingualTests final : public juce::UnitTest
{
public:
    LyricsMultilingualTests() : UnitTest ("Lyrics multilingual", "lyrics") {}
    void runTest() override
    {
        beginTest ("Multilingual lines retain role order, wrapping and one timed interaction group");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        SkinRenderer renderer;
        SkinSession session (skin, false);
        auto& animation = session.animations();
        animation.setReduceMotionEnabled (true);
        bool legacy = false;
        auto legacyStyle = *skin->resolveStyle (SkinRenderTarget::lyrics, "lyrics.document");
        legacyStyle.slotStyles.erase ("line.romanization");
        legacyStyle.slotStyles.erase ("line.translation");
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& requested)
        {
            const auto name = requested.containsChar ('.') ? requested : skinRenderTargetName (target) + "." + requested;
            return JuceSkinAdapter::RuntimeBinding { legacy && target == SkinRenderTarget::lyrics ? &legacyStyle : skin->resolveStyle (target, name),
                                                   &animation, &session, false, &session };
        }, renderer);
        LyricsTestRoot root;
        root.setSize (700, 650);
        root.addToDesktop (0); // TestComponentPeer has no native handle or window operations.
        root.setVisible (true);
        LyricsComponent component;
        root.addAndMakeVisible (component);
        component.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.document");
        component.setLookAndFeel (&adapter);
        component.setBounds (0, 0, 320, 480);
        auto document = std::make_shared<LyricsDocument>();
        document->lines = {
            { 1, "The blue cup is beside the window.", {}, juce::String::fromUTF8 ("蓝色的杯子放在窗边。") },
            { 4, juce::String::fromUTF8 ("青い箱を机に置く。窓から柔らかな光が入る。"), "Aoi hako o tsukue ni oku. Mado kara yawarakana hikari ga hairu.",
                 juce::String::fromUTF8 ("把蓝色的盒子放在桌上。柔和的光线从窗户照进来。") },
            { 8, juce::String::fromUTF8 ("파란 상자를 탁자 위에 놓아요."), "Paran sangjareul takja wie noayo.", juce::String::fromUTF8 ("把蓝色盒子放在桌上。") },
            { 12, {}, {}, juce::String::fromUTF8 ("一条保留独立时间的译文。") }
        };
        component.setDocument (document);
        component.setPlaybackPosition (4);
        expectEquals (static_cast<int> (component.rows.size()), 4);
        const auto& group = component.rows[1];
        expectEquals (static_cast<int> (group.parts.size()), 3);
        expectEquals (group.parts[0].text, document->lines[1].text);
        expectEquals (group.parts[1].text, document->lines[1].romanization);
        expectEquals (group.parts[2].text, document->lines[1].translation);
        float previousBottom = 0;
        for (size_t i = 0; i < group.parts.size(); ++i)
        {
            const auto& part = group.parts[i];
            expect (part.height > 0 && part.y >= previousBottom);
            previousBottom = part.y + part.height;
            const auto context = component.contextFor (1, { 0, 0, 300, part.height }, static_cast<int> (i));
            expect (context.state.selected);
            expectEquals (std::get<juce::String> (*context.extraLookup ("line.role")), juce::String (LyricsComponent::roleName (part.role)));
            expect (std::get<bool> (*context.extraLookup ("line.synced")));
            expectWithinAbsoluteError (std::get<double> (*context.extraLookup ("line.timeSeconds")), 4.0, 0.0001);
        }
        const auto stableHeight = group.height;
        component.setPlaybackPosition (8);
        expectWithinAbsoluteError (component.rows[1].height, stableHeight, 0.001f);
        component.setPlaybackPosition (-std::numeric_limits<double>::infinity());
        expectEquals (component.activeLine, -1);
        expectEquals (static_cast<int> (component.rows.size()), 4);
        expect (! component.contextFor (1, component.getLocalBounds().toFloat()).state.selected);
        component.setPlaybackPosition (4);
        expectEquals (component.activeLine, 1);
        const auto event = [&] (juce::Point<float> point)
        {
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent { juce::Desktop::getInstance().getMainMouseSource(), point,
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &component, &component, now, point, now, 1, false };
        };
        int seeks = 0;
        component.onSeek = [&] (double seconds) { expectWithinAbsoluteError (seconds, 4.0, 0.0001); ++seeks; return true; };
        for (size_t i = 0; i < component.rows[1].parts.size(); ++i)
        {
            const auto& row = component.rows[1];
            const auto& part = row.parts[i];
            const auto pointer = event ({ component.padding + 10, row.y + part.y + part.height * 0.5f - component.scrollPosition });
            component.mouseMove (pointer);
            expectEquals (component.hoveredLine, 1);
            component.mouseDown (pointer);
            expectEquals (component.activeLine, 1);
        }
        expectEquals (seeks, 3);
        expect (component.rows[3].parts.size() == 1 && component.rows[3].parts.front().role == LyricsComponent::Role::translation);

        beginTest ("Translation and pronunciation switches independently reflow whole groups without blank primary lines");
        component.setAnnotationsVisible (false, true);
        expect (component.rows[1].parts.size() == 2);
        expectWithinAbsoluteError (component.rows[3].height, 0.0f, 0.0001f);
        component.setAnnotationsVisible (true, false);
        expect (component.rows[1].parts.size() == 2 && component.rows[1].parts.back().role == LyricsComponent::Role::translation);
        component.setAnnotationsVisible (false, false);
        expect (component.rows[1].parts.size() == 1 && component.rows[1].height < stableHeight);
        expect (! component.seekToLine (3));
        component.keyboardLine = 2;
        component.keyPressed (juce::KeyPress (juce::KeyPress::downKey));
        expectEquals (component.keyboardLine, 2);
        component.setFollowing (true);
        component.setAnnotationsVisible (true, true);
        expectWithinAbsoluteError (component.rows[1].height, stableHeight, 0.001f);
        expect (component.hasTranslation() && component.hasRomanization());

        beginTest ("Offset cues follow the visible roles and preserve explicit source breaks");
        auto offset = std::make_shared<LyricsDocument>();
        LyricsBundle bundle;
        bundle.lyric = "[00:01.00]First\n[00:02.00]\n[00:04.00]Next";
        bundle.tlyric = "[00:01.10]First translation\n[00:02.00]Interlude\n[00:04.10]Next translation";
        bundle.rlyric = "[00:01.20]First reading\n[00:04.20]Next reading";
        expect (parseLyricsBundle (bundle, *offset).wasOk());
        for (const auto* presentation : { "document", "line" })
        {
            component.getProperties().set (JuceSkinAdapter::presentationProperty, presentation);
            component.setDocument (offset);
            component.setAnnotationsVisible (true, true);
            component.setPlaybackPosition (1.3);
            expectEquals (component.activeLine, 2);
            component.setAnnotationsVisible (true, false);
            expectEquals (component.activeLine, 1);
            component.setAnnotationsVisible (false, true);
            expectEquals (component.activeLine, 2);
            component.setAnnotationsVisible (false, false);
            expectEquals (component.activeLine, 0);
            expect (component.contextFor (0, {}).state.selected);
            component.setPlaybackPosition (2.1);
            expectEquals (component.activeLine, 3);
            expect (component.rowText (component.activeLine).isEmpty());
            component.setPlaybackPosition (4.3);
            expectEquals (component.activeLine, 4);
            component.setAnnotationsVisible (true, false);
            component.onSeek = [&] (double seconds)
            { expectWithinAbsoluteError (seconds, 4.1, 0.0001); return true; };
            expect (component.seekToLine (5));
            expect (! component.seekToLine (6));
        }
        component.getProperties().set (JuceSkinAdapter::presentationProperty, "document");
        component.setAnnotationsVisible (true, true);

        beginTest ("Untimed auxiliary text remains readable after timed groups without exposing a seek target");
        auto mixed = std::make_shared<LyricsDocument> (*document);
        mixed->plainRomanization = "Additional pronunciation without timestamps.";
        mixed->plainTranslation = juce::String::fromUTF8 ("这段译文没有时间轴，完整保留为附加内容。");
        component.setDocument (mixed);
        expectEquals (static_cast<int> (component.rows.size()), 6);
        const auto& untimed = component.rows[4];
        expect (untimed.height > 0);
        component.scrollPosition = untimed.y - 10;
        const auto untimedContext = component.contextFor (4, { 0, 0, 300, untimed.height }, 0);
        expect (! std::get<bool> (*untimedContext.extraLookup ("line.synced")));
        const auto pointer = event ({ component.padding + 10, 10 + untimed.height * 0.5f });
        component.mouseMove (pointer);
        expectEquals (component.hoveredLine, -1);
        component.mouseDown (pointer);
        expectEquals (seeks, 3);
        expect (! component.seekToLine (4));
        mixed = std::make_shared<LyricsDocument> (*mixed);
        mixed->untimedOriginal = "An untimed original bridge remains available.";
        component.setDocument (mixed);
        expectEquals (static_cast<int> (component.rows.size()), 7);
        expectEquals (component.rowText (4), mixed->untimedOriginal);
        expect (! component.seekToLine (4));
        auto plain = std::make_shared<LyricsDocument>();
        plain->plainText = "Original paragraph.";
        plain->plainRomanization = juce::String::fromUTF8 ("あいうえお / 가나다라마바사");
        plain->plainTranslation = juce::String::fromUTF8 ("完整的中文译文。");
        component.setDocument (plain);
        expectEquals (static_cast<int> (component.rows.size()), 3);
        expect (component.rowText (1).contains (plain->plainRomanization));
        expect (component.rowText (2).contains (plain->plainTranslation));
        expect (! component.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));

        beginTest ("Existing skins render every annotation through their original lyric slot");
        legacy = true;
        component.sendLookAndFeelChange();
        component.setDocument (document);
        expectEquals (component.slotFor (LyricsComponent::Role::translation), juce::String ("line.text"));
        expectEquals (component.slotFor (LyricsComponent::Role::romanization), juce::String ("line.text"));
        expect (component.rows[1].parts.size() == 3);
        const auto originalHeight = component.rows[1].parts[0].height;
        expect (originalHeight > 0 && component.rows[1].parts[1].height > 0 && component.rows[1].parts[2].height > 0);
        component.setPlaybackPosition (4);
        expect (component.createComponentSnapshot (component.getLocalBounds()).isValid());
        legacy = false;
        component.sendLookAndFeelChange();

        beginTest ("Annotation changes use an intermediate fade while reduced motion applies the new groups immediately");
        component.setBounds (root.getLocalBounds());
        component.setPlaybackPosition (4);
        animation.setReduceMotionEnabled (false);
        const auto capture = [&] { return root.createComponentSnapshot (root.getLocalBounds(), true, UiMotionImage::snapshotScale (root, root.getLocalBounds())); };
        const auto before = capture();
        component.setAnnotationsVisible (false, false);
        const auto start = capture();
        const auto duration = adapter.pageFadeDurationFor (component, SkinRenderTarget::lyrics);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (juce::jmax (20, duration / 3));
        const auto middle = capture();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (duration + 60);
        const auto end = capture();
        const auto total = lyricImageDifference (before, end);
        expect (total > 0.001);
        expect (lyricImageDifference (before, start) < total * 0.05);
        expect (lyricImageDifference (before, middle) > total * 0.05 && lyricImageDifference (middle, end) > total * 0.05);
        animation.setReduceMotionEnabled (true);
        component.setAnnotationsVisible (true, true);
        const auto reduced = capture();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (duration + 40);
        expect (lyricImageDifference (reduced, capture()) < 0.0001);

        beginTest ("English, Japanese and Korean groups render at narrow and full lyric widths in both appearances");
        const auto destination = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_LYRICS_CAPTURE_DIR", {});
        if (destination.isNotEmpty()) expect (juce::File (destination).createDirectory().wasOk());
        for (const auto dark : { false, true })
            for (const auto width : { 320, 700 })
            {
                root.background = juce::Colour (dark ? 0xff242424 : 0xfff4f4f4);
                root.setSize (width, 650);
                component.setBounds (root.getLocalBounds());
                component.getProperties().set (JuceSkinAdapter::styleProperty, dark ? "lyrics.darkDocument" : "lyrics.document");
                component.sendLookAndFeelChange();
                component.setPlaybackPosition (4);
                component.scrollPosition = component.rows[0].y - 24;
                const auto image = capture();
                expect (image.isValid());
                if (destination.isNotEmpty())
                {
                    juce::File file = juce::File (destination).getChildFile (juce::String (dark ? "dark-" : "light-") + juce::String (width) + ".png");
                    juce::FileOutputStream stream (file);
                    stream.setPosition (0); stream.truncate();
                    expect (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream));
                }
            }
        expect (! session.runtimeReport().hasErrors(), session.runtimeReport().toText());
        component.setLookAndFeel (nullptr);
        root.removeChildComponent (&component);
        root.removeFromDesktop();
    }
};

static LyricsMultilingualTests lyricsMultilingualTests;
