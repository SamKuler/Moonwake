#include "ui/AudioVisualiserComponent.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinManager.h"

namespace
{
class AudioVisualiserComponentTests final : public juce::UnitTest
{
public:
    AudioVisualiserComponentTests() : UnitTest ("AudioVisualiserComponent", "skin") {}
    void runTest() override
    {
        beginTest ("Visualizer route preserves skin selection and resolves both player sizes");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temp.getFile(), report), report.toText());
        const auto session = manager.activeSession();
        if (! session) return;
        const auto skin = session->compiledSkin();
        SkinRenderer renderer;
        session->animations().setReduceMotionEnabled (true);
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget t, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (t, style), &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (24000, juce::AudioChannelSet::stereo());
        juce::Component host;
        host.setLookAndFeel (&adapter);
        AudioVisualiserComponent panel (analyser, adapter);
        host.addAndMakeVisible (panel);
        host.addToDesktop (juce::ComponentPeer::windowIsTemporary);
        host.setVisible (true);
        for (const bool dark : { false, true })
        {
            const juce::Rectangle<int> bounds (0, 0, dark ? 1040 : 1240, dark ? 700 : 800);
            SkinLayoutState state;
            state.listeningView = ListeningView::visualizer;
            state.darkAppearance = dark;
            const auto page = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::listening),
                bounds.toFloat(), 1, report, WorkspaceMode::listening, skin.get(), state);
            expect (page.has_value(), report.toText());
            if (! page) break;
            const auto* node = page->component ("visualizer.view");
            expect (node && bounds.toFloat().contains (node->bounds));
            if (! node) break;
            const auto* transport = page->component ("transport.playPause");
            expect (transport && transport->visible && ! transport->bounds.intersects (node->bounds));
            panel.getProperties().set (JuceSkinAdapter::styleProperty, node->style);
            host.setSize (bounds.getWidth(), bounds.getHeight());
            panel.setBounds (node->bounds.toNearestInt());
            panel.sendLookAndFeelChange();
            panel.refreshVisibility();
            expect (analyser.beginBlock() != 0);
            if (! dark)
            {
                // Exercise the same PCM FIFO/FFT as playback with a deterministic swept harmonic signal.
                juce::AudioBuffer<float> audio (2, 4096);
                double phase = 0;
                for (int block = 0; block < 90; ++block)
                {
                    for (int j = 0; j < audio.getNumSamples(); ++j)
                    {
                        const double t = (block * audio.getNumSamples() + j) / 24000.0;
                        phase += juce::MathConstants<double>::twoPi * (180 + 110 * std::sin (0.87 * t)) / 24000.0;
                        const double level = 0.28 + 0.36 * std::pow (0.5 + 0.5 * std::cos (3.7 * t), 2.0);
                        for (int ch = 0; ch < 2; ++ch)
                            audio.setSample (ch, j, static_cast<float> (level * (std::sin (phase + ch * 0.8)
                                + 0.33 * std::sin (phase * 3.0 + ch) + 0.16 * std::sin (phase * 9.0)
                                + 0.08 * std::sin (phase * 18.0))));
                    }
                    analyser.push (audio, 0, audio.getNumSamples(), analyser.beginBlock());
                    juce::Thread::sleep (2);
                }
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
            const auto snapshot = analyser.snapshot();
            expect (snapshot.history.size() >= 400 && snapshot.droppedFrames == 0);
            const auto capture = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
            if (capture.isNotEmpty())
            {
                auto file = juce::File (capture).getChildFile (dark ? "visualizer-dark-1040.png" : "visualizer-light-1240.png");
                auto stream = file.createOutputStream();
                if (stream) { stream->setPosition (0); stream->truncate(); }
                juce::Image image (juce::Image::RGB, panel.getWidth(), panel.getHeight(), true);
                juce::Graphics graphics (image);
                graphics.fillAll (*skin->tokens.find<juce::Colour> (dark ? "colors.studio.background" : "colors.listening.background"));
                panel.paintEntireComponent (graphics, true);
                expect (stream && juce::PNGImageFormat().writeImageToStream (image, *stream));
            }
            for (int i = 0; i < 4; ++i)
            {
                juce::Button* expand = nullptr;
                for (auto* child : panel.getChildren())
                    if (child->getExplicitFocusOrder() == i + 5) expand = dynamic_cast<juce::Button*> (child);
                expect (expand != nullptr);
                if (! expand) continue;
                const auto before = expand->getBounds();
                expand->onClick();
                expect (expand->getButtonText() == "Restore" && expand->isVisible());
                for (auto* other : panel.getChildren())
                    if (other != expand && other->getExplicitFocusOrder() >= 5) expect (! other->isVisible());
                expect (panel.restoreGrid() && before == expand->getBounds());
            }
        }
        auto* freeze = dynamic_cast<juce::ToggleButton*> (panel.getChildComponent (0));
        expect (freeze != nullptr);
        if (freeze)
        {
            freeze->setToggleState (true, juce::sendNotificationSync);
            const auto before = panel.createComponentSnapshot (panel.getLocalBounds());
            juce::AudioBuffer<float> silence (2, 12000);
            silence.clear();
            analyser.push (silence, 0, silence.getNumSamples(), analyser.beginBlock());
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            const auto after = panel.createComponentSnapshot (panel.getLocalBounds());
            const auto still = analyser.snapshot();
            expect (! still.history.empty() && still.history.back().maximum[0] == 0.0f);
            // The data changed while the complete spectrum and XY plots held their frame.
            const auto area = panel.getLocalBounds().withTrimmedTop (32).withTrimmedLeft (panel.getWidth() * 2 / 3);
            juce::Image::BitmapData earlier (before, juce::Image::BitmapData::readOnly), later (after, juce::Image::BitmapData::readOnly);
            bool same = true;
            for (int y = area.getY(); y < area.getBottom() && same; ++y)
                for (int x = area.getX(); x < area.getRight(); ++x)
                    if (earlier.getPixelColour (x, y) != later.getPixelColour (x, y)) { same = false; break; }
            expect (same);
        }
        panel.setVisible (false);
        panel.refreshVisibility();
        expect (analyser.beginBlock() == 0 && analyser.snapshot().history.empty());
        host.removeFromDesktop();
        host.setLookAndFeel (nullptr);

        expect (manager.activate ({ "builtin.classic", "1.0.0" }, false, report), report.toText());
        auto original = manager.activeSession();
        auto fallback = manager.sessionForListeningView (SkinLayoutEntry::listening, ListeningView::visualizer);
        expect (fallback && fallback->compiledSkin()->manifest.id == "builtin.foundation");
        expect (manager.activeSession() == original && manager.sessionForListeningView (
            SkinLayoutEntry::listening, ListeningView::deck) == original);
    }
};
static AudioVisualiserComponentTests audioVisualiserComponentTests;
}
