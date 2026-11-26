#include "ui/AudioVisualiserWindow.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinManager.h"
#include "ui/SkinLayoutHost.h"
#include "fixtures/SkinTestControl.h"
#include "fixtures/NativeTestWindow.h"

#if JUCE_MAC
bool checkVisualiserWindowChrome (juce::DocumentWindow&, const juce::File& capture);
#endif

namespace
{
template <class T>
T* controlAt (juce::Component& panel, int order)
{
    for (auto* child : panel.getChildren())
        if (child->getExplicitFocusOrder() == order) return dynamic_cast<T*> (child);
    return nullptr;
}

bool writePng (const juce::File& file, const juce::Image& image)
{
    auto stream = file.createOutputStream();
    return stream && stream->setPosition (0) && stream->truncate().wasOk()
        && juce::PNGImageFormat().writeImageToStream (image, *stream);
}

struct VisualizerPage final : juce::Component
{
    SkinLayoutHost* layout = nullptr;
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
    { return layout ? layout->createKeyboardFocusTraverser() : juce::Component::createKeyboardFocusTraverser(); }
};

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
        auto edgeStyle = *skin->resolveStyle (SkinRenderTarget::visualizer, "visualizer.studio");
        auto& metrics = edgeStyle.renderer.controlStyle->properties;
        metrics.at ("padding").value = SkinCompiledRenderValue (24.0);
        metrics.at ("itemGap").value = SkinCompiledRenderValue (24.0);
        metrics.at ("leftColour").value = SkinCompiledRenderValue (juce::Colour (0xffef168e));
        bool boundary = false;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget t, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { boundary && t == SkinRenderTarget::visualizer ? &edgeStyle : skin->resolveStyle (t, style), &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        VisualizerPage host;
        host.setLookAndFeel (&adapter);
        AudioVisualiserDisplay shared (analyser);
        shared.setTrack ("Harmonic sweep", "48 kHz test signal");
        AudioVisualiserComponent panel (shared, adapter);
        double progress = 0;
        std::vector<std::unique_ptr<juce::Component>> peers;
        SkinComponentBindings bindings;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            auto* child = static_cast<juce::Component*> (&panel);
            if (descriptor.kind != SkinComponentKind::visualizer)
            {
                peers.push_back (makeSkinTestControl (descriptor.kind, progress));
                child = peers.back().get();
            }
            if (descriptor.id.startsWith ("player.view."))
                if (auto* button = dynamic_cast<juce::TextButton*> (child))
                {
                    auto name = descriptor.id.fromLastOccurrenceOf (".", false, false);
                    button->setButtonText (name.substring (0, 1).toUpperCase() + name.substring (1));
                    button->setToggleState (name == "visualizer", juce::dontSendNotification);
                }
            if (descriptor.id == "transport.title" || descriptor.id == "transport.artist")
                if (auto* label = dynamic_cast<juce::Label*> (child))
                    label->setText (descriptor.id == "transport.title" ? "Harmonic sweep" : "48 kHz test signal", juce::dontSendNotification);
            host.addAndMakeVisible (child);
            expect (bindings.bind (descriptor.id, *child, report), report.toText());
        }
        SkinLayoutHost layout (manager, bindings);
        host.layout = &layout;
        host.setSize (1240, 800);
        expect (layout.apply (SkinLayoutEntry::listening, host.getLocalBounds(), 1, report, WorkspaceMode::listening), report.toText());
        host.addToDesktop (0);
        host.setVisible (true);
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
        for (const bool dark : { false, true })
        {
            const juce::Rectangle<int> bounds (0, 0, size.x, size.y);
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
            host.setSize (bounds.getWidth(), bounds.getHeight());
            expect (layout.apply (SkinLayoutEntry::listening, bounds, 1, report, WorkspaceMode::listening, state), report.toText());
            // MainComponent presents the status overlay while a notice is active.
            bindings.find ("app.status")->setVisible (false);
            panel.refreshVisibility();
            auto* freezeControl = controlAt<juce::ToggleButton> (panel, 1);
            expect (freezeControl != nullptr);
            if (! freezeControl) return;
            expectEquals (freezeControl->getProperties()[JuceSkinAdapter::styleProperty].toString(),
                          dark ? juce::String ("toggleButton.studio") : juce::String ("toggleButton.listening"));
            expect (analyser.beginBlock() != 0);
            juce::Label* title = nullptr;
            for (auto* child : panel.getChildren())
                if (child->getTitle() == "Current track") title = dynamic_cast<juce::Label*> (child);
            expect (title && title->getY() == freezeControl->getY() && title->getRight() <= freezeControl->getX());
            if (title)
            {
                const auto boundsBefore = freezeControl->getBounds();
                const auto longTitle = juce::String::repeatedString ("Harmonic sweep and variations ", 12);
                shared.setTrack (longTitle, "Test ensemble");
                expect (title->getTooltip() == shared.trackCaption() && freezeControl->getBounds() == boundsBefore);
                shared.setTrack ("Harmonic sweep", "48 kHz test signal");
            }
            if (! dark)
            {
                // Exercise the same PCM FIFO/FFT as playback with a deterministic swept harmonic signal.
                juce::AudioBuffer<float> audio (4, 4096);
                audio.clear();
                double phase = 0;
                for (int block = 0; block < 180; ++block)
                {
                    for (int j = 0; j < audio.getNumSamples(); ++j)
                    {
                        const double t = (block * audio.getNumSamples() + j) / 48000.0;
                        phase += juce::MathConstants<double>::twoPi * (180 + 110 * std::sin (0.87 * t)) / 48000.0;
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
            juce::Image image (juce::Image::RGB, panel.getWidth(), panel.getHeight(), true);
            juce::Graphics graphics (image);
            graphics.fillAll (*skin->tokens.find<juce::Colour> (dark ? "colors.studio.background" : "colors.listening.background"));
            panel.paintEntireComponent (graphics, true);
            const auto plotTop = controlAt<juce::Button> (panel, 5)->getBottom() + 9;
            const auto quiet = image.getPixelAt (panel.getWidth() / 3, plotTop).getBrightness();
            const auto field = image.getPixelAt (panel.getWidth() * 9 / 10, plotTop).getBrightness();
            expect (dark ? quiet < 0.35f : quiet > 0.8f, "The spectrogram floor follows the page appearance");
            expect (std::abs (field - quiet) < 0.12f, "Quiet energy and the adjacent spectrum share a canvas");
            const auto capture = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
            const auto layoutCaptures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_LAYOUT_CAPTURES", {});
            if (layoutCaptures.isNotEmpty() && ((dark && size.x == 1040) || (! dark && size.x == 1240)))
                expect (writePng (juce::File (layoutCaptures).getChildFile ("header-" + juce::String (size.x) + ".png"),
                                  host.createComponentSnapshot (bounds)));
            if (capture.isNotEmpty())
            {
                const auto suffix = juce::String (dark ? "dark-" : "light-") + juce::String (size.x) + ".png";
                expect (writePng (juce::File (capture).getChildFile ("visualizer-" + suffix), image));
                expect (writePng (juce::File (capture).getChildFile ("visualizer-page-" + suffix), host.createComponentSnapshot (bounds)));
            }
            {
                auto baseline = shared.options();
                shared.setFrozen (true);
                for (int variant = 0; variant < 3; ++variant)
                {
                    auto options = baseline;
                    options.historyFrequency.scale = variant == 0 ? VisualiserScale::mel : VisualiserScale::linear;
                    options.spectrumFrequency.scale = options.historyFrequency.scale;
                    options.historySeconds = 15;
                    options.spectrogram = variant == 2 ? SpectrogramMode::waterfall : SpectrogramMode::flat;
                    options.spectrum = variant == 0 ? SpectrumMode::curve : SpectrumMode::bars;
                    options.bands = 64;
                    options.waveform = variant == 0 ? WaveformMode::overview : WaveformMode::scope;
                    options.scopeMs = 10;
                    options.overlay = variant == 2;
                    options.amplitude = variant == 1 ? 0.5f : 1;
                    options.stereo = std::array { StereoMode::fan, StereoMode::lissajous, StereoMode::trail }[static_cast<size_t> (variant)];
                    options.palettes = { SignalPalette::ice, SignalPalette::ember, SignalPalette::violet, SignalPalette::monochrome };
                    shared.setOptions (options);
                    if (capture.isNotEmpty())
                    {
                        const auto name = "modes-" + juce::String (variant) + "-" + (dark ? "dark-" : "light-") + juce::String (size.x) + ".png";
                        expect (writePng (juce::File (capture).getChildFile (name), host.createComponentSnapshot (bounds)));
                    }
                }
                shared.setOptions (baseline);
                shared.setFrozen (false);
            }
            if (dark)
            {
                std::vector<juce::Component*> controls;
                for (auto* child : panel.getChildren())
                    if (child->isVisible() && child->getExplicitFocusOrder() > 0) controls.push_back (child);
                std::sort (controls.begin(), controls.end(), [] (auto* left, auto* right)
                    { return left->getExplicitFocusOrder() < right->getExplicitFocusOrder(); });
                auto traverser = layout.createKeyboardFocusTraverser();
                const auto pageStops = traverser->getAllComponents (&host);
                const auto first = std::find (pageStops.begin(), pageStops.end(), controls.front());
                const auto last = std::find (pageStops.begin(), pageStops.end(), controls.back());
                const bool reachable = first != pageStops.end() && first != pageStops.begin()
                    && last != pageStops.end() && std::next (last) != pageStops.end();
                expect (reachable, "Page focus must enter and leave the analyzer toolbar and plots");
                if (reachable)
                {
                    controls.insert (controls.begin(), *std::prev (first));
                    controls.push_back (*std::next (last));
                    controls.front()->grabKeyboardFocus();
                    for (const bool forward : { true, false })
                    {
                        if (! forward) std::reverse (controls.begin(), controls.end());
                        for (size_t step = 1; step < controls.size(); ++step)
                        {
                            controls[step - 1]->moveKeyboardFocusToSibling (forward);
                            expect (dispatchNativeFocusTestEvents (host, 1));
                            expect (controls[step]->hasKeyboardFocus (true), "Tab must visit each control in declared order");
                        }
                    }
                }
            }
            for (int i = 0; i < 4; ++i)
            {
                auto* expand = controlAt<juce::Button> (panel, 6 + 2 * i);
                expect (expand != nullptr);
                if (! expand) continue;
                const auto before = expand->getBounds();
                expand->onClick();
                expect (expand->getButtonText() == "Restore" && expand->isVisible());
                for (auto* other : panel.getChildren())
                    if (other->getExplicitFocusOrder() >= 5)
                        expect (other->isVisible() == (other == expand || other->getExplicitFocusOrder() == 5 + 2 * i));
                expect (panel.restoreGrid() && before == expand->getBounds());
            }
        }
        beginTest ("A detached viewer shares the frozen frame and controls the producer with its host");
        const auto hostBounds = host.getBounds();
        {
            AudioVisualiserWindow detached (shared, renderer);
            SkinLayoutState state;
            state.listeningView = ListeningView::visualizer;
            state.darkAppearance = true;
            detached.applySkin (session, state, juce::Colour (0xff242424));
            detached.showTrack (shared.trackCaption());
            detached.show();
            const auto beforeHide = analyser.beginBlock();
            host.getPeer()->setVisible (false);
            panel.refreshVisibility();
            expect (beforeHide != 0 && analyser.beginBlock() == beforeHide);
            auto* other = dynamic_cast<AudioVisualiserComponent*> (detached.getContentComponent());
            expect (other != nullptr);
            if (other)
            {
                auto* hold = controlAt<juce::ToggleButton> (*other, 1);
                expect (hold != nullptr);
                if (hold) hold->setToggleState (true, juce::sendNotificationSync);
                expect (shared.isFrozen() && ! shared.snapshot().history.empty());
                detached.setSize (864, 464);
                expect (detached.getLocalBounds() == juce::Rectangle<int> (864, 464));
                expect (other->getBounds() == juce::Rectangle<int> (12, 12, 840, 440));
                auto options = shared.options();
                options.spectrogram = SpectrogramMode::waterfall;
                options.stereo = StereoMode::trail;
                options.spectrum = SpectrumMode::bars;
                options.waveform = WaveformMode::scope;
                shared.setOptions (options);
                const auto capture = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
                if (capture.isNotEmpty())
                    expect (writePng (juce::File (capture).getChildFile ("detached-864-dark.png"), detached.createComponentSnapshot (detached.getLocalBounds())));
               #if JUCE_MAC
                const auto nativeDirectory = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_LAYOUT_CAPTURES", capture);
                const auto nativeCapture = nativeDirectory.isEmpty() ? juce::File {} : juce::File (nativeDirectory).getChildFile ("detached-864-native.png");
                expect (checkVisualiserWindowChrome (detached, nativeCapture), "Native dark titled, movable, closable and resizable window");
               #endif
                if (auto* pin = controlAt<juce::TextButton> (*other, 4))
                {
                    pin->onClick();
                    expect (detached.isAlwaysOnTop() && pin->getToggleState());
                    pin->onClick();
                    expect (! detached.isAlwaysOnTop() && ! pin->getToggleState());
                }
                const auto frames = shared.snapshot().history.size();
                detached.closeButtonPressed();
                expect (analyser.beginBlock() == 0 && shared.snapshot().history.size() == frames);
                detached.show();
                expect (shared.isFrozen() && analyser.beginBlock() != 0);
                host.getPeer()->setVisible (true);
                panel.refreshVisibility();
                expect (controlAt<juce::ToggleButton> (panel, 1)->getToggleState());
                const auto active = analyser.beginBlock();
                detached.closeButtonPressed();
                expect (active != 0 && analyser.beginBlock() == active);
                detached.show();
                detached.setMinimised (true);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
                other->refreshVisibility();
                host.getPeer()->setVisible (false);
                panel.refreshVisibility();
                expect (analyser.beginBlock() == 0, "A minimised detached window and a hidden main peer suspend analysis");
                detached.show();
                host.getPeer()->setVisible (true);
                panel.refreshVisibility();
                expect (analyser.beginBlock() != 0);
                shared.setOptions (VisualiserOptions {});
                shared.setFrozen (false);
                if (juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_PROFILE", {}).isNotEmpty())
                {
                    auto stress = shared.options();
                    stress.historySeconds = stress.overviewSeconds = 60;
                    stress.spectrogram = SpectrogramMode::waterfall;
                    stress.stereo = StereoMode::trail;
                    stress.trailMs = 2000;
                    stress.waveform = WaveformMode::scope;
                    stress.scopeMs = 100;
                    shared.setOptions (stress);
                    juce::AudioBuffer<float> pcm (2, 4096);
                    for (int i = 0; i < pcm.getNumSamples(); ++i)
                    {
                        pcm.setSample (0, i, static_cast<float> (0.75 * std::sin (0.049 * i)));
                        pcm.setSample (1, i, static_cast<float> (0.75 * std::sin (0.051 * i + 0.4)));
                    }
                    for (int block = 0; block < 710; ++block)
                    {
                        analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
                        juce::Thread::sleep (2);
                    }
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (120);
                    shared.setFrozen (true);
                    expectEquals (static_cast<int> (shared.snapshot().history.size()), 1800);
                    juce::Image a (juce::Image::RGB, panel.getWidth(), panel.getHeight(), false);
                    juce::Image b (juce::Image::RGB, other->getWidth(), other->getHeight(), false);
                    juce::Graphics ga (a), gb (b);
                    std::array<double, 12> timings;
                    for (size_t i = 0; i < timings.size(); ++i)
                    {
                        const auto begin = juce::Time::getMillisecondCounterHiRes();
                        stress.waterfallCamera.yaw += 0.025f;
                        stress.stereoCamera.yaw -= 0.025f;
                        shared.setOptions (stress);
                        panel.paintEntireComponent (ga, true);
                        other->paintEntireComponent (gb, true);
                        timings[i] = juce::Time::getMillisecondCounterHiRes() - begin;
                    }
                    std::sort (timings.begin(), timings.end());
                    logMessage ("Two-window 60 s waterfall + 2 s trail + 100 ms scope raster and camera update: median "
                        + juce::String (timings[6], 2) + " ms, max " + juce::String (timings.back(), 2) + " ms");
                    shared.setOptions (VisualiserOptions {});
                    shared.setFrozen (false);
                }
            }
        }
        expect (host.getBounds() == hostBounds);
        analyser.prepare (48000, juce::AudioChannelSet::quadraphonic());
        juce::AudioBuffer<float> resumed (4, 6000);
        resumed.clear();
        analyser.push (resumed, 0, resumed.getNumSamples(), analyser.beginBlock());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        auto* freeze = controlAt<juce::ToggleButton> (panel, 1);
        expect (freeze != nullptr);
        if (freeze)
        {
            freeze->setToggleState (true, juce::sendNotificationSync);
            auto* display = controlAt<juce::TextButton> (panel, 4);
            auto* selector = controlAt<juce::ComboBox> (panel, 3);
            expect (display && selector);
            auto* spectrumOptions = controlAt<juce::TextButton> (panel, 7);
            if (spectrumOptions)
            {
                spectrumOptions->onClick();
                expect (juce::Component::getCurrentlyModalComponent() != nullptr);
                juce::PopupMenu::dismissAllActiveMenus();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
            }
            const auto before = panel.createComponentSnapshot (panel.getLocalBounds());
            juce::AudioBuffer<float> silence (4, 12000);
            silence.clear();
            analyser.push (silence, 0, silence.getNumSamples(), analyser.beginBlock());
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            auto options = shared.options();
            options.historySeconds = 5;
            options.historyFrequency.scale = VisualiserScale::mel;
            shared.setOptions (options);
            expectEquals (shared.options().historySeconds, 5);
            expect (shared.isFrozen());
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
            expect (same, "Changing frozen history must preserve the spectrum and XY frame");
            if (selector)
            {
                selector->setSelectedItemIndex (1, juce::sendNotificationSync);
                expect (! freeze->getToggleState() && analyser.snapshot().pair == VisualiserChannelPair { 0, 2 },
                        "A new pair starts a live measurement");
            }
        }
        const auto preceding = analyser.beginBlock();
        host.getPeer()->setVisible (false);
        panel.refreshVisibility();
        expect (host.isVisible() && panel.isVisible() && analyser.beginBlock() == 0,
                "Native orderOut stops the producer with component flags still visible");
        host.getPeer()->setVisible (true);
        panel.refreshVisibility();
        expect (analyser.beginBlock() != 0 && analyser.beginBlock() != preceding, "Showing the peer starts a fresh epoch");

        boundary = true;
        auto state = SkinLayoutState {};
        state.darkAppearance = true;
        expect (layout.apply (SkinLayoutEntry::listening, host.getLocalBounds(), 1, report, WorkspaceMode::listening, state));
        state.listeningView = ListeningView::visualizer;
        expect (layout.apply (SkinLayoutEntry::listening, host.getLocalBounds(), 1, report, WorkspaceMode::listening, state));
        const auto minimum = PlayerComponentCatalog::dimensionsForTarget ("visualizer");
        panel.setSize (juce::roundToInt (minimum.minimumWidth), juce::roundToInt (minimum.minimumHeight));
        panel.refreshVisibility();
        juce::AudioBuffer<float> tone (4, 24000);
        tone.clear();
        for (int i = 0; i < tone.getNumSamples(); ++i)
            for (int ch = 0; ch < tone.getNumChannels(); ++ch)
                tone.setSample (ch, i, static_cast<float> (std::sin (i * 0.10 + ch * 0.63)));
        analyser.push (tone, 0, tone.getNumSamples(), analyser.beginBlock());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        const auto edge = panel.createComponentSnapshot (panel.getLocalBounds());
        for (const bool right : { false, true })
        {
            auto* expand = controlAt<juce::Button> (panel, right ? 12 : 10);
            expect (expand != nullptr);
            if (! expand) continue;
            const auto rendered = edge.getBounds().withTrimmedTop (expand->getBottom() + 4).withTrimmedBottom (24);
            const auto cut = (panel.getWidth() - 24) * 2 / 3;
            const auto region = right ? rendered.withLeft (cut + 24) : rendered.withRight (cut);
            const auto titleStyle = adapter.slotTextStyleFor (panel, SkinRenderTarget::visualizer, "plot.title", {});
            expect (titleStyle.has_value());
            if (titleStyle)
                expect (expand->getX() - region.getX() - 24 >= juce::GlyphArrangement::getStringWidth (
                    titleStyle->font, right ? "Stereo image" : "Waveform"), "Panel title must fit beside its control");
            juce::Rectangle<int> signal;
            for (int y = region.getY(); y < region.getBottom(); ++y)
                for (int x = region.getX(); x < region.getRight(); ++x)
                {
                    const auto c = edge.getPixelAt (x, y);
                    if (c.getRed() - c.getGreen() > 90) signal = signal.getUnion ({ x, y, 1, 1 });
                }
            expect (signal.getWidth() >= 8 && signal.getHeight() >= 15, "Minimum layout must retain a readable signal in each lower plot");
        }
        layout.clear();
        host.layout = nullptr;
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
