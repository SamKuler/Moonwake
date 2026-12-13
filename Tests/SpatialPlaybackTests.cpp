#include "audio/GaplessAudioSource.h"
#include "audio/HeadphonePage.h"
#include "audio/VirtualSpeakers.h"
#include "fixtures/LibraryAudioBackend.h"

#include <cmath>

namespace
{
using Channels = juce::AudioChannelSet;
constexpr int rate = 48000, blockSize = 256;

Spatial::Settings orbit()
{
    Spatial::Settings settings;
    settings.mode = Spatial::Mode::point;
    settings.motion = Spatial::Motion::orbit;
    settings.period = 2;
    return settings;
}

float sampleAt (int channel, juce::int64 frame)
{
    return static_cast<float> (channel + 1) / 16 + static_cast<float> (frame % 257) / 4096;
}

void fillSignal (juce::AudioBuffer<float>& pcm, juce::int64 start, int count)
{
    for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
        for (int i = 0; i < count; ++i)
            pcm.setSample (ch, i, sampleAt (ch, start + i));
}

class SpatialPcm final : public PreparedAudioReader
{
public:
    SpatialPcm (Channels channels, int frames, bool native = false)
        : description { std::move (channels), rate, frames, native }
    {
        if (native)
        {
            using Timeline = ObjectAudio::SceneTimeline;
            scene = std::make_shared<Timeline> (rate);
            const Timeline::Update update { 0, 0, {{ 11, 0, { .25f, .5f, 1 } }} };
            const Timeline::Interval interval { 0, frames };
            scene->append (0, 1, { &update, 1 }, { &interval, 1 });
        }
    }

    PreparedAudioFormat format() const override { return description; }
    juce::String error() const override { return {}; }
    std::shared_ptr<const ObjectAudio::SceneTimeline> objectTimeline() const override { return scene; }
    PreparedRead read (juce::AudioBuffer<float>& pcm, juce::int64 frame, int count) override
    {
        if (blocked.load()) return PreparedRead::pending;
        fillSignal (pcm, frame, count);
        return PreparedRead::ready;
    }

    std::atomic_bool blocked { false };

private:
    PreparedAudioFormat description;
    std::shared_ptr<ObjectAudio::SceneTimeline> scene;
};

AudioPlaybackItem prepared (uint64_t token, std::shared_ptr<SpatialPcm> reader)
{
    AudioPlaybackItem item { {}, token };
    item.openRemote = [reader] (Channels) { return reader; };
    return item;
}

class SpatialPlaybackTests final : public juce::UnitTest
{
public:
    SpatialPlaybackTests() : UnitTest ("Spatial playback", "audio") {}

    void runTest() override
    {
        beginTest ("Create a stereo waveform with distinct channels and seek positions");
        juce::TemporaryFile wav (".wav");
        std::unique_ptr<juce::OutputStream> stream = wav.getFile().createOutputStream();
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
            .withSampleRate (rate).withNumChannels (2).withBitsPerSample (32)
            .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        expect (writer != nullptr);
        if (! writer) return;
        juce::AudioBuffer<float> signal (2, rate);
        fillSignal (signal, 0, rate);
        expect (writer->writeFromAudioSampleBuffer (signal, 0, rate));
        writer.reset();

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::TimeSliceThread worker ("Spatial playback read-ahead");
        expect (worker.startThread());
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOne, OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            beginTest ("Direct preserves stereo and Orbit seeks change the first sample in " + toString (layout));
            const auto channels = toAudioChannelSet (layout);
            GaplessAudioSource source (formats, worker);
            source.setDestinationLayout (channels);
            source.prepareToPlay (blockSize, rate);
            expect (source.loadPlan ({ { { wav.getFile(), 1 } } }));
            expect (source.progress().stereoSource);
            juce::AudioBuffer<float> pcm (channels.size(), blockSize);
            render (source, pcm);
            expectUnchanged (pcm, 0, blockSize, 2, 0);
            if (layout != OutputLayout::stereo)
            {
                Spatial::Settings virtualPair;
                virtualPair.mode = Spatial::Mode::virtualStereo;
                virtualPair.headphones = true;
                virtualPair.speakerAngle = 90;
                virtualPair.yaw = 65;
                source.setSpatialSettings (virtualPair);
                render (source, pcm);
                expectUnchanged (pcm, 0, blockSize, 2, blockSize);
            }

            source.setSpatialSettings (orbit());
            const auto side = channels.getChannelIndexForType (Channels::rightSurroundSide);
            const auto frame = side >= 0 ? rate / 2 : rate / 6; // +90 or +30 degrees.
            expect (source.seekToSeconds (static_cast<double> (frame) / rate));
            render (source, pcm);
            expectPoint (pcm, 0, frame, side >= 0 ? side : channels.getChannelIndexForType (Channels::right));
            expect (source.seekToSeconds (0));
            render (source, pcm);
            expectPoint (pcm, 0, 0, channels.getChannelIndexForType (Channels::centre));
        }

        for (const bool native : { false, true })
            checkHandoff (formats, worker, native);
        checkPause (wav.getFile());
        checkRoomAndHeadphones();
        checkStereoPaths();
        checkSpeakerMaps();
        checkHeadphonePaths();
    }

private:
    void checkSpeakerMaps()
    {
        beginTest ("A source on the left follows the edited physical cabinet across output layouts");
        Spatial::Panner engine;
        for (const auto layout : { OutputLayout::fiveOne, OutputLayout::stereo, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            const auto channels = toAudioChannelSet (layout);
            engine.prepare (channels, rate);
            Spatial::Settings settings;
            settings.mode = Spatial::Mode::point;
            settings.centre.azimuth = -30;
            auto& room = settings.map (layout, false);
            const auto left = channels.getChannelIndexForType (Channels::left);
            const auto right = channels.getChannelIndexForType (Channels::right);
            room.slots[static_cast<size_t> (left)].setPosition ({ 30, 0 });
            room.slots[static_cast<size_t> (right)].setPosition ({ -30, 0 });
            engine.setSettings (settings);
            juce::AudioBuffer<float> pcm (channels.size(), 1);
            pcm.clear();
            pcm.setSample (left, 0, 1.f);
            pcm.setSample (right, 0, 1.f);
            engine.process (pcm, 0, 1, 0.);
            expectWithinAbsoluteError (pcm.getSample (right, 0), 1.f, 1.e-6f, toString (layout));
            expectWithinAbsoluteError (pcm.getSample (left, 0), 0.f, 1.e-6f, toString (layout));
        }
    }

    void checkHeadphonePaths()
    {
        using namespace Spatial;
        constexpr int frames = 4096;
        Panner engine;
        engine.prepare (Channels::stereo(), rate);
        HeadphonePage page;
        page.layout = OutputLayout::fiveOne;
        page.pcm.setSize (6, frames);
        const auto bed = Channels::create5point1();
        Settings settings;
        settings.headphones = true;
        settings.yaw = 55;
        settings.pitch = -18;
        juce::AudioBuffer<float> output (2, frames);
        const auto monitor = [&]
        {
            engine.reset();
            engine.setSettings (settings);
            output.clear();
            juce::UnitTestAllocationChecker check (*this);
            engine.monitor (output, 0, frames, page, 0);
        };

        beginTest ("The same front pair has the same ear response and room tail in stereo and surround");
        page.pcm.clear();
        page.pcm.setSample (bed.getChannelIndexForType (Channels::left), 0, .75f);
        page.pcm.setSample (bed.getChannelIndexForType (Channels::right), 29, -.25f);
        settings.mode = Mode::virtualStereo;
        settings.room = .8f;
        monitor();
        juce::AudioBuffer<float> pair (2, frames);
        for (int ch = 0; ch < 2; ++ch) pair.copyFrom (ch, 0, page.pcm, ch, 0, frames);
        engine.reset();
        engine.process (pair, 0, frames, 0.);
        expect (pair.getMagnitude (1500, 2500) > .0001f);
        for (int ch = 0; ch < 2; ++ch) pair.addFrom (ch, 0, output, ch, 0, frames, -1.f);
        expectWithinAbsoluteError (pair.getMagnitude (0, 512), 0.f, 1.e-5f, "Direct sound");
        expectWithinAbsoluteError (pair.getMagnitude (512, frames - 512), 0.f, 1.e-5f, "Reflections");

        beginTest ("Bass bypasses ear filters and room reflections even without a virtual subwoofer");
        page.pcm.clear();
        page.pcm.setSample (bed.getChannelIndexForType (Channels::LFE), 13, 1.f);
        for (const auto choice : virtualLayouts())
        {
            settings.layout = choice.choice;
            monitor();
            for (int ch = 0; ch < 2; ++ch)
                output.addSample (ch, 13, -.25f);
            expectWithinAbsoluteError (output.getMagnitude (0, frames), 0.f, 1.e-6f, toString (choice.target));
        }
    }

    void checkStereoPaths()
    {
        beginTest ("Original stereo bypasses both ear filters while virtual channels feed both ears");
        Spatial::Panner engine;
        engine.prepare (Channels::stereo(), rate);
        Spatial::Settings settings;
        settings.headphones = true;
        settings.room = .5f;
        settings.yaw = 75;
        settings.motion = Spatial::Motion::orbit;
        settings.centre = { 30, 35, 3 };
        settings.width = 10;
        settings.rotation = 35;
        juce::AudioBuffer<float> pcm (2, 512);
        const auto impulse = [&]
        {
            engine.reset();
            engine.setSettings (settings);
            pcm.clear();
            pcm.setSample (0, 5, .75f);
            juce::UnitTestAllocationChecker check (*this);
            engine.process (pcm, 5, 507, 2.);
        };
        impulse();
        expectEquals (pcm.getSample (0, 5), .75f);
        expectEquals (pcm.getMagnitude (0, 6, 506), 0.f);
        expectEquals (pcm.getMagnitude (1, 0, 512), 0.f);

        settings.mode = Spatial::Mode::virtualStereo;
        settings.yaw = settings.room = 0;
        impulse();
        expect (pcm.getRMSLevel (0, 0, 512) > pcm.getRMSLevel (1, 0, 512));
        expect (pcm.getMagnitude (1, 0, 512) > .001f);
        const juce::AudioBuffer<float> fixed (pcm);
        settings.mode = Spatial::Mode::pair;
        settings.centre = {};
        settings.motion = Spatial::Motion::still;
        settings.rotation = 0;
        settings.width = 60;
        impulse();
        for (int ch = 0; ch < 2; ++ch)
        {
            pcm.addFrom (ch, 0, fixed, ch, 0, 512, -1.f);
            expect (pcm.getMagnitude (ch, 0, 512) < .00001f);
        }
        beginTest ("Turning toward a virtual speaker centres its impulse");
        settings.mode = Spatial::Mode::virtualStereo;
        settings.speakerAngle = 67;
        settings.yaw = -67;
        impulse();
        expect (pcm.getMagnitude (0, 0, 512) > .001f);
        pcm.addFrom (0, 0, pcm, 1, 0, 512, -1.f);
        expect (pcm.getMagnitude (0, 0, 512) < .00001f);

        beginTest ("Custom headphone assignment and position change the rendered signal independently");
        settings.yaw = 0;
        auto& custom = settings.map (OutputLayout::stereo, true);
        settings.speakerAngle = 0;
        custom.slots[0].setPosition ({ -30, 0 });
        custom.slots[1].setPosition ({ 30, 0 });
        impulse();
        for (int ch = 0; ch < 2; ++ch)
        {
            pcm.addFrom (ch, 0, fixed, ch, 0, 512, -1.f);
            expect (pcm.getMagnitude (ch, 0, 512) < .00001f);
        }
        custom.assign (0, 1);
        impulse();
        expect (pcm.getRMSLevel (1, 0, 512) > pcm.getRMSLevel (0, 0, 512));
        custom.slots[1].setPosition ({ -55, 0 });
        impulse();
        expect (pcm.getRMSLevel (0, 0, 512) > pcm.getRMSLevel (1, 0, 512));
        custom.assign (1, -1);
        impulse();
        expectEquals (pcm.getMagnitude (0, 512), 0.f);
    }

    void checkRoomAndHeadphones()
    {
        beginTest ("The stereo pair narrows to a point and distance attenuates both sides");
        Spatial::Panner renderer;
        const auto surround = Channels::create9point1point6();
        renderer.prepare (surround, rate);
        juce::AudioBuffer<float> pcm (surround.size(), 4096);
        Spatial::Settings settings;
        settings.mode = Spatial::Mode::pair;
        const auto impulse = [&]
        {
            renderer.reset();
            renderer.setSettings (settings);
            pcm.clear();
            pcm.setSample (0, 7, .75f);
            pcm.setSample (1, 7, .25f);
            juce::UnitTestAllocationChecker allocations (*this);
            renderer.process (pcm, 7, 4089, 0);
        };
        impulse();
        expectWithinAbsoluteError (pcm.getSample (0, 7), .75f, 1.e-5f);
        expectWithinAbsoluteError (pcm.getSample (1, 7), .25f, 1.e-5f);
        settings.width = 0;
        impulse();
        const int centre = surround.getChannelIndexForType (Channels::centre);
        expectWithinAbsoluteError (pcm.getSample (centre, 7), .5f, 1.e-5f);
        settings.centre.distance = 3;
        impulse();
        expectWithinAbsoluteError (pcm.getSample (centre, 7), .25f, 1.e-5f);

        beginTest ("Room reflections spare LFE and a seek clears the old response");
        settings.mode = Spatial::Mode::point;
        settings.room = .8f;
        impulse();
        expect (pcm.getMagnitude (1500, 2500) > .0001f);
        expectEquals (pcm.getMagnitude (surround.getChannelIndexForType (Channels::LFE), 0, 4096), 0.f);
        renderer.reset();
        pcm.clear();
        renderer.process (pcm, 0, 4096, 80);
        expectEquals (pcm.getMagnitude (0, 4096), 0.f);

        beginTest ("Headphones give the near ear an earlier impulse and Direct restores both channels");
        renderer.prepare (Channels::stereo(), rate);
        settings.headphones = true;
        settings.room = 0;
        settings.centre = { 90, 0, 1 };
        impulse();
        const auto arrival = [&] (int ear)
        {
            for (int n = 7; n < 256; ++n)
                if (std::abs (pcm.getSample (ear, n)) > .008f) return n;
            return 256;
        };
        expect (arrival (0) < 256 && arrival (1) + 10 < arrival (0));
        settings.mode = Spatial::Mode::direct;
        settings.headphones = false;
        renderer.setSettings (settings);
        fillSignal (pcm, 0, 1024);
        renderer.process (pcm, 0, 1024, 1);
        for (int ch = 0; ch < 2; ++ch) expectEquals (pcm.getSample (ch, 1023), sampleAt (ch, 1023));
    }

    void render (GaplessAudioSource& source, juce::AudioBuffer<float>& pcm)
    {
        juce::UnitTestAllocationChecker allocations (*this);
        source.getNextAudioBlock ({ &pcm, 0, blockSize });
    }

    void expectUnchanged (const juce::AudioBuffer<float>& pcm, int offset, int count, int channels, int first)
    {
        for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
            for (int i = 0; i < count; ++i)
            {
                const auto expected = ch < channels ? sampleAt (ch, first + i) : 0.0f;
                if (! juce::approximatelyEqual (pcm.getSample (ch, offset + i), expected))
                {
                    expect (false, "PCM changed on channel " + juce::String (ch) + " at frame " + juce::String (first + i));
                    return;
                }
            }
    }

    void expectPoint (const juce::AudioBuffer<float>& pcm, int offset, int frame, int speaker)
    {
        const auto mid = .5f * (sampleAt (0, frame) + sampleAt (1, frame));
        for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
        {
            const auto expected = speaker < 0 ? mid / std::sqrt (2.0f) : ch == speaker ? mid : 0.0f;
            expectWithinAbsoluteError (pcm.getSample (ch, offset), expected, 1.0e-5f, "Channel " + juce::String (ch));
        }
    }

    void checkHandoff (juce::AudioFormatManager& formats, juce::TimeSliceThread& worker, bool native)
    {
        beginTest (native ? "Buffered Orbit hands off to a rendered stereo scene and back within callbacks"
                          : "Buffered Orbit leaves 5.1 intact across both track boundaries");
        const auto channels = native ? Channels::stereo() : Channels::create5point1();
        GaplessAudioSource source (formats, worker);
        source.setDestinationLayout (channels);
        source.prepareToPlay (blockSize, rate);
        source.setSpatialSettings (orbit());
        constexpr int start = rate / 6, tail = 127;
        auto first = std::make_shared<SpatialPcm> (Channels::stereo(), start + tail);
        first->blocked = true;
        expect (source.loadPlan ({ { prepared (1, first),
                                     prepared (2, std::make_shared<SpatialPcm> (channels, blockSize, native)),
                                     prepared (3, std::make_shared<SpatialPcm> (Channels::stereo(), blockSize)) } },
                                 static_cast<double> (start) / rate));
        juce::AudioBuffer<float> pcm (channels.size(), blockSize);
        for (int i = 0; i < 96; ++i) render (source, pcm);
        expect (source.progress().buffering);
        expectWithinAbsoluteError (source.progress().positionSeconds, static_cast<double> (start) / rate, 1.0e-9);
        expectEquals (pcm.getMagnitude (0, blockSize), 0.0f);
        first->blocked = false;
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000;
        constexpr juce::int64 total = tail + 2 * blockSize;
        while (source.getTotalLength() != total && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::Thread::sleep (1);
        expectEquals (source.getTotalLength(), total);
        expect (source.progress().stereoSource);
        render (source, pcm);
        expectPoint (pcm, 0, start, channels.getChannelIndexForType (Channels::right));
        expectUnchanged (pcm, tail, blockSize - tail, channels.size(), 0);
        expect (! source.progress().stereoSource && source.progress().targetSpecific == native);
        if (native) expect (source.objectScene().points.size() == 1);
        render (source, pcm);
        expectUnchanged (pcm, 0, tail, channels.size(), blockSize - tail);
        expectPoint (pcm, tail, 0, channels.getChannelIndexForType (Channels::centre));
        expect (source.progress().stereoSource && ! source.objectScene().available);
    }

    void checkPause (const juce::File& wav)
    {
        beginTest ("Paused device callbacks freeze Orbit until playback resumes");
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        AudioEngine engine (std::move (backend));
        engine.setGain (1);
        expect (engine.initialise().isEmpty());
        expect (engine.setOutputLayout (OutputLayout::sevenOneTwo).isEmpty());
        engine.setSpatialSettings (orbit());
        expect (engine.loadFile (wav));
        juce::AudioBuffer<float> pcm (10, blockSize);
        engine.play();
        device->render (pcm);
        {
            const AudioEngine::ScopedPlaybackEdit edit (engine);
            engine.pause();
        }
        device->render (pcm); // Consume the final fade block.
        const auto paused = engine.getCurrentPositionSeconds();
        for (int i = 0; i < 96; ++i) device->render (pcm);
        expectEquals (engine.getCurrentPositionSeconds(), paused);
        expectEquals (pcm.getMagnitude (0, blockSize), 0.0f);
        engine.play();
        device->render (pcm);
        const auto channels = Channels::create7point1point2();
        const auto centre = channels.getChannelIndexForType (Channels::centre);
        const auto right = channels.getChannelIndexForType (Channels::right);
        expect (pcm.getMagnitude (centre, 0, blockSize) > .08f);
        for (int i = 0; i < 30; ++i) device->render (pcm);
        expectWithinAbsoluteError (engine.getCurrentPositionSeconds(), paused + 31.0 * blockSize / rate, 1.0e-9);
        expect (pcm.getMagnitude (right, 0, blockSize) > .08f && pcm.getMagnitude (centre, 0, blockSize) < .02f);
    }
};

SpatialPlaybackTests spatialPlaybackTests;
}
