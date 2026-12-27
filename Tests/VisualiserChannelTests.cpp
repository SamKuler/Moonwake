#include "ui/AudioVisualiserComponent.h"
#include "audio/SourceMonitor.h"
#include "fixtures/TestComponentPeer.h"
#include "skin/SkinManager.h"
#include "state/VisualiserPreferences.h"
#include "ui/VisualiserWaterfall.h"

namespace
{
struct ChannelObserver final : AudioVisualiserDisplay::Consumer { void displayChanged() override {} };
juce::AudioBuffer<float> channelSignal (int channels)
{
    juce::AudioBuffer<float> signal (channels, 8192);
    for (int channel = 0; channel < channels; ++channel)
        for (int sample = 0; sample < signal.getNumSamples(); ++sample)
            signal.setSample (channel, sample, static_cast<float> ((0.2 + channel * 0.03)
                * std::sin (juce::MathConstants<double>::twoPi * (channel + 1) * 375 * sample / 48000.0)));
    return signal;
}
void awaitChannelFrame (AudioVisualiserDisplay& display, AudioVisualiserFeed& feed)
{
    const auto deadline = juce::Time::getMillisecondCounter() + 1000;
    do { juce::Thread::sleep (1); feed.poll(); }
    while ((display.history().empty() || display.snapshot().rawEndSeconds * display.snapshot().sampleRate + 1.5
                < static_cast<double> (display.snapshot().nextInputSample - display.snapshot().streamStartSample))
           && juce::Time::getMillisecondCounter() < deadline);
}
}
class VisualiserChannelTests final : public juce::UnitTest
{
public:
    VisualiserChannelTests() : UnitTest ("Visualiser channel displays", "audio") {}
    void runTest() override
    {
        beginTest ("Concurrent source and Master displays isolate histories, channel pairs, freeze and peak tokens");
        {
            SourceMonitor source;
            source.prepare (48000);
            AudioVisualiser master;
            master.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (master, &source.visualiser());
            AudioVisualiserDisplay live (feed), held (feed), surround (feed);
            ChannelObserver first, second, third;
            auto options = live.options();
            options.peakHold = true;
            options.stereo = StereoMode::polarSample;
            live.setOptions (options);
            surround.selectPair ({ 4, 5 });
            live.setVisible (first, true);
            held.setVisible (second, true);
            surround.setVisible (third, true);
            const auto pushSource = [&] (const juce::AudioBuffer<float>& pcm, OutputLayout layout)
            {
                source.beginBlock();
                source.pushInput (pcm, 0, pcm.getNumSamples(), layout);
                source.endBlock();
            };
            auto mix = channelSignal (2);
            mix.applyGain (0.25f);
            const auto original = channelSignal (6);
            pushSource (original, OutputLayout::fiveOne);
            expect (master.beginBlock() != 0 && source.visualiser().beginBlock() == 0);
            master.push (mix, 0, mix.getNumSamples(), master.beginBlock());
            awaitChannelFrame (live, feed);
            expect (! live.history().empty() && ! surround.snapshot().inputAvailable);
            const auto maximum = [] (const auto& values) { return *std::max_element (values.begin(), values.end()); };
            const auto masterPeak = maximum (live.peakSpectrum());
            expect (masterPeak > 0 && maximum (live.polarHistory().levels()) > 0);
            held.setFrozen (true);
            live.clear();
            master.push (mix, 0, mix.getNumSamples(), master.beginBlock());
            awaitChannelFrame (live, feed);
            const auto* frozenMaster = &held.snapshot();
            surround.selectTap (VisualiserTap::input);
            expect (master.beginBlock() != 0 && source.visualiser().beginBlock() != 0);
            expect (surround.snapshot().inputAvailable && surround.availableChannels().size() == 6);
            expect (live.availableChannels().size() == 2 && ! live.history().empty());
            expect (live.tap() == VisualiserTap::output && &held.snapshot() == frozenMaster);
            pushSource (original, OutputLayout::fiveOne);
            awaitChannelFrame (surround, feed);
            expect (! surround.raw().empty());
            if (! surround.raw().empty())
                expectWithinAbsoluteError (surround.raw().back()[1], original.getSample (5, original.getNumSamples() - 1), 1.e-6f);
            expectWithinAbsoluteError (maximum (live.peakSpectrum()), masterPeak, 1.e-5f);
            live.selectTap (VisualiserTap::input);
            expect (master.snapshot().peakHolds.empty());
            expect (&held.snapshot() == frozenMaster && held.isFrozen() && held.tap() == VisualiserTap::output);
            expect (live.availableChannels().size() == 6 && ! surround.history().empty());
            pushSource (original, OutputLayout::fiveOne);
            awaitChannelFrame (live, feed);
            expectWithinAbsoluteError (maximum (live.peakSpectrum()), masterPeak * 16, 1.e-5f);
            expect (readVisualiserPreferences (storeVisualiserPreferences (live.options())) == live.options());
            held.setFrozen (false);
            expect (&held.snapshot() != &live.snapshot() && held.availableChannels().size() == 2);
            held.selectTap (VisualiserTap::input);
            expect (&held.snapshot() == &live.snapshot());
            expect (master.beginBlock() == 0 && source.visualiser().beginBlock() != 0);
            live.clear();
            expect (! held.history().empty() && ! surround.history().empty());
            pushSource (channelSignal (1), OutputLayout::mono);
            awaitChannelFrame (live, feed);
            expect (live.signalCount() == 1 && live.availableChannels().size() == 1 && ! live.raw().empty());
            expect (! surround.snapshot().inputAvailable && surround.raw().empty());
            live.selectTap (VisualiserTap::output);
            expect (master.beginBlock() != 0 && source.visualiser().beginBlock() != 0);
            expect (source.visualiser().snapshot().peakHolds.empty());
            expect (live.availableChannels().size() == 2 && held.availableChannels().size() == 1);
            expect (surround.options().input.pair == VisualiserChannelPair { 4, 5 });
            live.clear();
            mix.clear();
            master.push (mix, 0, mix.getNumSamples(), master.beginBlock());
            awaitChannelFrame (live, feed);
            expect (! live.history().empty() && juce::exactlyEqual (maximum (live.peakSpectrum()), 0.f));
            expectEquals (live.snapshot().peakHolds.size(), size_t { 1 });
            live.setVisible (first, false);
            expect (master.beginBlock() == 0 && source.visualiser().beginBlock() != 0);
            held.setVisible (second, false);
            surround.setVisible (third, false);
            expect (master.beginBlock() == 0 && source.visualiser().beginBlock() == 0);
        }
        beginTest ("Monitor follows device channels while Input and Master retain their own samples and peaks");
        {
            AudioVisualiser master, source, monitor;
            master.prepare (48000, toAudioChannelSet (OutputLayout::sevenOneTwo));
            source.prepare (48000, toAudioChannelSet (OutputLayout::fiveOne));
            monitor.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (master, &source, &monitor);
            AudioVisualiserDisplay mix (feed), original (feed), device (feed);
            ChannelObserver a, b, c;
            mix.selectPair ({ 8, 9 });
            original.selectTap (VisualiserTap::input);
            auto options = device.options();
            options.tap = VisualiserTap::monitor;
            options.peakHold = true;
            device.setOptions (options);
            mix.setVisible (a, true);
            original.setVisible (b, true);
            device.setVisible (c, true);

            const auto surround = channelSignal (10);
            auto rendered = channelSignal (2);
            rendered.applyGain (0.125f);
            master.push (surround, 0, surround.getNumSamples(), master.beginBlock());
            source.push (surround, 0, surround.getNumSamples(), source.beginBlock());
            monitor.push (rendered, 0, rendered.getNumSamples(), monitor.beginBlock());
            awaitChannelFrame (mix, feed);
            awaitChannelFrame (original, feed);
            awaitChannelFrame (device, feed);
            expect (mix.availableChannels().size() == 10 && original.availableChannels().size() == 6
                    && device.availableChannels().size() == 2);
            expect (! mix.raw().empty() && ! original.raw().empty() && ! device.raw().empty());
            if (! mix.raw().empty() && ! original.raw().empty() && ! device.raw().empty())
            {
                const int last = rendered.getNumSamples() - 1;
                expectWithinAbsoluteError (mix.raw().back()[1], surround.getSample (9, last), 1.e-6f);
                expectWithinAbsoluteError (original.raw().back()[1], surround.getSample (1, last), 1.e-6f);
                expectWithinAbsoluteError (device.raw().back()[1], rendered.getSample (1, last), 1.e-6f);
            }
            expect (device.snapshot().peakHolds.size() == 1 && original.snapshot().peakHolds.empty());
            expect (&device.snapshot() == &feed.snapshot (VisualiserTap::monitor));

            original.setFrozen (true);
            const auto* held = &original.snapshot();
            device.clear();
            device.selectTap (VisualiserTap::input);
            expect (monitor.beginBlock() == 0 && monitor.snapshot().peakHolds.empty());
            expect (! device.history().empty() && source.snapshot().peakHolds.size() == 1);
            mix.selectTap (VisualiserTap::monitor);
            expect (master.beginBlock() == 0 && monitor.beginBlock() != 0);
            expect (! mix.snapshot().inputAvailable && mix.raw().empty());
            monitor.prepare (48000, toAudioChannelSet (OutputLayout::sevenOneTwo));
            feed.poll();
            expect (mix.snapshot().inputAvailable && mix.availablePair() == VisualiserChannelPair { 8, 9 });
            monitor.release();
            feed.poll();
            expect (mix.tap() == VisualiserTap::monitor && mix.availableChannels().isEmpty());
            expect (&original.snapshot() == held && ! device.history().empty());
            mix.setVisible (a, false);
            original.setVisible (b, false);
            device.setVisible (c, false);
        }
        beginTest ("An absent analyser falls back to Master without losing the saved tap");
        {
            AudioVisualiser master, monitor;
            master.prepare (48000, toAudioChannelSet (OutputLayout::fiveOne));
            monitor.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (master, nullptr, &monitor);
            AudioVisualiserDisplay display (feed);
            ChannelObserver observer;
            display.selectTap (VisualiserTap::input);
            display.setVisible (observer, true);
            expect (display.tap() == VisualiserTap::output && display.options().tap == VisualiserTap::input);
            expect (display.availableChannels().size() == 6 && monitor.beginBlock() == 0);
            display.selectTap (VisualiserTap::monitor);
            expect (display.availableChannels().size() == 2 && master.beginBlock() == 0 && monitor.beginBlock() != 0);
            display.setVisible (observer, false);
            expect (monitor.beginBlock() == 0);
        }
        beginTest ("Independent panels retain actual channel pairs across stereo and surround layouts");
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            AudioVisualiser analyser;
            analyser.prepare (48000, toAudioChannelSet (layout));
            AudioVisualiserFeed feed (analyser);
            AudioVisualiserDisplay first (feed), last (feed);
            ChannelObserver a, b;
            first.setVisible (a, true); last.setVisible (b, true);
            const auto count = getChannelCount (layout);
            last.selectPair ({ count - 2, count - 1 });
            auto signal = channelSignal (count);
            analyser.push (signal, 0, signal.getNumSamples(), analyser.beginBlock());
            awaitChannelFrame (last, feed);
            expect (first.snapshot().pair == VisualiserChannelPair { 0, 1 });
            expect (last.snapshot().pair == VisualiserChannelPair { count - 2, count - 1 });
            expect (first.snapshot().inputAvailable && last.snapshot().inputAvailable);
            expectEquals (last.signalLabel (1), last.snapshot().channelLabels[count - 1]);
            expect (! first.raw().empty() && ! last.raw().empty());
            if (! first.raw().empty() && ! last.raw().empty())
            {
                expectWithinAbsoluteError (first.raw().back()[0], signal.getSample (0, signal.getNumSamples() - 1), 1.e-6f);
                expectWithinAbsoluteError (last.raw().back()[1], signal.getSample (count - 1, signal.getNumSamples() - 1), 1.e-6f);
            }
            first.setFrozen (true);
            const auto* held = &first.snapshot();
            last.clear();
            expect (&first.snapshot() == held && ! first.history().empty() && last.history().empty());
            auto next = last.options(); next.input.mode = VisualiserChannelMode::side; last.setOptions (next);
            expect (first.isFrozen() && &first.snapshot() == held && first.options().input.mode == VisualiserChannelMode::leftRight);
            first.setVisible (a, false); last.setVisible (b, false);
        }
        beginTest ("LR, MS and individual modes expose separate signals and spatial plots request the original pair");
        {
            AudioVisualiser analyser; analyser.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (analyser);
            std::array<std::unique_ptr<AudioVisualiserDisplay>, 6> displays;
            std::array<ChannelObserver, 6> views;
            for (size_t i = 0; i < displays.size(); ++i)
            {
                displays[i] = std::make_unique<AudioVisualiserDisplay> (feed);
                auto options = displays[i]->options(); options.input.mode = static_cast<VisualiserChannelMode> (i); options.peakHold = true;
                options.separateSpectrumChannels = true;
                displays[i]->setOptions (options); displays[i]->setVisible (views[i], true);
            }
            auto signal = channelSignal (2);
            analyser.push (signal, 0, signal.getNumSamples(), analyser.beginBlock());
            awaitChannelFrame (*displays.back(), feed);
            const auto left = signal.getSample (0, signal.getNumSamples() - 1), right = signal.getSample (1, signal.getNumSamples() - 1);
            const std::array expected { left, (left + right) * 0.5f, left, right, (left + right) * 0.5f, (left - right) * 0.5f };
            for (size_t i = 0; i < displays.size(); ++i)
            {
                expectEquals (displays[i]->signalCount(), i < 2 ? 2 : 1);
                expectEquals (displays[i]->snapshot().nextInputSample, displays.back()->snapshot().nextInputSample);
                expectWithinAbsoluteError (displays[i]->snapshot().rawEndSeconds, displays.back()->snapshot().rawEndSeconds, 1.e-9);
                expect (! displays[i]->raw().empty());
                if (! displays[i]->raw().empty()) expectWithinAbsoluteError (displays[i]->raw().back()[0], expected[i], 1.e-6f);
            }
            expectEquals (displays[1]->signalLabel (0), juce::String ("M"));
            expectEquals (displays[1]->signalLabel (1), juce::String ("S"));
            if (! displays[1]->raw().empty()) expectWithinAbsoluteError (displays[1]->raw().back()[1], (left - right) * 0.5f, 1.e-6f);
            const auto peakBin = [] (std::span<const float> levels) { return std::max_element (levels.begin(), levels.end()) - levels.begin(); };
            expect (peakBin (displays[0]->spectrum (0)) != peakBin (displays[0]->spectrum (1)));
            expect (peakBin (displays[0]->peakSpectrum (0)) != peakBin (displays[0]->peakSpectrum (1)));
            displays[1]->setFrozen (true); displays[1]->setSpatial (true);
            expect (displays[1]->isFrozen() && displays[1]->snapshot().inputMode == VisualiserChannelMode::leftRight);
            expect (displays[1]->options().input.mode == VisualiserChannelMode::midSide);
            displays[1]->setSpatial (false);
            expect (displays[1]->isFrozen() && displays[1]->snapshot().inputMode == VisualiserChannelMode::midSide);
            for (size_t i = 0; i < displays.size(); ++i) displays[i]->setVisible (views[i], false);
        }
        beginTest ("Unavailable surround selections survive smaller device layouts without choosing different speakers");
        {
            AudioVisualiser analyser; analyser.prepare (48000, toAudioChannelSet (OutputLayout::sevenOneTwo));
            AudioVisualiserFeed feed (analyser); AudioVisualiserDisplay display (feed); ChannelObserver view;
            display.setVisible (view, true); display.selectPair ({ 8, 9 });
            analyser.prepare (48000, juce::AudioChannelSet::stereo()); feed.poll();
            expect (display.options().input.pair == VisualiserChannelPair { 8, 9 } && display.snapshot().pair == VisualiserChannelPair { 8, 9 });
            expect (! display.snapshot().inputAvailable && display.history().empty() && display.raw().empty());
            analyser.prepare (48000, toAudioChannelSet (OutputLayout::sevenOneTwo)); feed.poll();
            expect (display.snapshot().inputAvailable && display.snapshot().pair == VisualiserChannelPair { 8, 9 });
            display.setVisible (view, false);
        }
        beginTest ("Channel modes render offscreen and preserve their held frame across resizing");
        juce::TemporaryFile temp; SkinManager manager; SkinValidationReport report;
        if (! manager.initialise (temp.getFile(), report)) { expect (false, report.toText()); return; }
        const auto session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        { return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style), &session->animations(), session.get(), false, session.get() }; }, renderer);
        AudioVisualiser analyser; analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser); AudioVisualiserDisplay display (feed);
        TestUiRoot host;
        AudioVisualiserComponent panel (display, adapter, VisualiserPlot::spectrogram);
        host.setLookAndFeel (&adapter); host.addAndMakeVisible (panel); host.setSize (680, 420); panel.setBounds (host.getLocalBounds());
        // TestUiRoot::createNewPeer returns TestComponentPeer with no native handle.
        host.addToDesktop (0); host.setVisible (true); panel.refreshVisibility();
        expect (host.getPeer()->getNativeHandle() == nullptr);
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_CHANNEL_CAPTURES", {});
        for (auto plot : visualiserPlots)
        for (int mode = 0; mode < (plot == VisualiserPlot::stereo ? 1 : 6); ++mode)
        {
            panel.setPlot (plot);
            auto options = display.options(); options.input.mode = static_cast<VisualiserChannelMode> (mode); options.historySeconds = 5;
            display.setOptions (options);
            auto signal = channelSignal (2); analyser.push (signal, 0, signal.getNumSamples(), analyser.beginBlock()); awaitChannelFrame (display, feed);
            expect (! display.history().empty());
            display.setFrozen (true); const auto* held = &display.snapshot(); panel.setSize (620, 360);
            expect (&display.snapshot() == held && display.isFrozen() && ! display.history().empty());
            const auto image = panel.createComponentSnapshot (panel.getLocalBounds()); expect (image.isValid());
            const auto saveCapture = [&] (const juce::Image& capture, const juce::String& suffix)
            {
                if (captures.isEmpty()) return;
                const juce::File directory (captures); directory.createDirectory();
                const auto file = directory.getChildFile ("plot-" + juce::String (static_cast<int> (plot)) + "-mode-"
                    + juce::String (mode) + suffix + ".png");
                auto output = file.createOutputStream();
                expect (output && output->setPosition (0) && output->truncate().wasOk() && juce::PNGImageFormat().writeImageToStream (capture, *output));
            };
            saveCapture (image, {});
            if (mode < 2 && plot != VisualiserPlot::stereo)
            {
                auto alternate = display.options();
                if (plot == VisualiserPlot::spectrogram) alternate.spectrogram = SpectrogramMode::waterfall;
                if (plot == VisualiserPlot::spectrum) alternate.spectrum = SpectrumMode::bars;
                if (plot == VisualiserPlot::waveform) alternate.waveform = WaveformMode::scope;
                display.setOptions (alternate);
                const auto variant = panel.createComponentSnapshot (panel.getLocalBounds());
                int changedSignalPixels = 0;
                for (int y = 60; y < image.getHeight() - 50; ++y)
                    for (int x = 80; x < image.getWidth() - 20; ++x)
                        if (image.getPixelAt (x, y) != variant.getPixelAt (x, y)) ++changedSignalPixels;
                expect (changedSignalPixels > 20, "The alternate renderer changes the signal drawing within the plot");
                saveCapture (variant, "-alternate");
                display.setOptions (options);
            }
            display.setFrozen (false);
        }
        beginTest ("Spectrum menu edits discrete bands without changing the resolution of a frozen curve");
        panel.setPlot (VisualiserPlot::spectrum);
        display.setFrozen (true);
        const auto select = [&] (juce::StringRef title, juce::StringRef subItem = "")
        {
            auto menu = panel.createSettingsMenu();
            juce::PopupMenu::MenuItemIterator entries (menu);
            while (entries.next())
            {
                const auto& item = entries.getItem();
                if (item.text != title || ! item.isEnabled) continue;
                if (item.subMenu)
                {
                    juce::PopupMenu::MenuItemIterator children (*item.subMenu);
                    while (children.next())
                    {
                        const auto& child = children.getItem();
                        if (child.text != subItem || ! child.isEnabled || ! child.action) continue;
                        child.action();
                        return true;
                    }
                }
                else if (item.action) { item.action(); return true; }
            }
            return false;
        };
        expect (select ("Frequency scale", "Mel"));
        expect (! select ("Frequency bands", "32"));
        expect (select ("Discrete bands") && select ("Frequency bands", "32"));
        expectEquals (display.spectrum().size(), size_t { 32 });
        expect (select ("Continuous curve") && ! select ("Frequency bands", "128"));
        expectEquals (display.spectrum().size(), size_t { 1024 });
        expect (select ("Band measurement", "RMS") && display.options().spectrumFrequency.measure == BandMeasure::rms);
        expect (select ("Discrete bands") && display.spectrum().size() == 32);
        panel.setPlot (VisualiserPlot::spectrogram);
        expect (select ("Band measurement", "Peak") && display.options().historyFrequency.measure == BandMeasure::peak);
        expect (select ("History", "8 s") && display.options().historySeconds == 8);
        expect (select ("3D waterfall") && select ("View angle", "Time across"));
        expect (display.options().waterfallCamera.yaw < -1.5f && display.options().waterfallCamera.pitch > 0);
        expect (display.options().spectrumFrequency.measure == BandMeasure::rms);
        panel.setPlot (VisualiserPlot::waveform);
        expect (select ("Overview") && select ("Detection method", "RMS") && display.options().waveformRms);
        expect (select ("Sample scope") && ! select ("Detection method", "Peak"));
        panel.setPlot (VisualiserPlot::stereo);
        expect (select ("Polar Level") && select ("Detection method", "Envelope")
                && display.options().polarDetection == PolarDetection::envelope);
        expect (select ("Radius scale", "Linear (dBFS)") && display.options().polarScale == PolarScale::linear);
        expect (select ("Polar Sample") && ! select ("Detection method", "Peak"));
        expect (! select ("Radius scale", "Relative") && display.options().polarScale == PolarScale::linear);
        expect (display.options().autoTraceScale());
        expect (select ("Scale", "Absolute") && ! display.options().autoTraceScale());
        expect (select ("Vectorscope (M / S)") && display.options().autoTraceScale());
        expectEquals (display.options().tracePersistenceMs(), 900);
        expect (select ("Persistence (half-life)", "100 ms") && display.options().tracePersistenceMs() == 100);
        expect (select ("Scale", "Absolute") && ! display.options().autoTraceScale());
        expect (select ("Polar Sample") && ! display.options().autoTraceScale());
        expectEquals (display.options().tracePersistenceMs(), 450);
        expect (select ("Scale", "Auto") && display.options().autoTraceScale());
        expect (display.options().midSideScale == TraceScale::absolute);
        expect (select ("Persistence (half-life)", "250 ms") && display.options().persistenceMs == 250);
        expectEquals (display.options().midSidePersistenceMs, 100);
        expect (select ("Relative level fan") && select ("Detection method", "RMS") && display.options().fanMeasure == FanMeasure::rms);
        expect (! select ("Scale", "Absolute"));
        expect (select ("Observation window", "100 ms") && display.observationMs() == 100);
        expect (select ("XY (L / R)") && display.options().autoTraceScale());
        expect (select ("Scale", "Absolute") && ! display.options().autoTraceScale());
        expect (select ("Observation window", "50 ms") && display.observationMs() == 50);
        expect (select ("Polar Sample") && display.options().autoTraceScale());
        expect (select ("Correlation window", "80 ms") && display.observationMs() == 80);
        expect (display.isFrozen());
        host.setVisible (false); panel.refreshVisibility(); host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
static VisualiserChannelTests visualiserChannelTests;

class VisualiserPaletteIsolationTests final : public juce::UnitTest
{
public:
    VisualiserPaletteIsolationTests() : UnitTest ("Visualiser palette isolation", "skin") {}
    void runTest() override
    {
        beginTest ("Recolouring one same-input spectrogram preserves the other image, history and palette");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (temp.getFile(), report)) { expect (false, report.toText()); return; }
        const auto session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser);
        AudioVisualiserDisplay first (feed), second (feed);
        auto firstOptions = first.options(); firstOptions.historySeconds = 5;
        auto secondOptions = firstOptions; secondOptions.palettes[0] = SignalPalette::viridis;
        first.setOptions (firstOptions); second.setOptions (secondOptions);
        TestUiRoot host;
        AudioVisualiserComponent firstPlot (first, adapter, VisualiserPlot::spectrogram), secondPlot (second, adapter, VisualiserPlot::spectrogram);
        host.setLookAndFeel (&adapter);
        host.addAndMakeVisible (firstPlot); host.addAndMakeVisible (secondPlot);
        host.setSize (1240, 360);
        firstPlot.setBounds (0, 0, 620, 360); secondPlot.setBounds (620, 0, 620, 360);
        host.addToDesktop (0); host.setVisible (true);
        firstPlot.refreshVisibility(); secondPlot.refreshVisibility();
        expect (host.getPeer()->getNativeHandle() == nullptr);
        auto signal = channelSignal (2);
        for (int block = 0; block < 24; ++block)
        {
            analyser.push (signal, 0, signal.getNumSamples(), analyser.beginBlock());
            awaitChannelFrame (second, feed);
        }
        expect (first.history().size() > 100 && &first.snapshot() == &second.snapshot());
        const auto fingerprint = [] (juce::Component& component)
        {
            const auto image = component.createComponentSnapshot (component.getLocalBounds());
            juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readOnly);
            uint64_t value = 1469598103934665603ULL;
            for (int y = 0; y < pixels.height; ++y)
                for (int x = 0; x < pixels.width; ++x)
                    value = (value ^ pixels.getPixelColour (x, y).getARGB()) * 1099511628211ULL;
            return value;
        };
        const auto otherImage = fingerprint (secondPlot);
        const auto epoch = second.snapshot().epoch;
        const auto rows = second.history().size();
        const auto firstBins = second.history().front().spectrum;
        const auto end = second.history().back().seconds;
        for (int state = 0; state < 4; ++state)
        {
            first.setFrozen ((state & 1) != 0);
            second.setFrozen ((state & 1) != 0);
            const bool hidden = state >= 2;
            const auto before = fingerprint (firstPlot);
            if (hidden) { secondPlot.setVisible (false); secondPlot.refreshVisibility(); }
            firstOptions.palettes[0] = state % 2 == 0 ? SignalPalette::ice : SignalPalette::ember;
            first.setOptions (firstOptions);
            expectEquals (first.history().size(), rows);
            expectEquals (second.history().size(), rows);
            expectEquals (second.snapshot().epoch, epoch);
            expectWithinAbsoluteError (second.history().back().seconds, end, 1.e-9);
            expect (second.history().front().spectrum == firstBins && second.options() == secondOptions);
            expect (second.isFrozen() == ((state & 1) != 0));
            if (hidden) { secondPlot.setVisible (true); secondPlot.refreshVisibility(); }
            expect (fingerprint (firstPlot) != before, "The selected spectrogram is recoloured from its existing history");
            expectEquals (fingerprint (secondPlot), otherImage, "The other spectrogram retains every rendered pixel");
        }

        beginTest ("A palette edit while both plots are hidden preserves their history after collection resumes");
        first.setFrozen (false); second.setFrozen (false);
        host.getPeer()->setVisible (false);
        firstPlot.refreshVisibility(); secondPlot.refreshVisibility();
        expectEquals (feed.visibleConsumers(), size_t { 0 });
        firstOptions.palettes[0] = SignalPalette::inferno;
        first.setOptions (firstOptions);
        host.getPeer()->setVisible (true);
        firstPlot.refreshVisibility(); secondPlot.refreshVisibility();
        expectEquals (second.history().size(), rows);
        expectEquals (second.snapshot().epoch, epoch);
        expectWithinAbsoluteError (second.history().back().seconds, end, 1.e-9);
        expectEquals (fingerprint (secondPlot), otherImage);
        expect (second.options() == secondOptions);

        beginTest ("Recolouring retains measured history through a bounded capture overflow");
        juce::AudioBuffer<float> flood (2, AudioVisualiserSnapshot::fftSize * 256);
        flood.clear();
        analyser.push (flood, 0, flood.getNumSamples(), analyser.beginBlock());
        double previous = analyser.snapshot().rawEndSeconds;
        for (int attempt = 0; attempt < 100; ++attempt)
        {
            juce::Thread::sleep (10);
            const auto next = analyser.snapshot().rawEndSeconds;
            if (juce::exactlyEqual (next, previous)) break;
            previous = next;
        }
        firstOptions.palettes[0] = SignalPalette::violet;
        first.setOptions (firstOptions);
        analyser.push (signal, 0, signal.getNumSamples(), analyser.beginBlock());
        awaitChannelFrame (second, feed);
        expect (second.snapshot().droppedFrames > 0, "The fixture reaches an actual FIFO discontinuity");
        expectEquals (second.snapshot().epoch, epoch);
        expect (second.history().size() > rows && second.history().front().spectrum == firstBins);
        expect (second.options() == secondOptions && first.options().palettes[0] == SignalPalette::violet);
        const auto afterGap = fingerprint (secondPlot);
        firstOptions.palettes[0] = SignalPalette::phosphor;
        first.setOptions (firstOptions);
        expectEquals (fingerprint (secondPlot), afterGap, "A later palette edit preserves the other chart's discontinuity rendering");
        host.setVisible (false); firstPlot.refreshVisibility(); secondPlot.refreshVisibility();
        host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
static VisualiserPaletteIsolationTests visualiserPaletteIsolationTests;


class VisualiserSpectrogramSeamTests final : public juce::UnitTest
{
public:
    VisualiserSpectrogramSeamTests() : UnitTest ("Visualiser spectrogram continuity", "skin") {}
    void runTest() override
    {
        beginTest ("Continuous history has identical pixels before and after rebuilding a wrapped raster");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (temp.getFile(), report)) { expect (false, report.toText()); return; }
        const auto session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser);
        AudioVisualiserDisplay display (feed);
        auto options = display.options();
        options.historySeconds = 5;
        options.palettes[0] = SignalPalette::inferno;
        display.setOptions (options);
        TestUiRoot host;
        AudioVisualiserComponent plot (display, adapter, VisualiserPlot::spectrogram);
        host.setLookAndFeel (&adapter); host.addAndMakeVisible (plot);
        host.setSize (620, 360); plot.setBounds (host.getLocalBounds());
        host.addToDesktop (0); host.setVisible (true); plot.refreshVisibility();
        expect (host.getPeer()->getNativeHandle() == nullptr);
        const auto signal = channelSignal (2);
        const auto append = [&]
        {
            analyser.push (signal, 0, signal.getNumSamples(), analyser.beginBlock());
            awaitChannelFrame (display, feed);
        };
        for (int block = 0; block < 40; ++block) append();
        expect (display.history().size() > 150);
        expectEquals (display.snapshot().droppedFrames, uint64_t { 0 });
        const auto path = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_SEAM_CAPTURES", {});
        const auto saveCapture = [&] (const juce::Image& image, const juce::String& name)
        {
            if (path.isEmpty()) return;
            const juce::File directory (path); directory.createDirectory();
            auto output = directory.getChildFile (name + ".png").createOutputStream();
            expect (output && output->setPosition (0) && output->truncate().wasOk()
                    && juce::PNGImageFormat().writeImageToStream (image, *output));
        };
        struct Size { int width; float scale; };
        const std::array sizes { Size { 620, 1.f }, Size { 1240, 2.f }, Size { 2293, 1.5f } };
        for (const bool separate : { false, true })
        for (const auto size : sizes)
        {
            options.separateSpectrogramChannels = separate; display.setOptions (options);
            host.setSize (size.width, 360); plot.setBounds (host.getLocalBounds());
            append();
            const auto before = plot.createComponentSnapshot (plot.getLocalBounds(), true, size.scale);
            const auto rows = display.history().size();
            plot.setVisible (false); plot.refreshVisibility();
            plot.setVisible (true); plot.refreshVisibility();
            expectEquals (display.history().size(), rows);
            const auto after = plot.createComponentSnapshot (plot.getLocalBounds(), true, size.scale);
            int different = 0;
            for (int y = 0; y < before.getHeight(); ++y)
                for (int x = 0; x < before.getWidth(); ++x)
                    if (before.getPixelAt (x, y) != after.getPixelAt (x, y)) ++different;
            expectEquals (different, 0, "Wrapped history differs at " + juce::String (size.width)
                + " points / " + juce::String (size.scale) + " scale / " + (separate ? "separate" : "combined"));
            const auto suffix = juce::String (size.width) + (separate ? "-separate" : "");
            saveCapture (before, "wrapped-" + suffix);
            saveCapture (after, "rebuilt-" + suffix);
        }

        beginTest ("Transients follow the sample cursor across partial hops, ring wrap and two-row updates");
        analyser.reset();
        options.separateSpectrogramChannels = false;
        options.palettes[0] = SignalPalette::monochrome;
        options.historyFrequency.levelRange = 120;
        display.setOptions (options);
        constexpr int hop = 48000 / AudioVisualiserSnapshot::framesPerSecond;
        const int window = options.historySeconds * AudioVisualiserSnapshot::framesPerSecond;
        // Start one hop before wrap. Separate impulses sample different alignments
        // of the same FFT window with the device pixel grid.
        const int start = AudioVisualiserSnapshot::fftSize + (2 * window - 2) * hop;
        constexpr std::array offsets { 0, hop / 4, 3 * hop / 4, hop, 7 * hop / 4, 3 * hop };
        juce::AudioBuffer<float> pcm (2, start + static_cast<int> (sizes.size()) * offsets.back());
        pcm.clear();
        constexpr int pulseCount = 7, spacing = 7 * hop;
        for (int pulse = 0; pulse < pulseCount; ++pulse)
        for (int channel = 0; channel < 2; ++channel)
            pcm.setSample (channel, start - window / 2 * hop + (pulse - pulseCount / 2) * spacing, 1.f);
        int sent = 0;
        const auto advanceTo = [&] (int sample)
        {
            while (sent < sample)
            {
                const int count = std::min (sample - sent, 32000);
                analyser.push (pcm, sent, count, analyser.beginBlock());
                sent += count;
                awaitChannelFrame (display, feed);
            }
        };
        advanceTo (start);
        for (const auto size : sizes)
        {
            host.setSize (size.width, 360); plot.setBounds (host.getLocalBounds());
            const int initial = sent;
            std::array<double, offsets.size()> centres {};
            for (size_t i = 0; i < offsets.size(); ++i)
            {
                advanceTo (initial + offsets[i]);
                const auto image = plot.createComponentSnapshot (plot.getLocalBounds(), true, size.scale);
                saveCapture (image, "motion-" + juce::String (size.width) + "-" + juce::String (offsets[i]));
                const int y = image.getHeight() / 2;
                const int floor = image.getPixelAt (image.getWidth() / 4, y).getRed();
                // Normalise each pulse independently. Native image resampling
                // quantises the brightness of its edges as it crosses pixels.
                int pulses = 0;
                double total = 0, moment = 0;
                for (int x = image.getWidth() / 4; x < 3 * image.getWidth() / 4; ++x)
                {
                    const int contrast = std::abs (image.getPixelAt (x, y).getRed() - floor);
                    if (contrast == 0 && total > 0)
                    {
                        centres[i] += moment / total;
                        ++pulses;
                        total = moment = 0;
                    }
                    total += contrast;
                    moment += x * contrast;
                }
                expectEquals (pulses, pulseCount, "All pulses must remain visible and distinct");
                centres[i] /= pulseCount;
            }
            const double perHop = (centres.front() - centres.back()) / 3;
            expect (perHop > 2, "History must move left");
            for (size_t i = 1; i + 1 < offsets.size(); ++i)
                expectWithinAbsoluteError (centres.front() - centres[i], perHop * offsets[i] / hop, 0.25,
                    "Pulse displacement in pixels at width " + juce::String (size.width) + " after " + juce::String (offsets[i]) + " samples");
        }
        expectEquals (display.snapshot().droppedFrames, uint64_t { 0 });
        host.setVisible (false); plot.refreshVisibility(); host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
static VisualiserSpectrogramSeamTests visualiserSpectrogramSeamTests;

class VisualiserStereoSelectionTests final : public juce::UnitTest
{
public:
    VisualiserStereoSelectionTests() : UnitTest ("Visualiser stereo selection", "audio") {}
    void runTest() override
    {
        beginTest ("Channel selectors swap occupied positions and capture each selected physical signal");
        for (const auto& layout : { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::quadraphonic(),
                toAudioChannelSet (OutputLayout::fiveOne), toAudioChannelSet (OutputLayout::fiveOneTwo),
                toAudioChannelSet (OutputLayout::sevenOneTwo) })
        {
            AudioVisualiser analyser;
            analyser.prepare (48000, layout);
            AudioVisualiserFeed feed (analyser);
            AudioVisualiserDisplay display (feed);
            ChannelObserver observer;
            auto options = display.options();
            options.input.mode = VisualiserChannelMode::midSide;
            display.setOptions (options);
            display.setSpatial (true);
            display.setVisible (observer, true);
            auto pcm = channelSignal (layout.size());
            const auto verifyPair = [&] (VisualiserChannelPair expected)
            {
                expect (display.options().input.pair == expected, "Requested pair for " + juce::String (layout.size()) + " outputs");
                expect (display.availablePair() == expected);
                analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
                awaitChannelFrame (display, feed);
                const auto& frame = display.snapshot();
                expect (frame.inputAvailable && frame.pair == expected);
                expect (frame.inputMode == VisualiserChannelMode::leftRight);
                expect (display.raw().size() >= static_cast<size_t> (pcm.getNumSamples()));
                if (display.raw().size() < static_cast<size_t> (pcm.getNumSamples())) return;
                const auto raw = display.raw().last (static_cast<size_t> (pcm.getNumSamples()));
                for (const auto sample : { 13, 117, 997, 8191 })
                {
                    expectWithinAbsoluteError (raw[static_cast<size_t> (sample)][0], pcm.getSample (expected.left, sample), 1.e-6f);
                    expectWithinAbsoluteError (raw[static_cast<size_t> (sample)][1], pcm.getSample (expected.right, sample), 1.e-6f);
                }
                expectEquals (display.signalLabel (0), frame.channelLabels[expected.left]);
                expectEquals (display.signalLabel (1), frame.channelLabels[expected.right]);
            };
            verifyPair ({ 0, 1 });
            display.selectFirstChannel (1);
            verifyPair ({ 1, 0 });
            display.selectSecondChannel (1);
            verifyPair ({ 0, 1 });
            display.selectPair ({ layout.size() - 1, 0 });
            verifyPair ({ layout.size() - 1, 0 });

            for (const float polarity : { 1.f, -1.f })
            {
                for (int sample = 0; sample < pcm.getNumSamples(); ++sample)
                {
                    const auto value = static_cast<float> (0.6 * std::sin (juce::MathConstants<double>::twoPi * sample / 64));
                    pcm.setSample (layout.size() - 1, sample, value);
                    pcm.setSample (0, sample, polarity * value);
                }
                analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
                awaitChannelFrame (display, feed);
                expectWithinAbsoluteError (display.correlation(), polarity, 1.e-6f);
                for (const auto& sample : display.xy())
                {
                    const auto point = VisualiserPolarHistory::project (sample[0], sample[1]);
                    expectWithinAbsoluteError (polarity > 0 ? point.side : point.mid, 0.f, 1.e-6f);
                }
            }
            for (const bool firstOnly : { true, false })
            {
                pcm.clear();
                std::fill_n (pcm.getWritePointer (firstOnly ? layout.size() - 1 : 0), pcm.getNumSamples(), 0.6f);
                analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
                awaitChannelFrame (display, feed);
                VisualiserPolarHistory polar;
                polar.update (display.snapshot(), display.xy(), 0);
                const auto peak = std::max_element (polar.levels().begin(), polar.levels().end());
                expectEquals (static_cast<int> (peak - polar.levels().begin()),
                              (VisualiserPolarHistory::bands - 1) * (firstOnly ? 1 : 3) / 4);
            }
            display.setVisible (observer, false);
        }

        beginTest ("The energy fan combines both antiphase half-cycles and measures each selected direction");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (temp.getFile(), report)) { expect (false, report.toText()); return; }
        const auto session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, toAudioChannelSet (OutputLayout::fiveOne));
        AudioVisualiserFeed feed (analyser);
        AudioVisualiserDisplay display (feed);
        TestUiRoot host;
        AudioVisualiserComponent plot (display, adapter, VisualiserPlot::stereo);
        host.setLookAndFeel (&adapter); host.addAndMakeVisible (plot);
        host.setSize (680, 420); plot.setBounds (host.getLocalBounds());
        host.addToDesktop (0); host.setVisible (true); plot.refreshVisibility();
        expect (host.getPeer()->getNativeHandle() == nullptr);
        juce::AudioBuffer<float> pcm (6, 8192);
        const auto capture = [&] (VisualiserChannelPair pair, int count = 8192, float scale = 1.f)
        {
            display.setFrozen (false);
            display.selectPair (pair);
            display.clear();
            analyser.push (pcm, 0, count, analyser.beginBlock());
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
            do { juce::Thread::sleep (1); feed.poll(); }
            while (display.raw().size() < static_cast<size_t> (count)
                   && juce::Time::getMillisecondCounterHiRes() < deadline);
            display.setFrozen (true);
            expectEquals (display.raw().size(), static_cast<size_t> (count));
            return plot.createComponentSnapshot (plot.getLocalBounds(), true, scale);
        };
        {
            auto options = display.options();
            options.stereo = StereoMode::fan;
            display.setOptions (options);
            pcm.clear();
            capture ({ 2, 3 });
            const auto silence = display.fanRadii();
            expect (std::all_of (silence.begin(), silence.end(), [] (auto radius) { return juce::exactlyEqual (radius, 0.0); }));

            // Equal durations of mono, antiphase, first-only and quieter second-only PCM.
            constexpr std::array<std::array<float, 2>, 4> gains {{
                { 0.5f, 0.5f }, { 0.5f, -0.5f }, { 0.5f, 0.f }, { 0.f, 0.25f }
            }};
            for (int i = 0; i < pcm.getNumSamples(); ++i)
            {
                const auto gain = gains[static_cast<size_t> (i / 960) % gains.size()];
                const auto sign = i % 2 == 0 ? 1.f : -1.f;
                pcm.setSample (2, i, gain[0] * sign);
                pcm.setSample (3, i, gain[1] * sign);
            }
            for (const auto reversed : { false, true })
            {
                capture (reversed ? VisualiserChannelPair { 3, 2 } : VisualiserChannelPair { 2, 3 });
                const auto radii = display.fanRadii();
                const auto quarter = radii.size() / 4;
                decltype (display.fanRadii()) expected {};
                expected[0] = expected[2 * quarter] = 1;
                expected[(reversed ? 3 : 1) * quarter] = std::sqrt (0.5);
                expected[(reversed ? 1 : 3) * quarter] = std::sqrt (0.125);
                for (size_t i = 0; i < radii.size(); ++i)
                    expectWithinAbsoluteError (radii[i], expected[i], 1.e-6);
            }
        }
        beginTest ("Fan area, peak and RMS distinguish duration and amplitude within each direction");
        {
            pcm.clear();
            for (int i = 0; i < pcm.getNumSamples(); i += 4)
            {
                for (int channel : { 0, 1 })
                {
                    pcm.setSample (channel, i, 1.f);
                    pcm.setSample (channel, i + 1, 0.5f);
                }
                pcm.setSample (0, i + 2, 1.f);
            }
            capture ({ 0, 1 });
            for (const auto [measure, ratio] : { std::pair { FanMeasure::energy, 0.5 / 1.25 },
                                                std::pair { FanMeasure::peak, 0.5 }, std::pair { FanMeasure::rms, 0.5 / 0.625 } })
            {
                auto options = display.options();
                options.fanMeasure = measure;
                display.setOptions (options);
                const auto radii = display.fanRadii();
                expectWithinAbsoluteError (radii[radii.size() / 4], std::sqrt (ratio), 1.e-6);
            }
        }
        beginTest ("Stereo plot axes follow the selected physical pair independently of equal signal geometry");
        for (int channel = 0; channel < pcm.getNumChannels(); ++channel)
            std::fill_n (pcm.getWritePointer (channel), pcm.getNumSamples(), 0.2f);
        for (const auto mode : { StereoMode::midSide, StereoMode::lissajous, StereoMode::fan,
                               StereoMode::trail, StereoMode::polarSample, StereoMode::polarLevel })
        {
            auto options = display.options();
            options.stereo = mode;
            options.stereoCamera = { 0, 0, 1 };
            options.trailMs = 100;
            display.setOptions (options);
            const auto front = capture ({ 0, 1 });
            const auto centreLfe = capture ({ 2, 3 });
            const auto reversed = capture ({ 1, 0 });
            for (const auto& selected : { centreLfe, reversed })
            {
                int changedAxisPixels = 0;
                for (int y = 70; y < front.getHeight() - 40; ++y)
                    for (int x = 40; x < front.getWidth() - 15; ++x)
                        if (front.getPixelAt (x, y) != selected.getPixelAt (x, y)) ++changedAxisPixels;
                expect (changedAxisPixels > 10, "Physical axis captions must change in mode " + juce::String (static_cast<int> (mode)));
            }
            const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_STEREO_CAPTURES", {});
            if (captures.isNotEmpty())
            {
                const juce::File directory (captures); directory.createDirectory();
                for (const auto& item : { std::pair { "front", front }, std::pair { "centre-lfe", centreLfe }, std::pair { "reversed", reversed } })
                {
                    auto output = directory.getChildFile (juce::String (item.first) + "-" + juce::String (static_cast<int> (mode)) + ".png").createOutputStream();
                    expect (output && output->setPosition (0) && output->truncate().wasOk()
                            && juce::PNGImageFormat().writeImageToStream (item.second, *output));
                }
            }
        }

        beginTest ("Known stereo polarities produce oriented traces and finite-area energy sectors");
        for (const auto mode : { StereoMode::midSide, StereoMode::lissajous, StereoMode::fan })
        {
            auto options = display.options(); options.stereo = mode; display.setOptions (options);
            pcm.clear();
            const auto silence = capture ({ 0, 1 });
            for (const float polarity : { 1.f, -1.f })
            {
                for (int sample = 0; sample < pcm.getNumSamples(); ++sample)
                {
                    const auto value = static_cast<float> (0.6 * std::sin (juce::MathConstants<double>::twoPi * sample / 64));
                    pcm.setSample (0, sample, value);
                    pcm.setSample (1, sample, polarity * value);
                }
                const auto signal = capture ({ 0, 1 });
                juce::Rectangle<int> changed;
                double count = 0, sumX = 0, sumY = 0, sumXY = 0;
                for (int y = 70; y < signal.getHeight() - 40; ++y)
                    for (int x = 40; x < signal.getWidth() - 15; ++x)
                        if (signal.getPixelAt (x, y) != silence.getPixelAt (x, y))
                        {
                            const juce::Rectangle<int> pixel { x, y, 1, 1 };
                            changed = juce::exactlyEqual (count, 0.0) ? pixel : changed.getUnion (pixel);
                            ++count; sumX += x; sumY += y; sumXY += x * y;
                        }
                if (mode == StereoMode::midSide)
                    expect (count > 0 && count <= 64, "A repeated 64-sample cycle only lights measured positions");
                else expect (count > 50);
                if (mode == StereoMode::midSide)
                {
                    expect ((polarity > 0 ? changed.getWidth() : changed.getHeight()) < 8);
                    expect ((polarity > 0 ? changed.getHeight() : changed.getWidth()) > 60);
                }
                else if (mode == StereoMode::fan)
                {
                    const auto thickness = polarity > 0 ? changed.getWidth() : changed.getHeight();
                    const auto radius = polarity > 0 ? changed.getHeight() : changed.getWidth() / 2;
                    expect (radius > 60 && thickness >= 4 && thickness < radius / 10);
                }
                else
                {
                    expect (changed.getWidth() > 60 && changed.getHeight() > 60);
                    expect ((count * sumXY - sumX * sumY) * polarity < 0,
                            "XY is a rising diagonal for equal inputs and a falling diagonal for opposite inputs");
                }
            }
        }
        beginTest ("Image modes retain short bursts, zero-crossing tones and samples before FFT warmup");
        const auto changedBounds = [] (const juce::Image& silence, const juce::Image& signal)
        {
            juce::Rectangle<int> changed;
            // Auto reaches the upper edge of the XY square, above the old fixed inset.
            for (int y = 48; y < signal.getHeight() - 40; ++y)
                for (int x = 40; x < signal.getWidth() - 15; ++x)
                    if (signal.getPixelAt (x, y) != silence.getPixelAt (x, y))
                        changed = changed.getUnion ({ x, y, 1, 1 });
            return changed;
        };
        for (const auto mode : { StereoMode::midSide, StereoMode::lissajous, StereoMode::trail })
        {
            auto options = display.options();
            options.stereo = mode;
            options.stereoCamera = { 0, 0, 1 };
            display.setOptions (options);
            const bool trail = mode == StereoMode::trail;
            const int count = pcm.getNumSamples();
            pcm.clear();
            const auto silence = capture ({ 0, 1 }, count);
            const auto start = trail ? 0 : count - 1500;
            const auto end = trail ? count : start + 480;
            const auto phase = trail ? static_cast<int> (display.snapshot().nextInputSample % 12) : 0;
            for (int i = start; i < end; ++i)
            {
                const auto value = static_cast<float> (0.8 * std::sin (juce::MathConstants<double>::twoPi * (i - start + phase) / 12));
                pcm.setSample (0, i, value);
                pcm.setSample (1, i, value);
            }
            const auto signal = capture ({ 0, 1 }, count);
            const auto extent = changedBounds (silence, signal);
            if (trail)
            {
                bool matchesPcm = true;
                float peak = 0;
                const auto first = display.snapshot().rawEndPosition() - static_cast<uint64_t> (count);
                for (const auto& sample : display.trail())
                {
                    if (sample.position < first || sample.position >= display.snapshot().rawEndPosition()
                        || ! juce::exactlyEqual (sample.value[0], pcm.getSample (0, static_cast<int> (sample.position - first))))
                        matchesPcm = false;
                    peak = std::max (peak, std::abs (sample.value[0]));
                }
                expect (matchesPcm && peak > 0.79f);
            }
            expectWithinAbsoluteError (display.correlation(), 1.f, 1.e-6f);
            expect (extent.getHeight() > 100);
            expect (mode == StereoMode::midSide ? extent.getWidth() < 8 : extent.getWidth() > 100);
        }
        for (const auto mode : { StereoMode::midSide, StereoMode::lissajous, StereoMode::fan,
                                 StereoMode::polarSample, StereoMode::polarLevel })
        {
            auto options = display.options();
            options.stereo = mode;
            display.setOptions (options);
            pcm.clear();
            const int samples = mode == StereoMode::polarLevel ? 480 : 128;
            const auto silence = capture ({ 0, 1 }, samples);
            for (int i = 0; i < 128; ++i)
            {
                const float value = static_cast<float> (0.9 * std::sin (juce::MathConstants<double>::twoPi * i / 128));
                pcm.setSample (0, i, value);
                pcm.setSample (1, i, -value);
            }
            const auto signal = capture ({ 0, 1 }, samples);
            const auto extent = changedBounds (silence, signal);
            expectWithinAbsoluteError (display.correlation(), -1.f, 1.e-6f);
            expect (extent.getWidth() > 100);
            if (isPolarStereoMode (mode)) expect (extent.getHeight() < 5);
        }
        beginTest ("Equal and unequal output amplitudes retain their physical ratio in the front view");
        for (const auto mode : { StereoMode::midSide, StereoMode::lissajous, StereoMode::trail })
        {
            auto options = display.options();
            options.stereo = mode;
            options.stereoCamera = { 0, 0, 1 };
            display.setOptions (options);
            pcm.clear();
            const auto silence = capture ({ 0, 1 });
            for (const auto quadrature : { false, true })
            {
                for (int i = 0; i < pcm.getNumSamples(); ++i)
                {
                    const auto angle = juce::MathConstants<double>::twoPi * i / 64;
                    pcm.setSample (0, i, static_cast<float> (0.8 * std::sin (angle)));
                    pcm.setSample (1, i, static_cast<float> (quadrature ? 0.8 * std::cos (angle) : 0.4 * std::sin (angle)));
                }
                const auto signal = capture ({ 0, 1 });
                const auto extent = changedBounds (silence, signal);
                expectWithinAbsoluteError (display.correlation(), quadrature ? 0.f : 1.f, 1.e-6f);
                const auto ratio = quadrature ? 1.0 : mode == StereoMode::midSide ? 1.0 / 3 : 2.0;
                expect (extent.getHeight() > 30);
                expectWithinAbsoluteError (static_cast<double> (extent.getWidth()), ratio * extent.getHeight(), 4.0);
            }
        }
        beginTest ("Independent sign changes retain four measured clusters without connecting diagonals");
        for (const auto mode : { StereoMode::midSide, StereoMode::lissajous, StereoMode::trail })
        {
            auto options = display.options();
            options.stereo = mode;
            options.stereoCamera = { 0, 0, 1 };
            display.setOptions (options);
            pcm.clear();
            const auto silence = capture ({ 0, 1 });
            for (int i = 0; i < pcm.getNumSamples(); ++i)
            {
                pcm.setSample (0, i, (i & 1) ? 0.8f : -0.8f);
                pcm.setSample (1, i, (i & 2) ? 0.8f : -0.8f);
            }
            const auto signal = capture ({ 0, 1 });
            const auto extent = changedBounds (silence, signal);
            int pixels = 0;
            for (int y = extent.getY(); y < extent.getBottom(); ++y)
                for (int x = extent.getX(); x < extent.getRight(); ++x)
                    if (signal.getPixelAt (x, y) != silence.getPixelAt (x, y)) ++pixels;
            expect (extent.getWidth() > 100 && extent.getHeight() > 100 && pixels < 64);
        }
        beginTest ("Only sample trace modes mark overloads on the edge, and Clear removes their pixels");
        for (const auto mode : { StereoMode::midSide, StereoMode::polarSample, StereoMode::polarLevel })
        {
            auto options = display.options();
            options.stereo = mode;
            display.setOptions (options);
            const auto redPixels = [&] (float amplitude)
            {
                pcm.clear();
                std::fill_n (pcm.getWritePointer (0), pcm.getNumSamples(), amplitude);
                const auto image = capture ({ 0, 1 });
                int count = 0;
                for (int y = 70; y < image.getHeight() / 2; ++y)
                    for (int x = 45; x < image.getWidth() / 2; ++x)
                    {
                        const auto colour = image.getPixelAt (x, y);
                        if (colour.getRed() > 150 && colour.getRed() > 2 * colour.getGreen()) ++count;
                    }
                return count;
            };
            expectEquals (redPixels (1.f), 0);
            expect ((redPixels (1.02f) > 0) == (mode != StereoMode::polarLevel));
            expectEquals (redPixels (0.f), 0);
        }
        beginTest ("A narrow polar plot preserves the mono centre line");
        {
            auto options = display.options();
            options.stereo = StereoMode::polarSample;
            display.setOptions (options);
            for (const int width : { 340, 341 })
            {
                plot.setSize (width, 180);
                pcm.clear();
                const auto silence = capture ({ 0, 1 });
                for (int i = 0; i < pcm.getNumSamples(); ++i)
                {
                    const auto value = static_cast<float> (0.9 * std::sin (juce::MathConstants<double>::twoPi * i / 1024));
                    pcm.setSample (0, i, value);
                    pcm.setSample (1, i, value);
                }
                const auto extent = changedBounds (silence, capture ({ 0, 1 }));
                expect (extent.getHeight() > 45 && extent.getWidth() == 1);
            }
        }
        beginTest ("Switching a frozen point trace reprojects the same samples without leaving the previous scale behind");
        for (const auto mode : { StereoMode::midSide, StereoMode::polarSample })
        {
            auto options = display.options();
            options.stereo = mode;
            auto& scale = mode == StereoMode::midSide ? options.midSideScale : options.polarSampleScale;
            scale = TraceScale::automatic;
            display.setOptions (options);
            plot.setSize (680, 520);
            pcm.clear();
            const auto emptyAuto = capture ({ 0, 1 }, 128);
            const auto snapshot = [&] { return plot.createComponentSnapshot (plot.getLocalBounds()); };
            scale = TraceScale::absolute;
            display.setOptions (options);
            const auto emptyAbsolute = snapshot();
            for (const auto channel : { 0, 1 })
            {
                pcm.setSample (channel, 126, 0.25f);
                pcm.setSample (channel, 127, 0.125f);
            }
            const auto absolute = capture ({ 0, 1 }, 128);
            const auto held = display.polarHistory().revision();
            scale = TraceScale::automatic;
            display.setOptions (options);
            const auto automatic = snapshot();
            const auto a = changedBounds (emptyAbsolute, absolute);
            const auto b = changedBounds (emptyAuto, automatic);
            expect (a.getHeight() > 5 && b.getWidth() == 1);
            expectWithinAbsoluteError (b.getHeight() - 1, 4 * (a.getHeight() - 1), 4);
            scale = TraceScale::absolute;
            display.setOptions (options);
            expect (changedBounds (absolute, snapshot()).isEmpty());
            expectEquals (display.polarHistory().revision(), held);
        }
        beginTest ("A 2x Absolute Polar Sample plot resolves close amplitudes on the mono axis");
        {
            auto options = display.options();
            options.polarSampleScale = TraceScale::absolute;
            display.setOptions (options);
            plot.setSize (1240, 800);
            const auto mono = [&] (float amplitude)
            {
                pcm.clear();
                pcm.setSample (0, 127, amplitude);
                pcm.setSample (1, 127, amplitude);
                return capture ({ 0, 1 }, 128, 2.f);
            };
            const auto lower = mono (0.4982f);
            const auto upper = mono (0.5018f);
            const auto moved = changedBounds (lower, upper);
            expect (moved.getWidth() == 1 && moved.getHeight() >= 4,
                    "Position change in physical pixels: " + moved.toString());
        }
        host.setVisible (false); plot.refreshVisibility(); host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
static VisualiserStereoSelectionTests visualiserStereoSelectionTests;

class VisualiserCombinedSpectrogramTests final : public juce::UnitTest
{
public:
    VisualiserCombinedSpectrogramTests() : UnitTest ("Visualiser combined displays", "audio") {}
    void runTest() override
    {
        beginTest ("Combined bin power precedes max-band reduction for live and compressed spectra");
        for (const auto scale : { VisualiserScale::linear, VisualiserScale::logarithmic })
        {
            VisualiserFilterBank bank; bank.prepare (40960, 20000, scale, 1);
            std::array<float, VisualiserHistoryRow::bands> first {}, second {};
            first[8] = 1; second[12] = 1;
            auto a = std::make_shared<VisualiserHistoryRow::Spectrum>();
            auto b = std::make_shared<VisualiserHistoryRow::Spectrum>();
            (*a)[8] = 255; (*b)[12] = 255;
            VisualiserHistoryRow row; row.spectrum = a; row.spectrumSecondary = b;
            std::array<float, 1> live {}, history {};
            for (const auto mode : { VisualiserChannelMode::leftRight, VisualiserChannelMode::midSide, VisualiserChannelMode::left })
            {
                bank.projectCombined (first, second, live, mode);
                bank.projectCombined (row, history, mode);
                const float expected = mode == VisualiserChannelMode::leftRight ? 0.5f : 1.f;
                expectWithinAbsoluteError (live[0], expected, 1.e-6f);
                expectWithinAbsoluteError (history[0], expected, 1.e-6f);
            }
        }

        beginTest ("LR and half-sum MS retain the same physical pair energy across polarity and single-sided signals");
        for (const float rightGain : { 1.f, -1.f, 0.f })
        {
            AudioVisualiser analyser; analyser.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (analyser);
            AudioVisualiserDisplay lr (feed), ms (feed);
            ChannelObserver leftView, midView;
            auto options = lr.options(); options.peakHold = true; lr.setOptions (options);
            options.input.mode = VisualiserChannelMode::midSide; ms.setOptions (options);
            lr.setVisible (leftView, true); ms.setVisible (midView, true);
            juce::AudioBuffer<float> pcm (2, 8192);
            for (int sample = 0; sample < pcm.getNumSamples(); ++sample)
            {
                const auto value = static_cast<float> (0.5 * std::sin (juce::MathConstants<double>::twoPi * sample / 64));
                pcm.setSample (0, sample, value); pcm.setSample (1, sample, value * rightGain);
            }
            analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock()); awaitChannelFrame (ms, feed);
            expect (! lr.history().empty() && ! ms.history().empty());
            expectWithinAbsoluteError (*std::max_element (lr.peakSpectrum().begin(), lr.peakSpectrum().end()),
                                       *std::max_element (ms.peakSpectrum().begin(), ms.peakSpectrum().end()), 1.e-6f);
            if (! lr.history().empty() && ! ms.history().empty())
                for (const auto scale : { VisualiserScale::linear, VisualiserScale::logarithmic, VisualiserScale::mel })
                {
                    VisualiserFilterBank bank; bank.prepare (48000, 20000, scale, 64);
                    std::array<float, 64> lrPower {}, msPower {}, lrHistory {}, msHistory {};
                    bank.projectCombined (lr.snapshot().spectrumPower, lr.snapshot().spectrumPowerSecondary,
                                          lrPower, VisualiserChannelMode::leftRight);
                    bank.projectCombined (ms.snapshot().spectrumPower, ms.snapshot().spectrumPowerSecondary,
                                          msPower, VisualiserChannelMode::midSide);
                    bank.projectCombined (lr.history().back(), lrHistory, VisualiserChannelMode::leftRight);
                    bank.projectCombined (ms.history().back(), msHistory, VisualiserChannelMode::midSide);
                    const auto peak = static_cast<size_t> (std::max_element (lrPower.begin(), lrPower.end()) - lrPower.begin());
                    for (size_t band = 0; band < lrPower.size(); ++band)
                        expectWithinAbsoluteError (lrPower[band], msPower[band], 1.e-6f);
                    if (scale == VisualiserScale::linear)
                        expectWithinAbsoluteError (lrPower[peak], juce::exactlyEqual (rightGain, 0.0f) ? 0.125f : 0.25f, 0.0001f);
                    // Independently quantized histories differ by at most one 160/254 dB step.
                    expect (std::abs (10.f * std::log10 (lrHistory[peak] / msHistory[peak])) <= 160.f / 254.f + 0.001f);
                }
            lr.setVisible (leftView, false); ms.setVisible (midView, false);
        }

        beginTest ("Presentation preferences persist independently in panels and windows with combined legacy defaults");
        {
            const auto defaults = readVisualiserPreferences ({});
            expect (! defaults.separateSpectrogramChannels && ! defaults.separateSpectrumChannels && ! defaults.overlay);
            auto separate = defaults; separate.separateSpectrogramChannels = separate.separateSpectrumChannels = true; separate.overlay = true;
            expect (readVisualiserPreferences (storeVisualiserPreferences (separate)) == separate);
            auto legacy = storeVisualiserPreferences (separate);
            legacy.removeProperty ("separateSpectrogramChannels", nullptr); legacy.removeProperty ("separateSpectrumChannels", nullptr);
            const auto migrated = readVisualiserPreferences (legacy);
            expect (! migrated.separateSpectrogramChannels && ! migrated.separateSpectrumChannels && migrated.overlay);
            VisualiserWorkspaceState state;
            state.panels = { { "combined", VisualiserPlot::spectrogram, defaults }, { "separate", VisualiserPlot::spectrum, separate } };
            state.windows = { { { "overlay", VisualiserPlot::waveform, separate }, {} } };
            juce::ValueTree app ("AppState"); app.appendChild (storeVisualiserWorkspace (state), nullptr);
            expect (readVisualiserWorkspace (app) == state);
        }

        beginTest ("Equal stereo signals share a full-size spectrogram and spectrum by default");
        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (temp.getFile(), report)) { expect (false, report.toText()); return; }
        const auto session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser);
        AudioVisualiserDisplay combined (feed), single (feed);
        auto options = single.options(); options.input.mode = VisualiserChannelMode::left; single.setOptions (options);
        TestUiRoot host;
        AudioVisualiserComponent combinedPlot (combined, adapter, VisualiserPlot::spectrogram);
        AudioVisualiserComponent singlePlot (single, adapter, VisualiserPlot::spectrogram);
        host.setLookAndFeel (&adapter); host.addAndMakeVisible (combinedPlot); host.addAndMakeVisible (singlePlot);
        host.setSize (1360, 420); combinedPlot.setBounds (0, 0, 680, 420); singlePlot.setBounds (680, 0, 680, 420);
        host.addToDesktop (0); host.setVisible (true); combinedPlot.refreshVisibility(); singlePlot.refreshVisibility();
        expect (host.getPeer()->getNativeHandle() == nullptr);
        auto pcm = channelSignal (2);
        pcm.copyFrom (1, 0, pcm, 0, 0, pcm.getNumSamples());
        analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
        awaitChannelFrame (combined, feed);
        combined.setFrozen (true); single.setFrozen (true);
        const auto difference = [] (const juce::Image& a, const juce::Image& b, juce::Rectangle<int> bounds)
        {
            int count = 0;
            for (int y = bounds.getY(); y < bounds.getBottom(); ++y)
                for (int x = bounds.getX(); x < bounds.getRight(); ++x)
                    if (a.getPixelAt (x, y) != b.getPixelAt (x, y)) ++count;
            return count;
        };
        const auto save = [&] (const juce::Image& image, const juce::String& name)
        {
            const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_COMBINED_CAPTURES", {});
            if (captures.isEmpty()) return;
            const juce::File directory (captures); directory.createDirectory();
            auto output = directory.getChildFile (name + ".png").createOutputStream();
            expect (output && output->setPosition (0) && output->truncate().wasOk()
                    && juce::PNGImageFormat().writeImageToStream (image, *output));
        };
        const juce::Rectangle<int> signalArea { 80, 70, 585, 310 };
        for (const auto kind : { VisualiserPlot::spectrogram, VisualiserPlot::spectrum })
        for (int variant = 0; variant < 2; ++variant)
        {
            combinedPlot.setPlot (kind); singlePlot.setPlot (kind);
            options = combined.options(); options.spectrogram = static_cast<SpectrogramMode> (variant);
            options.spectrum = static_cast<SpectrumMode> (variant); combined.setOptions (options);
            options = single.options(); options.spectrogram = static_cast<SpectrogramMode> (variant);
            options.spectrum = static_cast<SpectrumMode> (variant); single.setOptions (options);
            const auto stereoImage = combinedPlot.createComponentSnapshot (combinedPlot.getLocalBounds());
            const auto singleImage = singlePlot.createComponentSnapshot (singlePlot.getLocalBounds());
            expectEquals (difference (stereoImage, singleImage, signalArea), 0,
                          "Combined equal stereo must match the physical single-signal energy image");
            const auto* held = &combined.snapshot();
            const auto rows = combined.history().size();
            options = combined.options();
            if (kind == VisualiserPlot::spectrogram) options.separateSpectrogramChannels = true;
            else options.separateSpectrumChannels = true;
            combined.setOptions (options);
            const auto separateImage = combinedPlot.createComponentSnapshot (combinedPlot.getLocalBounds());
            expect (difference (stereoImage, separateImage, signalArea) > 10);
            expect (&combined.snapshot() == held && combined.isFrozen() && combined.history().size() == rows);
            expectEquals (difference (singleImage, singlePlot.createComponentSnapshot (singlePlot.getLocalBounds()), singleImage.getBounds()), 0,
                          "Changing presentation leaves the other panel's pixels unchanged");
            const auto name = kind == VisualiserPlot::spectrogram ? (variant == 0 ? "spectrogram-flat" : "spectrogram-waterfall")
                                                                 : (variant == 0 ? "spectrum-curve" : "spectrum-bars");
            save (stereoImage, juce::String (name) + "-combined"); save (separateImage, juce::String (name) + "-separate");
            if (kind == VisualiserPlot::spectrogram && options.spectrogram == SpectrogramMode::waterfall)
            {
                const auto initial = options.waterfallCamera;
                options.waterfallCamera.zoom = 1.7f;
                combined.setOptions (options);
                const auto zoomed = combinedPlot.createComponentSnapshot (combinedPlot.getLocalBounds());
                const auto divider = zoomed.getBounds().withSizeKeepingCentre (zoomed.getWidth(), 6);
                expectEquals (difference (separateImage, zoomed, divider), 0,
                              "Zoomed floor grids must stay inside the two channel lanes");
                options.waterfallCamera = initial;
            }
            if (kind == VisualiserPlot::spectrogram) options.separateSpectrogramChannels = false;
            else options.separateSpectrumChannels = false;
            combined.setOptions (options);
            expectEquals (difference (stereoImage, combinedPlot.createComponentSnapshot (combinedPlot.getLocalBounds()), stereoImage.getBounds()), 0,
                          "Restoring combined presentation rebuilds the same frozen image");
        }

        beginTest ("Waveform overlay shares the plot while preserving both samples and other presentation choices");
        combined.setFrozen (false);
        pcm = channelSignal (2);
        analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock()); awaitChannelFrame (combined, feed);
        combined.setFrozen (true); combinedPlot.setPlot (VisualiserPlot::waveform);
        const auto* held = &combined.snapshot();
        const std::vector<AudioVisualiserSnapshot::StereoSample> raw (combined.raw().begin(), combined.raw().end());
        for (const auto mode : { WaveformMode::overview, WaveformMode::scope })
        {
            options = combined.options(); options.waveform = mode; options.overlay = false; combined.setOptions (options);
            const auto separate = combinedPlot.createComponentSnapshot (combinedPlot.getLocalBounds());
            options.overlay = true; combined.setOptions (options);
            const auto overlay = combinedPlot.createComponentSnapshot (combinedPlot.getLocalBounds());
            expect (difference (separate, overlay, signalArea) > 10);
            expect (&combined.snapshot() == held && combined.isFrozen());
            expect (std::equal (raw.begin(), raw.end(), combined.raw().begin(), combined.raw().end()));
            expect (! combined.options().separateSpectrogramChannels && ! combined.options().separateSpectrumChannels);
            const auto name = mode == WaveformMode::overview ? "waveform-overview" : "waveform-scope";
            save (separate, juce::String (name) + "-separate"); save (overlay, juce::String (name) + "-overlay");
        }
        const auto snapshot = [&] { return combinedPlot.createComponentSnapshot (combinedPlot.getLocalBounds()); };
        const auto send = [&] (const juce::AudioBuffer<float>& audio)
        {
            analyser.push (audio, 0, audio.getNumSamples(), analyser.beginBlock());
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
            do { juce::Thread::sleep (1); feed.poll(); }
            while ((combined.raw().empty() || combined.snapshot().rawEndPosition() != combined.snapshot().nextInputSample)
                   && juce::Time::getMillisecondCounterHiRes() < deadline);
            expectEquals (combined.snapshot().rawEndPosition(), combined.snapshot().nextInputSample);
        };
        beginTest ("Sample scope draws the first five milliseconds before a complete FFT exists");
        combined.setFrozen (false);
        options = combined.options();
        options.scopeMs = 5;
        combined.setOptions (options);
        combined.clear();
        juce::AudioBuffer<float> shortBlock (2, 240);
        shortBlock.clear();
        send (shortBlock);
        const auto silentScope = snapshot();
        for (int i = 0; i < 240; ++i)
            shortBlock.setSample (0, i, static_cast<float> (0.8 * std::sin (juce::MathConstants<double>::twoPi * i / 48)));
        send (shortBlock);
        expect (combined.history().empty() && combined.raw().size() == 480);
        expect (difference (silentScope, snapshot(), signalArea) > 500);

        beginTest ("Peak envelope leaves missing audio blank between measured intervals");
        options.waveform = WaveformMode::overview;
        options.overviewSeconds = 1;
        combined.setOptions (options);
        const auto interrupted = [&] (bool tone)
        {
            analyser.reset();
            juce::AudioBuffer<float> block (2, 12000);
            block.clear();
            if (tone)
                for (int i = 0; i < block.getNumSamples(); ++i)
                    block.setSample (0, i, i % 2 == 0 ? 0.8f : -0.8f);
            send (block);
            const auto old = analyser.beginBlock();
            analyser.setActive (false);
            analyser.setActive (true);
            analyser.push (block, 0, block.getNumSamples(), old);
            send (block);
            expectEquals (combined.snapshot().droppedFrames, uint64_t { 12000 });
            return snapshot();
        };
        const auto silentGap = interrupted (false);
        const auto toneGap = interrupted (true);
        expect (difference (silentGap, toneGap, { 555, 80, 90, 285 }) > 1000);
        expectEquals (difference (silentGap, toneGap, { 410, 80, 70, 285 }), 0);

        beginTest ("A short event survives time pooling at every frequency and the mesh fills between layers");
        {
            constexpr int columns = 60 * AudioVisualiserSnapshot::framesPerSecond;
            constexpr int bands = VisualiserWaterfall::bands;
            std::vector<uint8_t> ring (columns * bands);
            constexpr int next = 417;
            for (int i = 0; i < columns; ++i)
                ring[static_cast<size_t> (((next + i) % columns) * bands + i % bands)] = 255;
            VisualiserWaterfall field;
            field.load (ring, next, columns);
            expectEquals (static_cast<int> (field.rows.size()), 512);
            int peaks = 0;
            for (const auto& row : field.rows)
                peaks += static_cast<int> (std::count (row.begin(), row.end(), 255));
            expectEquals (peaks, columns);
            for (auto& row : field.rows) row.fill (128);
            std::array<juce::Colour, 256> palette;
            palette.fill (juce::Colours::white);
            palette.front() = juce::Colours::black;
            const auto surface = field.render (360, 200, { 0, 0.7f, 1.f }, palette, 0.25f, 0.9f);
            bool solid = true;
            for (int y = 80; y <= 120; ++y)
                for (int x = 95; x <= 265; ++x)
                    solid = solid && surface.getPixelAt (x, y).isOpaque();
            expect (solid && surface.getPixelAt (180, 115).getBrightness() > surface.getPixelAt (180, 85).getBrightness());
        }

        beginTest ("A single-band transient reaches its projected level even when several bands share a pixel");
        {
            VisualiserWaterfall field;
            field.rows.resize (15);
            std::array<juce::Colour, 256> palette;
            palette.fill (juce::Colours::white);
            palette.front() = juce::Colours::black;
            constexpr int width = 305, height = 310;
            for (const auto camera : { PlotCamera { 0, 0, 1 }, PlotCamera {}, PlotCamera { -1.55f, 0.68f, 1.f } })
            {
                const VisualiserWaterfall::View view ({ 0, 0, width, height }, camera);
                for (const auto band : { 402, 798, VisualiserWaterfall::bands - 1 })
                {
                    field.rows[7][static_cast<size_t> (band)] = 255;
                    const auto surface = field.render (width, height, camera, palette, 0.25f, 0.9f);
                    const float frequency = 2.f * static_cast<float> (band) / (VisualiserWaterfall::bands - 1) - 1;
                    const auto peak = view.project (frequency, 1.f, 0);
                    const int x = static_cast<int> (std::floor (peak.x)), y = juce::roundToInt (peak.y);
                    expect (surface.getPixelAt (x, y).isOpaque() && surface.getPixelAt (x, y - 1).isTransparent());
                    field.rows[7][static_cast<size_t> (band)] = 0;
                }
            }
        }

        beginTest ("Waterfall preserves a transient between two displayed depth slices");
        combinedPlot.setPlot (VisualiserPlot::spectrogram);
        options.spectrogram = SpectrogramMode::waterfall;
        options.historySeconds = 15;
        options.waterfallCamera = { 0, 0, 1 };
        combined.setOptions (options);
        analyser.reset();
        juce::AudioBuffer<float> block (2, 32000);
        block.clear();
        for (int i = 0; i < 23; ++i) send (block);
        juce::AudioBuffer<float> tail (2, 4096 + 4 * 1600);
        tail.clear();
        send (tail);
        const auto silence = snapshot();
        // The newest four rows have ages 0..3. Age 2 contains the centre of the impulse.
        block.setSize (2, 4 * 1600);
        block.clear();
        block.setSample (0, 1152, 1.0f);
        send (block);
        expectEquals (combined.snapshot().droppedFrames, uint64_t { 0 });
        expect (difference (silence, snapshot(), signalArea) > 100);

        beginTest ("Waterfall draws an isolated peak in the final visible frequency band");
        options.historyFrequency = { VisualiserScale::linear, 0, 60 };
        combined.setOptions (options);
        analyser.reset();
        pcm.setSize (2, 4096);
        pcm.clear();
        send (pcm);
        const auto quiet = snapshot();
        analyser.reset();
        for (int i = 0; i < pcm.getNumSamples(); ++i)
            pcm.setSample (0, i, static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * 2046 * i / 4096)));
        send (pcm);
        expect (difference (quiet, snapshot(), signalArea) > 50);
        host.setVisible (false); combinedPlot.refreshVisibility(); singlePlot.refreshVisibility();
        host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
static VisualiserCombinedSpectrogramTests visualiserCombinedSpectrogramTests;
