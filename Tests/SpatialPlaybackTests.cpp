#include "audio/GaplessAudioSource.h"
#include "audio/AppleSpatialMixer.h"
#include "audio/ChannelRouter.h"
#include "audio/HeadphonePage.h"
#include "audio/VirtualSpeakers.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/SystemAudioFeed.h"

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
            Spatial::Settings virtualPair;
            virtualPair.mode = Spatial::Mode::virtualStereo;
            virtualPair.headphones = true;
            virtualPair.speakerAngle = 90;
            virtualPair.yaw = 65;
            source.setSpatialSettings (virtualPair);
            render (source, pcm);
            expectUnchanged (pcm, 0, blockSize, 2, blockSize);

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
        checkSystemAudio();
        beginTest ("Multichannel seek applies the same field at the same media sample through the original planes");
        {
            const auto channels = Channels::create5point1();
            auto surroundPcm = std::make_shared<SpatialPcm> (channels, rate * 2);
            GaplessAudioSource source (formats, worker);
            source.setDestinationLayout (Channels::stereo());
            source.prepareToPlay (blockSize, rate);
            auto settings = orbit();
            settings.mode = Spatial::Mode::soundfield;
            source.setSpatialSettings (settings);
            expect (source.loadPlan ({ { prepared (1, surroundPcm) } }));
            juce::AudioBuffer<float> pcm (2, blockSize), reference (2, blockSize);
            Spatial::Panner engine;
            engine.prepare (Channels::stereo(), rate);
            engine.setSettings (settings);
            Spatial::HeadphonePage page;
            page.layout = OutputLayout::fiveOne;
            page.pcm.setSize (6, blockSize);
            for (const int at : { rate / 2, rate, rate / 2 })
            {
                expect (source.seekToSeconds (static_cast<double> (at) / rate));
                render (source, pcm);
                fillSignal (page.pcm, at, blockSize);
                ChannelRouter::route (page.pcm, Channels::create5point1(), reference, Channels::stereo(), 0, blockSize);
                engine.reset();
                engine.monitor (reference, 0, blockSize, page, 0, 0, static_cast<double> (at) / rate);
                expect (reference.getMagnitude (0, blockSize) > .1f);
                for (int ch = 0; ch < 2; ++ch) pcm.addFrom (ch, 0, reference, ch, 0, blockSize, -1.f);
                expectWithinAbsoluteError (pcm.getMagnitude (0, blockSize), 0.f, 1.e-5f);
            }
        }
        checkSoundfield();
        checkHeadphonePaths();
        checkObjectBypass();
    }

private:
    void checkSystemAudio()
    {
        SystemAudioFeed feed;
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            beginTest ("System audio follows Orbit on the device clock in " + toString (layout));
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto& device = *backend;
            AudioEngine engine (std::move (backend));
            expect (engine.initialise().isEmpty());
            expect (engine.setOutputLayout (layout).isEmpty());
            expect (engine.selectLiveInput (moonwake::live::systemAudioDeviceID).isEmpty());
            expect (engine.spatialMonitor().input == Spatial::Input::stereo);
            engine.setGain (1.f);
            engine.setSpatialSettings (orbit());
            const auto error = engine.startLiveInput();
            if (error.isNotEmpty()) { expect (false, error); return; }
            juce::AudioBuffer<float> frame (getChannelCount (layout), blockSize);
            feed.push (8);
            auto renderTo = [&] (int blocks)
            {
                for (int b = 0; b < blocks; ++b)
                {
                    feed.push();
                    juce::UnitTestAllocationChecker check (*this);
                    device.render (frame);
                }
            };
            renderTo (32);
            expectWithinAbsoluteError (engine.livePosition(), 32. * blockSize / rate, 1.e-9);
            expect (frame.getMagnitude (1, 0, blockSize) > .1f && frame.getMagnitude (0, 0, blockSize) < .04f);
            const auto input = engine.getSourceMonitor();
            expect (input.available && input.layout == OutputLayout::stereo && input.peaks[0] > .35f && input.peaks[1] < .2f);
            renderTo (312);
            expect (frame.getMagnitude (0, 0, blockSize) > .1f && frame.getMagnitude (1, 0, blockSize) < .04f);
            const auto attachments = device.callbackAttachments;
            auto moving = engine.getSpatialSettings();
            moving.bypassed = true;
            engine.setSpatialSettings (moving);
            renderTo (24);
            expectWithinAbsoluteError (frame.getMagnitude (0, 0, blockSize), .4f, .01f);
            expectWithinAbsoluteError (frame.getMagnitude (1, 0, blockSize), .15f, .01f);
            moving.bypassed = false;
            engine.setSpatialSettings (moving);
            renderTo (39);
            expect (frame.getMagnitude (1, 0, blockSize) > .1f && frame.getMagnitude (0, 0, blockSize) < .04f);
            expectWithinAbsoluteError (engine.livePosition(), 407. * blockSize / rate, 1.e-9);
            expectEquals (device.callbackAttachments, attachments);
            auto direct = Spatial::Settings {};
            direct.map (layout, false).slots[0].setPosition ({ 86, 20 });
            engine.setSpatialSettings (direct);
            renderTo (24);
            expectWithinAbsoluteError (frame.getMagnitude (0, 0, blockSize), .4f, .01f);
            expectWithinAbsoluteError (frame.getMagnitude (1, 0, blockSize), .15f, .01f);
            for (int ch = 2; ch < frame.getNumChannels(); ++ch) expectEquals (frame.getMagnitude (ch, 0, blockSize), 0.f);
            const auto stoppedAt = engine.livePosition();
            engine.stopLiveInput();
            device.render (frame);
            expectEquals (engine.livePosition(), stoppedAt);
            expectEquals (frame.getMagnitude (0, blockSize), 0.f);
            expect (engine.selectLiveInput ({}).isEmpty());
        }

        for (const auto mode : { MonitorMode::before, MonitorMode::binaural, MonitorMode::apple })
        {
            if (mode == MonitorMode::apple && ! AppleSpatialMixer::available()) continue;
            const bool beforeMaster = mode == MonitorMode::before;
            beginTest ("System audio uses one binaural stage with " + monitorModeDisplayName (mode));
            auto backend = std::make_unique<LibraryAudioBackend> (2);
            auto& device = *backend;
            AudioEngine engine (std::move (backend));
            expect (engine.initialise().isEmpty());
            expect (engine.selectLiveInput (moonwake::live::systemAudioDeviceID).isEmpty());
            expect (engine.setMonitorMode (mode).isEmpty());
            if (! beforeMaster) expect (engine.setOutputLayout (OutputLayout::nineOneSix).isEmpty());
            expect (engine.setOutputRouting ({ 1, 0 }).isEmpty());
            auto settings = orbit();
            settings.motion = Spatial::Motion::still;
            settings.centre.azimuth = 30.f;
            engine.setSpatialSettings (settings);
            expect (engine.supportsHeadTracking());
            const auto error = engine.startLiveInput();
            if (error.isNotEmpty()) { expect (false, error); return; }
            feed.push (8);
            juce::AudioBuffer<float> frame (2, blockSize);
            const auto run = [&]
            {
                for (int n = 0; n < 30; ++n)
                {
                    feed.push();
                    device.render (frame);
                }
            };
            run();
            expect (frame.getMagnitude (0, 0, blockSize) > .001f && frame.getMagnitude (1, 0, blockSize) > .001f);
            const auto left = engine.getConsoleMeter ("speaker.L").peak;
            const auto right = engine.getConsoleMeter ("speaker.R").peak;
            expect (beforeMaster ? left > .001f && right > .001f : left < .001f && right > .01f);
            const auto attachments = device.callbackAttachments;
            settings.monitorBypassed = true;
            engine.setSpatialSettings (settings);
            run();
            expect (frame.getMagnitude (0, 0, blockSize) > .001f && frame.getMagnitude (1, 0, blockSize) < .0001f,
                    "Bypassing headphones keeps the right pan and port swap");
            if (beforeMaster)
            {
                settings.bypassed = true;
                settings.monitorBypassed = false;
                settings.map (OutputLayout::stereo, true).assign (0, -1);
                settings.map (OutputLayout::stereo, true).assign (1, -1);
                engine.setSpatialSettings (settings);
                run();
                expect (frame.getMagnitude (0, blockSize) < .0001f);
                expect (engine.getSourceMonitor().peaks[0] > .35f);
            }

            beginTest ("Both bypasses preserve console gain, mute and port swap with " + monitorModeDisplayName (mode));
            engine.setGain (.5);
            expect (engine.setOutputChannelMix (Channels::left, 1.f, true, false));
            expect (engine.setOutputChannelMix (Channels::right, .5f, false, false));
            settings.bypassed = true;
            settings.monitorBypassed = true;
            engine.setSpatialSettings (settings);
            run();
            const auto bus = toAudioChannelSet (engine.getOutputLayout());
            juce::AudioBuffer<float> master (bus.size(), 1), expected (2, 1);
            master.clear();
            master.setSample (1, 0, .15f * .5f);
            ChannelRouter::route (master, bus, expected, Channels::stereo(), 0, 1);
            expectWithinAbsoluteError (frame.getMagnitude (0, 0, blockSize), .5f * expected.getSample (1, 0), .001f);
            expectWithinAbsoluteError (frame.getMagnitude (1, 0, blockSize), 0.f, .0001f);
            expectEquals (device.callbackAttachments, attachments);
            expect (engine.supportsHeadTracking() && engine.getMonitorMode() == mode);
            expect (engine.getSpatialSettings() == settings);
        }
    }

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

    void checkSoundfield()
    {
        using namespace Spatial;
        beginTest ("An unedited field preserves the bus and bypass restores each original sample");
        for (auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                             OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            const auto set = toAudioChannelSet (layout);
            Panner engine;
            engine.prepare (set, rate);
            Settings settings;
            settings.mode = Mode::soundfield;
            juce::AudioBuffer<float> block (set.size(), blockSize);
            for (bool bypassed : { false, true })
            {
                settings.bypassed = bypassed;
                if (bypassed) settings.centre.azimuth = 90;
                engine.setSettings (settings);
                fillSignal (block, 0, blockSize);
                {
                    juce::UnitTestAllocationChecker check (*this);
                    engine.process (block, 0, blockSize, 0., layout);
                }
                expectUnchanged (block, 0, blockSize, set.size(), 0);
            }
        }
        beginTest ("Field rotation follows media time, preserves the LFE and leaves speaker calibration alone");
        const auto layout = OutputLayout::fiveOne;
        Panner engine;
        engine.prepare (Channels::create5point1(), rate);
        Settings settings;
        settings.mode = Mode::soundfield;
        settings.motion = Motion::orbit;
        settings.period = 4;
        juce::AudioBuffer<float> bed (6, blockSize);
        const auto rotate = [&] (double seconds)
        {
            engine.reset();
            engine.setSettings (settings);
            bed.clear();
            bed.setSample (2, 0, .75f);
            bed.setSample (3, 0, .25f);
            juce::UnitTestAllocationChecker check (*this);
            engine.process (bed, 0, blockSize, seconds, layout);
        };
        rotate (1);
        expect (bed.getSample (1, 0) > 0 && bed.getSample (5, 0) > 0);
        for (int ch : { 0, 2, 4 }) expectWithinAbsoluteError (bed.getSample (ch, 0), 0.f, 1.e-5f);
        expectWithinAbsoluteError (bed.getSample (3, 0), .25f, 1.e-6f);
        rotate (0);
        expectWithinAbsoluteError (bed.getSample (2, 0), .75f, 1.e-5f);
        beginTest ("A channel pendulum composes with field orbit at the seek clock, leaving LFE independent");
        Trajectory swing;
        swing.motion = Motion::pendulum;
        swing.period = 4;
        swing.phaseOffset = .5;
        settings.field (layout).set (2, swing);
        settings.period = 12;
        for (const double seconds : { 1., 0., 1. })
        {
            rotate (seconds);
            // At one second, the field adds 30 degrees to the centre voice's -60.
            expectWithinAbsoluteError (bed.getSample (seconds > 0 ? 0 : 2, 0), .75f, 1.e-5f);
            expectWithinAbsoluteError (bed.getSample (3, 0), .25f, 1.e-6f);
        }

        beginTest ("A source can orbit independently while the field and surround feeds are stationary");
        settings.motion = Motion::still;
        Trajectory orbiting;
        orbiting.motion = Motion::orbit;
        orbiting.period = 12;
        settings.field (layout).set (2, orbiting);
        engine.reset();
        engine.setSettings (settings);
        bed.clear();
        bed.setSample (2, 0, .5f);
        bed.setSample (4, 1, .25f);
        {
            juce::UnitTestAllocationChecker check (*this);
            engine.process (bed, 0, blockSize, 1., layout);
        }
        expectWithinAbsoluteError (bed.getSample (1, 0), .5f, 1.e-5f);
        expectWithinAbsoluteError (bed.getSample (2, 0), 0.f, 1.e-5f);
        expectWithinAbsoluteError (bed.getSample (4, 1), .25f, 1.e-6f);
        Trajectory centreTrack;
        centreTrack.centre = { -30, 0, 1 };
        settings.field (layout).set (2, centreTrack);
        rotate (0);
        expectWithinAbsoluteError (bed.getSample (0, 0), .75f, 1.e-5f);
        expectWithinAbsoluteError (bed.getSample (2, 0), 0.f, 1.e-5f);
        expect (engine.getSettings().physical == Settings {}.physical);

        beginTest ("Moving the centre alone preserves the original 5.1 surround routing and folded bass");
        for (auto destination : { OutputLayout::stereo, OutputLayout::nineOneSix })
        {
            const auto set = toAudioChannelSet (destination);
            HeadphonePage input;
            input.layout = layout;
            input.pcm.setSize (6, blockSize);
            input.pcm.clear();
            input.pcm.setSample (3, 1, .25f);
            input.pcm.setSample (4, 2, .5f);
            input.pcm.setSample (5, 3, .75f);
            juce::AudioBuffer<float> mix (set.size(), blockSize);
            ChannelRouter::route (input.pcm, Channels::create5point1(), mix, set, 0, blockSize);
            const juce::AudioBuffer<float> original (mix);
            input.pcm.setSample (2, 0, .5f);
            ChannelRouter::route (input.pcm, Channels::create5point1(), mix, set, 0, blockSize);
            Panner field;
            field.prepare (set, rate);
            field.setSettings (settings);
            field.monitor (mix, 0, blockSize, input, 0);
            expectWithinAbsoluteError (mix.getSample (0, 0), .5f, 1.e-5f);
            mix.addSample (0, 0, -.5f);
            for (int ch = 0; ch < set.size(); ++ch)
                mix.addFrom (ch, 0, original, ch, 0, blockSize, -1.f);
            expectWithinAbsoluteError (mix.getMagnitude (0, blockSize), 0.f, 1.e-5f);
        }

        beginTest ("Source movement and world-space dragging are inverses after a tilt, roll and translation");
        settings.centre = { 65, -30, 1 };
        settings.rotation = -23;
        settings.offsetX = .75f;
        settings.offsetY = -.2f;
        settings.offsetZ = .3f;
        const FieldTransform transform (settings, 0);
        const Cartesian input { -.25f, .4f, -.8f };
        const auto back = transform.inverse (transform.apply (input));
        expectWithinAbsoluteError (back.x, input.x, 1.e-6f);
        expectWithinAbsoluteError (back.y, input.y, 1.e-6f);
        expectWithinAbsoluteError (back.z, input.z, 1.e-6f);

        beginTest ("A mono point uses the original plane, including when normal routing only feeds the centre");
        HeadphonePage mono;
        mono.layout = OutputLayout::mono;
        mono.pcm.setSize (1, blockSize);
        mono.pcm.clear();
        mono.pcm.setSample (0, 0, .75f);
        settings = {};
        settings.mode = Mode::point;
        settings.centre.azimuth = 30;
        engine.setSettings (settings);
        engine.reset();
        bed.clear();
        bed.setSample (2, 0, .75f);
        engine.monitor (bed, 0, blockSize, mono, 0);
        expectWithinAbsoluteError (bed.getSample (1, 0), .75f, 1.e-5f);
        expectWithinAbsoluteError (bed.getSample (2, 0), 0.f, 1.e-5f);

        beginTest ("A native voice rotates with the bed and honours its source position override before rotation");
        auto frame = std::make_shared<ObjectAudio::HeadphoneFrame>();
        frame->layout = layout;
        frame->native.setSize (2, blockSize);
        frame->slots = { { 3, 0, true, Channels::unknown }, { 4, 1, false, Channels::centre } };
        frame->positions = { { { 0, 0, 1 } }, { { 0, 0, 1 } } };
        frame->lfe = { false, false };
        HeadphonePage page;
        page.layout = layout;
        page.token = 17;
        page.pcm.setSize (maximumOutputChannels + 2, blockSize);
        page.pcm.clear();
        page.pcm.setSample (maximumOutputChannels, 0, .5f);
        page.pcm.setSample (maximumOutputChannels + 1, 1, .25f);
        page.controls.resize (blockSize / HeadphonePage::stride, { frame, 0 });
        settings.mode = Mode::soundfield;
        engine.setSettings (settings);
        const auto native = [&]
        {
            engine.reset();
            bed.clear();
            juce::UnitTestAllocationChecker check (*this);
            engine.monitor (bed, 0, blockSize, page, 0);
        };
        native();
        expectWithinAbsoluteError (bed.getSample (1, 0), .5f, 1.e-5f);
        expectWithinAbsoluteError (bed.getSample (1, 1), .25f, 1.e-5f);
        ObjectAudio::ObjectMix mix;
        mix.token = page.token;
        mix.edits[0].id = 3;
        mix.edits[0].position = ObjectAudio::Position { .25f, .5f - std::sqrt (3.f) / 4, 0 };
        engine.setObjectMix (mix);
        native();
        expectWithinAbsoluteError (bed.getSample (2, 0), .5f, 1.e-5f);
        expectWithinAbsoluteError (bed.getSample (1, 1), .25f, 1.e-5f);
    }

    void checkHeadphonePaths()
    {
        using namespace Spatial;
        constexpr int frames = 4096;
        Panner engine;
        engine.prepare (Channels::stereo(), rate);
        engine.setMonitorMode (MonitorMode::before);
        HeadphonePage page;
        page.layout = OutputLayout::fiveOne;
        page.pcm.setSize (6, frames);
        const auto bed = Channels::create5point1();
        Settings settings;
        settings.yaw = 55;
        settings.pitch = -18;
        juce::AudioBuffer<float> output (2, frames);
        const auto monitor = [&] (double seconds = 0.)
        {
            engine.reset();
            engine.setSettings (settings);
            ChannelRouter::route (page.pcm, bed, output, Channels::stereo(), 0, frames);
            juce::UnitTestAllocationChecker check (*this);
            engine.monitor (output, 0, frames, page, 0, 0, seconds);
        };

        beginTest ("The same front pair has the same ear response and room tail in stereo and surround");
        page.pcm.clear();
        page.pcm.setSample (bed.getChannelIndexForType (Channels::left), 0, .75f);
        page.pcm.setSample (bed.getChannelIndexForType (Channels::right), 29, -.25f);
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

        beginTest ("Before Mix rotates a 5.1 centre to the exact binaural response of the front right");
        settings = {};
        page.pcm.clear();
        page.pcm.setSample (bed.getChannelIndexForType (Channels::right), 0, .5f);
        monitor();
        pair.makeCopyOf (output);
        settings.mode = Mode::soundfield;
        settings.centre.azimuth = 30;
        page.pcm.clear();
        page.pcm.setSample (bed.getChannelIndexForType (Channels::centre), 0, .5f);
        monitor();
        expect (output.getMagnitude (0, frames) > .01f);
        for (int ch = 0; ch < 2; ++ch) pair.addFrom (ch, 0, output, ch, 0, frames, -1.f);
        expectWithinAbsoluteError (pair.getMagnitude (0, frames), 0.f, 1.e-5f);

        beginTest ("Before Mix applies the selected channel's media-time offset before rotating the field");
        pair.makeCopyOf (output);
        settings.centre.azimuth = -60;
        Trajectory localOrbit;
        localOrbit.motion = Motion::orbit;
        localOrbit.period = 4;
        settings.field (page.layout).set (2, localOrbit);
        monitor (1.);
        for (int ch = 0; ch < 2; ++ch) pair.addFrom (ch, 0, output, ch, 0, frames, -1.f);
        expectWithinAbsoluteError (pair.getMagnitude (0, frames), 0.f, 1.e-5f);
        settings.field (page.layout) = {};
        settings.centre.azimuth = 30;

        beginTest ("Bypassing the binaural monitor preserves the scene on the stereo fold");
        settings.monitorBypassed = true;
        monitor();
        expectWithinAbsoluteError (output.getSample (0, 0), 0.f, 1.e-5f);
        expectWithinAbsoluteError (output.getSample (1, 0), .5f, 1.e-5f);
        settings.monitorBypassed = false;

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

    void checkObjectBypass()
    {
        beginTest ("A muted object stays silent on both sides of the Before Mix crossfade");
        using namespace Spatial;
        Panner engine;
        engine.prepare (Channels::stereo(), rate);
        engine.setMonitorMode (MonitorMode::before);
        auto frame = std::make_shared<ObjectAudio::HeadphoneFrame>();
        frame->layout = OutputLayout::stereo;
        frame->speakers.setSize (2, blockSize);
        frame->native.setSize (1, blockSize);
        frame->slots = { { 3, 0, true, Channels::unknown } };
        frame->positions = { { { -30, 0, 1 } } };
        frame->lfe = { false };
        HeadphonePage page {};
        page.layout = frame->layout;
        page.token = 12;
        page.pcm.setSize (maximumOutputChannels + 1, blockSize);
        page.pcm.clear();
        for (int ch : { 0, maximumOutputChannels })
            std::fill_n (page.pcm.getWritePointer (ch), blockSize, .5f);
        page.controls.resize (blockSize / HeadphonePage::stride, { frame, 0 });
        ObjectAudio::ObjectMix mix;
        mix.token = page.token;
        mix.edits[0].id = 3;
        mix.edits[0].muted = true;
        engine.setObjectMix (mix);
        Settings settings;
        settings.bypassed = true;
        juce::AudioBuffer<float> output (2, blockSize);
        for (const auto renderer : { Renderer::native, Renderer::speakers })
        {
            engine.reset();
            settings.renderer = renderer;
            for (bool bypass : { true, false, true })
            {
                settings.monitorBypassed = bypass;
                engine.setSettings (settings);
                for (int ch = 0; ch < 2; ++ch)
                    output.copyFrom (ch, 0, page.pcm, ch, 0, blockSize);
                {
                    juce::UnitTestAllocationChecker check (*this);
                    engine.monitor (output, 0, blockSize, page, 0);
                }
                expectEquals (output.getMagnitude (0, blockSize), 0.f);
            }
        }
    }

    void checkStereoPaths()
    {
        beginTest ("Original stereo stays dry on Direct and reaches both ears before the mix");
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

        engine.setMonitorMode (MonitorMode::before);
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
        beginTest ("An unchanged stereo image stays continuous when switching between fixed speakers and a moving pair");
        {
            Spatial::Panner reference;
            reference.prepare (Channels::stereo(), rate);
            reference.setMonitorMode (MonitorMode::before);
            reference.setSettings ({});
            engine.reset();
            Spatial::Settings pose;
            juce::AudioBuffer<float> expected (2, 512);
            for (auto mode : { Spatial::Mode::direct, Spatial::Mode::pair, Spatial::Mode::direct })
            {
                pose.mode = mode;
                engine.setSettings (pose);
                for (int n = 0; n < 512; ++n)
                {
                    const float sample = .4f * std::sin (.16f * static_cast<float> (n));
                    pcm.setSample (0, n, sample);
                    pcm.setSample (1, n, -sample);
                }
                expected.makeCopyOf (pcm);
                {
                    juce::UnitTestAllocationChecker check (*this);
                    reference.process (expected, 0, 512, 0.);
                    engine.process (pcm, 0, 512, 0.);
                }
                expect (pcm.getMagnitude (0, 512) > .01f);
                for (int ch = 0; ch < 2; ++ch) pcm.addFrom (ch, 0, expected, ch, 0, 512, -1.f);
                expectWithinAbsoluteError (pcm.getMagnitude (0, 512), 0.f, .00001f);
            }
        }
        beginTest ("Monitor bypass keeps an antiphase point source silent throughout both fades");
        engine.reset();
        settings.mode = Spatial::Mode::point;
        for (bool bypass : { false, true, false })
        {
            settings.monitorBypassed = bypass;
            engine.setSettings (settings);
            for (int i = 0; i < pcm.getNumSamples(); ++i)
            {
                pcm.setSample (0, i, .25f);
                pcm.setSample (1, i, -.25f);
            }
            {
                juce::UnitTestAllocationChecker check (*this);
                engine.process (pcm, 0, pcm.getNumSamples(), 2.);
            }
            expectEquals (pcm.getMagnitude (0, pcm.getNumSamples()), 0.f);
        }
        settings.mode = Spatial::Mode::pair;

        beginTest ("Spatial bypass restores the virtual pair with its own head angle");
        settings.bypassed = true;
        settings.centre.azimuth = 90;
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

        beginTest ("Monitor bypass retains the pan independently of physical and virtual speaker edits");
        settings.monitorBypassed = true;
        settings.bypassed = false;
        settings.mode = Spatial::Mode::point;
        settings.centre.azimuth = 30;
        auto& physical = settings.map (OutputLayout::stereo, false);
        physical.slots[0].setPosition ({ 30, 0 });
        physical.slots[1].setPosition ({ -30, 0 });
        impulse();
        expectWithinAbsoluteError (pcm.getSample (1, 5), .375f, 1.e-6f);
        expectEquals (pcm.getMagnitude (0, 0, 512), 0.f);
        settings.bypassed = true;
        impulse();
        expectEquals (pcm.getSample (0, 5), .75f);
        expectEquals (pcm.getMagnitude (1, 0, 512), 0.f);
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

        beginTest ("Stereo Pair targets follow the physical front bearings, including the rear fold");
        renderer.prepare (Channels::stereo(), rate);
        settings = {};
        settings.mode = Spatial::Mode::pair;
        impulse();
        expectWithinAbsoluteError (pcm.getSample (0, 7), .75f, .00001f);
        expectWithinAbsoluteError (pcm.getSample (1, 7), .25f, .00001f);
        settings.centre.azimuth = 90;
        // Both +60 and +120 degrees reach the right limit of a +/-30 degree pair.
        impulse();
        expectWithinAbsoluteError (pcm.getSample (0, 7), 0.f, .00001f);
        expectWithinAbsoluteError (pcm.getSample (1, 7), 1.f, .00001f);

        beginTest ("Headphones give the near ear an earlier impulse and Direct restores both channels");
        renderer.setMonitorMode (MonitorMode::before);
        settings.mode = Spatial::Mode::point;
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
        beginTest ("Facing each stereo source places its impulse at the centre of the binaural image");
        settings.mode = Spatial::Mode::pair;
        settings.centre = {};
        for (int side : { 0, 1 })
        {
            const auto voice = [&] (float yaw)
            {
                settings.yaw = yaw;
                renderer.reset();
                renderer.setSettings (settings);
                pcm.clear();
                pcm.setSample (side, 7, 1.f);
                renderer.process (pcm, 7, 512, 0);
            };
            voice (0);
            expect (arrival (side) < arrival (1 - side) && arrival (1 - side) < 256);
            voice (side == 0 ? -30.f : 30.f);
            expect (arrival (0) == arrival (1) && arrival (0) < 256);
            pcm.addFrom (0, 7, pcm, 1, 7, 512, -1.f);
            expect (pcm.getMagnitude (0, 7, 512) < 1.e-5f);
        }
        settings.mode = Spatial::Mode::direct;
        renderer.setMonitorMode (MonitorMode::speakers);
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
