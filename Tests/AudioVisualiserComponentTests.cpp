#include "ui/AudioVisualiserWindow.h"
#include "app/PlayerController.h"
#include "state/StateRestoreService.h"
#include "fixtures/LibraryAudioBackend.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinManager.h"
#include "ui/SkinLayoutHost.h"
#include "fixtures/SkinTestControl.h"
#include "fixtures/NativeTestWindow.h"

#if JUCE_MAC
bool checkVisualiserWindowChrome (juce::DocumentWindow&, bool dark, const juce::File& capture);
bool changeVisualiserFixtureFullscreen (juce::DocumentWindow&, bool enter);
#endif

namespace
{
template <class T>
T* controlAt (AudioVisualiserComponent& panel, int order)
{
    auto* owner = order <= 4 ? static_cast<juce::Component*> (panel.toolbar()) : &panel;
    if (! owner) return nullptr;
    for (auto* child : owner->getChildren())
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
        juce::TemporaryFile mediaRoot;
        const auto mediaDirectory = mediaRoot.getFile();
        expect (mediaDirectory.createDirectory());
        const auto trackFile = mediaDirectory.getChildFile ("fixture.wav");
        {
            std::unique_ptr<juce::OutputStream> out = trackFile.createOutputStream();
            auto writer = juce::WavAudioFormat().createWriterFor (out, juce::AudioFormatWriterOptions {}
                .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
            expect (writer != nullptr);
            if (! writer) return;
            juce::AudioBuffer<float> samples (2, 48000);
            samples.clear();
            expect (writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples()));
        }
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        PlayerController player (std::move (backend), {}, mediaDirectory.getChildFile ("artwork"), mediaDirectory.getChildFile ("cache"),
                                 MusicSourceStore (mediaDirectory.getChildFile ("sources.xml")));
        player.addFiles ({ trackFile });
        expect (player.setPlaying (true) && player.setPlaying (false) && player.seekToSeconds (0.375));
        const auto position = player.getCurrentPositionSeconds();
        const auto deviceChanges = device->setupChanges;
        auto& analyser = player.getVisualiser();
        VisualizerPage host;
        host.setLookAndFeel (&adapter);
        AudioVisualiserDisplay shared (analyser);
        shared.setTrack ("Harmonic sweep", "48 kHz test signal");
        AudioVisualiserToolbar navTools (shared, adapter);
        AudioVisualiserComponent panel (shared, adapter, std::nullopt, &navTools);
        double progress = 0;
        std::vector<std::unique_ptr<juce::Component>> peers;
        SkinComponentBindings bindings;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            auto* child = descriptor.id == "visualizer.toolbar" ? static_cast<juce::Component*> (&navTools)
                                                              : static_cast<juce::Component*> (&panel);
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
            const auto capture = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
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
            const auto* tools = page->component ("visualizer.toolbar");
            const auto* title = page->component ("transport.title");
            const auto* artist = page->component ("transport.artist");
            expect (tools && tools->bounds.getBottom() <= node->bounds.getY() && panel.toolbar() == &navTools);
            expect (transport && title && artist && title->bounds.getRight() <= transport->bounds.getX()
                    && artist->bounds.getY() >= node->bounds.getBottom());
            if (! dark)
            {
                if (capture.isNotEmpty())
                {
                    auto held = shared.options();
                    held.peakHold = true;
                    shared.setOptions (held);
                }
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
            if (capture.isNotEmpty() && ! dark)
            {
                expect (writePng (juce::File (capture).getChildFile ("peak-curve-" + juce::String (size.x) + ".png"),
                                  host.createComponentSnapshot (bounds)));
                auto live = shared.options();
                live.peakHold = false;
                shared.setOptions (live);
            }
            juce::Image image (juce::Image::RGB, panel.getWidth(), panel.getHeight(), true);
            juce::Graphics graphics (image);
            graphics.fillAll (*skin->tokens.find<juce::Colour> (dark ? "colors.studio.background" : "colors.listening.background"));
            panel.paintEntireComponent (graphics, true);
            const auto plotTop = controlAt<juce::Button> (panel, 5)->getBottom() + 9;
            const auto quiet = image.getPixelAt (panel.getWidth() / 3, plotTop).getBrightness();
            const auto field = image.getPixelAt (panel.getWidth() * 9 / 10, plotTop).getBrightness();
            expect (dark ? quiet < 0.35f : quiet > 0.8f, "The spectrogram floor follows the page appearance");
            expect (std::abs (field - quiet) < 0.12f, "Quiet energy and the adjacent spectrum share a canvas");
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
                std::vector<juce::Component*> expected;
                for (int i = 1; i <= 12; ++i)
                    if (auto* control = controlAt<juce::Component> (panel, i); control && control->isShowing()) expected.push_back (control);
                auto traverser = layout.createKeyboardFocusTraverser();
                const auto pageStops = traverser->getAllComponents (&host);
                auto cursor = pageStops.begin();
                for (auto* control : expected)
                {
                    cursor = std::find (cursor, pageStops.end(), control);
                    expect (cursor != pageStops.end(), "Each toolbar and plot action follows the declared page order");
                    if (cursor == pageStops.end()) break;
                    ++cursor;
                }
                const auto first = std::find (pageStops.begin(), pageStops.end(), expected.front());
                const auto last = std::find (pageStops.begin(), pageStops.end(), expected.back());
                const bool reachable = first != pageStops.end() && first != pageStops.begin() && last != pageStops.end()
                    && first <= last && std::next (last) != pageStops.end();
                expect (reachable, "Page focus must enter and leave both composite controls");
                if (reachable)
                {
                    std::vector<juce::Component*> controls (std::prev (first), std::next (last, 2));
                    controls.front()->grabKeyboardFocus();
                    for (const bool forward : { true, false })
                    {
                        if (! forward) std::reverse (controls.begin(), controls.end());
                        for (size_t step = 1; step < controls.size(); ++step)
                        {
                            controls[step - 1]->moveKeyboardFocusToSibling (forward);
                            expect (dispatchNativeFocusTestEvents (host, 1));
                            expect (controls[step]->hasKeyboardFocus (true), "Tab must visit each control in declared order");
                            if (capture.isNotEmpty() && forward && size.x == 1040 && controls[step] == controlAt<juce::Button> (panel, 5))
                                expect (writePng (juce::File (capture).getChildFile ("state-focused.png"), host.createComponentSnapshot (bounds)));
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
        const auto layoutCaptureDirectory = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_LAYOUT_CAPTURES", {});
        if (layoutCaptureDirectory.isNotEmpty())
        {
            shared.setFrozen (true);
            SkinLayoutState input;
            input.listeningView = ListeningView::visualizer;
            input.darkAppearance = input.liveInput = input.systemAudio = true;
            for (bool media : { false, true })
            {
                input.systemMediaAvailable = media;
                expect (layout.apply (SkinLayoutEntry::listening, host.getLocalBounds(), 1, report, WorkspaceMode::listening, input));
                bindings.find ("app.status")->setVisible (false);
                expect (writePng (juce::File (layoutCaptureDirectory).getChildFile (media ? "nav-system-media.png" : "nav-live-monitor.png"),
                                  host.createComponentSnapshot (host.getLocalBounds())));
            }
            input.liveInput = input.systemAudio = input.systemMediaAvailable = false;
            expect (layout.apply (SkinLayoutEntry::listening, host.getLocalBounds(), 1, report, WorkspaceMode::listening, input));
            shared.setFrozen (false);
        }
        beginTest ("Restoring a frozen grid catches up the spectrogram to the shared frame");
        auto* expandSpectrum = controlAt<juce::Button> (panel, 8);
        expect (expandSpectrum != nullptr);
        if (expandSpectrum)
        {
            shared.clear();
            juce::AudioBuffer<float> signal (2, 24000);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < signal.getNumSamples(); ++i)
                    signal.setSample (ch, i, static_cast<float> (0.65 * std::sin (juce::MathConstants<double>::twoPi * 500.0 * i / 48000)));
            analyser.push (signal, 0, signal.getNumSamples(), analyser.beginBlock());
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            const auto& startFrame = shared.snapshot();
            const auto seedCount = startFrame.history.size();
            expect (seedCount > 0, "Live grid contains the initial 500 Hz portion");
            if (seedCount == 0) return;
            const auto startTime = startFrame.history.back().seconds;
            auto* header = controlAt<juce::Button> (panel, 6);
            const auto crop = juce::Rectangle<int> (40, header->getBottom() + 8, header->getRight() - 44, 110);
            const auto seedImage = panel.createComponentSnapshot (crop);
            expandSpectrum->onClick();
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < signal.getNumSamples(); ++i)
                    signal.setSample (ch, i, static_cast<float> (0.65 * std::sin (juce::MathConstants<double>::twoPi * 8000.0 * i / 48000)));
            analyser.push (signal, 0, signal.getNumSamples(), analyser.beginBlock());
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            shared.setFrozen (true);
            const auto& held = shared.snapshot();
            expect (held.history.size() > seedCount && held.history.back().seconds > startTime + 0.4);
            const auto peakBin = std::distance (held.spectrumPower.begin(), std::max_element (held.spectrumPower.begin(), held.spectrumPower.end()));
            expect (std::abs (peakBin - 683) <= 1, "The frozen FFT resolves the new 8 kHz signal");
            expect (panel.restoreGrid());
            auto restored = panel.createComponentSnapshot (crop);
            auto originalOptions = shared.options();
            auto changed = originalOptions;
            changed.historyFrequency.scale = VisualiserScale::mel;
            shared.setOptions (changed);
            shared.setOptions (originalOptions);
            auto rebuilt = panel.createComponentSnapshot (crop);
            juce::Image::BitmapData a (restored, juce::Image::BitmapData::readOnly);
            juce::Image::BitmapData b (rebuilt, juce::Image::BitmapData::readOnly);
            bool equal = true;
            for (int y = 0; y < crop.getHeight() && equal; ++y)
                equal = std::memcmp (a.getLinePointer (y), b.getLinePointer (y), static_cast<size_t> (crop.getWidth() * a.pixelStride)) == 0;
            expect (equal, "Restored frozen texture must match a fresh projection of the same snapshot");
            juce::Image::BitmapData seed (seedImage, juce::Image::BitmapData::readOnly);
            int newSignalPixels = 0;
            for (int y = 0; y < a.height; ++y)
                for (int x = juce::jmax (0, a.width - 16); x < a.width; ++x)
                    if (std::abs (a.getPixelColour (x, y).getBrightness() - seed.getPixelColour (x, y).getBrightness()) > 0.1f)
                        ++newSignalPixels;
            expect (newSignalPixels > 0, "The latest portion of the restored plot visibly differs from the initial grid");
            logMessage ("Frozen projection: " + juce::String (startTime, 3) + " to " + juce::String (held.history.back().seconds, 3)
                + " s, FFT bin " + juce::String (static_cast<int> (peakBin)) + ", latest changed pixels " + juce::String (newSignalPixels));
            shared.setFrozen (false);
        }
        beginTest ("Four independent plot windows share one frozen frame and restore their placement");
        const auto hostBounds = host.getBounds();
        {
            SkinLayoutState viewState;
            viewState.listeningView = ListeningView::visualizer;
            viewState.darkAppearance = true;
            AudioVisualiserWindows windows (shared, renderer);
            windows.onPlacementChanged = [&] (auto plot, const auto& placement)
            {
                player.setVisualiserWindow (plot, placement);
            };
            const auto open = [&] (VisualiserPlot plot) -> AudioVisualiserWindow&
            {
                return windows.open (plot, player.getVisualiserWindow (plot), session, viewState);
            };
            panel.setWindowActions ([&] (auto plot) { open (plot); }, [&] (auto plot) { return windows.isOpen (plot); });
            const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_PLOT_WINDOW_CAPTURES", {});
            const auto selectItem = [&] (juce::String name, bool checked = false)
            {
                auto* menu = juce::Component::getCurrentlyModalComponent();
                if (menu && checked && name == "Waveform" && captures.isNotEmpty())
                    expect (writePng (juce::File (captures).getChildFile ("open-windows-menu.png"),
                                      menu->createComponentSnapshot (menu->getLocalBounds())));
                bool pressed = false;
                if (menu)
                    for (auto* child : menu->getChildren())
                        if (auto* a = child->getAccessibilityHandler(); a && a->getTitle() == name)
                        {
                            expect (a->getCurrentState().isChecked() == checked);
                            pressed = a->getActions().invoke (juce::AccessibilityActionType::press);
                            break;
                        }
                expect (pressed, "Activate menu item " + name);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            };
            auto* menuButton = controlAt<juce::Button> (panel, 4);
            menuButton->onClick();
            selectItem ("Waveform");
            expect (windows.isOpen (VisualiserPlot::waveform));
            auto* spectrumOptions = controlAt<juce::Button> (panel, 7);
            spectrumOptions->onClick();
            selectItem ("Open in window");
            expect (windows.isOpen (VisualiserPlot::spectrum));
            auto* firstSettings = controlAt<juce::Button> (panel, 5);
            host.toFront (true);
            firstSettings->grabKeyboardFocus();
            expect (dispatchNativeFocusTestEvents (host, 20), "The main fixture owns focus before the plot context click");
            const auto point = host.getLocalPoint (&panel, firstSettings->getBounds().getBottomLeft().translated (-15, 16)).toFloat();
            auto* peer = host.getPeer();
            const auto time = juce::Time::currentTimeMillis();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, juce::ModifierKeys::rightButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time + 2);
            selectItem ("Open in window");
            expect (windows.isOpen (VisualiserPlot::spectrogram));
            std::array<AudioVisualiserWindow*, 4> opened;
            for (auto plot : visualiserPlots)
                opened[static_cast<size_t> (plot)] = &open (plot);
            const auto epoch = analyser.beginBlock();
            const auto plotControl = [&] (int i) -> juce::Button*
            {
                auto* view = dynamic_cast<AudioVisualiserComponent*> (opened[static_cast<size_t> (i)]->getContentComponent());
                expect (view && view->toolbar() == nullptr && view->getNumChildComponents() == 1);
                return view ? controlAt<juce::Button> (*view, 5 + 2 * i) : nullptr;
            };
            for (int i = 0; i < 4; ++i)
            {
                auto* control = plotControl (i);
                expect (control && control->getWidth() >= 32 && control->getHeight() == 32);
            }
            menuButton->onClick();
            selectItem ("Waveform", true);
            expect (opened[2] == &open (VisualiserPlot::waveform));
            host.getPeer()->setVisible (false);
            panel.refreshVisibility();
            expect (epoch != 0 && analyser.beginBlock() == epoch);

            // Drive several seconds of real stereo PCM through the one analyser for both visual modes.
            shared.setFrozen (false);
            juce::AudioBuffer<float> pcm (2, 1600);
            for (int block = 0; block < 185; ++block)
            {
                for (int n = 0; n < pcm.getNumSamples(); ++n)
                {
                    const double t = (block * pcm.getNumSamples() + n) / 48000.;
                    const double phase = 2 * juce::MathConstants<double>::pi * (115 * t + 32 * t * t);
                    const double envelope = 0.45 + 0.27 * std::sin (2.4 * t);
                    pcm.setSample (0, n, static_cast<float> (envelope * std::sin (phase) + 0.16 * std::sin (phase * 3)));
                    pcm.setSample (1, n, static_cast<float> (envelope * std::sin (phase + t) + 0.12 * std::sin (phase * 5)));
                }
                analyser.push (pcm, 0, pcm.getNumSamples(), epoch);
                juce::Thread::sleep (2);
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            plotControl (0)->onClick();
            selectItem ("Freeze all analysis");
            expect (shared.isFrozen() && shared.snapshot().history.size() > 90);
            plotControl (1)->onClick();
            selectItem ("Discrete bands");
            expect (shared.options().spectrum == SpectrumMode::bars);
            for (int pass = 0; pass < 2; ++pass)
            {
                auto opts = shared.options();
                opts.spectrogram = pass ? SpectrogramMode::waterfall : SpectrogramMode::flat;
                opts.historySeconds = opts.overviewSeconds = 5;
                opts.historyFrequency.scale = VisualiserScale::mel;
                opts.spectrum = pass ? SpectrumMode::bars : SpectrumMode::curve;
                opts.waveform = pass ? WaveformMode::scope : WaveformMode::overview;
                opts.stereo = pass ? StereoMode::trail : StereoMode::fan;
                shared.setOptions (opts);
                viewState.darkAppearance = pass == 0;
                windows.applySkin (session, viewState);
                for (auto plot : visualiserPlots)
                {
                    const auto i = static_cast<size_t> (plot);
                    auto& window = *opened[i];
                    const auto* limits = window.getConstrainer();
                    window.setBoundsConstrained (window.getBounds().withSize (limits->getMinimumWidth(), limits->getMinimumHeight()));
                    expect (window.getWidth() < 840 && window.getHeight() < 440);
                    const auto file = juce::String (visualiserPlotTitles[i]) + (pass ? "-light" : "-dark") + ".png";
                   #if JUCE_MAC
                    expect (checkVisualiserWindowChrome (window, viewState.darkAppearance,
                        captures.isEmpty() ? juce::File {} : juce::File (captures).getChildFile (file)), file);
                   #endif
                }
            }
            if (juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_PROFILE", {}).isNotEmpty())
            {
                auto options = shared.options();
                options.historySeconds = options.overviewSeconds = 60;
                options.scopeMs = 100;
                options.trailMs = 2000;
                shared.setOptions (options);
                host.getPeer()->setVisible (true);
                panel.refreshVisibility();
                shared.setFrozen (false);
                for (int block = 0; block < 1805; ++block)
                {
                    analyser.push (pcm, 0, pcm.getNumSamples(), epoch);
                    juce::Thread::sleep (2);
                }
                juce::MessageManager::getInstance()->runDispatchLoopUntil (120);
                shared.setFrozen (true);
                expectEquals (static_cast<int> (shared.snapshot().history.size()), 1800);
                std::array<juce::Component*, 5> charts { &panel, opened[0]->getContentComponent(), opened[1]->getContentComponent(),
                                                         opened[2]->getContentComponent(), opened[3]->getContentComponent() };
                std::array<juce::Image, 5> surfaces;
                for (size_t i = 0; i < charts.size(); ++i)
                    surfaces[i] = juce::Image (juce::Image::RGB, charts[i]->getWidth(), charts[i]->getHeight(), false);
                std::array<double, 12> times;
                for (auto& duration : times)
                {
                    const auto start = juce::Time::getMillisecondCounterHiRes();
                    options.waterfallCamera.yaw += 0.025f;
                    options.stereoCamera.yaw -= 0.025f;
                    shared.setOptions (options);
                    for (size_t i = 0; i < charts.size(); ++i)
                    {
                        juce::Graphics g (surfaces[i]);
                        charts[i]->paintEntireComponent (g, true);
                    }
                    duration = juce::Time::getMillisecondCounterHiRes() - start;
                }
                std::sort (times.begin(), times.end());
                logMessage ("Overview and four plot windows, 60 s history, 2 s trail, 100 ms scope; raster median "
                    + juce::String (times[6], 2) + " ms, max " + juce::String (times.back(), 2) + " ms");
                host.getPeer()->setVisible (false);
                panel.refreshVisibility();
            }
            const auto beforeMinimise = shared.snapshot().history.empty() ? 0.0 : shared.snapshot().history.back().seconds;
            auto& stereo = *opened[3];
            stereo.setBoundsConstrained (stereo.getBounds().translated (11, 13).withSize (412, 302));
            const auto stereoBounds = stereo.getBounds();
            plotControl (3)->onClick();
            selectItem ("Keep window on top");
            expect (stereo.isAlwaysOnTop() && player.getVisualiserWindow (VisualiserPlot::stereo).pinned);
            stereo.toFront (true);
            plotControl (3)->grabKeyboardFocus();
            expect (dispatchNativeFocusTestEvents (stereo, 20), "The stereo window owns focus before Command-W");
            stereo.getPeer()->handleKeyPress (juce::KeyPress ('w', juce::ModifierKeys::commandModifier, 0));
            expect (! windows.isOpen (VisualiserPlot::stereo) && windows.isOpen (VisualiserPlot::waveform));
            expect (open (VisualiserPlot::stereo).getBounds() == stereoBounds && stereo.isAlwaysOnTop());
            for (size_t i = 1; i < opened.size(); ++i) opened[i]->closeButtonPressed();
            expect (analyser.beginBlock() == epoch);
            const auto settleVisibility = [&] (bool enabled)
            {
                const auto timeout = juce::Time::getMillisecondCounterHiRes() + 2500.0;
                do
                {
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                    windows.refreshVisibility();
                }
                while ((analyser.beginBlock() != 0) != enabled && juce::Time::getMillisecondCounterHiRes() < timeout);
            };
            opened[0]->setMinimised (true);
            settleVisibility (false);
            expect (analyser.beginBlock() == 0, "The last window minimised");
            open (VisualiserPlot::spectrogram);
            settleVisibility (true);
            expect (analyser.beginBlock() != 0 && ! opened[0]->isMinimised(), "The restored peer resumes the shared producer");
            expect (shared.isFrozen() && ! shared.snapshot().history.empty(), "Restore retains the frozen history");
            if (! shared.snapshot().history.empty())
                expectWithinAbsoluteError (shared.snapshot().history.back().seconds, beforeMinimise, 1.e-10);
            host.getPeer()->setVisible (true);
            panel.refreshVisibility();
            windows.closeAll();
            expect (analyser.beginBlock() != 0);

            expectWithinAbsoluteError (position, 0.375, 1.0 / 48000);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 1.0 / 48000);
            expect (! player.isPlaying() && device->setupChanges == deviceChanges);
            const auto archive = mediaDirectory.getChildFile ("state.xml"), plugins = mediaDirectory.getChildFile ("plugins.xml");
            expect (player.saveState (archive, plugins));
            PlayerController restored (std::make_unique<LibraryAudioBackend>(), {}, mediaDirectory.getChildFile ("artwork"), mediaDirectory.getChildFile ("cache"),
                                       MusicSourceStore (mediaDirectory.getChildFile ("sources.xml")));
            expect (restored.loadState (archive, plugins));
            for (auto plot : visualiserPlots) expect (player.getVisualiserWindow (plot) == restored.getVisualiserWindow (plot));
            AudioVisualiserWindows reopened (shared, renderer);
            expect (! reopened.isOpen (VisualiserPlot::stereo));
            auto& restoredWindow = reopened.open (VisualiserPlot::stereo, restored.getVisualiserWindow (VisualiserPlot::stereo), session, viewState);
            expect (restoredWindow.getBounds() == stereoBounds && restoredWindow.isAlwaysOnTop() && ! restoredWindow.isMinimised());
           #if JUCE_MAC
            if (captures.isNotEmpty())
                expect (checkVisualiserWindowChrome (restoredWindow, viewState.darkAppearance,
                          juce::File (captures).getChildFile ("stereo-restored-pinned.png")));
           #endif
            auto& offscreen = reopened.open (VisualiserPlot::waveform, { "fs -100000 -100000 620 260", false }, session, viewState);
            expect (! offscreen.isFullScreen() && juce::Desktop::getInstance().getDisplays().getRectangleList (true).intersectsRectangle (offscreen.getBounds()));
            reopened.closeAll();
            shared.setOptions (VisualiserOptions {});
            shared.setFrozen (false);
            panel.setWindowActions ([] (auto) {}, [] (auto) { return false; });
        }
        expect (host.getBounds() == hostBounds);
        analyser.prepare (48000, juce::AudioChannelSet::quadraphonic());
        juce::AudioBuffer<float> resumed (4, 6000);
        resumed.clear();
        analyser.push (resumed, 0, resumed.getNumSamples(), analyser.beginBlock());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        bindings.find ("app.status")->setVisible (false);
        const auto stateCaptures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_VISUALIZER_CAPTURES", {});
        if (stateCaptures.isNotEmpty())
            expect (writePng (juce::File (stateCaptures).getChildFile ("state-quiet.png"), host.createComponentSnapshot (host.getLocalBounds())));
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

        if (stateCaptures.isNotEmpty())
        {
            analyser.release();
            shared.clear();
            expect (writePng (juce::File (stateCaptures).getChildFile ("state-no-device.png"), host.createComponentSnapshot (host.getLocalBounds())));
            navTools.setEnabled (false);
            expect (writePng (juce::File (stateCaptures).getChildFile ("state-disabled-tools.png"), host.createComponentSnapshot (host.getLocalBounds())));
            navTools.setEnabled (true);
            analyser.prepare (48000, juce::AudioChannelSet::quadraphonic());
        }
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

        beginTest ("Detached plots, canvas, ancillary rendering and tooltip ownership follow the detached skin context");
        if (! fallback) return;
        AudioVisualiserWindow detached (VisualiserPlot::spectrogram, shared, renderer);
        auto* other = dynamic_cast<AudioVisualiserComponent*> (detached.getContentComponent());
        if (! other) { expect (false); return; }
        SkinLayoutState detachedState;
        detached.applySkin (fallback, detachedState);
        detached.show();
        const auto foundationCanvas = fallback->compiledSkin()->tokens.find<juce::Colour> ("colors.background");
        expect (foundationCanvas && detached.getBackgroundColour() == *foundationCanvas);
        // Navigating the primary window back to Classic Deck leaves the detached Foundation canvas in place.
        expect (layout.apply (SkinLayoutEntry::listening, { 0, 0, 1240, 800 }, 1, report, WorkspaceMode::listening, detachedState, original));
        detached.applySkin (manager.sessionForListeningView (SkinLayoutEntry::listening, ListeningView::visualizer), detachedState);
        expect (foundationCanvas && detached.getBackgroundColour() == *foundationCanvas);
        auto* optionsIcon = controlAt<juce::TextButton> (*other, 5);
        expect (optionsIcon != nullptr);
        AppTooltipWindow scopedTips (detached);
        if (optionsIcon)
        {
            const bool ready = dispatchNativeFocusTestEvents (detached, 20);
            const auto tip = scopedTips.getTipFor (*optionsIcon);
            expect (ready && tip == optionsIcon->getTooltip() && optionsIcon->getTooltip().isNotEmpty(),
                    "Detached options tooltip: foreground=" + juce::String (static_cast<int> (juce::Process::isForegroundProcess()))
                        + ", peerFocused=" + juce::String (static_cast<int> (detached.getPeer()->isFocused()))
                        + ", samePeer=" + juce::String (static_cast<int> (optionsIcon->getPeer() == detached.getPeer()))
                        + ", mouseDown=" + juce::String (static_cast<int> (juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown()))
                        + ", blocked=" + juce::String (static_cast<int> (optionsIcon->isCurrentlyBlockedByAnotherModalComponent())));
            expect (scopedTips.getTipFor (panel).isEmpty());
        }

        auto conditionalSkin = std::make_shared<CompiledSkin> (*skin);
        auto& listening = conditionalSkin->layouts.at (SkinLayoutEntry::listening);
        const auto makeRoot = [] (juce::String canvas, juce::String style)
        {
            SkinLayoutNode node;
            node.nodeType = SkinLayoutNodeType::component;
            node.common.style = std::move (style);
            node.payload = SkinComponentLayout { "visualizer.view", {}, 1 };
            SkinLayoutNode root;
            root.nodeType = SkinLayoutNodeType::stack;
            root.common.style = std::move (canvas);
            root.payload = SkinStackLayout { { node } };
            return root;
        };
        listening.base = makeRoot ("surface.listeningCanvas", "visualizer.listening");
        listening.ancillaryStyles["tooltip"] = "tooltip.listening";
        listening.breakpoints.clear();
        SkinLayoutDefinition::Breakpoint narrowLive;
        narrowLive.widths.maximum = 900;
        narrowLive.stateCondition = SkinExpression::compile ("view.liveInput", skinLayoutContextTypes(), conditionalSkin->tokens,
                                                             report, "layout.json", "/when");
        narrowLive.root = makeRoot ("surface.studioCanvas", "visualizer.studio");
        narrowLive.ancillaryStyles["tooltip"] = "tooltip.studio";
        listening.breakpoints.push_back (std::move (narrowLive));
        auto conditionalSession = std::make_shared<SkinSession> (conditionalSkin, false);
        detached.setSize (864, 464);
        detached.applySkin (conditionalSession, detachedState);
        const auto light = detached.getBackgroundColour();
        const auto tooltipPixels = [&]
        {
            juce::Image img (juce::Image::ARGB, 240, 40, true);
            juce::Graphics g (img);
            other->getLookAndFeel().drawTooltip (g, "Scope", 240, 40);
            return img.getPixelAt (12, 10);
        };
        const auto lightTip = tooltipPixels();
        auto plotColour = [&]
        {
            auto& look = dynamic_cast<JuceSkinAdapter&> (other->getLookAndFeel());
            return look.controlStyleFor (*other, SkinRenderTarget::visualizer)->energyLow;
        };
        const auto lightPlot = plotColour();
        detachedState.liveInput = true;
        detached.applySkin (conditionalSession, detachedState);
        expect (detached.getBackgroundColour() != light && tooltipPixels() != lightTip && plotColour() != lightPlot);
        detached.setSize (1040, 620);
        expect (detached.getBackgroundColour() == light && tooltipPixels() == lightTip && plotColour() == lightPlot);
        detached.closeButtonPressed();
        layout.clear();

    }
};
class VisualiserHostContexts final : public juce::UnitTest
{
public:
    VisualiserHostContexts() : UnitTest ("Visualiser host contexts", "skin") {}
    void runTest() override
    {
        beginTest ("A text-only toolbar at its declared minimum displays actions, the selected surround pair and device status");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        const auto example = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("docs/skin-api/examples/CompleteThirdParty");
        if (! manager.initialise (temp.getFile(), report) || ! manager.setDeveloperDirectory (example, report)
            || ! manager.reloadDeveloperSkin (report)) { expect (false, report.toText()); return; }
        auto skin = std::make_shared<CompiledSkin> (*manager.activeSession()->compiledSkin());
        auto& textTools = skin->renderers.at ("visualizer.default");
        textTools.slotStyles.erase ("toolbar.actionIcon");
        textTools.slotStyles.erase ("toolbar.window");
        auto session = std::make_shared<SkinSession> (skin, false);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), &session->animations(),
                                                    session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        AudioVisualiserDisplay display (analyser);
        struct Plot : AudioVisualiserDisplay::Consumer { void displayChanged() override {} } plot;
        juce::Component host;
        AudioVisualiserToolbar toolbar (display, adapter);
        host.setLookAndFeel (&adapter);
        host.addAndMakeVisible (toolbar);
        const auto* descriptor = PlayerComponentCatalog::find ("visualizer.toolbar");
        toolbar.setSize (juce::roundToInt (descriptor->dimensions->minimumWidth), 32);
        toolbar.setWindowAction ("Open window", "Open the visualizer", "openWindow", [] {});
        display.setVisible (plot, true);
        for (int gap : { 8, 24 })
        {
            textTools.renderer.controlStyle->properties.at ("itemGap").value = SkinCompiledRenderValue (static_cast<double> (gap));
            for (int hz : { 48000, 192000 })
            {
                analyser.prepare (hz, juce::AudioChannelSet::create5point1());
                display.selectPair ({ 4, 5 });
                toolbar.refresh();
                toolbar.resized();
                std::vector<juce::Rectangle<int>> regions;
                juce::String geometry;
                for (auto* child : toolbar.getChildren())
                {
                    if (! child->isVisible()) continue;
                    const auto bounds = child->getBounds();
                    expect (toolbar.getLocalBounds().contains (bounds) && bounds.getHeight() == 32 && bounds.getWidth() >= 32);
                    for (const auto previous : regions) expect (! previous.intersects (bounds));
                    regions.push_back (bounds);
                    juce::String value;
                    auto target = SkinRenderTarget::label;
                    if (auto* button = dynamic_cast<juce::Button*> (child))
                    {
                        value = button->getButtonText();
                        target = dynamic_cast<juce::ToggleButton*> (button) ? SkinRenderTarget::toggleButton : SkinRenderTarget::textButton;
                    }
                    else if (auto* pair = dynamic_cast<juce::ComboBox*> (child))
                    {
                        target = SkinRenderTarget::comboBox;
                        value = pair->getText();
                        expect (pair->getNumItems() == 15 && pair->getSelectedItemIndex() == 14);
                    }
                    else if (auto* label = dynamic_cast<juce::Label*> (child))
                    {
                        value = label->getText();
                        expectWithinAbsoluteError (value.getDoubleValue() * 1000, static_cast<double> (hz), 0.1);
                        expect (label->getTooltip().contains ("Waiting for output"));
                    }
                    SkinRenderContext context;
                    context.bounds = context.contentBounds = child->getLocalBounds().toFloat();
                    context.primaryText = value;
                    if (const auto type = adapter.textStyleFor (*child, target, context))
                        expect (juce::GlyphArrangement::getStringWidth (type->font, value) <= type->bounds.getWidth(),
                                value + " must fit its actual text renderer at the public minimum");
                    geometry += value + "=" + juce::String (bounds.getWidth()) + "  ";
                }
                expectEquals (static_cast<int> (regions.size()), 5);
                logMessage ("350pt toolbar, " + juce::String (gap) + "pt requested gap: " + geometry);
            }
        }
        const auto positions = [&]
        {
            std::vector<juce::Rectangle<int>> result;
            for (auto* child : toolbar.getChildren())
                if (child->getExplicitFocusOrder() > 0) result.push_back (child->getBounds());
            return result;
        };
        const auto actions = positions();
        const auto checkStatus = [&] (const juce::String& reason)
        {
            display.setFrozen (true);
            display.setFrozen (false);
            toolbar.refresh();
            for (auto* child : toolbar.getChildren())
                if (auto* label = dynamic_cast<juce::Label*> (child); label && label->isVisible() && label->getTooltip().isNotEmpty())
                {
                    expect (label->getTooltip().contains (reason) && label->getWidth() > 0 && label->getText().isNotEmpty());
                    return;
                }
            expect (false, "The status field must remain available for its tooltip");
        };
        juce::AudioBuffer<float> pcm (6, 4096 * 256);
        pcm.clear();
        analyser.push (pcm, 0, 8192, analyser.beginBlock());
        for (int i = 0; i < 100 && analyser.snapshot().history.empty(); ++i) juce::Thread::sleep (2);
        checkStatus ("Quiet output");
        expect (positions() == actions, "Silence must leave the action group in place");
        analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
        double previous = analyser.snapshot().rawEndSeconds;
        for (int attempt = 0; attempt < 100; ++attempt)
        {
            juce::Thread::sleep (10);
            const auto next = analyser.snapshot().rawEndSeconds;
            if (previous == next) break;
            previous = next;
        }
        analyser.push (pcm, 0, 64, analyser.beginBlock());
        for (int i = 0; i < 100 && analyser.snapshot().droppedFrames == 0; ++i) juce::Thread::sleep (2);
        checkStatus ("Interrupted");
        expect (positions() == actions, "An interruption must leave the action group in place");
        analyser.release();
        checkStatus ("No output device");
        display.setVisible (plot, false);
        host.setLookAndFeel (nullptr);

        beginTest ("Fullscreen breakpoints follow the detached native peer while the other player window changes state");
        auto& layout = skin->layouts.at (SkinLayoutEntry::listening);
        const auto normal = layout.select ({ 0, 0, 1040, 700 }, 1, WorkspaceMode::listening, [] {
            SkinLayoutState state; state.listeningView = ListeningView::visualizer; return state; }()).root;
        layout.base = normal;
        layout.base.common.style = "surface.canvas";
        layout.breakpoints.clear();
        SkinLayoutDefinition::Breakpoint fullscreen;
        fullscreen.stateCondition = SkinExpression::compile ("window.fullscreen", skinLayoutContextTypes(), skin->tokens, report, "layout.json", "/when");
        fullscreen.root = normal;
        fullscreen.root.common.style = "surface.card";
        layout.breakpoints.push_back (std::move (fullscreen));
        const auto canvas = SkinLayoutHost::resolveBackdrop (*session, "surface.canvas", { 0, 0, 1040, 620 }, 1);
        const auto card = SkinLayoutHost::resolveBackdrop (*session, "surface.card", { 0, 0, 1040, 620 }, 1);
        expect (canvas != card);
        juce::DocumentWindow player ("Fixture player", canvas, juce::DocumentWindow::allButtons, false);
        player.setUsingNativeTitleBar (true);
        player.setResizable (true, true);
        player.centreWithSize (600, 300);
        player.addToDesktop();
        player.setVisible (true);
        AudioVisualiserWindow detached (VisualiserPlot::spectrum, display, renderer);
        SkinLayoutState playerState;
        const auto applyPlayerState = [&]
        {
            playerState.fullscreen = player.isFullScreen();
            detached.applySkin (session, playerState);
            detached.refreshVisibility();
        };
        const auto changeFullscreen = [&] (juce::DocumentWindow& window, bool enter)
        {
           #if JUCE_MAC
            expect (changeVisualiserFixtureFullscreen (window, enter), "The fixture native transition must complete");
           #else
            window.setFullScreen (enter);
            expect (window.isFullScreen() == enter);
           #endif
        };
        detached.show();
        const auto scale = static_cast<float> (detached.getPeer()->getPlatformScaleFactor())
            * juce::Component::getApproximateScaleFactorForComponent (&detached);
        layout.breakpoints.front().scaleFactors.minimum = scale - 0.01f;
        layout.breakpoints.front().scaleFactors.maximum = scale + 0.01f;
        changeFullscreen (player, true);
        applyPlayerState();
        expect (! detached.isFullScreen() && detached.getBackgroundColour() == canvas);
        changeFullscreen (player, false);
        applyPlayerState();
        changeFullscreen (detached, true);
        detached.refreshVisibility();
        expect (! player.isFullScreen() && detached.getBackgroundColour() == card);
        changeFullscreen (detached, false);
        detached.refreshVisibility();
        expect (detached.getBackgroundColour() == canvas);
        detached.closeButtonPressed();
        player.setVisible (false);
    }
};

class VisualiserWindowRecoveryTests final : public juce::UnitTest
{
public:
    VisualiserWindowRecoveryTests() : UnitTest ("Visualiser window recovery", "skin") {}
    void runTest() override
    {
        beginTest ("Compile a third-party skin with wide Foundation labels");
        juce::TemporaryFile temp;
        const auto root = temp.getFile();
        expect (root.createDirectory());
        SkinManager manager;
        SkinValidationReport report;
        const auto repo = juce::File (MOONWAKE_SOURCE_DIR);
        const auto package = root.getChildFile ("skin");
        expect (repo.getChildFile ("docs/skin-api/examples/CompleteThirdParty").copyDirectoryTo (package));
        const auto indexFile = package.getChildFile ("components/index.json");
        auto index = juce::JSON::parse (indexFile);
        index["label"].getDynamicObject()->setProperty ("data", "components/wide-data.json");
        expect (indexFile.replaceWithText (juce::JSON::toString (index)));
        auto label = juce::JSON::parse (repo.getChildFile ("Resources/Skins/Foundation/components/data-label.json"));
        label["layers"][0].getDynamicObject()->setProperty ("fontSize", 20);
        expect (package.getChildFile ("components/wide-data.json").replaceWithText (juce::JSON::toString (label)));
        if (! manager.initialise (root.getChildFile ("installed"), report)
            || ! manager.setDeveloperDirectory (package, report) || ! manager.reloadDeveloperSkin (report))
        {
            expect (false, report.toText());
            return;
        }
        const auto session = manager.activeSession();
        SkinRenderer renderer;
        SkinLayoutState view;
        view.listeningView = ListeningView::visualizer;
        PlayerController player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("artwork"), root.getChildFile ("cache"),
                                 MusicSourceStore (root.getChildFile ("sources.xml")));
        AudioVisualiserDisplay display (player.getVisualiser());
        beginTest ("A request before asynchronous startup restore retains saved placement on close and save");
        const auto available = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea;
        const auto bounds = juce::Rectangle<int> (462, 316).withCentre (available.getCentre());
        const auto plot = VisualiserPlot::stereo;
        PlayerAppState saved;
        auto& expected = saved.visualiserWindows[static_cast<size_t> (plot)];
        expected = { bounds.toString(), true };
        const auto archive = root.getChildFile ("state.xml"), plugins = root.getChildFile ("plugins.xml");
        juce::String error;
        expect (AppStateStore::writeAtomically (saved, archive, error), error);
        AudioVisualiserWindows windows (display, renderer);
        windows.onPlacementChanged = [&] (auto kind, const auto& next) { player.setVisualiserWindow (kind, next); };
        AudioVisualiserWindow* opened = nullptr;
        int opens = 0;
        const auto open = [&] (auto kind)
        {
            ++opens;
            opened = &windows.open (kind, player.getVisualiserWindow (kind), session, view);
        };
        bool complete = false;
        StateRestoreService restore (root.getChildFile ("artwork"));
        expect (restore.start (archive, plugins, [&] (StateRestoreResult result)
        {
            expect (player.applyPreparedState (std::move (result)));
            windows.setOpenAction (open);
            complete = true;
        }));
        windows.requestOpen (plot);
        windows.requestOpen (plot);
        expect (! windows.isOpen (plot), "Pending requests must not create a default-placement window");
        const auto timeout = juce::Time::getMillisecondCounterHiRes() + 4000;
        while (! complete && juce::Time::getMillisecondCounterHiRes() < timeout)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        expect (complete && opened && opens == 1, "Drain only explicitly requested plots once");
        if (opened)
        {
            expect (opened->getBounds() == bounds && opened->isAlwaysOnTop(), "Open with restored normal geometry and pin");
            opened->closeButtonPressed();
        }
        expect (player.saveState (archive, plugins));
        PlayerAppState reread;
        expect (AppStateStore::readFromFile (archive, reread, error), error);
        expect (reread.visualiserWindows == saved.visualiserWindows, "Closing and saving must retain the original placement");

        beginTest ("Wide Foundation axis typography keeps the entire waterfall readout at minimum client width");
        AudioVisualiserWindow history (VisualiserPlot::spectrogram, display, renderer);
        history.applySkin (session, view);
        history.show();
        auto* chart = history.getContentComponent();
        const auto* limits = history.getConstrainer();
        history.setBoundsConstrained (history.getBounds().withSize (limits->getMinimumWidth(), 320));
        const int before = history.getWidth();
        auto options = display.options();
        options.spectrogram = SpectrogramMode::waterfall;
        options.historySeconds = 60;
        options.historyFrequency = { VisualiserScale::logarithmic, 20000, 120 };
        display.setOptions (options);
        const int minimum = history.getWidth();
        const auto footerPixels = [&]
        {
            const auto img = chart->createComponentSnapshot (chart->getLocalBounds());
            int count = 0;
            for (int y = img.getHeight() - 40; y < img.getHeight() - 8; ++y)
            {
                const auto bg = img.getPixelAt (15, y);
                for (int x = 25; x < img.getWidth() - 12; ++x)
                    if (std::abs (img.getPixelAt (x, y).getBrightness() - bg.getBrightness()) > 0.18f) ++count;
            }
            return count;
        };
        const int compact = footerPixels();
        history.setBoundsConstrained (history.getBounds().withWidth (1100));
        const int full = footerPixels();
        logMessage ("Waterfall client " + juce::String (before) + " to " + juce::String (minimum)
            + " pt; minimum and 1100pt footer ink " + juce::String (compact) + "/" + juce::String (full));
        expect (minimum > before, "The mode change must grow the current minimum window");
        expect (full > 500 && std::abs (compact - full) <= full / 50, "All glyphs must render at both widths");
        options.historySeconds = 5;
        display.setOptions (options);
        const int shortHistory = limits->getMinimumWidth();
        options.historyFrequency.levelRange = 60;
        display.setOptions (options);
        const int shortRange = limits->getMinimumWidth();
        expect (shortRange < shortHistory && shortHistory < minimum, "Each shorter readout changes the same waterfall's limit");
        expectEquals (history.getWidth(), 1100); // Updating the lower limit preserves the user's larger width.
       #if JUCE_MAC
        beginTest ("Fullscreen title drag following a plot rotation leaves the camera fixed");
        history.toFront (true);
        chart->getChildComponent (0)->grabKeyboardFocus();
        expect (dispatchNativeFocusTestEvents (history, 30), "Focus the shown test window before switching Spaces");
        expect (changeVisualiserFixtureFullscreen (history, true));
        const auto drag = [&] (juce::Point<float> from, juce::Point<float> to)
        {
            const auto when = juce::Time::getCurrentTime();
            const auto event = [&] (auto point, bool moved)
            {
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), point,
                    juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, chart, chart, when, from, when, 1, moved);
            };
            chart->mouseDown (event (from, false));
            chart->mouseDrag (event (to, true));
        };
        const auto initial = display.options().waterfallCamera;
        drag ({ 150, 160 }, { 210, 185 });
        const auto rotated = display.options().waterfallCamera;
        expect (rotated != initial);
        drag ({ 180, 15 }, { 200, 24 });
        expect (display.options().waterfallCamera == rotated, "Title drag reused the preceding plot gesture");
        expect (changeVisualiserFixtureFullscreen (history, false));
       #endif
        history.closeButtonPressed();
    }
};
static VisualiserWindowRecoveryTests visualiserWindowRecoveryTests;

static VisualiserHostContexts visualiserHostContexts;
static AudioVisualiserComponentTests audioVisualiserComponentTests;
}
