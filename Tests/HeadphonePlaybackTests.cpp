#include "audio/GaplessAudioSource.h"
#include "audio/SpatialHeadphones.h"

#if JUCE_MAC && MOONWAKE_OBJECT_AUDIO
 #include "app/RemotePlaybackService.h"
 #include "audio/ObjectAudioReader.h"
 #include "fixtures/ObjectAudioProgramme.h"
#endif

namespace
{
using Set = juce::AudioChannelSet;
using Buffer = juce::AudioBuffer<float>;
constexpr int rate = 48000, unit = 1536, block = 257;
constexpr int referenceStart = unit - 512;

class HeadphonePlaybackTests final : public juce::UnitTest
{
public:
    HeadphonePlaybackTests() : UnitTest ("Headphone playback", "object-audio") {}

    void runTest() override
    {
        beginTest ("Prepare the read-ahead worker and reference ears");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::TimeSliceThread worker ("Headphone playback");
        expect (worker.startThread());
        reference.prepare (rate, maximumOutputChannels);
        for (auto layout : { OutputLayout::fiveOne, OutputLayout::sevenOneFour })
            surround (formats, worker, layout);
       #if JUCE_MAC && MOONWAKE_OBJECT_AUDIO
        objects (formats, worker);
       #endif
    }

private:
    bool prefetched (GaplessAudioSource& source, juce::int64 length)
    {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
        while (source.getTotalLength() > length && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::Thread::sleep (1);
        for (const auto& failure : source.drainPreparationFailures()) expect (false, failure.error);
        expectEquals (source.getTotalLength(), length);
        return source.getTotalLength() == length;
    }

    // Odd callback sizes split both the 1024-frame read-ahead pages and the object updates.
    void render (GaplessAudioSource& source, Buffer& output, const Spatial::Settings& settings)
    {
        const auto before = source.progress();
        source.setSpatialSettings (settings);
        for (int i = 0; i < output.getNumSamples(); i += block)
        {
            juce::UnitTestAllocationChecker allocations (*this);
            source.getNextAudioBlock ({ &output, i, std::min (block, output.getNumSamples() - i) });
        }
        expect (before.generation == source.progress().generation);
        expectWithinAbsoluteError (source.progress().positionSeconds,
                                   before.positionSeconds + output.getNumSamples() / source.outputSampleRate(), 1.e-9);
    }

    void expectPcm (const Buffer& output, const Buffer& expected, int first = 0)
    {
        const int n = output.getNumSamples() - first;
        Buffer error (output.getNumChannels(), n);
        for (int ch = 0; ch < output.getNumChannels(); ++ch)
        {
            error.copyFrom (ch, 0, output, ch, first, n);
            error.addFrom (ch, 0, expected, ch, first, n, -1.f);
        }
        expect (expected.getMagnitude (first, n) > .0001f);
        expectWithinAbsoluteError (error.getMagnitude (0, n), 0.f, 2.e-5f);
    }

    void expectHrtf (const Buffer& output, std::vector<Spatial::Voice> voices,
                     const Spatial::Settings& settings, int warmup = 0)
    {
        reference.reset();
        Buffer expected (2, unit);
        constexpr int count = Spatial::Binaural::blockSize;
        for (int i = referenceStart; i < unit; i += count)
        {
            reference.render (voices, count, settings, expected.getWritePointer (0, i), expected.getWritePointer (1, i));
            for (auto& voice : voices) voice.samples += count;
        }
        expectPcm (output, expected, referenceStart + warmup);
    }

    void surround (juce::AudioFormatManager& formats, juce::TimeSliceThread& worker, OutputLayout layout)
    {
        beginTest ("Prefetched " + toString (layout) + " WAVE keeps speaker directions through yaw and pitch edits");
        const bool heights = layout == OutputLayout::sevenOneFour;
        // WAVE assigns BL/BR before SL/SR, while JUCE puts Lrs/Rrs after the height channels.
        auto wave = Set::create5point1();
        if (heights)
            for (auto role : { Set::leftSurroundSide, Set::rightSurroundSide, Set::topFrontLeft,
                               Set::topFrontRight, Set::topRearLeft, Set::topRearRight })
                wave.addChannel (role);
        const int rear = wave.getChannelIndexForType (Set::leftSurround);
        const int right = wave.getChannelIndexForType (heights ? Set::topRearRight : Set::rightSurround);
        Buffer impulses (wave.size(), unit);
        impulses.clear();
        impulses.setSample (rear, 1043, .75f);
        impulses.setSample (right, 1309, -.5f);
        juce::TemporaryFile file (".wav");
        std::unique_ptr<juce::OutputStream> stream = file.getFile().createOutputStream();
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
            .withSampleRate (rate).withChannelLayout (wave).withBitsPerSample (32)
            .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (! writer) { expect (false, "Could not create surround WAVE"); return; }
        constexpr OutputLayout physicalLayouts[] { OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                                    OutputLayout::sevenOneTwo, OutputLayout::sevenOneFour,
                                                    OutputLayout::nineOneSix };
        constexpr int repetitions = 5 + static_cast<int> (std::size (physicalLayouts));
        for (int i = 0; i < repetitions; ++i) expect (writer->writeFromAudioSampleBuffer (impulses, 0, unit));
        writer.reset();

        GaplessAudioSource source (formats, worker);
        source.prepareToPlay (block, rate);
        expect (source.loadPlan ({ { { file.getFile(), 1 } } }));
        if (! prefetched (source, repetitions * unit)) return;
        Buffer output (2, unit);
        Spatial::Settings settings;
        source.setMonitorMode (MonitorMode::before);
        const auto checkPose = [&]
        {
            render (source, output, settings);
            const auto monitor = source.spatialMonitor();
            expect (monitor.input == Spatial::Input::surround && monitor.layout == layout
                    && monitor.binaural && ! monitor.native);
            expectHrtf (output, {
                { impulses.getReadPointer (rear, referenceStart), heights ? -135.f : -110.f, 0 },
                { impulses.getReadPointer (right, referenceStart), heights ? 135.f : 110.f, heights ? 45.f : 0.f }
            }, settings);
        };
        checkPose();
        settings.bypassed = true;
        settings.yaw = 160;
        checkPose();
        settings.pitch = 35;
        checkPose();

        beginTest ("Changing the virtual room remaps " + toString (layout) + " and bypass restores the stereo fold");
        Buffer original (output);
        settings.layout = heights ? Spatial::Layout::fiveOne : Spatial::Layout::sevenOneFour;
        render (source, output, settings);
        expect (source.spatialMonitor().layout == (heights ? OutputLayout::fiveOne : OutputLayout::sevenOneFour));
        for (int ch = 0; ch < 2; ++ch) original.addFrom (ch, 0, output, ch, 0, unit, -1.f);
        expect (original.getMagnitude (0, unit) > .001f && output.getMagnitude (0, unit) > .001f);
        settings.monitorBypassed = true;
        render (source, output, settings);
        Buffer dry (2, unit);
        ChannelRouter::route (impulses, wave, dry, Set::stereo(), 0, unit);
        expectPcm (output, dry);
        expect (! source.spatialMonitor().binaural);

        beginTest ("Physical speaker outputs keep the normal " + toString (layout) + " routing");
        settings.monitorBypassed = false;
        source.setMonitorMode (MonitorMode::speakers);
        for (auto target : physicalLayouts)
        {
            const auto channels = toAudioChannelSet (target);
            source.setDestinationLayout (channels);
            Buffer physical (channels.size(), unit), routed (channels.size(), unit);
            render (source, physical, settings);
            ChannelRouter::route (impulses, wave, routed, channels, 0, unit);
            expectPcm (physical, routed);
            expect (! source.spatialMonitor().binaural);
        }
    }

   #if JUCE_MAC && MOONWAKE_OBJECT_AUDIO
    void objects (juce::AudioFormatManager& formats, juce::TimeSliceThread& worker)
    {
        beginTest ("A prefetched JOC follows the consumed object poses across live renderer edits");
        juce::TemporaryFile file (".ec3"), cache;
        const auto bytes = ObjectAudioFixture::movingProgramme();
        expect (file.getFile().replaceWithData (bytes.getData(), bytes.getSize()));
        auto decoded = ObjectAudio::open (formats, file.getFile(), Set::stereo());
        if (! decoded.reader || ! decoded.timeline) { expect (false, decoded.error); return; }
        RemotePlaybackService service (cache.getFile());
        TrackSource local;
        local.path = file.getFile().getFullPathName();
        AudioPlaybackItem item { file.getFile(), 1 };
        item.openRemote = service.reference (local);
        GaplessAudioSource source (formats, worker);
        source.prepareToPlay (block, rate);
        expect (source.loadPlan ({ { item } }));
        if (! prefetched (source, 15 * unit)) return;

        Buffer output (2, unit), dry (2, unit);
        Spatial::Settings settings;
        source.setMonitorMode (MonitorMode::before);
        const auto checkUnit = [&] (int index, bool native)
        {
            expect (decoded.reader->read (&dry, 0, unit, index * unit, true, true));
            render (source, output, settings);
            const auto status = source.spatialMonitor();
            expect (status.input == Spatial::Input::objects && status.binaural && status.native == native);
            // Codec trimming shifts the decoded planes relative to the authored access units.
            // Compare the settled pose using the corresponding interval on the reader clock.
            const auto sample = index * unit + referenceStart;
            const auto frame = decoded.timeline->headphonesAt (sample);
            if (! frame || frame->native.getNumChannels() != 2) { expect (false, "Missing JOC signals"); return; }
            const auto speakers = toAudioChannelSet (frame->layout);
            const auto& pcm = native ? frame->native : frame->speakers;
            const auto offset = static_cast<int> (sample - frame->start);
            if (offset + unit - referenceStart > pcm.getNumSamples()) { expect (false, "Incomplete JOC interval"); return; }
            const auto step = static_cast<size_t> (offset / ObjectAudio::HeadphoneFrame::stride);
            std::vector<Spatial::Voice> voices;
            for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
            {
                const auto role = speakers.getTypeOfChannel (ch);
                const auto p = native ? frame->positions[static_cast<size_t> (ch)][step] : Spatial::speakerPosition (role);
                voices.push_back ({ pcm.getReadPointer (ch, offset), p.azimuth, p.elevation, ! native && role == Set::LFE });
            }
            expectHrtf (output, voices, settings, 256);
        };
        checkUnit (0, true);
        settings.bypassed = true;
        settings.yaw = -75;
        settings.pitch = 25;
        checkUnit (1, true);
        settings.renderer = Spatial::Renderer::speakers;
        checkUnit (2, false);
        settings.renderer = Spatial::Renderer::native;
        checkUnit (3, true);
        settings.monitorBypassed = true;
        render (source, output, settings);
        expect (decoded.reader->read (&dry, 0, unit, 4 * unit, true, true));
        expectPcm (output, dry, referenceStart);

        beginTest ("A backward seek at 44.1 kHz lands on the JOC ramp heard by the listener");
        source.clear();
        source.prepareToPlay (block, 44100);
        expect (source.loadPlan ({ { item } }, .144));
        constexpr double duration = 15.0 * unit / rate;
        if (! prefetched (source, juce::roundToInt ((duration - .144) * 44100))) return;
        expect (source.seekToSeconds (.020));
        if (! prefetched (source, juce::roundToInt ((duration - .020) * 44100))) return;
        settings.monitorBypassed = false;
        Buffer resampled (2, 3584);
        render (source, resampled, settings);
        expect (source.spatialMonitor().native && resampled.getMagnitude (0, 3584) > .0001f);
        const auto scene = source.objectScene();
        const double seconds = .020 + 3584.0 / 44100;
        const auto phase = static_cast<float> ((seconds * rate - 3 * unit + 1) / 513);
        expectWithinAbsoluteError (scene.positionSeconds, seconds, 1.e-9);
        expect (scene.points.size() == 2);
        for (const auto& point : scene.points) expectWithinAbsoluteError (point.y, (31 + 15 * phase) / 62, .002f);
    }
   #endif

    Spatial::Headphones reference;
};

HeadphonePlaybackTests headphonePlaybackTests;
}
