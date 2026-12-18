#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include "audio/ChannelMappedAudioSource.h"
#include "audio/GaplessAudioSource.h"
#include "audio/OutputLayout.h"

#include <atomic>
#include <cmath>
#include <thread>

namespace
{
struct ReaderProbe
{
    std::atomic<juce::Thread::ThreadID> audioThread { nullptr };
    std::atomic_bool readOnAudioThread { false };
    std::atomic_bool blockReads { false };
    std::atomic_bool failReads { false };
    juce::int64 length = 200000;
    juce::int64 failFromFrame = std::numeric_limits<juce::int64>::max();
    juce::WaitableEvent readEntered;
    juce::WaitableEvent allowRead;
};

class ProbedAudioReader final : public juce::AudioFormatReader
{
public:
    explicit ProbedAudioReader (ReaderProbe& probeToUse)
        : AudioFormatReader (nullptr, "Probe"), probe (probeToUse)
    {
        sampleRate = 48000.0;
        numChannels = 10;
        bitsPerSample = 32;
        usesFloatingPointData = true;
        lengthInSamples = probe.length;
    }

    static float valueAt (int channel, juce::int64 sample)
    {
        return static_cast<float> (channel + 1) * 0.04f
             + static_cast<float> (sample % 1024) / 4096.0f;
    }

    bool readSamples (int* const* channels, int channelCount, int destinationOffset,
                      juce::int64 startSample, int samples) override
    {
        if (juce::Thread::getCurrentThreadId() == probe.audioThread.load())
            probe.readOnAudioThread.store (true);
        if (probe.blockReads.load())
        {
            probe.readEntered.signal();
            probe.allowRead.wait (5000);
        }
        if (probe.failReads.load() || startSample >= probe.failFromFrame)
            return false;
        for (int channel = 0; channel < channelCount; ++channel)
            if (channels[channel] != nullptr)
                for (int sample = 0; sample < samples; ++sample)
                    reinterpret_cast<float*> (channels[channel])[destinationOffset + sample]
                        = valueAt (channel, startSample + sample);
        return true;
    }

private:
    ReaderProbe& probe;
};

class ProbedAudioFormat final : public juce::AudioFormat
{
public:
    explicit ProbedAudioFormat (ReaderProbe& probeToUse)
        : AudioFormat ("Probe", ".probe"), probe (probeToUse) {}
    juce::Array<int> getPossibleSampleRates() override { return { 48000 }; }
    juce::Array<int> getPossibleBitDepths() override { return { 32 }; }
    bool canDoStereo() override { return true; }
    bool canDoMono() override { return true; }
    juce::AudioFormatReader* createReaderFor (juce::InputStream* stream, bool) override
    {
        auto reader = std::make_unique<ProbedAudioReader> (probe);
        reader->input = stream;
        return reader.release();
    }
    std::unique_ptr<juce::AudioFormatWriter> createWriterFor (
        std::unique_ptr<juce::OutputStream>&,
        const juce::AudioFormatWriterOptions&) override { return {}; }
private:
    ReaderProbe& probe;
};

class NamedLayoutReader final : public juce::AudioFormatReader
{
public:
    NamedLayoutReader (juce::AudioChannelSet layoutToUse, juce::AudioBuffer<float> samplesToUse)
        : AudioFormatReader (nullptr, "Named layout PCM"),
          layout (std::move (layoutToUse)), samples (std::move (samplesToUse))
    {
        sampleRate = 48000.0;
        numChannels = static_cast<unsigned int> (samples.getNumChannels());
        bitsPerSample = 32;
        usesFloatingPointData = true;
        lengthInSamples = samples.getNumSamples();
    }

    juce::AudioChannelSet getChannelLayout() override { return layout; }

    bool readSamples (int* const* channels, int channelCount, int destinationOffset,
                      juce::int64 startSample, int count) override
    {
        for (int channel = 0; channel < channelCount; ++channel)
            if (channels[channel] != nullptr)
                juce::FloatVectorOperations::copy (
                    reinterpret_cast<float*> (channels[channel]) + destinationOffset,
                    samples.getReadPointer (channel, static_cast<int> (startSample)), count);
        return true;
    }

private:
    juce::AudioChannelSet layout;
    juce::AudioBuffer<float> samples;
};

class GaplessReconfigurationTests final : public juce::UnitTest
{
public:
    GaplessReconfigurationTests() : UnitTest ("GaplessReconfiguration", "audio") {}
    void runTest() override
    {
        beginTest ("a failed first decode restores old cached samples and removes transient preparation failures");
        ReaderProbe probe;
        probe.length = 1024;
        juce::AudioFormatManager formats;
        formats.registerFormat (new ProbedAudioFormat (probe), true);
        juce::TimeSliceThread thread ("Output reconfiguration test");
        expect (thread.startThread());
        GaplessAudioSource source (formats, thread);
        source.setDestinationLayout (juce::AudioChannelSet::create7point1point2());
        source.prepareToPlay (256, 48000.0);
        const auto file = juce::File::getCurrentWorkingDirectory()
            .getNonexistentChildFile ("reconfiguration-read-failure", ".probe");
        expect (file.replaceWithText ("probe"));
        expect (source.loadPlan ({ { { file, 41 } }, 0 }));
        const auto before = source.progress();
        probe.failReads.store (true);
        const auto result = source.reconfigureOutput (juce::AudioChannelSet::create5point1(), 96000.0);
        expect (result.failed());
        expect (source.isLoaded());
        expect (! source.progress().readError);
        expectEquals (source.progress().token, before.token);
        expectWithinAbsoluteError (source.progress().positionSeconds, before.positionSeconds, 0.00001);
        expect (source.drainPreparationFailures().empty());
        juce::AudioBuffer<float> block (10, 256);
        for (int callback = 0; callback < 8; ++callback)
        {
            {
                juce::UnitTestAllocationChecker allocations (*this);
                source.getNextAudioBlock ({ &block, 0, 256 });
            }
            for (int channel = 0; channel < 10; ++channel)
                expectWithinAbsoluteError (block.getSample (channel, 128),
                    static_cast<float> (channel + 1) * 0.04f
                        + static_cast<float> ((callback * 256 + 128) % 1024) / 4096.0f, 0.00001f);
        }
        expect (source.progress().sequence > 0);
        expect (! source.progress().readError);
        expect (source.drainPreparationFailures().empty());
        source.clear();
        expect (file.deleteFile());

        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                   OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo,
                                   OutputLayout::nineOneSix })
        {
            checkBufferedRollback (layout, 8192, 0.0, false);
            checkBufferedRollback (layout, 48000, 0.0, false);
            checkBufferedRollback (layout, 200000, 4.0, false);
            checkBufferedRollback (layout, 8192, 0.0, true);
            checkBufferedRollback (layout, 200000, 0.0, false, true);
        }
    }

private:
    void checkBufferedRollback (OutputLayout layout, int length, double start, bool withNext,
                                bool failDecoder = false)
    {
        beginTest ("failed output preparation preserves queued PCM in " + toString (layout)
            + " at " + juce::String (start) + " s of " + juce::String (length)
            + " frames" + (withNext ? " with the next track already prepared" : "")
            + (failDecoder ? " while retaining an open decoder" : ""));
        ReaderProbe probe;
        probe.length = length;
        juce::AudioFormatManager formats;
        formats.registerFormat (new ProbedAudioFormat (probe), true);
        juce::TimeSliceThread thread ("Buffered rollback test");
        expect (thread.startThread());
        GaplessAudioSource source (formats, thread), control (formats, thread);
        const auto speakers = toAudioChannelSet (layout);
        const auto file = juce::File::getCurrentWorkingDirectory()
            .getNonexistentChildFile ("buffered-rollback", ".probe");
        expect (file.replaceWithText ("probe"));
        AudioPlaybackPlan plan { { { file, 41 } }, -1 };
        if (withNext) plan.items.push_back ({ file, 42 });
        for (auto* candidate : { &source, &control })
        {
            candidate->setDestinationLayout (speakers);
            candidate->prepareToPlay (256, 48000.0);
            expect (candidate->loadPlan (plan, start));
            // Joining the producer retains its completed queue while allowing the
            // next operation to fail independently of any ongoing file reads.
            candidate->releaseResources();
        }
        juce::AudioBuffer<float> actual (speakers.size(), 256), expected (speakers.size(), 256);
        source.getNextAudioBlock ({ &actual, 0, 256 });
        control.getNextAudioBlock ({ &expected, 0, 256 });
        const auto before = source.progress();
        if (failDecoder) probe.failReads.store (true);
        else expect (file.deleteFile());
        const auto target = layout == OutputLayout::stereo ? juce::AudioChannelSet::create5point1()
                                                          : juce::AudioChannelSet::stereo();
        const auto result = source.reconfigureOutput (target, 96000.0);
        expect (result.failed());
        expect (source.isLoaded());
        expect (! source.progress().readError);
        expectEquals (source.progress().generation, before.generation);
        expectEquals (source.progress().sequence, before.sequence);
        expectEquals (source.progress().token, before.token);
        expectEquals (source.progress().positionSeconds, before.positionSeconds);
        expect (source.drainPreparationFailures().empty());
        if (failDecoder)
        {
            probe.failReads.store (false);
            source.prepareToPlay (256, 48000.0);
            control.prepareToPlay (256, 48000.0);
        }
        const auto remaining = length - juce::roundToInt (start * 48000.0) + (withNext ? length : 0);
        for (int frame = 256; frame < remaining + 512; frame += 256)
        {
            {
                juce::UnitTestAllocationChecker allocations (*this);
                source.getNextAudioBlock ({ &actual, 0, 256 });
            }
            control.getNextAudioBlock ({ &expected, 0, 256 });
            for (int channel = 0; channel < speakers.size(); ++channel)
                expect (std::equal (actual.getReadPointer (channel), actual.getReadPointer (channel) + 256,
                                    expected.getReadPointer (channel)), "Buffered audio differs from uninterrupted playback");
            if (failDecoder) juce::Thread::sleep (1);
        }
        expect (source.progress().finished);
        expectEquals (source.progress().token, withNext ? uint64_t { 42 } : uint64_t { 41 });
        expect (source.drainPreparationFailures().empty());
        source.clear();
        control.clear();
        if (failDecoder) expect (file.deleteFile());
    }
} gaplessReconfigurationTests;

class ChannelMappedAudioSourceTests final : public juce::UnitTest
{
public:
    ChannelMappedAudioSourceTests()
        : UnitTest ("ChannelMappedAudioSource", "audio")
    {
    }

    void runTest() override
    {
        beginTest ("reads a native 5.1 WAV into matching 7.1.2 speaker roles");
        {
            const auto directory = juce::File::getCurrentWorkingDirectory()
                                       .getChildFile ("build")
                                       .getChildFile ("channel-source-tests");
            expect (directory.createDirectory());
            const auto file = directory.getNonexistentChildFile ("native-5-1", ".wav");
            juce::WavAudioFormat format;
            const auto sourceLayout = juce::AudioChannelSet::create5point1();
            auto output = std::unique_ptr<juce::OutputStream> (file.createOutputStream());
            auto writer = format.createWriterFor (output,
                                                   juce::AudioFormatWriterOptions{}
                    .withSampleRate (48000.0)
                    .withChannelLayout (sourceLayout)
                    .withBitsPerSample (32)
                    .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            expect (writer != nullptr);

            if (writer != nullptr)
            {
                juce::AudioBuffer<float> sourceBuffer (sourceLayout.size(), 32);
                for (int channel = 0; channel < sourceBuffer.getNumChannels(); ++channel)
                    for (int sample = 0; sample < sourceBuffer.getNumSamples(); ++sample)
                        sourceBuffer.setSample (channel, sample, 0.1f * static_cast<float> (channel + 1));
                expect (writer->writeFromAudioSampleBuffer (sourceBuffer, 0, sourceBuffer.getNumSamples()));
                writer.reset();
            }

            std::unique_ptr<juce::AudioFormatReader> reader (
                format.createReaderFor (file.createInputStream().release(), true));
            expect (reader != nullptr);
            if (reader != nullptr)
            {
                const auto destinationLayout = juce::AudioChannelSet::create7point1point2();
                ChannelMappedAudioSource source (std::move (reader), destinationLayout);
                source.prepareToPlay (16, 48000.0);
                juce::AudioBuffer<float> destination (destinationLayout.size(), 16);
                source.getNextAudioBlock ({ &destination, 0, 16 });

                for (int channel = 0; channel < sourceLayout.size(); ++channel)
                {
                    const auto type = sourceLayout.getTypeOfChannel (channel);
                    auto destinationChannel = destinationLayout.getChannelIndexForType (type);
                    if (destinationChannel < 0 && type == juce::AudioChannelSet::leftSurround)
                        destinationChannel = destinationLayout.getChannelIndexForType (
                            juce::AudioChannelSet::leftSurroundSide);
                    if (destinationChannel < 0 && type == juce::AudioChannelSet::rightSurround)
                        destinationChannel = destinationLayout.getChannelIndexForType (
                            juce::AudioChannelSet::rightSurroundSide);

                    expect (destinationChannel >= 0);
                    if (destinationChannel >= 0)
                        expectWithinAbsoluteError (destination.getSample (destinationChannel, 0),
                                                   0.1f * static_cast<float> (channel + 1),
                                                   0.0001f);
                }

                const auto rearLeft = destinationLayout.getChannelIndexForType (
                    juce::AudioChannelSet::leftSurroundRear);
                const auto heightLeft = destinationLayout.getChannelIndexForType (
                    juce::AudioChannelSet::topSideLeft);
                expectWithinAbsoluteError (destination.getSample (rearLeft, 0), 0.0f, 0.0001f);
                expectWithinAbsoluteError (destination.getSample (heightLeft, 0), 0.0f, 0.0001f);
            }

            expect (file.deleteFile());
        }

        beginTest ("named 12, 14 and 16 channel sources retain every speaker and clear only the active region");
        for (const auto output : { OutputLayout::sevenOneFour, OutputLayout::sevenOneSix,
                                    OutputLayout::nineOneFour, OutputLayout::nineOneSix })
        {
            const auto layout = toAudioChannelSet (output);
            juce::AudioBuffer<float> input (layout.size(), 67);
            for (int channel = 0; channel < layout.size(); ++channel)
                for (int frame = 0; frame < input.getNumSamples(); ++frame)
                    input.setSample (channel, frame, 0.025f * static_cast<float> (channel + 1) + 0.001f * static_cast<float> (frame));
            ChannelMappedAudioSource source (
                std::make_unique<NamedLayoutReader> (layout, std::move (input)), layout);
            expect (source.getSourceLayout() == layout);
            source.prepareToPlay (16, 48000.0);
            juce::AudioBuffer<float> rendered (layout.size(), 138);
            for (int channel = 0; channel < layout.size(); ++channel)
                juce::FloatVectorOperations::fill (rendered.getWritePointer (channel), -0.875f, 138);
            source.getNextAudioBlock ({ &rendered, 5, 128 });
            for (int channel = 0; channel < layout.size(); ++channel)
            {
                for (int frame = 0; frame < 67; ++frame)
                    expectWithinAbsoluteError (rendered.getSample (channel, 5 + frame),
                        0.025f * static_cast<float> (channel + 1) + 0.001f * static_cast<float> (frame), 0.000001f);
                expectWithinAbsoluteError (rendered.getMagnitude (channel, 72, 61), 0.0f, 0.000001f);
                expectWithinAbsoluteError (rendered.getSample (channel, 4), -0.875f, 0.000001f);
                expectWithinAbsoluteError (rendered.getSample (channel, 133), -0.875f, 0.000001f);
            }
        }

        beginTest ("stereo source leaves every added speaker silent in larger output layouts");
        for (const auto output : { OutputLayout::sevenOneFour, OutputLayout::sevenOneSix,
                                    OutputLayout::nineOneFour, OutputLayout::nineOneSix })
        {
            const auto layout = toAudioChannelSet (output);
            juce::AudioBuffer<float> input (2, 64);
            juce::FloatVectorOperations::fill (input.getWritePointer (0), 0.25f, 64);
            juce::FloatVectorOperations::fill (input.getWritePointer (1), -0.5f, 64);
            ChannelMappedAudioSource source (std::make_unique<NamedLayoutReader> (
                juce::AudioChannelSet::stereo(), std::move (input)), layout);
            source.prepareToPlay (64, 48000.0);
            juce::AudioBuffer<float> rendered (layout.size(), 64);
            for (int channel = 0; channel < layout.size(); ++channel)
                juce::FloatVectorOperations::fill (rendered.getWritePointer (channel), 0.875f, 64);
            source.getNextAudioBlock ({ &rendered, 0, 64 });
            for (int channel = 0; channel < layout.size(); ++channel)
            {
                const auto role = layout.getTypeOfChannel (channel);
                const auto expected = role == juce::AudioChannelSet::left ? 0.25f
                    : role == juce::AudioChannelSet::right ? -0.5f : 0.0f;
                for (int frame = 0; frame < 64; ++frame)
                    expectWithinAbsoluteError (rendered.getSample (channel, frame), expected, 0.000001f);
            }
        }

        beginTest ("native 9.1.6 downmix preserves every speaker on the correct stereo side");
        {
            using Set = juce::AudioChannelSet;
            const auto layout = Set::create9point1point6();
            juce::AudioBuffer<float> input (16, 17);
            input.clear();
            for (int channel = 0; channel < 16; ++channel)
            {
                input.setSample (channel, channel, 1.0f);
                input.setSample (channel, 16, 1.0f);
            }
            ChannelMappedAudioSource source (
                std::make_unique<NamedLayoutReader> (layout, std::move (input)), Set::stereo());
            source.prepareToPlay (17, 48000.0);
            juce::AudioBuffer<float> rendered (2, 17);
            source.getNextAudioBlock ({ &rendered, 0, 17 });
            for (const auto role : { Set::left, Set::leftSurroundSide, Set::leftSurroundRear,
                                     Set::wideLeft, Set::topFrontLeft, Set::topSideLeft, Set::topRearLeft })
            {
                const auto frame = layout.getChannelIndexForType (role);
                expect (rendered.getSample (0, frame) > 0.0f,
                        "Left speaker dropped: " + Set::getChannelTypeName (role));
                expectWithinAbsoluteError (rendered.getSample (1, frame), 0.0f, 0.000001f);
            }
            for (const auto role : { Set::right, Set::rightSurroundSide, Set::rightSurroundRear,
                                     Set::wideRight, Set::topFrontRight, Set::topSideRight, Set::topRearRight })
            {
                const auto frame = layout.getChannelIndexForType (role);
                expect (rendered.getSample (1, frame) > 0.0f,
                        "Right speaker dropped: " + Set::getChannelTypeName (role));
                expectWithinAbsoluteError (rendered.getSample (0, frame), 0.0f, 0.000001f);
            }
            for (const auto role : { Set::centre, Set::LFE })
            {
                const auto frame = layout.getChannelIndexForType (role);
                expect (rendered.getSample (0, frame) > 0.0f);
                expectWithinAbsoluteError (rendered.getSample (0, frame),
                                           rendered.getSample (1, frame), 0.000001f);
            }
            for (int channel = 0; channel < 2; ++channel)
                expectWithinAbsoluteError (rendered.getSample (channel, 16), 1.0f, 0.000001f,
                                           "Simultaneous full-scale inputs retain normalised headroom.");
        }

        beginTest ("high-quality conversion preserves in-band tones and removes the folded harmonic");
        for (const auto rate : { 44100., 48000., 96000., 192000. })
        {
            const auto layout = juce::AudioChannelSet::stereo();
            // 44.1 kHz retains the 18.9 kHz harmonic. At 96 and 192 kHz the
            // 32 kHz harmonic would fold onto 16 kHz in a 48 kHz render.
            const auto period = rate >= 96000. ? juce::roundToInt (rate / 32000.) * 3 : 7;
            const auto file = writeWave (rate, layout, 0, juce::roundToInt (rate / 5), period);
            const AudioPlaybackPlan plan { { { file, 1 } }, -1 };
            const auto standard = renderPlan (plan, layout, 9600);
            const auto high = renderPlan (plan, layout, 9600, true, 0., true);
            if (rate == 48000.)
                expectSameWaveform (standard, high, rate);
            else
            {
                const auto error = [&] (const juce::AudioBuffer<float>& pcm)
                {
                    double squared = 0.;
                    for (int i = 240; i < 9360; ++i)
                    {
                        const auto phase = juce::MathConstants<double>::twoPi * i * rate / (48000. * period);
                        const auto ideal = .15 + .16 * std::sin (phase)
                                         + (rate == 44100. ? .07 * std::cos (3 * phase) : 0.);
                        const auto delta = pcm.getSample (0, i) - ideal;
                        squared += delta * delta;
                    }
                    return std::sqrt (squared / 9120.);
                };
                const auto residual = error (high);
                expect (residual < .00001 && residual < error (standard) * .01,
                        "RMS error at " + juce::String (rate) + " Hz: " + juce::String (residual, 8));
            }
            expect (file.deleteFile());
        }

        beginTest ("live quality edits preserve queued PCM, elapsed time and varispeed after seeking");
        {
            // The 32 kHz tone aliases in standard mode. Only its DC component
            // survives the high-quality low-pass at the 48 kHz device rate.
            const auto file = writeWave (96000., juce::AudioChannelSet::stereo(), 0, 360000, 3);
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            juce::TimeSliceThread thread ("Resampling quality change");
            expect (thread.startThread());
            GaplessAudioSource source (formats, thread);
            source.prepareToPlay (256, 48000.);
            expect (source.loadPlan ({ { { file, 13 } }, -1 }));
            const auto generation = source.progress().generation;
            juce::AudioBuffer<float> output (2, 256);
            const auto rippleAt = [&] (int target)
            {
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.;
                float ripple = 0;
                while (source.getNextReadPosition() < target && juce::Time::getMillisecondCounterHiRes() < deadline)
                {
                    const auto first = static_cast<int> (source.getNextReadPosition());
                    {
                        juce::UnitTestAllocationChecker allocations (*this);
                        source.getNextAudioBlock ({ &output, 0, std::min (256, target - first) });
                    }
                    const auto end = static_cast<int> (source.getNextReadPosition());
                    if (first == end) juce::Thread::sleep (1);
                    for (int i = std::max (first, target - 256); i < end; ++i)
                        ripple = std::max (ripple, std::abs (output.getSample (0, i - first) - .22f));
                }
                expectEquals (source.progress().generation, generation);
                expectWithinAbsoluteError (source.progress().positionSeconds, target / 48000., 1.e-9);
                return ripple;
            };
            expect (rippleAt (1024) > .01f);
            source.setHighQualityResampling (true);
            expect (rippleAt (76800) < .00001f);
            source.setHighQualityResampling (false);
            expect (rippleAt (153600) > .01f);
            source.setHighQualityResampling (true);
            source.setPlaybackRate (1.25);
            expect (source.seekToSeconds (.5));
            source.getNextAudioBlock ({ &output, 0, 256 });
            expectWithinAbsoluteError (source.progress().positionSeconds, .5 + 320. / 48000., 1.e-9);
            expectWithinAbsoluteError (output.getSample (0, 220), .22f, .00001f);
            source.clear();
            expect (thread.stopThread (2000));
            expect (file.deleteFile());
        }

        beginTest ("continuous native PCM is identical when split across resampled files");
        for (const auto rate : { 44100.0, 96000.0 })
            for (const auto& layout : { juce::AudioChannelSet::stereo(),
                                        juce::AudioChannelSet::create5point1(),
                                        juce::AudioChannelSet::create5point1point2(),
                                        juce::AudioChannelSet::create7point1point2(),
                                        juce::AudioChannelSet::create7point1point4(),
                                        juce::AudioChannelSet::create7point1point6(),
                                        juce::AudioChannelSet::create9point1point4(),
                                        juce::AudioChannelSet::create9point1point6() })
            {
                // Neither split is an integral device-frame duration at both rates.
                const auto whole = writeWave (rate, layout, 0, 12347, 0);
                const auto first = writeWave (rate, layout, 0, 4421, 0);
                const auto second = writeWave (rate, layout, 4421, 3199, 0);
                const auto third = writeWave (rate, layout, 7620, 4727, 0);
                const auto frames = static_cast<int> (std::llround (12347.0 * 48000.0 / rate));
                for (const bool highQuality : { false, true })
                {
                    const auto reference = renderPlan ({ { { whole, 1 } }, -1 }, layout, frames, true, 0., highQuality);
                    const auto split = renderPlan (
                        { { { first, 1 }, { second, 2 }, { third, 3 } }, -1 }, layout, frames, true, 0., highQuality);
                    expectSameWaveform (reference, split, rate);
                    for (int channel = 0; channel < layout.size(); ++channel)
                        expect (reference.getMagnitude (channel, 128, frames - 256) > 0.1f,
                                "Resampled channel " + juce::String (channel + 1) + " must contain source PCM.");
                }
                for (const auto& file : { whole, first, second, third }) expect (file.deleteFile());
            }

        beginTest ("cached native loops preserve phase and cumulative fractional duration");
        for (const auto rate : { 44100.0, 96000.0 })
        for (const auto& layout : { juce::AudioChannelSet::create7point1point2(),
                                    juce::AudioChannelSet::create9point1point6() })
        {
            constexpr auto period = 113;
            constexpr auto repetitions = 200;
            // Two trailing periods also supply the right half of the 96 kHz sinc window.
            const auto whole = writeWave (rate, layout, 0, period * (repetitions + 2), period);
            const auto loop = writeWave (rate, layout, 0, period, period);
            const auto frames = static_cast<int> (std::llround (period * repetitions * 48000.0 / rate));
            for (const bool highQuality : { false, true })
            {
                const auto reference = renderPlan ({ { { whole, 1 } }, -1 }, layout, frames, false, 0., highQuality);
                const auto repeated = renderPlan ({ { { loop, 1 } }, 0 }, layout, frames, false, 0., highQuality);
                expectSameWaveform (reference, repeated, rate);
            }
            expect (whole.deleteFile());
            expect (loop.deleteFile());
        }

        beginTest ("rate changes preserve DC and use one cumulative output clock");
        {
            const auto layout = juce::AudioChannelSet::stereo();
            AudioPlaybackPlan plan;
            long double duration = 0.0L;
            for (const auto rate : { 44100.0, 96000.0, 32000.0, 48000.0, 88200.0 })
            {
                constexpr auto length = 4319;
                plan.items.push_back ({ writeWave (rate, layout, 0, length, -1),
                                        static_cast<uint64_t> (plan.items.size() + 1) });
                duration += length * 48000.0L / rate;
            }
            for (const bool highQuality : { false, true })
            {
                const auto rendered = renderPlan (plan, layout, static_cast<int> (std::llround (duration)),
                                                  true, 0., highQuality);
                float maximumError = 0.0f;
                const auto end = rendered.getNumSamples() - (highQuality ? 128 : 32);
                for (int channel = 0; channel < layout.size(); ++channel)
                    for (int frame = 128; frame < end; ++frame)
                        maximumError = juce::jmax (maximumError,
                            std::abs (rendered.getSample (channel, frame) - 0.25f));
                expectWithinAbsoluteError (maximumError, 0.0f, 0.00001f);
            }
            for (const auto& item : plan.items) expect (item.file.deleteFile());
        }

        beginTest ("mixed source rates retain fractional phase on the device clock");
        for (const auto rate : { 44100.0, 96000.0 })
        {
            const auto layout = juce::AudioChannelSet::stereo();
            constexpr auto length = 4319;
            const auto boundary = length * 48000.0 / rate;
            const auto first = writeWave (rate, layout, 0, length, -2);
            const auto second = writeWave (48000.0, layout, 0, length, -2, boundary);
            const auto frames = static_cast<int> (std::llround (boundary + length));
            const auto rendered = renderPlan ({ { { first, 1 }, { second, 2 } }, -1 }, layout, frames);
            float maximumError = 0.0f;
            for (int frame = static_cast<int> (std::ceil (boundary)) + 64; frame < frames - 32; ++frame)
                maximumError = juce::jmax (maximumError, std::abs (rendered.getSample (0, frame)
                    - static_cast<float> (0.05 + 0.00003 * frame)));
            expectWithinAbsoluteError (maximumError, 0.0f, 0.000001f);
            expect (first.deleteFile());
            expect (second.deleteFile());
        }

        beginTest ("seeking and unavailable items keep the remaining native stream continuous");
        for (const auto rate : { 44100.0, 96000.0 })
        {
            const auto layout = juce::AudioChannelSet::stereo();
            const auto whole = writeWave (rate, layout, 0, 9247, 0);
            const auto first = writeWave (rate, layout, 0, 4319, 0);
            const auto second = writeWave (rate, layout, 4319, 4928, 0);
            const auto missing = first.getSiblingFile ("unavailable-" + first.getFileName());
            constexpr auto seekFrame = 307;
            const auto frames = static_cast<int> (std::llround ((9247.0 - seekFrame) * 48000.0 / rate));
            const auto reference = renderPlan ({ { { whole, 1 } }, -1 }, layout, frames,
                                               true, seekFrame / rate);
            const auto split = renderPlan (
                { { { first, 1 }, { missing, 2 }, { second, 3 } }, -1 }, layout, frames,
                true, seekFrame / rate);
            expectSameWaveform (reference, split, rate);
            for (const auto& file : { whole, first, second }) expect (file.deleteFile());
        }

        beginTest ("gapless callbacks consume cached samples without waiting for disk reads");
        {
            ReaderProbe probe;
            juce::AudioFormatManager formats;
            formats.registerFormat (new ProbedAudioFormat (probe), true);
            juce::TimeSliceThread readAheadThread ("Read isolation test");
            expect (readAheadThread.startThread());
            GaplessAudioSource source (formats, readAheadThread);
            source.setDestinationLayout (juce::AudioChannelSet::create7point1point2());
            source.prepareToPlay (256, 48000.0);
            const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                  .getNonexistentChildFile ("moonwake-reader-probe", ".probe");
            expect (file.replaceWithText ("probe"));
            expect (source.loadPlan ({ { { file, 1 } }, -1 }));
            probe.blockReads.store (true);
            juce::AudioBuffer<float> prefix (10, 256);
            source.getNextAudioBlock ({ &prefix, 0, 256 });
            const auto producerBlocked = probe.readEntered.wait (2000);
            expect (producerBlocked);

            juce::WaitableEvent callbackFinished;
            juce::AudioBuffer<float> output (10, 256);
            std::thread callback ([&]
            {
                probe.audioThread.store (juce::Thread::getCurrentThreadId());
#if JUCE_ENABLE_ALLOCATION_HOOKS
                juce::UnitTestAllocationChecker allocationChecker (*this);
#endif
                source.getNextAudioBlock ({ &output, 0, output.getNumSamples() });
                callbackFinished.signal();
            });
            const auto completedWhileReadBlocked = callbackFinished.wait (1000);
            probe.blockReads.store (false);
            probe.allowRead.signal();
            callback.join();
            expect (completedWhileReadBlocked);
            expect (! probe.readOnAudioThread.load());
            for (int channel = 0; channel < output.getNumChannels(); ++channel)
                expectWithinAbsoluteError (output.getSample (channel, 255),
                    ProbedAudioReader::valueAt (channel, 511), 0.0001f);
            source.clear();
            expect (readAheadThread.stopThread (2000));
            expect (file.deleteFile());
        }

        beginTest ("worker decoding preserves positions, routing and read errors");
        {
            ReaderProbe probe;
            ChannelMappedAudioSource source (
                std::make_unique<ProbedAudioReader> (probe),
                juce::AudioChannelSet::create7point1point2());
            source.prepareToPlay (256, 48000.0);
            juce::AudioBuffer<float> output (10, 256);

            for (int block = 0; block < 300; ++block)
            {
                const auto position = source.getNextReadPosition();
                source.getNextAudioBlock ({ &output, 0, 256 });
                for (int channel = 0; channel < output.getNumChannels(); ++channel)
                    expectWithinAbsoluteError (output.getSample (channel, 255),
                        ProbedAudioReader::valueAt (channel, position + 255), 0.0001f);
                expectEquals (source.getNextReadPosition(), position + 256);
            }

            source.setNextReadPosition (130007);
            source.setDestinationLayout (juce::AudioChannelSet::stereo());
            juce::AudioBuffer<float> stereo (2, 256);
            source.getNextAudioBlock ({ &stereo, 0, 256 });
            expectWithinAbsoluteError (stereo.getSample (1, 0),
                ProbedAudioReader::valueAt (1, 130007), 0.0001f);
            source.setDestinationLayout (juce::AudioChannelSet::create7point1point2());
            source.getNextAudioBlock ({ &output, 0, 256 });
            expectWithinAbsoluteError (output.getSample (9, 0),
                ProbedAudioReader::valueAt (9, 130263), 0.0001f);

            source.setNextReadPosition (source.getTotalLength() - 7);
            source.getNextAudioBlock ({ &output, 0, 256 });
            expectEquals (source.getNextReadPosition(), source.getTotalLength());
            expectWithinAbsoluteError (output.getSample (9, 6),
                ProbedAudioReader::valueAt (9, source.getTotalLength() - 1), 0.0001f);
            expectWithinAbsoluteError (output.getSample (9, 7), 0.0f, 0.0001f);

            probe.failReads.store (true);
            source.setNextReadPosition (1000);
            source.getNextAudioBlock ({ &output, 0, 256 });
            expect (source.hasReadError());
            expectWithinAbsoluteError (output.getMagnitude (0, 256), 0.0f, 0.0001f);
            expectEquals (source.getNextReadPosition(), juce::int64 { 1000 });
            probe.failReads.store (false);
            source.setNextReadPosition (1000);
            expect (! source.hasReadError());
            source.getNextAudioBlock ({ &output, 0, 256 });
            expectWithinAbsoluteError (output.getSample (9, 0),
                ProbedAudioReader::valueAt (9, 1000), 0.0001f);
        }

        beginTest ("gapless FIFO wraps and resumes after starvation without losing frames");
        {
            ReaderProbe probe;
            juce::AudioFormatManager formats;
            formats.registerFormat (new ProbedAudioFormat (probe), true);
            juce::TimeSliceThread thread ("Gapless FIFO test");
            expect (thread.startThread());
            GaplessAudioSource source (formats, thread);
            source.setDestinationLayout (juce::AudioChannelSet::create7point1point2());
            source.prepareToPlay (256, 48000.0);
            const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                  .getNonexistentChildFile ("moonwake-fifo-probe", ".probe");
            expect (file.replaceWithText ("probe"));
            expect (source.loadPlan ({ { { file, 1 } }, -1 }));
            const auto generation = source.progress().generation;
            source.releaseResources();
            juce::AudioBuffer<float> output (10, 256);
            const auto renderAndVerify = [&]
            {
                const auto before = source.getNextReadPosition();
                {
#if JUCE_ENABLE_ALLOCATION_HOOKS
                    juce::UnitTestAllocationChecker allocationChecker (*this);
#endif
                    source.getNextAudioBlock ({ &output, 0, 256 });
                }
                const auto count = static_cast<int> (source.getNextReadPosition() - before);
                for (int channel = 0; channel < 10; ++channel)
                {
                    if (count > 0)
                        expectWithinAbsoluteError (output.getSample (channel, count - 1),
                            ProbedAudioReader::valueAt (channel, before + count - 1), 0.0001f);
                    if (count < 256)
                        expectWithinAbsoluteError (output.getSample (channel, count), 0.0f, 0.0001f);
                }
                return count;
            };
            bool starved = false;
            for (int block = 0; block < 300 && ! starved; ++block)
                starved = renderAndVerify() == 0;
            expect (starved);
            expect (! source.progress().finished);
            const auto stoppedAt = source.getNextReadPosition();
            expectEquals (renderAndVerify(), 0);
            expectEquals (source.getNextReadPosition(), stoppedAt);
            source.prepareToPlay (256, 48000.0);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
            while (source.getNextReadPosition() < 100000
                   && juce::Time::getMillisecondCounterHiRes() < deadline)
                if (renderAndVerify() == 0) juce::Thread::sleep (1);
            expect (source.getNextReadPosition() >= 100000);
            expectEquals (source.progress().generation, generation);
            expectEquals (source.progress().sequence, uint64_t { 0 });
            source.clear();
            expect (thread.stopThread (2000));
            expect (file.deleteFile());
        }

        beginTest ("EOF snapshots identify the last consumed occurrence");
        {
            ReaderProbe probe;
            probe.length = 17;
            juce::AudioFormatManager formats;
            formats.registerFormat (new ProbedAudioFormat (probe), true);
            juce::TimeSliceThread thread ("Gapless snapshot test");
            expect (thread.startThread());
            GaplessAudioSource source (formats, thread);
            source.prepareToPlay (256, 48000.0);
            const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                  .getNonexistentChildFile ("moonwake-snapshot-probe", ".probe");
            expect (file.replaceWithText ("probe"));
            std::atomic_bool stopObserver { false }, inconsistent { false };
            std::thread observer ([&]
            {
                while (! stopObserver.load())
                {
                    const auto progress = source.progress();
                    if (progress.finished && (progress.sequence != 1 || progress.token != 22))
                        inconsistent.store (true);
                }
            });
            juce::AudioBuffer<float> output (2, 34);
            for (int repetition = 0; repetition < 50; ++repetition)
            {
                expect (source.loadPlan ({ { { file, 11 }, { file, 22 } }, -1 }));
                source.getNextAudioBlock ({ &output, 0, 34 });
                const auto progress = source.progress();
                expect (progress.finished);
                expectEquals (progress.sequence, uint64_t { 1 });
            }
            stopObserver.store (true);
            observer.join();
            expect (! inconsistent.load());
            source.clear();
            expect (thread.stopThread (2000));
            expect (file.deleteFile());
        }

        beginTest ("gapless failures distinguish initial rejection from queued audio");
        {
            ReaderProbe probe;
            juce::AudioFormatManager formats;
            formats.registerFormat (new ProbedAudioFormat (probe), true);
            juce::TimeSliceThread thread ("Gapless failure test");
            expect (thread.startThread());
            GaplessAudioSource source (formats, thread);
            source.prepareToPlay (256, 48000.0);
            const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                  .getNonexistentChildFile ("moonwake-failure-probe", ".probe");
            expect (file.replaceWithText ("probe"));
            probe.failReads.store (true);
            expect (! source.loadPlan ({ { { file, 1 }, { file, 2 } }, -1 }));
            auto failures = source.drainPreparationFailures();
            expectEquals (static_cast<int> (failures.size()), 1);
            if (! failures.empty()) expect (! failures.front().hadBufferedAudio);
            probe.failReads.store (false);
            expect (source.loadPlan ({ { { file, 1 } }, -1 }));
            probe.failReads.store (true);
            juce::AudioBuffer<float> output (2, 256);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
            while (! source.progress().readError
                   && juce::Time::getMillisecondCounterHiRes() < deadline)
            {
                // Consume queued PCM so the producer must request fresh samples from the failing reader.
                source.getNextAudioBlock ({ &output, 0, 256 });
                juce::Thread::sleep (1);
            }
            expect (source.progress().readError);
            failures = source.drainPreparationFailures();
            expectEquals (static_cast<int> (failures.size()), 1);
            if (! failures.empty()) expect (failures.front().hadBufferedAudio);
            source.clear();
            expect (thread.stopThread (2000));
            expect (file.deleteFile());
        }

        beginTest ("future read failures report native prefixes retained for playback");
        {
            ReaderProbe probe;
            probe.length = 2048;
            probe.failFromFrame = 1024;
            const auto layout = juce::AudioChannelSet::stereo();
            const auto first = writeWave (48000.0, layout, 0, 97, -1);
            const auto last = writeWave (48000.0, layout, 0, 256, -1);
            const auto partial = first.getSiblingFile (first.getFileNameWithoutExtension() + ".probe");
            expect (partial.replaceWithText ("probe"));
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            formats.registerFormat (new ProbedAudioFormat (probe), false);
            juce::TimeSliceThread thread ("Partial future read test");
            expect (thread.startThread());
            GaplessAudioSource source (formats, thread);
            source.prepareToPlay (256, 48000.0);
            expect (source.loadPlan ({ { { first, 11 }, { partial, 22 }, { last, 33 } }, -1 }));
            const auto failures = source.drainPreparationFailures();
            expectEquals (static_cast<int> (failures.size()), 1);
            if (! failures.empty())
            {
                expectEquals (failures.front().sequence, uint64_t { 1 });
                expect (failures.front().hadBufferedAudio);
            }
            juce::AudioBuffer<float> output (2, 1377);
            source.getNextAudioBlock ({ &output, 0, 161 });
            expectEquals (source.progress().sequence, uint64_t { 1 });
            expectEquals (source.progress().token, uint64_t { 22 });
            source.getNextAudioBlock ({ &output, 161, 1216 });
            expect (source.progress().finished);
            expect (! source.progress().readError);
            expectEquals (source.progress().sequence, uint64_t { 2 });
            for (int frame = 0; frame < 1024; ++frame)
                expectWithinAbsoluteError (output.getSample (0, frame + 97),
                                           ProbedAudioReader::valueAt (0, frame), 0.000001f);
            source.clear();
            expect (thread.stopThread (2000));
            for (const auto& file : { first, partial, last }) expect (file.deleteFile());
        }

        beginTest ("gapless device rate and layout changes resume the consumed occurrence");
        {
            const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                  .getNonexistentChildFile ("moonwake-gapless-rate", ".wav");
            juce::WavAudioFormat wav;
            auto stream = std::unique_ptr<juce::OutputStream> (file.createOutputStream());
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                .withSampleRate (48000.0).withNumChannels (10).withBitsPerSample (24));
            expect (writer != nullptr);
            if (writer)
            {
                juce::AudioBuffer<float> input (10, 2000);
                for (int channel = 0; channel < 10; ++channel)
                    for (int sample = 0; sample < input.getNumSamples(); ++sample)
                        input.setSample (channel, sample, 0.02f * static_cast<float> (channel + 1));
                expect (writer->writeFromAudioSampleBuffer (input, 0, input.getNumSamples()));
                writer.reset();
            }

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            juce::TimeSliceThread thread ("Gapless configuration test");
            expect (thread.startThread());
            {
                GaplessAudioSource source (formats, thread);
                source.setDestinationLayout (juce::AudioChannelSet::create7point1point2());
                source.prepareToPlay (256, 48000.0);
                expect (source.loadPlan ({ { { file, 11 }, { file, 22 } }, 0 }));
                juce::AudioBuffer<float> output (10, 512);
                source.getNextAudioBlock ({ &output, 0, 512 });
                const auto original = source.progress();
                source.prepareToPlay (256, 96000.0);
                expectEquals (source.progress().generation, original.generation);
                expectEquals (source.progress().sequence, original.sequence);
                expectWithinAbsoluteError (source.progress().positionSeconds,
                                           original.positionSeconds, 0.000001);
                source.getNextAudioBlock ({ &output, 0, 512 });
                expectWithinAbsoluteError (source.progress().positionSeconds,
                                           original.positionSeconds + 512.0 / 96000.0, 0.000001);
                for (int channel = 0; channel < 10; ++channel)
                    expectWithinAbsoluteError (output.getSample (channel, 511),
                                               0.02f * static_cast<float> (channel + 1), 0.0001f);

                source.prepareToPlay (256, 48000.0);
                expect (source.seekToSeconds (0.04));
                source.getNextAudioBlock ({ &output, 0, 256 });
                expectEquals (source.progress().sequence, uint64_t { 1 });
                expectEquals (source.progress().token, uint64_t { 22 });
                expectWithinAbsoluteError (source.progress().positionSeconds, 176.0 / 48000.0, 0.000001);
                source.setDestinationLayout (juce::AudioChannelSet::stereo());
                source.setDestinationLayout (juce::AudioChannelSet::create7point1point2());
                expectEquals (source.progress().sequence, uint64_t { 1 });
                {
#if JUCE_ENABLE_ALLOCATION_HOOKS
                    juce::UnitTestAllocationChecker allocationChecker (*this);
#endif
                    source.getNextAudioBlock ({ &output, 0, 256 });
                }
                expectWithinAbsoluteError (output.getSample (9, 255), 0.2f, 0.0001f);
                source.clear();
            }
            expect (thread.stopThread (2000));
            expect (file.deleteFile());
        }
    }

private:
    juce::File writeWave (double rate, const juce::AudioChannelSet& layout,
                         int start, int length, int period, double timelineStart = 0.0)
    {
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getNonexistentChildFile ("moonwake-continuous-pcm", ".wav");
        juce::WavAudioFormat wav;
        // WAV names front heights but lacks the side-height roles. Use the
        // corresponding front pair so the router can feed both height outputs.
        using Set = juce::AudioChannelSet;
        auto waveLayout = layout;
        if (layout.getChannelIndexForType (Set::topSideLeft) >= 0
            && layout.getChannelIndexForType (Set::topFrontLeft) < 0)
        {
            waveLayout.removeChannel (Set::topSideLeft);
            waveLayout.removeChannel (Set::topSideRight);
            waveLayout.addChannel (Set::topFrontLeft);
            waveLayout.addChannel (Set::topFrontRight);
        }
        if (! wav.isChannelLayoutSupported (waveLayout)) waveLayout = Set::discreteChannels (layout.size());
        auto stream = std::unique_ptr<juce::OutputStream> (file.createOutputStream());
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
            .withSampleRate (rate).withChannelLayout (waveLayout)
            .withBitsPerSample (32)
            .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        expect (writer != nullptr, "Could not write " + file.getFullPathName());
        if (writer)
        {
            juce::AudioBuffer<float> input (layout.size(), length);
            for (int channel = 0; channel < layout.size(); ++channel)
                for (int frame = 0; frame < length; ++frame)
                {
                    const auto phase = period > 0
                        ? 2.0 * juce::MathConstants<double>::pi * (start + frame) / period
                        : (start + frame) * (0.031 + channel * 0.0037);
                    input.setSample (channel, frame, period == -1 ? 0.25f
                        : period == -2 ? static_cast<float> (0.05 + 0.00003
                            * (timelineStart + (start + frame) * 48000.0 / rate))
                        : static_cast<float> (0.15 + 0.16 * std::sin (phase)
                                                   + 0.07 * std::cos (phase * 3.0 + channel * 0.1)));
                }
            expect (writer->writeFromAudioSampleBuffer (input, 0, length));
        }
        return file;
    }

    juce::AudioBuffer<float> renderPlan (AudioPlaybackPlan plan,
        const juce::AudioChannelSet& layout, int frames, bool expectEnd = true,
        double startSeconds = 0.0, bool highQuality = false)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::TimeSliceThread thread ("Continuous PCM regression");
        expect (thread.startThread());
        GaplessAudioSource source (formats, thread);
        source.setHighQualityResampling (highQuality);
        source.setDestinationLayout (layout);
        source.prepareToPlay (256, 48000.0);
        const auto loaded = source.loadPlan (std::move (plan), startSeconds);
        expect (loaded);
        juce::AudioBuffer<float> rendered (layout.size(), frames);
        rendered.clear();
        juce::AudioBuffer<float> block (layout.size(), 1024);
        int position = 0, iteration = 0;
        const int sizes[] { 1, 17, 255, 1024 };
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
        while (loaded && position < frames && juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            const auto before = source.getNextReadPosition();
            const auto requested = juce::jmin (sizes[iteration++ % 4], frames - position);
            {
#if JUCE_ENABLE_ALLOCATION_HOOKS
                juce::UnitTestAllocationChecker allocationChecker (*this);
#endif
                source.getNextAudioBlock ({ &block, 0, requested });
            }
            const auto count = static_cast<int> (source.getNextReadPosition() - before);
            for (int channel = 0; channel < layout.size(); ++channel)
                rendered.copyFrom (channel, position, block, channel, 0, count);
            position += count;
            if (count == 0)
            {
                if (source.progress().finished || source.progress().readError) break;
                juce::Thread::sleep (1);
            }
        }
        expectEquals (position, frames);
        expect (! source.progress().readError);
        if (expectEnd && loaded)
        {
            while (! source.progress().finished && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::Thread::sleep (1);
            expect (source.progress().finished);
            expectEquals (source.getTotalLength(), static_cast<juce::int64> (frames));
        }
        source.clear();
        expect (thread.stopThread (2000));
        return rendered;
    }

    void expectSameWaveform (const juce::AudioBuffer<float>& reference,
                             const juce::AudioBuffer<float>& actual, double rate)
    {
        float maximumError = 0.0f;
        for (int channel = 0; channel < reference.getNumChannels(); ++channel)
            for (int frame = 0; frame < reference.getNumSamples(); ++frame)
                maximumError = juce::jmax (maximumError,
                    std::abs (reference.getSample (channel, frame) - actual.getSample (channel, frame)));
        expectWithinAbsoluteError (maximumError, 0.0f, 0.000001f,
            "Rate " + juce::String (rate) + ", channels " + juce::String (reference.getNumChannels()));
    }

};

ChannelMappedAudioSourceTests channelMappedAudioSourceTests;
} // namespace
