#include "app/PlayerController.h"
#include "audio/AppleSpatialMixer.h"
#include "audio/MonitorMode.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/PluginScan.h"
#include "fixtures/TestProfile.h"
#include "plugins/PluginManager.h"

#include <algorithm>
#include <cmath>

namespace
{
using Buffer = juce::AudioBuffer<float>;
using Set = juce::AudioChannelSet;
constexpr auto mix = OutputLayout::nineOneSix;
constexpr int rate = 48000, block = 256, impulseFrames = 16 * block, slot = 1;
constexpr float impulse = 0.5f;

bool writeWave (const juce::File& path, const Buffer& audio)
{
    juce::TemporaryFile temporary (path);
    std::unique_ptr<juce::OutputStream> stream = temporary.getFile().createOutputStream();
    const auto channels = audio.getNumChannels();
    auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
        .withSampleRate (rate).withBitsPerSample (32)
        .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint)
        .withChannelLayout (Set::canonicalChannelSet (channels)));
    if (! writer || ! writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples())) return false;
    writer.reset();
    return temporary.overwriteTargetFileWithTemporary();
}

bool writeSequence (const juce::File& file, const Set& layout, int interval, bool audition)
{
    // WAVE has no mask for all 9.1.6 speakers. Discrete planes follow the exact JUCE bus order.
    Buffer source (layout.size(), layout.size() * interval);
    source.clear();
    for (int ch = 0; ch < layout.size(); ++ch)
    {
        const int start = ch * interval;
        source.setSample (ch, start + 17, impulse);
        if (! audition) continue;

        // Follow each isolated impulse with a short pluck for listening comparisons.
        const auto hz = layout.getTypeOfChannel (ch) == Set::LFE ? 65.0 : 440.0;
        for (int n = 0; n < rate / 3; ++n)
        {
            const double t = static_cast<double> (n) / rate;
            const auto phase = juce::MathConstants<double>::twoPi * hz * t;
            const auto envelope = (1 - std::exp (-700 * t)) * std::exp (-22 * t);
            const auto tone = std::sin (phase) + 0.5 * std::sin (3 * phase) + 0.25 * std::sin (8 * phase);
            source.setSample (ch, start + impulseFrames + n, static_cast<float> (0.2 * envelope * tone));
        }
    }
    return writeWave (file, source);
}

class MonitorChainTests final : public juce::UnitTest
{
public:
    MonitorChainTests() : UnitTest ("MonitorChain", "audio") {}

    void runTest() override
    {
        beginTest ("A stereo device hosts a full 9.1.6 master VST3 while headphone monitoring is active");
        const auto path = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_MONITOR_EXPORT_DIR", {});
        const bool audition = path.isNotEmpty();
        const int interval = audition ? 96 * block : impulseFrames;
        const auto layout = Set::create9point1point6();
        juce::TemporaryFile source (".wav");
        if (! writeSequence (source.getFile(), layout, interval, audition))
        {
            expect (false, "Could not write the 16-channel probe");
            return;
        }

        juce::String error;
        const auto descriptions = scanWithHelper ("VST3", MOONWAKE_TEST_VST3_PATH, error);
        expectEquals (descriptions.size(), 1, error);
        if (descriptions.isEmpty()) return;
        checkMixRoundTrip (descriptions[0]);
        checkHeadphoneEq();
        beginTest ("The 9.1.6 master insert uses two physical outputs");
        PluginManager manager;
        auto fixture = manager.createPluginInstance (descriptions[0], rate, block, error);
        expect (fixture != nullptr, error);
        if (! fixture) return;

        auto backend = std::make_unique<LibraryAudioBackend> (2);
        auto& device = *backend;
        AudioEngine engine (std::move (backend));
        engine.setGain (1);
        if (! succeeded (engine.initialise())) return;
        expect (engine.setOutputLayout (mix).isNotEmpty());
        expect (engine.getOutputLayout() == OutputLayout::stereo);
        if (! succeeded (engine.setMonitorMode (MonitorMode::binaural))
            || ! succeeded (engine.setOutputLayout (mix))) return;
        auto* instance = fixture.get();
        if (! engine.addEffectPlugin (slot, std::move (fixture), error))
        {
            expect (false, error);
            return;
        }

        Buffer frontLeft (2, block);
        for (const auto mode : { MonitorMode::binaural, MonitorMode::apple })
        {
            const juce::String name = mode == MonitorMode::apple ? "Apple" : "Moonwake";
            if (mode == MonitorMode::apple && ! AppleSpatialMixer::available())
            {
                beginTest ("An unavailable Apple mixer leaves the active binaural monitor intact");
                expect (engine.setMonitorMode (mode).isNotEmpty());
                expect (engine.getMonitorMode() == MonitorMode::binaural);
               #if JUCE_MAC
                expect (! audition, "Apple Spatial Mixer is unavailable for the requested audition export");
               #endif
                continue;
            }

            beginTest (name + " renders all sixteen speaker impulses after the master insert");
            if (mode == MonitorMode::apple && ! succeeded (engine.setMonitorMode (mode))) return;
            expect (engine.setMonitorMode (MonitorMode::speakers).isNotEmpty());
            expect (engine.getMonitorMode() == mode && engine.getOutputLayout() == mix);
            expect (engine.getDeviceOutputLayout() == OutputLayout::stereo);
            expect (engine.getDeviceSettings().outputRouting == std::vector<int> { 0, 1 });
            expectEquals (device.getAudioDeviceSetup().outputChannels.countNumberOfSetBits(), 2);
            const auto* master = engine.getChannelEffectPlugin ("master", slot);
            expect (master == instance);
            if (! master) return;
            expect (master->getBusesLayout().getMainInputChannelSet() == layout);
            expect (master->getBusesLayout().getMainOutputChannelSet() == layout);

            Buffer dry (2, interval * layout.size()), wet (2, interval * layout.size());
            if (! render (engine, device, source.getFile(), layout, interval, true, dry)
                || ! render (engine, device, source.getFile(), layout, interval, false, wet)) return;
            compare (layout, interval, dry, wet);
            for (int ear = 0; ear < 2; ++ear)
                if (mode == MonitorMode::binaural) frontLeft.copyFrom (ear, 0, wet, ear, 0, block);
                else frontLeft.addFrom (ear, 0, wet, ear, 0, block, -1.f);
            if (mode == MonitorMode::apple)
                expect (frontLeft.getMagnitude (0, block) > 1.0e-4f,
                        "Switching renderers must change the front-left impulse response");
            if (audition)
            {
                const juce::File directory (path);
                expect (directory.createDirectory().wasOk());
                expect (writeWave (directory.getChildFile (name + "-bypassed.wav"), dry));
                expect (writeWave (directory.getChildFile (name + "-VST3.wav"), wet));
            }
        }
    }

private:
    void checkHeadphoneEq()
    {
        beginTest ("Before and After apply the device EQ to both ears and keep speaker trim separate");
        auto backend = std::make_unique<LibraryAudioBackend> (2);
        auto& device = *backend;
        device.addOutput ("Second headset", rate);
        AudioEngine engine (std::move (backend));
        engine.setGain (1);
        if (! succeeded (engine.initialise())) return;
        const auto first = engine.getCurrentAudioDeviceName();
        OutputEqualizer correction;
        correction.bands[4].gainDb = -6.020599913;
        OutputChannelCalibration speaker { Set::left };
        speaker.trimDb = -12.f;
        if (! succeeded (engine.setOutputCalibration (speaker))) return;
        Buffer tone (2, block * 240);
        for (int i = 0; i < tone.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch)
                tone.setSample (ch, i, static_cast<float> (.25 * std::sin (juce::MathConstants<double>::twoPi * i / 48.)));
        juce::TemporaryFile source (".wav");
        if (! writeWave (source.getFile(), tone) || ! engine.loadFile (source.getFile()))
            { expect (false, "Failed to open the EQ reference"); return; }
        engine.play();
        Buffer out (2, block);
        const auto levels = [&]
        {
            for (int i = 0; i < 24; ++i) device.renderPhysicalOutputs (out);
            return std::array { out.getRMSLevel (0, 0, 240), out.getRMSLevel (1, 0, 240) };
        };
        for (auto mode : { MonitorMode::before, MonitorMode::binaural })
        {
            if (! succeeded (engine.setMonitorMode (mode))) return;
            expect (engine.setHeadphoneEqualizer ({}).wasOk());
            const auto flat = levels();
            expect (flat[0] > .01f);
            expectWithinAbsoluteError (flat[0], flat[1], .001f);
            expect (engine.setHeadphoneEqualizer (correction).wasOk());
            const auto corrected = levels();
            for (size_t ear = 0; ear < 2; ++ear)
                expectWithinAbsoluteError (corrected[ear], .5f * flat[ear], .001f);
        }
        if (! succeeded (engine.setMonitorMode (MonitorMode::speakers))) return;
        const auto speakers = levels();
        expectWithinAbsoluteError (speakers[1], .25f / std::sqrt (2.f), .001f);
        expectWithinAbsoluteError (speakers[0], speakers[1] * juce::Decibels::decibelsToGain (-12.f), .001f);
        if (! succeeded (engine.selectOutputDevice ("Second headset"))) return;
        expect (engine.getHeadphoneEqualizer() == OutputEqualizer {});
        if (! succeeded (engine.selectOutputDevice (first))) return;
        expect (engine.getHeadphoneEqualizer() == correction);
    }

    void checkMixRoundTrip (const juce::PluginDescription& fixture)
    {
        beginTest ("Before Mix and After Mix preserve 9.1.6 VST3 programs, speaker mapping and headphone ports");
        const auto profile = ProductPaths::isolatedProfile();
        // Leave time for control-thread graph publication and both plug-in fades.
        const auto bed = Set::create5point1();
        constexpr int settle = 32 * block;
        constexpr int segment = settle + block;
        Buffer probe (bed.size(), 6 * segment);
        probe.clear();
        for (int start = 0; start < probe.getNumSamples(); start += segment)
            probe.setSample (bed.getChannelIndexForType (Set::leftSurround), start + settle + 17, impulse);
        juce::TemporaryFile source (".wav");
        if (! writeWave (source.getFile(), probe)) { expect (false, "Could not write the 5.1 probe"); return; }

        auto backend = std::make_unique<LibraryAudioBackend> (4);
        auto& device = *backend;
        PlayerController player (std::move (backend));
        const auto side = consoleSpeakerId (Set::leftSurroundSide);
        const auto right = Set::create9point1point6().getChannelIndexForType (Set::rightSurroundSide);
        const std::vector<int> ports { 3, 2 };
        juce::KnownPluginList known;
        known.addType (fixture);
        StateRestoreResult initial;
        initial.pluginCache = known.createXml();
        auto& state = initial.state.emplace();
        state.volume = 1;
        state.outputLayout = mix;
        state.monitorMode = MonitorMode::binaural;
        state.console = makeDefaultConsoleState();
        state.console.findChannel (side)->outputRoute = { "master", right };
        for (const auto& id : { side, juce::String ("master") })
            state.console.findChannel (id)->inserts.addSlot (fixture.name, fixture.createIdentifierString(), fixture.pluginFormatName);

        const auto awaitInserts = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
            while (player.isPresetApplyRunning() && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (! player.isPresetApplyRunning(), player.getLastStatusMessage());
            return ! player.isPresetApplyRunning();
        };
        if (! player.applyPreparedState (std::move (initial))) { expect (false, player.getLastStatusMessage()); return; }
        if (! awaitInserts() || ! succeeded (player.setOutputRouting (ports))) return;
        auto* master = player.getChannelPluginForEditor ("master", 0);
        auto* speaker = player.getChannelPluginForEditor (side, 0);
        if (! master || ! speaker) { expect (false, player.getLastStatusMessage()); return; }
        master->setCurrentProgram (2);  // 0.75 gain
        speaker->setCurrentProgram (1); // 0.25 gain
        player.addFiles ({ source.getFile() });
        if (! player.setPlaying (true)) { expect (false, player.getLastStatusMessage()); return; }

        Buffer frame (4, block), reference;
        int elapsed = 0;
        const auto renderSegment = [&] (MonitorMode mode)
        {
            const bool before = mode == MonitorMode::before;
            const auto layout = before ? OutputLayout::stereo : mix;
            expect (player.getMonitorMode() == mode && player.getOutputLayout() == layout);
            expect (player.getDeviceOutputLayout() == OutputLayout::stereo && player.getAudioDeviceSettings().outputRouting == ports);
            expect (player.isPlaying());
            expectEquals (juce::roundToInt (player.getCurrentPositionSeconds() * rate), elapsed);
            auto* active = player.getChannelPluginForEditor ("master", 0);
            expect (active == master);
            if (! active) return;
            expect (active->getBusesLayout().getMainInputChannelSet() == toAudioChannelSet (layout));
            expect (active->getBusesLayout().getMainOutputChannelSet() == toAudioChannelSet (layout));
            expectEquals (active->getCurrentProgram(), 2);
            const auto& strip = *player.getConsoleState().findChannel (side);
            expectEquals (resolveConsoleSlot (strip.outputRoute.targetSlot, mix), right);
            const auto* insert = strip.inserts.getSlot (0);
            auto* live = player.getChannelPluginForEditor (side, 0);
            if (before)
                expect (! live && insert && ! insert->available && insert->serializedState.getSize() > 0);
            else
                expect (live && live->getCurrentProgram() == 1, player.getLastStatusMessage());

            // Allow the asynchronous graph publication to settle in the silence between impulses.
            for (int i = 0; i < settle; i += block)
            {
                device.renderPhysicalOutputs (frame);
                juce::MessageManager::getInstance()->runDispatchLoopUntil ((1000 * block + rate - 1) / rate);
            }
            device.renderPhysicalOutputs (frame);
            elapsed += segment;
            expectEquals (juce::roundToInt (player.getCurrentPositionSeconds() * rate), elapsed);
            expectEquals (frame.getMagnitude (0, 0, block), 0.f);
            expectEquals (frame.getMagnitude (1, 0, block), 0.f);
            const auto leftEar = frame.getRMSLevel (ports[0], 0, block);
            const auto rightEar = frame.getRMSLevel (ports[1], 0, block);
            expect (leftEar > 0.f && rightEar > 0.f);
            if (before)
            {
                expect (leftEar > rightEar, "Before Mix should render the source on the left");
                expectWithinAbsoluteError (frame.getMagnitude (ports[0], 0, block),
                    .75f * player.getConsoleMeter ("speaker.L").peak, 1.e-5f);
                return;
            }
            expect (rightEar > leftEar, "After Mix should render the remapped speaker on the right");
            expectWithinAbsoluteError (player.getConsoleMeter (side).peak, impulse * .25f, 1.e-5f);
            expectWithinAbsoluteError (player.getConsoleMeter ("master").peak, impulse * .25f * .75f, 1.e-5f);
            if (reference.getNumSamples() == 0) reference.makeCopyOf (frame);
            else
            {
                for (int port : ports) frame.addFrom (port, 0, reference, port, 0, block, -1.f);
                expectWithinAbsoluteError (frame.getMagnitude (0, block), 0.f, 1.e-5f, "Restored 9.1.6 headphone PCM");
            }
        };
        renderSegment (MonitorMode::binaural);
        if (! succeeded (player.setMonitorMode (MonitorMode::before))) return;
        renderSegment (MonitorMode::before);
        if (! succeeded (player.setMonitorMode (MonitorMode::binaural)) || ! awaitInserts()) return;
        renderSegment (MonitorMode::binaural);

        beginTest ("An unavailable 16-port direct output keeps Before Mix playing until an explicit 9.1.6 headphone mix is selected");
        if (! succeeded (player.setMonitorMode (MonitorMode::before))) return;
        expect (player.setMixAndMonitor (mix, MonitorMode::speakers).isNotEmpty());
        renderSegment (MonitorMode::before);
        if (! succeeded (player.setMixAndMonitor (mix, MonitorMode::binaural)) || ! awaitInserts()) return;
        renderSegment (MonitorMode::binaural);
    }

    bool succeeded (const juce::String& error)
    {
        expect (error.isEmpty(), error);
        return error.isEmpty();
    }

    bool render (AudioEngine& engine, LibraryAudioBackend& device, const juce::File& source,
                 const Set& layout, int interval, bool bypassed, Buffer& audio)
    {
        if (! engine.setEffectBypassed (slot, bypassed) || ! engine.loadFile (source))
        {
            expect (false, "Could not prepare the VST3 bypass comparison");
            return false;
        }
        // Let the graph publish its new connections and drain any previous monitor tail.
        Buffer silence (2, block);
        for (int i = 0; i < impulseFrames; i += block)
        {
            device.renderPhysicalOutputs (silence);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
        engine.play();
        for (int offset = 0; offset < audio.getNumSamples(); offset += block)
        {
            Buffer output (audio.getArrayOfWritePointers(), 2, offset, block);
            device.renderPhysicalOutputs (output);
            if (offset == 0)
            {
                const auto ears = engine.getMonitorPeaks();
                for (int ear = 0; ear < 2; ++ear)
                    expectWithinAbsoluteError (ears[static_cast<size_t> (ear)], output.getMagnitude (ear, 0, block),
                                               1.0e-6f, "Monitor meters must follow the physical stereo output");
            }
            if (offset % interval == 0)
            {
                const auto ch = offset / interval;
                const auto peak = engine.getOutputPeakLevels()[static_cast<size_t> (ch)];
                expectWithinAbsoluteError (peak, bypassed ? impulse : impulse * 0.5f, 1.0e-5f,
                    "Master peak on " + Set::getChannelTypeName (layout.getTypeOfChannel (ch)));
            }
            if (juce::roundToInt (engine.getCurrentPositionSeconds() * rate) != offset + block)
            {
                expect (false, "Playback lost sync at sample " + juce::String (offset));
                return false;
            }
            // Keep the longer audition clip within the asynchronous reader's prefetch window.
            if (interval > impulseFrames && offset % impulseFrames == 0) juce::Thread::sleep (1);
        }
        expect (engine.hasStreamFinished() && ! engine.hasReadError());
        return true;
    }

    void compare (const Set& layout, int interval, const Buffer& dry, const Buffer& wet)
    {
        for (int ch = 0; ch < layout.size(); ++ch)
        {
            const auto type = layout.getTypeOfChannel (ch);
            const auto label = Set::getChannelTypeName (type);
            const int start = ch * interval;
            for (int ear = 0; ear < 2; ++ear)
            {
                const auto peak = dry.getMagnitude (ear, start, impulseFrames);
                expect (peak > 1.0e-5f, label + " did not reach ear " + juce::String (ear));
                float error = 0;
                for (int i = start; i < start + interval; ++i)
                {
                    const float difference = wet.getSample (ear, i) - 0.5f * dry.getSample (ear, i);
                    if (! std::isfinite (difference)) { expect (false, label + " produced invalid PCM"); return; }
                    error = std::max (error, std::abs (difference));
                }
                expectWithinAbsoluteError (error, 0.f, 2.0e-5f, label + " VST3 gain at ear " + juce::String (ear));
            }
            if (type == Set::leftSurroundSide || type == Set::rightSurroundSide)
            {
                const int nearEar = type == Set::leftSurroundSide ? 0 : 1;
                expect (wet.getRMSLevel (nearEar, start, impulseFrames) > wet.getRMSLevel (1 - nearEar, start, impulseFrames),
                        label + " should be stronger at the nearer ear");
            }
        }
    }
};

MonitorChainTests monitorChainTests;
}
