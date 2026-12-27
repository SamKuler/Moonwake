#include "fixtures/TestComponentPeer.h"
#include "fixtures/SkinTestControl.h"
#include "ui/SkinLayoutHost.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/PlaybackMetadataLabel.h"
#include "ui/UiMotionImage.h"

namespace
{
bool transportContains (const SkinResolvedNode& node, const juce::String& id)
{
    return node.componentId == id || std::any_of (node.children.begin(), node.children.end(),
        [&] (const auto& child) { return transportContains (child, id); });
}
std::optional<juce::Rectangle<float>> transportBounds (const SkinResolvedNode& node)
{
    for (const auto& child : node.children)
        if (auto bounds = transportBounds (child)) return bounds;
    if (node.visible && node.type == SkinLayoutNodeType::row && transportContains (node, "transport.playPause")
        && transportContains (node, "transport.seek")) return node.bounds;
    return std::nullopt;
}
double transportImageDistance (const juce::Image& a, const juce::Image& b)
{
    if (a.getBounds() != b.getBounds()) return 1e12;
    double value = 0;
    for (int y = 0; y < a.getHeight(); ++y)
        for (int x = 0; x < a.getWidth(); ++x)
        {
            const auto c = a.getPixelAt (x, y), d = b.getPixelAt (x, y);
            value += std::abs (c.getRed() - d.getRed()) + std::abs (c.getGreen() - d.getGreen())
                + std::abs (c.getBlue() - d.getBlue());
        }
    return value;
}
class FocusedTransportTests final : public juce::UnitTest
{
public:
    FocusedTransportTests() : UnitTest ("Focused transport", "skin") {}
    void runTest() override
    {
        beginTest ("Load the built-in transport layouts");
        const auto directory = juce::File ("/tmp").getChildFile ("moonwake-focused-transport-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { directory.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        const auto initialised = manager.initialise (directory, report);
        expect (initialised, report.toText());
        if (! initialised) return;
        const auto session = manager.activeSession();
        if (! session) return;
        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
        for (const auto dark : { false, true })
        {
            beginTest ("Stable dock, artwork and pause glyph at " + juce::String (static_cast<int> (entry)) + " "
                       + size.toString() + (dark ? " dark" : " light"));
            TestUiRoot root;
            root.setSize (size.x, size.y);
            root.addToDesktop (0); root.setVisible (true);
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
            {
                return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                    &session->animations(), session.get(), false, session.get() };
            }, renderer);
            root.setLookAndFeel (&adapter);
            double progress = 0;
            SkinComponentBindings bindings;
            std::vector<std::unique_ptr<juce::Component>> controls;
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            {
                std::unique_ptr<juce::Component> control = descriptor.id == "nowPlaying.title"
                    ? std::make_unique<PlaybackMetadataLabel>() : makeSkinTestControl (descriptor.kind, progress);
                root.addAndMakeVisible (*control);
                expect (bindings.bind (descriptor.id, *control, report));
                controls.push_back (std::move (control));
            }
            auto& play = *dynamic_cast<juce::TextButton*> (bindings.find ("transport.playPause"));
            const auto action = [&] (const char* name)
            {
                play.setButtonText (name);
                play.getProperties().set (SkinComponentBindings::iconNameProperty, juce::String (name).toLowerCase());
                play.repaint();
            };
            action ("Pause");
            SkinLayoutHost host (manager, bindings);
            SkinLayoutState state;
            state.darkAppearance = dark;
            const auto apply = [&] (ListeningView view)
            {
                state.listeningView = view;
                expect (host.apply (entry, root.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
            };
            const auto boundsFor = [&] (const char* id) { auto* c = bindings.find (id); return root.getLocalArea (c, c->getLocalBounds()); };
            const auto glyph = [&]
            {
                const auto bounds = boundsFor ("transport.playPause").withSizeKeepingCentre (18, 18);
                return root.createComponentSnapshot (bounds, true, UiMotionImage::snapshotScale (root, bounds));
            };
            apply (ListeningView::deck); host.finishAnimations();
            if (entry == SkinLayoutEntry::listening && size.x == 1040)
            {
                beginTest (dark ? "Dark playback mode indicators" : "Light playback mode indicators");
                const auto reduced = session->animations().isReduceMotionEnabled();
                session->animations().setReduceMotionEnabled (true);
                auto& shuffle = *dynamic_cast<juce::ToggleButton*> (bindings.find ("transport.shuffle"));
                auto& repeat = *dynamic_cast<juce::TextButton*> (bindings.find ("transport.repeatCycle"));
                const auto render = [&] (juce::Button& button, bool selected, bool hover)
                {
                    button.setToggleState (selected, juce::dontSendNotification);
                    juce::Image image (juce::Image::ARGB, button.getWidth(), button.getHeight(), true);
                    juce::Graphics g (image);
                    if (&button == &shuffle) adapter.drawToggleButton (g, shuffle, hover, false);
                    else adapter.drawButtonBackground (g, repeat, {}, hover, false);
                    return image;
                };
                for (auto* button : std::initializer_list<juce::Button*> { &shuffle, &repeat })
                {
                    const int x = button->getWidth() / 2, y = button->getHeight() / 2;
                    for (bool hover : { false, true })
                    {
                        const auto off = render (*button, false, hover);
                        const auto on = render (*button, true, hover);
                        expect (off.getPixelAt (x, y + 10).getAlpha() < 64 && on.getPixelAt (x, y + 10).getAlpha() > 192,
                                "Only an active mode has a visible marker below the glyph, including on hover");
                        if (button == &repeat)
                        {
                            repeat.getProperties().set (SkinComponentBindings::iconNameProperty, "repeatOne");
                            const auto single = render (repeat, true, hover);
                            expect (on.getPixelAt (x, y).getAlpha() < 64 && single.getPixelAt (x, y).getAlpha() > 128,
                                    "Repeat one adds a visible numeral inside the arrows");
                            repeat.getProperties().set (SkinComponentBindings::iconNameProperty, "repeat");
                        }
                    }
                    button->setToggleState (false, juce::dontSendNotification);
                }
                session->animations().setReduceMotionEnabled (reduced);
            }
            if (entry == SkinLayoutEntry::listening && size.x == 1040 && ! dark)
            {
                auto& title = *dynamic_cast<PlaybackMetadataLabel*> (bindings.find ("nowPlaying.title"));
                title.setText ("Piano Concerto No. 2 in B-flat major, Op. 83 - Allegro non troppo", juce::dontSendNotification);
                const auto capture = [&] { return title.createComponentSnapshot (title.getLocalBounds()); };
                const auto reduced = session->animations().isReduceMotionEnabled();
                session->animations().setReduceMotionEnabled (false);
                const auto first = capture();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1750);
                expect (transportImageDistance (first, capture()) > 100, "An overflowing title advances across its clipped frame");
                session->animations().setReduceMotionEnabled (true);
                const auto still = capture();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
                expect (transportImageDistance (still, capture()) < 1, "Reduced motion keeps the title stationary");
                session->animations().setReduceMotionEnabled (reduced);
            }
            const auto baselinePlay = boundsFor ("transport.playPause");
            const auto baselineCover = boundsFor ("transport.artwork");
            const auto resolvedDeck = SkinLayoutEngine::resolve (session->compiledSkin()->layouts.at (entry),
                root.getLocalBounds().toFloat(), 1, report, WorkspaceMode::listening, session->compiledSkin().get(), state);
            expect (resolvedDeck.has_value());
            const auto dock = resolvedDeck ? transportBounds (resolvedDeck->root) : std::nullopt;
            expect (dock.has_value());
            for (const auto view : { ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer,
                                     ListeningView::lyrics, ListeningView::artwork, ListeningView::deck })
            {
                apply (view);
                const auto resolved = SkinLayoutEngine::resolve (session->compiledSkin()->layouts.at (entry),
                    root.getLocalBounds().toFloat(), 1, report, WorkspaceMode::listening, session->compiledSkin().get(), state);
                expect (resolved.has_value());
                if (resolved && dock) expect (transportBounds (resolved->root) == dock, "Dock bounds are stable across views");
                expect (boundsFor ("transport.playPause") == baselinePlay, "Play action bounds are stable across views");
                auto* cover = bindings.find ("transport.artwork");
                const auto showsThumbnail = view == ListeningView::deck || view == ListeningView::visualizer;
                expect (cover->isShowing() == showsThumbnail);
                if (showsThumbnail) expect (boundsFor ("transport.artwork") == baselineCover);
                const auto initial = glyph();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (35);
                const auto middle = glyph();
                host.finishAnimations();
                const auto pauseGlyph = glyph();
                action ("Play");
                const auto playGlyph = glyph();
                action ("Pause");
                expect (transportImageDistance (pauseGlyph, playGlyph) > 100, "The fixture distinguishes pause and play geometry");
                expect (transportImageDistance (initial, pauseGlyph) < transportImageDistance (initial, playGlyph),
                        "The first frame preserves the pause glyph");
                expect (transportImageDistance (middle, pauseGlyph) < transportImageDistance (middle, playGlyph),
                        "The mixed frame preserves the pause glyph");
                expectEquals (play.getProperties()[SkinComponentBindings::iconNameProperty].toString(), juce::String ("pause"));
            }
            for (const bool precaptured : { false, true })
            {
                beginTest (juce::String (precaptured ? "Precaptured" : "Direct")
                    + " page fades keep playback actions live through reversal at " + size.toString()
                    + (dark ? " dark" : " light"));
                apply (ListeningView::artwork); host.finishAnimations();
                action ("Pause"); const auto pauseReference = glyph();
                action ("Play"); const auto playReference = glyph();
                if (precaptured) host.animateNextContentChange();
                apply (ListeningView::lyrics);
                action ("Pause");
                const auto changedDuringFade = glyph();
                expect (transportImageDistance (changedDuringFade, pauseReference) < transportImageDistance (changedDuringFade, playReference),
                        "A playback action update is visible immediately during the page fade");
                apply (ListeningView::artwork);
                const auto reversed = glyph();
                expect (transportImageDistance (reversed, pauseReference) < transportImageDistance (reversed, playReference),
                        "Reversing the page fade preserves the current playback action");
                apply (ListeningView::visualizer);
                const auto retargeted = glyph();
                expect (transportImageDistance (retargeted, pauseReference) < transportImageDistance (retargeted, playReference),
                        "A second page change preserves the current playback action");
                expectEquals (play.getProperties()[SkinComponentBindings::iconNameProperty].toString(), juce::String ("pause"));
                host.finishAnimations();
            }
            root.setLookAndFeel (nullptr);
            host.clear();
            root.removeFromDesktop();
        }
    }
};
static FocusedTransportTests focusedTransportTests;
}
