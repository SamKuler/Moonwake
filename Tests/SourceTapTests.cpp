#include "audio/GaplessAudioSource.h"
#include "audio/HeadphoneFrame.h"
#if MOONWAKE_OBJECT_AUDIO
 #include "audio/ObjectAudioReader.h"
 #include "fixtures/ObjectAudioProgramme.h"
#endif

namespace
{
using Set = juce::AudioChannelSet;
using Buffer = juce::AudioBuffer<float>;
constexpr int rate = 48000;

struct InputReader final : PreparedAudioReader
{
    InputReader (Set channels, int frames, bool rendered = false)
        : metadata { std::move (channels), rate, frames, rendered }, pcm (metadata.layout.size(), frames)
    {
        for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
            for (int i = 0; i < frames; ++i)
                pcm.setSample (ch, i, static_cast<float> ((ch + 1) * 256 + i % 251) / 8192.f);
    }

    PreparedAudioFormat format() const override { return metadata; }
    juce::String error() const override { return {}; }
    std::shared_ptr<const ObjectAudio::SceneTimeline> objectTimeline() const override { return timeline; }
    PreparedRead read (Buffer& output, juce::int64 first, int count) override
    {
        if (pending.load()) return PreparedRead::pending;
        for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
            output.copyFrom (ch, 0, pcm, ch, static_cast<int> (first), count);
        readFrames += count;
        return PreparedRead::ready;
    }

    PreparedAudioFormat metadata;
    Buffer pcm;
    std::shared_ptr<ObjectAudio::SceneTimeline> timeline;
    std::atomic_bool pending { false };
    std::atomic<int> readFrames { 0 };
};

AudioPlaybackItem item (uint64_t token, const std::shared_ptr<InputReader>& reader)
{
    AudioPlaybackItem result { {}, token, std::make_shared<std::atomic<float>> (.5f) };
    result.openRemote = [reader] (Set) { return reader; };
    return result;
}

struct Capture final : PlaybackInputTap
{
    explicit Capture (GaplessAudioSource& playback) : source (playback)
    {
        data.clear();
        source.setInputTap (this);
    }

    ~Capture() override { source.setInputTap (nullptr); }

    void inputTrackChanged() noexcept override { starts[static_cast<size_t> (tracks++)] = frames; }
    void pushInput (const Buffer& pcm, int first, int count, OutputLayout layout) noexcept override
    {
        for (const auto& description : outputLayouts())
            if (layout == description.layout)
            {
                layouts[static_cast<size_t> (tracks)] = layout;
                append (pcm, first, count, description.channels.size());
                return;
            }
    }
    void pushDiscreteInput (const Buffer& pcm, int first, int count, int channels) noexcept override
    {
        discrete = channels;
        append (pcm, first, count, channels);
    }
    void append (const Buffer& pcm, int first, int count, int channels) noexcept
    {
        for (int ch = 0; ch < channels; ++ch)
            data.copyFrom (ch, frames, pcm, ch, first, count);
        frames += count;
    }

    GaplessAudioSource& source;
    Buffer data { maximumOutputChannels, 8192 };
    int frames = 0, tracks = 0, discrete = 0;
    std::array<int, 8> starts {};
    std::array<OutputLayout, 8> layouts {};
};

class SourceTapTests final : public juce::UnitTest
{
public:
    SourceTapTests() : UnitTest ("Playback input tap", "audio") {}

    void runTest() override
    {
        beginTest ("Start the playback worker");
        juce::AudioFormatManager formats;
        juce::TimeSliceThread worker ("Playback input tap");
        expect (worker.startThread());
        GaplessAudioSource source (formats, worker);
        source.prepareToPlay (257, rate);
        for (auto target : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                             OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
            checkRouting (source, target);
        checkBoundaries (source);
        checkQueueEdit (source);
        checkObjects (source);
        source.setHighQualityResampling (true);
        checkObjects (source);
        source.setHighQualityResampling (false);
        checkDiscrete (source);
        checkSpeed (source);
       #if MOONWAKE_OBJECT_AUDIO
        checkJoc (source, formats);
       #endif
    }

private:
    bool ready (GaplessAudioSource& source, int frames)
    {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000;
        while (source.getTotalLength() > frames && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::Thread::sleep (1);
        for (const auto& failure : source.drainPreparationFailures()) expect (false, failure.error);
        expectEquals (source.getTotalLength(), static_cast<juce::int64> (frames));
        return source.getTotalLength() == frames;
    }

    void consume (GaplessAudioSource& source, Buffer& output, int start, int count)
    {
        juce::UnitTestAllocationChecker allocations (*this);
        source.getNextAudioBlock ({ &output, start, count });
    }

    void expectPcm (const Buffer& actual, int start, const Buffer& expected, int first, int count)
    {
        float error = 0;
        for (int ch = 0; ch < std::min (actual.getNumChannels(), expected.getNumChannels()); ++ch)
            for (int i = 0; i < count; ++i)
                error = std::max (error, std::abs (actual.getSample (ch, start + i) - expected.getSample (ch, first + i)));
        expectWithinAbsoluteError (error, 0.f, 1.e-6f);
    }

    void checkRouting (GaplessAudioSource& source, OutputLayout target)
    {
        beginTest ("Dry 7.1.4 WAVE channels survive routing to " + toString (target) + " and odd callback sizes");
        source.clear();
        const auto bus = toAudioChannelSet (target);
        source.setDestinationLayout (bus);
        Capture tap (source);
        constexpr int frames = 2179;
        auto wave = Set::create5point1();
        for (auto role : { Set::leftSurroundSide, Set::rightSurroundSide, Set::topFrontLeft,
                           Set::topFrontRight, Set::topRearLeft, Set::topRearRight })
            wave.addChannel (role);
        auto reader = std::make_shared<InputReader> (wave, frames);
        expect (source.loadPlan ({ { item (1, reader) } }));
        if (! ready (source, frames)) return;
        expectEquals (tap.frames, 0);
        Buffer output (bus.size(), frames), expected (bus.size(), frames);
        for (int i = 0; i < frames; i += 257) consume (source, output, i, std::min (257, frames - i));
        expectEquals (reader->readFrames.load(), frames);
        expectEquals (tap.frames, frames);
        expect (tap.layouts[1] == OutputLayout::sevenOneFour);
        const auto canonical = Set::create7point1point4();
        Buffer dry (canonical.size(), frames);
        for (int ch = 0; ch < wave.size(); ++ch)
        {
            const auto type = wave.getTypeOfChannel (ch);
            const auto role = type == Set::leftSurround ? Set::leftSurroundRear
                            : type == Set::rightSurround ? Set::rightSurroundRear : type;
            dry.copyFrom (canonical.getChannelIndexForType (role), 0, reader->pcm, ch, 0, frames);
        }
        expectPcm (tap.data, 0, dry, 0, frames);
        ChannelRouter::route (reader->pcm, wave, expected, bus, 0, frames);
        expected.applyGain (.5f);
        expectPcm (output, 0, expected, 0, frames);
    }

    void checkBoundaries (GaplessAudioSource& source)
    {
        beginTest ("Stalled input, a cached seek and gapless changes follow consumed samples before panning");
        source.clear();
        source.setDestinationLayout (Set::create5point1());
        Spatial::Settings settings;
        settings.mode = Spatial::Mode::point;
        source.setSpatialSettings (settings);
        Capture tap (source);
        auto mono = std::make_shared<InputReader> (Set::mono(), 107);
        auto stereo = std::make_shared<InputReader> (Set::stereo(), 137);
        auto surround = std::make_shared<InputReader> (Set::create5point1(), 99);
        mono->pending = true;
        expect (source.loadPlan ({ { item (1, mono), item (2, stereo), item (3, surround) } }));
        Buffer output (6, 512);
        consume (source, output, 7, 400);
        expectEquals (tap.frames, 0);
        mono->pending = false;
        if (! ready (source, 343)) return;
        consume (source, output, 7, 31);
        expect (source.seekToSeconds (49. / rate));
        if (! ready (source, 294)) return;
        consume (source, output, 11, 420);
        expectEquals (tap.frames, 325);
        expectEquals (tap.tracks, 4);
        expect (tap.starts[0] == 0 && tap.starts[1] == 31 && tap.starts[2] == 89 && tap.starts[3] == 226);
        expect (tap.layouts[1] == OutputLayout::mono && tap.layouts[2] == OutputLayout::mono
                && tap.layouts[3] == OutputLayout::stereo && tap.layouts[4] == OutputLayout::fiveOne);
        expectPcm (tap.data, 31, mono->pcm, 49, 58);
        expectPcm (tap.data, 89, stereo->pcm, 0, 137);
        expectPcm (tap.data, 226, surround->pcm, 0, 99);
        expectEquals (mono->readFrames.load(), 107);
        expectEquals (output.getMagnitude (0, 69, 137), 0.f);
        expect (output.getMagnitude (2, 69, 137) > .01f);
    }

    void checkQueueEdit (GaplessAudioSource& source)
    {
        beginTest ("Editing the queue retains stereo before a mono fold and resets at the next stereo track");
        source.clear();
        source.setDestinationLayout (Set::mono());
        auto first = std::make_shared<InputReader> (Set::stereo(), 181);
        auto second = std::make_shared<InputReader> (Set::stereo(), 127);
        second->pcm.applyGain (-1.f);
        Capture tap (source);
        expect (source.loadPlan ({ { item (1, first) } }));
        if (! ready (source, 181)) return;
        Buffer output (1, 308);
        consume (source, output, 0, 57);
        expect (source.setUpcoming ({ item (2, second) }, -1));
        if (! ready (source, 308)) return;
        consume (source, output, 57, 251);
        expectEquals (tap.tracks, 2);
        expectEquals (tap.starts[1], 181);
        expectEquals (tap.frames, 308);
        expectPcm (tap.data, 0, first->pcm, 0, 181);
        expectPcm (tap.data, 181, second->pcm, 0, 127);
    }

    void checkObjects (GaplessAudioSource& source)
    {
        beginTest (source.getHighQualityResampling() ? "High-quality SRC keeps compatibility channels on the device clock"
                                                   : "A stereo scene taps the compatible mix on the device clock");
        source.clear();
        source.setDestinationLayout (Set::stereo());
        source.prepareToPlay (257, 44100);
        auto reader = std::make_shared<InputReader> (Set::stereo(), 4800, true);
        auto frame = std::make_shared<ObjectAudio::HeadphoneFrame>();
        frame->layout = OutputLayout::sevenOneFour;
        frame->speakers.setSize (12, 4800);
        frame->speakers.clear();
        frame->baseLayout = OutputLayout::fiveOne;
        frame->base.setSize (6, 4800);
        frame->base.clear();
        frame->base.copyFrom (5, 0, reader->pcm, 1, 0, 4800);
        reader->timeline = std::make_shared<ObjectAudio::SceneTimeline> (rate);
        reader->timeline->appendHeadphones (frame);
        Capture tap (source);
        expect (source.loadPlan ({ { item (7, reader) } }));
        if (! ready (source, 4410)) return;
        Buffer output (2, 4410);
        for (int i = 0; i < 4410; i += 257) consume (source, output, i, std::min (257, 4410 - i));
        expectEquals (tap.frames, 4410);
        expect (tap.layouts[1] == OutputLayout::fiveOne);
        expectEquals (tap.data.getMagnitude (0, 0, 4410), 0.f);
        expect (tap.data.getMagnitude (5, 0, 4410) > .05f);
        tap.data.addFrom (5, 0, output, 1, 0, 4410, -2.f);
        expectWithinAbsoluteError (tap.data.getMagnitude (5, 0, 4410), 0.f, 1.e-6f);
    }

    void checkDiscrete (GaplessAudioSource& source)
    {
        beginTest ("Unlabelled tracks preserve numbered planes up to the monitor capacity");
        source.clear();
        source.prepareToPlay (257, rate);
        for (int channels : { 6, 18 })
        {
            auto reader = std::make_shared<InputReader> (Set::discreteChannels (channels), 127);
            Capture tap (source);
            expect (source.loadPlan ({ { item (4, reader) } }));
            if (! ready (source, 127)) return;
            Buffer output (2, 127);
            consume (source, output, 0, 127);
            expectEquals (tap.discrete, std::min (channels, maximumOutputChannels));
            expectPcm (tap.data, 0, reader->pcm, 0, 127);
        }
    }

    void checkSpeed (GaplessAudioSource& source)
    {
        source.setSpatialSettings ({});
        constexpr int frames = 32000;
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            beginTest ("Varispeed changes pitch and media time together on " + toString (layout));
            source.clear();
            const auto bus = toAudioChannelSet (layout);
            source.setDestinationLayout (bus);
            const auto reader = std::make_shared<InputReader> (bus, frames);
            for (int ch = 0; ch < bus.size(); ++ch)
                for (int i = 0; i < frames; ++i)
                    reader->pcm.setSample (ch, i, .4f * std::sin (juce::MathConstants<float>::twoPi
                                                * static_cast<float> (i % 48) / 48.f));
            source.setPlaybackRate (1.35);
            expect (source.loadPlan ({ { item (11, reader) } }));
            if (! ready (source, frames)) return;
            Buffer out (bus.size(), 16384);
            out.clear();
            for (int i = 0; i < 9600; i += 257)
                consume (source, out, i + 1, std::min (257, 9600 - i));
            expectWithinAbsoluteError (source.progress().positionSeconds, .27, 1.1 / rate);
            for (int ch = 0; ch < bus.size(); ++ch)
            {
                expectEquals (out.getSample (ch, 0), 0.f);
                int crossings = 0;
                for (int i = 4800; i < 9600; ++i)
                    if (out.getSample (ch, i) < 0 && out.getSample (ch, i + 1) >= 0) ++crossings;
                expectWithinAbsoluteError (crossings, 135, 1);
                expectWithinAbsoluteError (out.getMagnitude (ch, 4800, 4800), .2f, .003f);
            }
            source.setPlaybackRate (.92);
            expect (source.seekToSeconds (.1));
            if (! ready (source, frames - 4800)) return;
            consume (source, out, 0, 4800);
            expectWithinAbsoluteError (source.progress().positionSeconds, .192, 1.1 / rate);
            source.setPlaybackRate (1.);
            consume (source, out, 0, 6000);
            const auto position = source.getNextReadPosition();
            consume (source, out, 0, 1000);
            expectEquals (source.getNextReadPosition() - position, juce::int64 (1000));
            out.addFrom (0, 0, reader->pcm, 0, 4800 + static_cast<int> (position), 1000, -.5f);
            expectWithinAbsoluteError (out.getMagnitude (0, 0, 1000), 0.f, 1.e-5f);
        }
    }

   #if MOONWAKE_OBJECT_AUDIO
    void checkJoc (GaplessAudioSource& source, juce::AudioFormatManager& formats)
    {
        const auto programme = ObjectAudioFixture::movingProgramme();
        constexpr int frames = 3072;
        const auto stream = [&] { return std::make_unique<juce::MemoryInputStream> (programme, false); };
        auto base = ObjectAudio::open (formats, stream(), Set::stereo(), {}, {}, false,
                                       { -1, ObjectAudio::DecodeMode::channels });
        if (! base.reader) { expect (false, base.error); return; }
        expect (base.reader->getChannelLayout() == Set::create5point0());
        Buffer original (base.sourceChannels, frames);
        expect (base.reader->read (&original, 0, frames, 0, true, true));
        for (auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                            #if MOONWAKE_OOA_HAS_716_914
                             OutputLayout::nineOneFour, OutputLayout::sevenOneSix,
                            #endif
                           })
        {
            beginTest ("JOC retains the decoded 5.0 input when rendering to " + toString (layout));
            source.clear();
            const auto bus = toAudioChannelSet (layout);
            source.setDestinationLayout (bus);
            auto decoded = ObjectAudio::open (formats, stream(), bus);
            if (! decoded.reader || ! decoded.timeline) { expect (false, decoded.error); return; }
            auto reader = std::make_shared<InputReader> (bus, frames, true);
            reader->timeline = decoded.timeline;
            expect (decoded.reader->read (&reader->pcm, 0, frames, 0, true, true));
            Capture tap (source);
            expect (source.loadPlan ({ { item (8, reader) } }));
            if (! ready (source, frames)) return;
            Buffer output (bus.size(), frames);
            consume (source, output, 0, frames);
            expectEquals (tap.frames, frames);
            expect (tap.data.getMagnitude (0, frames) > .0001f);
            expect (tap.layouts[1] == OutputLayout::fiveZero);
            expectPcm (tap.data, 0, original, 0, frames);
            beginTest ("Rendered JOC follows varispeed after a seek on " + toString (layout));
            source.setPlaybackRate (1.35);
            expect (source.seekToSeconds (480. / rate));
            if (! ready (source, frames - 480)) return;
            consume (source, output, 0, 1024);
            const auto scene = source.objectScene();
            const auto expected = (480. + 1024 * 1.35) / rate;
            expectWithinAbsoluteError (source.progress().positionSeconds, expected, 1.1 / rate);
            expectWithinAbsoluteError (scene.positionSeconds, expected, 1.1 / rate);
            expect (scene.available && ! scene.points.empty());
            expect (output.getMagnitude (0, 1024) > .0001f);
            source.setPlaybackRate (1.);
        }
    }
   #endif
};

SourceTapTests sourceTapTests;
}
