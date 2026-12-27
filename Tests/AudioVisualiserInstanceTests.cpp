#include "ui/VisualiserAxisTicks.h"
#include <juce_graphics/juce_graphics.h>
#include "ui/AudioVisualiserDisplay.h"
#include "fixtures/VisualiserTestAudio.h"

namespace
{
using Frame = AudioVisualiserSnapshot;
constexpr int fftSamples = Frame::fftSize;
constexpr double sampleRate = 48000;
struct PlotConsumer : AudioVisualiserDisplay::Consumer
{
    int updates = 0;
    void displayChanged() override { ++updates; }
};
using VisualiserTestAudio::waitForSamples;
void fillTone (juce::AudioBuffer<float>& pcm, double frequency, uint64_t first, float polarity = 1.f)
{
    for (int i = 0; i < pcm.getNumSamples(); ++i)
    {
        const float value = juce::exactlyEqual (frequency, 0.0) ? 0.f : static_cast<float> (0.5 * std::sin (
            juce::MathConstants<double>::twoPi * frequency * static_cast<double> (first + static_cast<unsigned> (i)) / sampleRate));
        pcm.setSample (0, i, value);
        pcm.setSample (1, i, value * polarity);
    }
}
float largest (std::span<const float> values)
{
    return values.empty() ? 0.f : *std::max_element (values.begin(), values.end());
}

class AudioVisualiserInstanceTests final : public juce::UnitTest
{
public:
    AudioVisualiserInstanceTests() : UnitTest ("AudioVisualiser instances", "audio") {}
    void runTest() override
    {
        beginTest ("Waveform Clear keeps complete and partial intervals independently of FFT overlap");
        for (int offset : { 0, 500 })
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay display (feed);
            PlotConsumer observer;
            display.setVisible (observer, true);
            constexpr int hop = 1600;
            juce::AudioBuffer<float> pcm (2, fftSamples + hop);
            pcm.clear();
            pcm.setSample (0, fftSamples + offset - 1, 1.f);
            pcm.setSample (0, fftSamples + offset, -0.75f);
            pcm.setSample (0, fftSamples + offset + 1, 0.25f);
            source.push (pcm, 0, fftSamples + offset, source.beginBlock());
            waitForSamples (source, static_cast<uint64_t> (fftSamples + offset));
            feed.poll();
            display.clear();
            source.push (pcm, fftSamples + offset, hop - offset, source.beginBlock());
            waitForSamples (source, fftSamples + hop);
            feed.poll();
            expect (display.history().empty());
            expectEquals (display.waveform().rows.size(), size_t { 1 });
            pcm.clear();
            for (int i = 1; i <= 8; ++i)
            {
                source.push (pcm, 0, 4800, source.beginBlock());
                waitForSamples (source, static_cast<uint64_t> (fftSamples + hop + i * 4800));
                feed.poll();
            }
            const auto wave = display.waveform();
            expectEquals (wave.peak(), 0.75f);
            expectWithinAbsoluteError (wave.peak (true), std::sqrt (0.625f / static_cast<float> (hop - offset)), 1.e-6f);
            if (! wave.rows.empty())
            {
                expectEquals (static_cast<int> (wave[0].sampleCount), hop - offset);
                expectEquals (wave[0].maximum[0], 0.25f);
            }
            display.setVisible (observer, false);
        }

        beginTest ("The XY, correlation and fan window follows audio time at high sample rates");
        for (const auto rate : { 48000, 96000, 192000, 384000 })
        {
            AudioVisualiser source;
            source.prepare (rate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay display (feed);
            PlotConsumer observer;
            display.setVisible (observer, true);
            const auto count = rate * 80 / 1000;
            juce::AudioBuffer<float> pcm (2, count);
            pcm.clear();
            pcm.setSample (0, 0, 1.f);
            pcm.setSample (1, 0, 1.f);
            pcm.setSample (0, count - 1, 0.5f);
            pcm.setSample (1, count - 1, -0.5f);
            source.push (pcm, 0, count, source.beginBlock());
            waitForSamples (source, static_cast<uint64_t> (count));
            feed.poll();
            display.setFrozen (true);
            expectEquals (static_cast<int> (display.xy().size()), count);
            expectWithinAbsoluteError (display.correlation(), 0.6f, 1.e-6f);
            expectWithinAbsoluteError (display.snapshot().correlation, 0.6f, 1.e-6f);
            expectWithinAbsoluteError (display.fanRadii().front(), 0.5, 1.e-6);
            auto options = display.options();
            options.observationMs = 50;
            display.setOptions (options);
            expectEquals (static_cast<int> (display.xy().size()), rate / 20);
            expectWithinAbsoluteError (display.correlation(), -1.f, 1.e-6f);
            expectEquals (display.fanRadii().front(), 1.0);
            display.setVisible (observer, false);
        }

        beginTest ("Old trail extrema retain their simultaneous channel pair after the raw ring wraps");
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            AudioVisualiser source;
            const auto channels = toAudioChannelSet (layout);
            source.prepare (sampleRate, channels);
            const int last = channels.size() - 1;
            const auto token = source.addInput ({ { last, 0 }, VisualiserChannelMode::leftRight });
            source.setActive (true);
            juce::AudioBuffer<float> pcm (channels.size(), 16000);
            for (int i = 0; i < 6; ++i)
            {
                pcm.clear();
                if (i == 0)
                {
                    pcm.setSample (last, 177, -0.93f);
                    pcm.setSample (0, 177, 0.32f);
                    pcm.setSample (0, 781, 0.86f);
                }
                source.push (pcm, 0, 16000, source.beginBlock());
                waitForSamples (source, static_cast<uint64_t> (i + 1) * 16000);
            }
            const auto frame = source.snapshot (token);
            expectEquals (frame.droppedFrames, uint64_t { 0 });
            expect (std::ranges::is_sorted (frame.trail, {}, &Frame::TrailSample::position));
            const auto low = std::ranges::find (frame.trail, uint64_t { 177 }, &Frame::TrailSample::position);
            const auto high = std::ranges::find (frame.trail, uint64_t { 781 }, &Frame::TrailSample::position);
            expect (low != frame.trail.end() && low->value == Frame::StereoSample { -0.93f, 0.32f });
            expect (high != frame.trail.end() && high->value == Frame::StereoSample { 0.f, 0.86f });
        }

        beginTest ("Visibility suspends collection while retaining history, peaks and clear boundaries");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay live (feed), cleared (feed), frozen (feed);
            PlotConsumer liveView, clearedView, frozenView;
            auto options = live.options(); options.peakHold = true;
            live.setOptions (options); cleared.setOptions (options); frozen.setOptions (options);
            live.setVisible (liveView, true); cleared.setVisible (clearedView, true); frozen.setVisible (frozenView, true);
            juce::AudioBuffer<float> pcm (2, fftSamples);
            fillTone (pcm, 750, 0);
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples); feed.poll();
            frozen.setFrozen (true);
            const auto fixedUpdates = frozenView.updates;
            const auto liveUpdates = liveView.updates;
            feed.poll();
            expectEquals (frozenView.updates, fixedUpdates, "A held frame should not request a redraw on every poll");
            expect (liveView.updates > liveUpdates);
            const auto* held = &frozen.snapshot();
            const auto before = source.snapshot();
            const auto oldTicket = source.beginBlock();
            const auto peak = largest (live.peakSpectrum());
            cleared.clear();
            live.setVisible (liveView, false); cleared.setVisible (clearedView, false); frozen.setVisible (frozenView, false);
            expect (source.beginBlock() == 0);
            expectEquals (live.history().size(), before.history.size());
            live.setVisible (liveView, true); cleared.setVisible (clearedView, true); frozen.setVisible (frozenView, true);
            expect (source.beginBlock() != oldTicket && source.beginBlock() != 0);
            expectEquals (live.snapshot().epoch, before.epoch);
            expectEquals (live.history().size(), before.history.size());
            expectWithinAbsoluteError (largest (live.peakSpectrum()), peak, 1.e-7f);
            expect (cleared.history().empty() && cleared.raw().empty());
            expect (&frozen.snapshot() == held && frozen.isFrozen());
            // A callback captured before suspension must never enter the resumed FFT.
            for (int ch = 0; ch < 2; ++ch) std::fill_n (pcm.getWritePointer (ch), fftSamples, 1.f);
            source.push (pcm, 0, fftSamples, oldTicket);
            pcm.clear();
            source.push (pcm, 0, 64, source.beginBlock());
            waitForSamples (source, 2 * fftSamples + 64); feed.poll();
            expectEquals (live.raw().size(), size_t { 64 });
            expectEquals (live.history().size(), before.history.size());
            expect (std::all_of (live.raw().begin(), live.raw().end(), [] (const auto& s) { return juce::exactlyEqual (s[0], 0.f) && juce::exactlyEqual (s[1], 0.f); }));
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, 3 * fftSamples + 64); feed.poll();
            expect (live.history().size() > before.history.size());
            expectWithinAbsoluteError (largest (live.peakSpectrum()), peak, 1.e-7f);
            expectEquals (cleared.history().size(), size_t { 1 });
            expect (largest (cleared.spectrum()) == 0.f && largest (cleared.peakSpectrum()) == 0.f);
            expect (&frozen.snapshot() == held);
        }

        beginTest ("Independent subscriptions preserve exact frame peaks while UI collection pauses");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay mel (feed), linear (feed);
            PlotConsumer melView, linearView;
            auto options = mel.options();
            options.peakHold = true;
            options.spectrum = SpectrumMode::bars;
            options.bands = 32;
            options.spectrumFrequency.scale = VisualiserScale::mel;
            mel.setOptions (options);
            options.bands = 64;
            options.spectrumFrequency.scale = VisualiserScale::linear;
            linear.setOptions (options);
            mel.setVisible (melView, true);
            linear.setVisible (linearView, true);
            VisualiserFilterBank melBank, linearBank;
            melBank.prepare (sampleRate, 20000, VisualiserScale::mel, 32);
            linearBank.prepare (sampleRate, 20000, VisualiserScale::linear, 64);
            std::array<float, 32> melExpected {}, melFrame {}, mergedProjection {};
            std::array<float, 64> linearExpected {}, linearFrame {};
            std::array<float, Frame::fftSize / 2 + 1> mergedBins {};
            uint64_t input = 0;
            for (int step = 0; step < 25; ++step)
            {
                juce::AudioBuffer<float> pcm (2, step == 0 ? fftSamples : 1600);
                const auto frequency = step < 4 ? 10125.0 : step >= 9 && step < 14 ? 10500.0 : 0.0;
                fillTone (pcm, frequency, input);
                source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
                input += static_cast<unsigned> (pcm.getNumSamples());
                const auto frame = waitForSamples (source, input);
                expectEquals (static_cast<int> (frame.history.size()), step + 1);
                melBank.project (frame.spectrumPower, melFrame);
                linearBank.project (frame.spectrumPower, linearFrame);
                for (size_t i = 0; i < melExpected.size(); ++i) melExpected[i] = std::max (melExpected[i], melFrame[i]);
                for (size_t i = 0; i < linearExpected.size(); ++i) linearExpected[i] = std::max (linearExpected[i], linearFrame[i]);
                for (size_t i = 0; i < mergedBins.size(); ++i) mergedBins[i] = std::max (mergedBins[i], frame.spectrumPower[i]);
            }
            feed.poll();
            expect (&mel.snapshot() == &linear.snapshot(), "Live displays retain the same immutable frame");
            expect (largest (mel.spectrum()) < 1.e-10f && largest (linear.spectrum()) < 1.e-10f);
            for (size_t i = 0; i < melExpected.size(); ++i) expectWithinAbsoluteError (mel.peakSpectrum()[i], melExpected[i], 1.e-7f);
            for (size_t i = 0; i < linearExpected.size(); ++i) expectWithinAbsoluteError (linear.peakSpectrum()[i], linearExpected[i], 1.e-7f);
            melBank.project (mergedBins, mergedProjection);
            expect (largest (mergedProjection) > largest (melExpected) * 1.2f, "The separated tones distinguish exact band peaks from merged FFT-bin peaks");
            const auto kept = std::vector<float> (linear.peakSpectrum().begin(), linear.peakSpectrum().end());
            auto changed = mel.options();
            changed.bands = 16;
            changed.spectrumFrequency.maximumHz = 5000;
            mel.setOptions (changed);
            feed.poll();
            expectEquals (static_cast<int> (mel.peakSpectrum().size()), 16);
            expect (largest (mel.peakSpectrum()) < 1.e-10f);
            expect (std::equal (kept.begin(), kept.end(), linear.peakSpectrum().begin()));
            mel.clear();
            feed.poll();
            expect (largest (mel.peakSpectrum()) == 0.f);
            expect (std::equal (kept.begin(), kept.end(), linear.peakSpectrum().begin()));
        }

        beginTest ("Freeze and clear retain independent frames and exclude all pre-clear samples");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay first (feed), second (feed);
            PlotConsumer firstView, secondView;
            auto options = first.options();
            options.peakHold = true;
            options.stereo = StereoMode::polarSample;
            first.setOptions (options);
            second.setOptions (options);
            first.setVisible (firstView, true);
            second.setVisible (secondView, true);
            juce::AudioBuffer<float> pcm (2, fftSamples);
            fillTone (pcm, 750, 0);
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples);
            feed.poll();
            first.setFrozen (true);
            const auto* frozenFrame = &first.snapshot();
            const auto frozenRevision = first.polarHistory().revision();
            fillTone (pcm, 1500, fftSamples);
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples * 2);
            feed.poll();
            expect (&first.snapshot() == frozenFrame && &second.snapshot() != frozenFrame);
            expectEquals (first.polarHistory().revision(), frozenRevision);
            const auto epoch = second.snapshot().epoch;
            const auto retainedHistory = second.history().size();
            const auto retainedPeak = largest (second.peakSpectrum());
            first.clear();
            expect (first.isFrozen());
            expect (first.history().empty() && first.raw().empty() && first.trail().empty() && first.xy().empty());
            expect (first.correlation() == 0.f && largest (first.spectrum()) == 0.f && largest (first.peakSpectrum()) == 0.f);
            expectEquals (second.snapshot().epoch, epoch);
            expectEquals (second.history().size(), retainedHistory);
            expectWithinAbsoluteError (largest (second.peakSpectrum()), retainedPeak, 1.e-7f);
            options.palettes[0] = SignalPalette::ember;
            options.historySeconds = 60;
            options.stereo = StereoMode::polarLevel;
            first.setOptions (options);
            feed.poll();
            expect (first.history().empty() && first.raw().empty() && largest (first.polarHistory().levels()) == 0.f);
            first.setVisible (firstView, false);
            expect (source.beginBlock() != 0);
            first.setVisible (firstView, true);
            first.setFrozen (false);
            juce::AudioBuffer<float> postClear (2, 128);
            for (int i = 0; i < 128; ++i) { postClear.setSample (0, i, 0.25f); postClear.setSample (1, i, -0.25f); }
            source.push (postClear, 0, 128, source.beginBlock());
            waitForSamples (source, fftSamples * 2 + 128);
            feed.poll();
            expectEquals (first.raw().size(), size_t { 128 });
            expectEquals (first.xy().size(), size_t { 128 });
            expectWithinAbsoluteError (first.correlation(), -1.f, 1.e-7f);
            expect (first.history().empty() && largest (first.spectrum()) == 0.f && largest (first.peakSpectrum()) == 0.f);
            expect (second.raw().size() > first.raw().size());
            // Complete the first 10 ms window with silence after the short burst.
            juce::AudioBuffer<float> tail (2, 480 - 128);
            tail.clear();
            source.push (tail, 0, tail.getNumSamples(), source.beginBlock());
            waitForSamples (source, fftSamples * 2 + 480);
            feed.poll();
            expect (first.polarHistory().levels().front() > 0.24f);
        }

        beginTest ("Visible instances own activity and release subscriptions on destruction");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            PlotConsumer a, b;
            auto first = std::make_unique<AudioVisualiserDisplay> (feed);
            auto second = std::make_unique<AudioVisualiserDisplay> (feed);
            auto options = first->options(); options.peakHold = true;
            first->setOptions (options); second->setOptions (options);
            expect (source.beginBlock() == 0 && source.snapshot().peakHolds.size() == 2);
            first->setVisible (a, true); second->setVisible (b, true);
            const auto ticket = source.beginBlock();
            expect (ticket != 0 && feed.visibleConsumers() == 2);
            first->setVisible (a, false);
            expect (source.beginBlock() == ticket && feed.visibleConsumers() == 1);
            juce::AudioBuffer<float> pcm (2, fftSamples); pcm.clear();
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples); feed.poll();
            expect (&first->snapshot() == &second->snapshot(), "Hidden live instances release superseded shared frames");
            first.reset();
            expect (source.beginBlock() == ticket && source.snapshot().peakHolds.size() == 1);
            second->setFrozen (true);
            second.reset();
            expect (source.beginBlock() == 0 && feed.visibleConsumers() == 0 && source.snapshot().peakHolds.empty());
        }

        beginTest ("Freezing a hidden instance captures the current shared signal and its exact peaks");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay hidden (feed), live (feed);
            PlotConsumer hiddenView, liveView;
            auto options = hidden.options(); options.peakHold = true; options.stereo = StereoMode::polarLevel;
            hidden.setOptions (options); live.setOptions (options);
            hidden.setVisible (hiddenView, true); live.setVisible (liveView, true);
            juce::AudioBuffer<float> pcm (2, fftSamples);
            fillTone (pcm, 750, 0);
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples); feed.poll();
            hidden.setVisible (hiddenView, false);
            fillTone (pcm, 1500, fftSamples);
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples * 2); feed.poll();
            hidden.setFrozen (true);
            expect (std::equal (hidden.spectrum().begin(), hidden.spectrum().end(), live.spectrum().begin()));
            expect (std::equal (hidden.peakSpectrum().begin(), hidden.peakSpectrum().end(), live.peakSpectrum().begin()));
            expect (largest (hidden.polarHistory().levels()) > 0.45f);
            const auto* held = &hidden.snapshot();
            hidden.setVisible (hiddenView, true);
            feed.poll();
            expect (&hidden.snapshot() == held && &live.snapshot() != held);
        }

        beginTest ("Batch freeze and clear consume one immutable frame and one feed notification");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            struct Counter : AudioVisualiserFeed::Consumer
            {
                int calls = 0;
                void feedChanged() override { ++calls; }
            } counter;
            feed.addConsumer (counter);
            std::array<PlotConsumer, 3> views;
            std::array<std::unique_ptr<AudioVisualiserDisplay>, 3> displays;
            for (size_t i = 0; i < displays.size(); ++i)
            {
                displays[i] = std::make_unique<AudioVisualiserDisplay> (feed);
                auto options = displays[i]->options();
                options.peakHold = true;
                options.spectrum = SpectrumMode::bars;
                options.bands = 64;
                options.spectrumFrequency.scale = VisualiserScale::linear;
                displays[i]->setOptions (options);
                displays[i]->setVisible (views[i], true);
            }
            juce::AudioBuffer<float> pcm (2, fftSamples);
            fillTone (pcm, 750, 0);
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples);
            counter.calls = 0;
            feed.poll();
            const auto frozenFrame = feed.snapshotPtr();
            for (auto& display : displays) display->setFrozen (true);
            expectEquals (counter.calls, 1);
            for (auto& display : displays) expect (&display->snapshot() == frozenFrame.get());

            counter.calls = 0;
            feed.poll();
            const auto clearFrame = feed.snapshotPtr();
            // Audio accepted after capture belongs after the shared clear boundary.
            juce::AudioBuffer<float> recent (2, 2000);
            for (int ch = 0; ch < 2; ++ch) std::fill_n (recent.getWritePointer (ch), recent.getNumSamples(), 0.5f);
            source.push (recent, 0, recent.getNumSamples(), source.beginBlock());
            waitForSamples (source, fftSamples + 2000);
            for (auto& display : displays) display->clear();
            expectEquals (counter.calls, 1);
            for (auto& display : displays)
            {
                expect (&display->snapshot() == clearFrame.get());
                expect (display->history().empty() && display->raw().empty() && largest (display->peakSpectrum()) == 0.f);
            }
            expect (! clearFrame->history.empty(), "Instance clears preserve the captured shared source history");

            juce::AudioBuffer<float> silence (2, 2800); silence.clear();
            source.push (silence, 0, silence.getNumSamples(), source.beginBlock());
            waitForSamples (source, fftSamples + 4800);
            counter.calls = 0;
            feed.poll();
            const auto resumedFrame = feed.snapshotPtr();
            for (auto& display : displays) display->setFrozen (false);
            expectEquals (counter.calls, 1);
            for (auto& display : displays)
            {
                expect (&display->snapshot() == resumedFrame.get());
                expectEquals (display->raw().size(), size_t { 4800 });
                expectEquals (display->history().size(), size_t { 1 });
                expect (largest (display->peakSpectrum()) > 0.0001f);
                expect (std::equal (display->peakSpectrum().begin(), display->peakSpectrum().end(), displays[0]->peakSpectrum().begin()));
            }
            feed.removeConsumer (counter);
        }

        beginTest ("Captured Clear retains every complete post-boundary transient after the latest FFT is silent");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            std::array<PlotConsumer, 3> views;
            std::array<std::unique_ptr<AudioVisualiserDisplay>, 3> displays;
            for (size_t i = 0; i < displays.size(); ++i)
            {
                displays[i] = std::make_unique<AudioVisualiserDisplay> (feed);
                auto options = displays[i]->options(); options.peakHold = true;
                options.spectrum = SpectrumMode::bars; options.bands = 64;
                options.spectrumFrequency.scale = VisualiserScale::linear;
                displays[i]->setOptions (options);
                displays[i]->setVisible (views[i], true);
            }
            juce::AudioBuffer<float> warmup (2, fftSamples); warmup.clear();
            source.push (warmup, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples); feed.poll();
            const auto captured = feed.snapshotPtr();
            uint64_t input = fftSamples;
            juce::AudioBuffer<float> pcm (2, fftSamples * 3);
            for (int interval = 0; interval < 2; ++interval)
            {
                fillTone (pcm, interval == 0 ? 750.0 : 3000.0, input);
                source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
                input += static_cast<unsigned> (pcm.getNumSamples());
                waitForSamples (source, input);
                pcm.clear();
                source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
                input += static_cast<unsigned> (pcm.getNumSamples());
                const auto silent = waitForSamples (source, input);
                expect (largest (silent.spectrumPower) < 1.e-12f);
                displays[static_cast<size_t> (interval)]->clear();
                expect (&displays[static_cast<size_t> (interval)]->snapshot() == captured.get());
            }
            feed.poll();
            const auto expected = displays[2]->peakSpectrum();
            expect (largest (expected) > 0.2f);
            for (size_t i = 0; i < 2; ++i)
            {
                expect (! displays[i]->history().empty());
                expect (largest (displays[i]->spectrum()) < 1.e-12f);
                for (size_t band = 0; band < expected.size(); ++band)
                    expectWithinAbsoluteError (displays[i]->peakSpectrum()[band], expected[band], 1.e-7f);
            }
        }

        beginTest ("Reconfiguring or enabling peaks retains the original Clear boundary with stopped input");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay display (feed);
            PlotConsumer view;
            auto options = display.options(); options.peakHold = true;
            options.spectrum = SpectrumMode::bars; options.bands = 64;
            options.spectrumFrequency.scale = VisualiserScale::linear;
            display.setOptions (options); display.setVisible (view, true);
            juce::AudioBuffer<float> pcm (2, fftSamples);
            fillTone (pcm, 750, 0);
            source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
            waitForSamples (source, fftSamples); feed.poll(); display.clear();
            options.peakHold = false; display.setOptions (options);
            options.peakHold = true; display.setOptions (options); feed.poll();
            expect (largest (display.peakSpectrum()) == 0.f && largest (display.spectrum()) == 0.f);
            pcm.setSize (2, fftSamples * 3);
            fillTone (pcm, 1500, fftSamples);
            source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
            waitForSamples (source, fftSamples * 4); feed.poll();
            for (auto scale : { VisualiserScale::linear, VisualiserScale::logarithmic, VisualiserScale::mel })
            {
                options.bands /= 2;
                options.spectrumFrequency.scale = scale;
                display.setOptions (options);
                feed.poll();
                expect (largest (display.spectrum()) > 0.01f);
                for (size_t band = 0; band < display.spectrum().size(); ++band)
                    expectWithinAbsoluteError (display.peakSpectrum()[band], display.spectrum()[band], 1.e-7f);
            }
            options.peakHold = false; display.setOptions (options);
            options.peakHold = true; display.setOptions (options); feed.poll();
            expect (largest (display.peakSpectrum()) > 0.01f);
            for (size_t band = 0; band < display.spectrum().size(); ++band)
                expectWithinAbsoluteError (display.peakSpectrum()[band], display.spectrum()[band], 1.e-7f);
        }

        beginTest ("Peak checkpoints follow configuration and reset with channel epochs and sample rates");
        for (int boundary = 0; boundary < 3; ++boundary)
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::stereo());
            source.setActive (true);
            const auto token = source.addPeakHold (VisualiserScale::linear, 20000, 64);
            (void) source.capture();
            juce::AudioBuffer<float> pcm (2, fftSamples * 3);
            fillTone (pcm, 1500, 0);
            source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
            const auto measured = waitForSamples (source, static_cast<uint64_t> (pcm.getNumSamples()));
            VisualiserFilterBank bank;
            bank.prepare (sampleRate, 20000, VisualiserScale::mel, 32);
            std::array<float, 32> expected {};
            bank.project (measured.spectrumPower, expected);
            const auto configured = source.updatePeakHold (token, VisualiserScale::mel, 20000, 32);
            const auto cleared = source.clearPeakHold (token);
            const auto projected = source.snapshot();
            expect (cleared > configured && projected.peakHolds.front().revision == cleared);
            expect (largest (expected) > 0.01f);
            for (size_t band = 0; band < expected.size(); ++band)
                expectWithinAbsoluteError (projected.peakHolds.front().bands[band], expected[band], 1.e-7f);
            if (boundary == 0) source.reset();
            if (boundary == 1) source.configure ({ 1, 0 }, Frame::maxHistorySeconds);
            if (boundary == 2) source.prepare (96000, juce::AudioChannelSet::stereo());
            (void) source.clearPeakHold (token);
            const auto reset = source.snapshot();
            expect (reset.epoch != measured.epoch && reset.history.empty() && reset.raw.empty());
            expect (largest (reset.peakHolds.front().bands) == 0.f);
        }

        beginTest ("Channel changes renew one instance while sample-rate changes renew every live stream");
        {
            AudioVisualiser source;
            source.prepare (sampleRate, juce::AudioChannelSet::create5point1());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay display (feed), unchanged (feed);
            PlotConsumer view, unchangedView;
            auto options = display.options(); options.peakHold = true; options.stereo = StereoMode::polarLevel;
            display.setOptions (options); display.setVisible (view, true);
            unchanged.setOptions (options); unchanged.setVisible (unchangedView, true);
            juce::AudioBuffer<float> pcm (6, fftSamples); pcm.clear();
            for (int i = 0; i < fftSamples; ++i) { pcm.setSample (0, i, 0.5f); pcm.setSample (1, i, 0.5f); }
            source.push (pcm, 0, fftSamples, source.beginBlock());
            waitForSamples (source, fftSamples); feed.poll();
            const auto retained = unchanged.history().size();
            const auto retainedPeak = largest (unchanged.peakSpectrum());
            display.clear();
            const auto epoch = display.snapshot().epoch;
            display.selectPair ({ 2, 3 });
            expect (display.snapshot().epoch != epoch && display.history().empty() && display.raw().empty());
            expectEquals (unchanged.history().size(), retained);
            expectWithinAbsoluteError (largest (unchanged.peakSpectrum()), retainedPeak, 1.e-7f);
            juce::AudioBuffer<float> nextPair (6, fftSamples + 1600);
            nextPair.clear();
            source.push (nextPair, 0, nextPair.getNumSamples(), source.beginBlock());
            waitForSamples (source, fftSamples * 2 + 1600); feed.poll();
            expect (! display.history().empty() && largest (display.peakSpectrum()) == 0.f);
            source.prepare (96000, juce::AudioChannelSet::stereo()); feed.poll();
            expectEquals (display.snapshot().sampleRate, 96000.0);
            expect (display.history().empty() && display.raw().empty() && largest (display.polarHistory().levels()) == 0.f);
            expect (unchanged.history().empty() && unchanged.raw().empty());
        }
    }
};
AudioVisualiserInstanceTests audioVisualiserInstanceTests;
class VisualiserFullRangeTests final : public juce::UnitTest
{
public:
    VisualiserFullRangeTests() : UnitTest ("Visualiser full frequency range", "audio") {}
    void runTest() override
    {
        for (const auto rate : { 48000.0, 96000.0, 192000.0 })
        {
            beginTest ("Full-range curves, bars, history and held peaks retain high-frequency tones at " + juce::String (rate));
            AudioVisualiser analyser;
            analyser.prepare (rate, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (analyser);
            AudioVisualiserDisplay display (feed);
            PlotConsumer consumer;
            display.setVisible (consumer, true);
            uint64_t position = 0;
            // Allow a full post-Clear group of overlapping FFTs plus one publication interval.
            const int samples = fftSamples + 2 * static_cast<int> (rate / Frame::framesPerSecond);
            juce::AudioBuffer<float> pcm (2, samples);
            const auto push = [&] (bool silent)
            {
                for (int ch = 0; ch < 2; ++ch)
                    for (int n = 0; n < samples; ++n)
                        pcm.setSample (ch, n, silent ? 0.f : static_cast<float> (0.5 * std::sin (
                            juce::MathConstants<double>::twoPi * 0.46875 * static_cast<double> (position + static_cast<uint64_t> (n)))));
                analyser.push (pcm, 0, samples, analyser.beginBlock());
                position += static_cast<uint64_t> (samples);
                waitForSamples (analyser, position);
                feed.poll();
            };
            for (const auto scale : { VisualiserScale::linear, VisualiserScale::logarithmic, VisualiserScale::mel })
            for (const auto mode : { SpectrumMode::curve, SpectrumMode::bars })
            {
                auto options = display.options();
                options.spectrumFrequency = { scale, 0, 90 };
                options.historyFrequency = options.spectrumFrequency;
                options.spectrum = mode;
                options.peakHold = true;
                display.setOptions (options);
                display.clear();
                push (false);
                expect (largest (display.spectrum()) > 0.01f, "The live plot includes tones above 22 kHz");
                expect (largest (display.peakSpectrum()) > 0.01f, "Peak hold uses the same full-range bands");
                const auto spectrum = display.spectrum();
                const auto index = static_cast<int> (std::max_element (spectrum.begin(), spectrum.end()) - spectrum.begin());
                const VisualiserBandAxis axis { scale, static_cast<int> (spectrum.size()) };
                expectWithinAbsoluteError (axis.centre (index), visualiserPosition (rate * 0.46875, rate / 2, scale), axis.spacing() * 1.5);
                VisualiserFilterBank history;
                history.prepare (rate, 0, scale, Frame::curveBands);
                std::array<float, Frame::curveBands> levels {};
                expect (! display.history().empty());
                if (! display.history().empty()) history.project (display.history().back(), levels);
                expect (largest (levels) > 0.01f, "Spectrogram history includes the same high-frequency signal");
                push (true);
                expect (largest (display.spectrum()) < 1.e-8f && largest (display.peakSpectrum()) > 0.01f);
            }
            display.setVisible (consumer, false);
        }
        beginTest ("Full-range limits follow sample-rate changes and preserve the rate of a frozen frame");
        AudioVisualiser analyser;
        analyser.prepare (48000, juce::AudioChannelSet::stereo());
        AudioVisualiserFeed feed (analyser);
        AudioVisualiserDisplay display (feed);
        PlotConsumer consumer;
        auto options = display.options();
        options.spectrumFrequency.maximumHz = options.historyFrequency.maximumHz = 0;
        options.peakHold = true;
        display.setOptions (options);
        display.setVisible (consumer, true);
        juce::AudioBuffer<float> pcm (2, 8192);
        for (int ch = 0; ch < 2; ++ch)
            for (int n = 0; n < pcm.getNumSamples(); ++n)
                pcm.setSample (ch, n, static_cast<float> (0.5 * std::sin (juce::MathConstants<double>::twoPi * 0.46875 * n)));
        analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
        waitForSamples (analyser, 8192); feed.poll();
        display.setFrozen (true);
        const auto* held = &display.snapshot();
        analyser.prepare (96000, juce::AudioChannelSet::stereo()); feed.poll();
        expect (&display.snapshot() == held);
        expectWithinAbsoluteError (visualiserMaximumFrequency (display.snapshot().sampleRate, 0), 24000.0, 0.001);
        display.setFrozen (false);
        expectWithinAbsoluteError (visualiserMaximumFrequency (display.snapshot().sampleRate, 0), 48000.0, 0.001);
        expectWithinAbsoluteError (visualiserMaximumFrequency (display.snapshot().sampleRate, 20000), 20000.0, 0.001);
        expect (display.history().empty() && largest (display.peakSpectrum()) == 0.f);
        analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
        waitForSamples (analyser, 16384); feed.poll();
        expect (largest (display.spectrum()) > 0.01f && largest (display.peakSpectrum()) > 0.01f);
        display.setVisible (consumer, false);
    }
} visualiserFullRangeTests;

class VisualiserFrequencyTickTests final : public juce::UnitTest
{
public:
    VisualiserFrequencyTickTests() : UnitTest ("Visualiser axis ticks", "ui") {}
    void runTest() override
    {
        beginTest ("History axes retain a sparse major scale as the panel grows");
        const juce::Font timeFont { juce::FontOptions (12.f) };
        const auto timeText = [] (double value) { return visualiserNumberText (value) + " s"; };
        const auto textWidth = [&] (const juce::String& text) { return juce::GlyphArrangement::getStringWidth (timeFont, text) + 2; };
        for (const double duration : { 15.0, 30.0, 60.0, 120.0 })
        for (const float length : { 160.f, 320.f, 640.f, 1280.f })
        {
            const auto ticks = visualiserLinearTicks (-duration, 0, length, 5.f, false, timeText, textWidth);
            expect (ticks.size() <= 5, "Wider history plots keep a small set of major labels");
            expectWithinAbsoluteError (ticks.front().value, -duration, 0.000001);
            expectWithinAbsoluteError (ticks.back().value, 0.0, 0.000001);
        }
        const auto thirtySeconds = visualiserLinearTicks (-30, 0, 640.f, 5.f, false, timeText, textWidth);
        expectEquals (static_cast<int> (thirtySeconds.size()), 4);
        for (size_t i = 0; i < thirtySeconds.size(); ++i)
            expectWithinAbsoluteError (thirtySeconds[i].value, -30.0 + 10.0 * static_cast<double> (i), 0.000001);
        beginTest ("Linear time and level ticks preserve units, bounds and zero across display ranges");
        for (const auto range : { std::pair { -0.03125, 0.03125 }, std::pair { -1.0, 1.0 }, std::pair { -90.0, 0.0 }, std::pair { -120.0, 0.0 } })
        {
            const auto ticks = visualiserLinearTicks (range.first, range.second, 500.f, 5.f, true, visualiserNumberText,
                [] (const juce::String&) { return 17.f; });
            expectWithinAbsoluteError (ticks.front().value, range.first, 0.000001);
            expectWithinAbsoluteError (ticks.back().value, range.second, 0.000001);
            expect (std::any_of (ticks.begin(), ticks.end(), [] (auto tick) { return std::abs (tick.value) < 0.000001; }));
            for (size_t i = 1; i < ticks.size(); ++i)
            {
                expect (ticks[i].value > ticks[i - 1].value);
                expectWithinAbsoluteError (range.first + ticks[i].position * (range.second - range.first), ticks[i].value, 0.000001);
                expect (ticks[i - 1].labelStart >= ticks[i].labelStart + ticks[i].labelSize + 4.999f);
            }
        }
        beginTest ("Short split-channel axes retain distinct endpoints");
        const auto shortTicks = visualiserFrequencyTicks (24000, VisualiserScale::logarithmic, 30.f, 5.f, true,
            [] (const juce::String&) { return 17.f; });
        expectEquals (static_cast<int> (shortTicks.size()), 2);
        expect (shortTicks.front().labelStart >= shortTicks.back().labelStart + shortTicks.back().labelSize + 5.f);
        beginTest ("Frequency labels cover the full axis without collisions across scales and sizes");
        for (const double maximum : { 2000.0, 8000.0, 22050.0, 24000.0, 48000.0, 96000.0 })
        for (const auto scale : { VisualiserScale::linear, VisualiserScale::logarithmic, VisualiserScale::mel })
        for (const float length : { 160.f, 320.f, 960.f })
        for (const bool vertical : { false, true })
        for (const float fontSize : { 12.f, 20.f })
        {
            const juce::Font font { juce::FontOptions (fontSize) };
            const auto ticks = visualiserFrequencyTicks (maximum, scale, length, 5.f, vertical,
                [&] (const juce::String& text) { return vertical ? fontSize + 2 : juce::GlyphArrangement::getStringWidth (font, text) + 2; });
            expectWithinAbsoluteError (ticks.front().value, visualiserFrequency (0, maximum, scale), 0.001);
            expectWithinAbsoluteError (ticks.back().value, maximum, 0.001);
            for (size_t i = 0; i < ticks.size(); ++i)
            {
                const auto& tick = ticks[i];
                const float margin = vertical ? tick.labelSize * 0.5f : 0.f;
                expect (tick.labelStart >= -margin && tick.labelStart + tick.labelSize <= length + margin + 0.001f);
                expectWithinAbsoluteError (visualiserFrequency (tick.position, maximum, scale), tick.value, 0.001);
                if (i > 0)
                {
                    const auto& previous = ticks[i - 1];
                    expect (tick.value > previous.value);
                    const float clearance = vertical ? previous.labelStart - tick.labelStart - tick.labelSize
                                                     : tick.labelStart - previous.labelStart - previous.labelSize;
                    expect (clearance >= 4.999f, "Axis labels must remain separated");
                }
            }
            if (length == 960.f)
            {
                expect (ticks.size() >= 3, "Frequency axes retain a readable interior reference");
                if (maximum >= 48000 && scale == VisualiserScale::linear)
                    expect (std::any_of (ticks.begin(), ticks.end(), [=] (const auto& tick) { return tick.value > 20000 && tick.value < maximum; }),
                            "High-rate axes need intermediate labels above 20 kHz");
            }
        }
    }
} visualiserFrequencyTickTests;

}
