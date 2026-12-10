#include "audio/SourceMonitor.h"
#include "fixtures/LibraryAudioBackend.h"

namespace
{
AudioVisualiserSnapshot waitForAudio (AudioVisualiser& analyser, AudioVisualiser::InputToken token, size_t count)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000;
    auto result = analyser.snapshot (token);
    while (result.raw.size() < count && juce::Time::getMillisecondCounterHiRes() < deadline)
    {
        juce::Thread::sleep (2);
        result = analyser.snapshot (token);
    }
    return result;
}

class SourceMonitorTests final : public juce::UnitTest
{
public:
    SourceMonitorTests() : UnitTest ("SourceMonitor", "audio") {}

    void runTest() override
    {
        beginTest ("Source channels and analysis follow each consumed layout and ignore unused planes");
        SourceMonitor monitor;
        auto& input = monitor.visualiser();
        monitor.prepare (48000);
        input.setActive (true);
        constexpr int n = AudioVisualiserSnapshot::fftSize;
        juce::AudioBuffer<float> pcm (maximumOutputChannels, n + 32);
        for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
        {
            std::fill_n (pcm.getWritePointer (ch), n + 32, -1.f);
            std::fill_n (pcm.getWritePointer (ch, 16), n, -static_cast<float> (ch + 1) / 32.f);
        }
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, OutputLayout::nineOneSix, OutputLayout::mono })
        {
            const auto width = getChannelCount (layout);
            const auto token = width == 1 ? 0 : input.addInput ({{ width - 2, width - 1 }, VisualiserChannelMode::leftRight});
            {
                juce::UnitTestAllocationChecker allocations (*this);
                monitor.beginBlock();
                monitor.pushInput (pcm, 16, n, layout);
                monitor.endBlock();
            }
            const auto readings = monitor.readings();
            expect (readings.available && readings.layout == layout && readings.discreteChannels == 0);
            for (int ch = 0; ch < maximumOutputChannels; ++ch)
                expectEquals (readings.peaks[static_cast<size_t> (ch)], ch < width ? static_cast<float> (ch + 1) / 32.f : 0.f);
            const auto frame = waitForAudio (input, token, n);
            expect (frame.inputAvailable && frame.channelLabels.size() == width && frame.history.size() == 1);
            expectEquals (static_cast<int> (frame.raw.size()), n);
            if (! frame.raw.empty()) expectEquals (frame.raw.back()[1], -static_cast<float> (width) / 32.f);
            if (width == 1) expect (frame.inputMode == VisualiserChannelMode::left);
            else input.removeInput (token);
        }

        beginTest ("A same-layout handoff within a block removes the previous peak, waveform and FFT");
        monitor.beginBlock();
        monitor.pushInput (pcm, 0, 16, OutputLayout::stereo);
        monitor.inputTrackChanged();
        monitor.pushInput (pcm, 16, n, OutputLayout::stereo);
        monitor.endBlock();
        expectEquals (monitor.readings().peaks[0], 1.f / 32.f);
        const auto frame = waitForAudio (input, 0, n);
        expectEquals (static_cast<int> (frame.raw.size()), n);
        if (! frame.raw.empty()) expectEquals (frame.raw.front()[0], -1.f / 32.f);
        expectEquals (static_cast<int> (frame.history.size()), 1);
        if (! frame.history.empty()) expectEquals (frame.history.front().minimum[0], -1.f / 32.f);

        beginTest ("Numbered ports keep their independent levels with the analyser hidden and on resume");
        input.setActive (false);
        monitor.beginBlock();
        monitor.pushDiscreteInput (pcm, 16, 32, 7);
        monitor.endBlock();
        expectEquals (monitor.readings().discreteChannels, 7);
        expectEquals (monitor.readings().peaks[6], 7.f / 32.f);
        expect (input.snapshot().raw.empty() && input.snapshot().channelLabels.size() == 7);
        input.setActive (true);
        const auto last = input.addInput ({{14, 15}, VisualiserChannelMode::leftRight});
        monitor.beginBlock();
        monitor.pushDiscreteInput (pcm, 0, n, pcm.getNumChannels());
        monitor.endBlock();
        expectEquals (monitor.readings().discreteChannels, maximumOutputChannels);
        const auto live = waitForAudio (input, last, n);
        if (! live.raw.empty()) expectEquals (live.raw.back()[1], -0.5f);
        else expect (false);
        input.removeInput (last);

        beginTest ("Silent PCM releases peaks at 20 dB per second and an idle transport zeros them");
        input.setActive (false);
        pcm.clear();
        for (int block = 0; block < 100; ++block)
        {
            monitor.beginBlock();
            monitor.pushDiscreteInput (pcm, 0, 480, pcm.getNumChannels());
            monitor.endBlock();
        }
        expectWithinAbsoluteError (monitor.readings().peaks[15], 0.1f, 0.00001f);
        monitor.beginBlock();
        monitor.endBlock();
        expectEquals (monitor.readings().peaks[15], 0.f);
        monitor.clear();
        expect (! monitor.readings().available && input.snapshot().channelLabels.isEmpty());
        monitor.prepare (96000);
        expectEquals (input.snapshot().sampleRate, 96000.0);
        expect (input.snapshot().raw.empty());

        beginTest ("Engine observes source before normalization and master after dual mono, before monitor gain");
        juce::TemporaryFile file (".wav");
        std::unique_ptr<juce::OutputStream> stream = file.getFile().createOutputStream();
        auto writer = juce::WavAudioFormat{}.createWriterFor (stream, juce::AudioFormatWriterOptions{}
            .withSampleRate (48000).withChannelLayout (juce::AudioChannelSet::stereo()).withBitsPerSample (24));
        juce::AudioBuffer<float> stereo (2, 24000);
        std::fill_n (stereo.getWritePointer (0), stereo.getNumSamples(), 0.5f);
        std::fill_n (stereo.getWritePointer (1), stereo.getNumSamples(), -0.25f);
        expect (writer && writer->writeFromAudioSampleBuffer (stereo, 0, stereo.getNumSamples()));
        writer.reset();
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        AudioEngine engine (std::move (backend));
        expect (engine.setOutputLayout (OutputLayout::dualMono).isEmpty());
        engine.setGain (0.5);
        expect (engine.initialise().isEmpty());
        expect (engine.loadPlaybackPlan ({{{file.getFile(), 1, std::make_shared<std::atomic<float>> (3.f)}}, -1}));
        engine.getInputVisualiser().setActive (true);
        engine.getVisualiser().setActive (true);
        engine.play();
        juce::AudioBuffer<float> output (2, 256);
        {
            juce::UnitTestAllocationChecker allocations (*this);
            for (int i = 0; i < n / 256; ++i) device->render (output);
        }
        const auto before = waitForAudio (engine.getInputVisualiser(), 0, n);
        const auto after = waitForAudio (engine.getVisualiser(), 0, n);
        expect (before.raw.size() == n && after.raw.size() == n);
        if (! before.raw.empty() && ! after.raw.empty())
        {
            expectWithinAbsoluteError (before.raw.back()[0], 0.5f, 1.e-5f);
            expectWithinAbsoluteError (before.raw.back()[1], -0.25f, 1.e-5f);
            expectWithinAbsoluteError (after.raw.back()[0], 0.375f, 1.e-5f);
            expectWithinAbsoluteError (after.raw.back()[1], 0.375f, 1.e-5f);
        }
        expectWithinAbsoluteError (engine.getSourceMonitor().peaks[1], 0.25f, 1.e-5f);
        expect (engine.getConsoleMeter ("speaker.L").clipped);
        const auto master = engine.getConsoleMeter ("master");
        expect (! master.clipped);
        expectWithinAbsoluteError (master.peak, 0.375f, 1.e-5f);
        expectWithinAbsoluteError (output.getSample (1, 255), 0.1875f, 1.e-5f);

        beginTest ("Seek, stop and release retire source samples independently of master history");
        expect (engine.seekToSeconds (0.25));
        expectEquals (engine.getSourceMonitor().peaks[0], 0.f);
        expect (engine.getInputVisualiser().snapshot().raw.empty());
        expect (engine.getVisualiser().snapshot().epoch == after.epoch);
        device->render (output);
        expect (engine.getSourceMonitor().available);
        {
            const AudioEngine::ScopedPlaybackEdit edit (engine);
            engine.stop();
        }
        expectEquals (engine.getSourceMonitor().peaks[0], 0.f);
        engine.shutdown();
        expect (! engine.getSourceMonitor().available);
        expectEquals (engine.getInputVisualiser().snapshot().sampleRate, 0.0);
    }
} sourceMonitorTests;
}
