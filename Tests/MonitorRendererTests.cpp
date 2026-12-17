#include "audio/AppleSpatialMixer.h"
#include "audio/ChannelRouter.h"
#include "audio/HrtfProfile.h"
#include "audio/MonitorRenderer.h"
#include "audio/SpatialHeadphones.h"
#include "fixtures/TemporaryDirectoryCleanup.h"

#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>

namespace
{
using Buffer = juce::AudioBuffer<float>;
using Channels = juce::AudioChannelSet;

class MonitorRendererTests final : public juce::UnitTest
{
public:
    MonitorRendererTests() : UnitTest ("Post-master headphone monitoring", "MonitorRenderer") {}

    void runTest() override
    {
        checkBuses();
        checkBypass();
        checkListener();
        checkApple();
        if (AppleSpatialMixer::available()) checkMonitorLevels();
        checkProfile();
    }

private:
    MonitorRenderer monitor;

    void render (const Buffer& input, Buffer& output, const Spatial::Settings& settings, Spatial::HeadPose pose = {})
    {
        bool ok;
        {
            juce::UnitTestAllocationChecker guard (*this);
            ok = monitor.process (input, output, input.getNumSamples(), settings, pose);
        }
        expect (ok);
    }

    void checkBuses()
    {
        beginTest ("Every master channel retains its speaker direction through a partial final block");
        constexpr int size = 307, impulse = 123;
        Buffer stereo (2, size);
        Spatial::Settings settings;
        settings.mode = Spatial::Mode::point;
        settings.centre = { 90, 45 };
        settings.layout = Spatial::Layout::stereo;
        Spatial::Binaural reference;
        reference.prepare (48000, 1);
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, OutputLayout::sevenOneSix, OutputLayout::nineOneFour,
                                   OutputLayout::nineOneSix })
        {
            const auto bus = toAudioChannelSet (layout);
            expect (monitor.prepare (MonitorMode::binaural, bus, 48000, size).wasOk());
            expectEquals (monitor.latencySamples(), 0);
            Buffer master (bus.size(), size);
            for (int ch = 0; ch < bus.size(); ++ch)
            {
                master.clear();
                master.setSample (ch, impulse, 1);
                monitor.reset();
                render (master, stereo, settings);

                Buffer expected (2, size);
                expected.clear();
                const auto speaker = bus.getTypeOfChannel (ch);
                if (speaker == Channels::LFE)
                {
                    expected.setSample (0, impulse, .25f);
                    expected.setSample (1, impulse, .25f);
                }
                else
                {
                    reference.reset();
                    const auto p = Spatial::speakerPosition (speaker);
                    for (int start = impulse; start < size; start += Spatial::Binaural::blockSize)
                        reference.render (0, master.getReadPointer (ch, start),
                                          std::min (Spatial::Binaural::blockSize, size - start), p.azimuth, p.elevation,
                                          expected.getWritePointer (0, start), expected.getWritePointer (1, start));
                    expected.applyGain (.5f);
                }
                for (int ear = 0; ear < 2; ++ear)
                    stereo.addFrom (ear, 0, expected, ear, 0, size, -1.f);
                expect (stereo.getMagnitude (0, size) < 1.e-6f,
                        toString (layout) + " " + Channels::getAbbreviatedChannelTypeName (speaker));
            }
        }

        beginTest ("A rejected layout leaves no active renderer from the previous bus");
        expect (monitor.prepare (MonitorMode::binaural, Channels::discreteChannels (6), 48000, size).failed());
        Buffer scratch (maximumOutputChannels, size);
        scratch.clear();
        expect (! monitor.process (scratch, stereo, size, settings, {}));
    }

    void checkBypass()
    {
        constexpr int size = 513;
        for (const auto mode : { MonitorMode::binaural, MonitorMode::apple })
        {
            if (mode == MonitorMode::apple && ! AppleSpatialMixer::available()) continue;
            beginTest (monitorModeDisplayName (mode) + " bypass keeps all Master roles and clears old reflections on return");
            for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                       OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
            {
                const auto bus = toAudioChannelSet (layout);
                const auto prepared = monitor.prepare (mode, bus, 48000, size);
                expect (prepared.wasOk(), prepared.getErrorMessage());
                if (prepared.failed()) continue;
                Buffer input (bus.size(), size), stereo (2, size), expected (2, size);
                input.clear();
                for (int ch = 0; ch < bus.size(); ++ch)
                    input.setSample (ch, ch * 19, .5f);
                ChannelRouter::route (input, bus, expected, Channels::stereo(), 0, size);
                Spatial::Settings settings;
                settings.monitorBypassed = true;
                settings.room = 1;
                settings.map (layout, true).assign (0, -1);
                const auto checkDry = [&]
                {
                    render (input, stereo, settings, { Spatial::TrackingState::tracking, 9000, -2000, 1200 });
                    for (int ear = 0; ear < 2; ++ear)
                        stereo.addFrom (ear, 0, expected, ear, 0, size, -1.f);
                    expectEquals (stereo.getMagnitude (0, size), 0.f, toString (layout));
                };
                checkDry();
                settings.monitorBypassed = false;
                render (input, stereo, settings);
                render (input, stereo, settings);
                expect (stereo.getMagnitude (0, size) > .001f);
                settings.monitorBypassed = true;
                render (input, stereo, settings);
                checkDry();
                input.clear();
                settings.monitorBypassed = false;
                for (int i = 0; i < 6; ++i)
                {
                    render (input, stereo, settings);
                    expect (stereo.getMagnitude (0, size) < 1.e-6f);
                }
            }
        }
    }

    void checkListener()
    {
        beginTest ("A virtual height speaker follows its assigned input and live pose with spatial edits bypassed");
        constexpr int size = 256;
        constexpr auto layout = OutputLayout::sevenOneTwo;
        const auto bus = toAudioChannelSet (layout);
        expect (monitor.prepare (MonitorMode::binaural, bus, 44100, size).wasOk());
        Buffer master (bus.size(), size), stereo (2, size);
        master.clear();
        master.setSample (0, 0, 1);
        Spatial::Settings settings;
        settings.bypassed = true;
        settings.yaw = -45;
        settings.pitch = 30;
        auto& room = settings.map (layout, true);
        const int height = bus.getChannelIndexForType (Channels::topSideLeft);
        room.assign (height, 0);
        room.slots[static_cast<size_t> (height)].setPosition ({ 30, 60 });
        // The source is overhead after yaw and pitch. A rightward tilt moves it to the left ear.
        render (master, stereo, settings, { Spatial::TrackingState::tracking, 3000, -3000, 9000 });
        expectWithinAbsoluteError (stereo.getSample (0, 6), -28001.0f / 65536, 1.e-5f);
        expect (stereo.getRMSLevel (0, 0, size) > 4 * stereo.getRMSLevel (1, 0, size));

        beginTest ("When tracking pauses, the manual listener pose takes over");
        monitor.reset();
        settings.yaw = 30;
        settings.pitch = 60;
        render (master, stereo, settings, { Spatial::TrackingState::waiting, 3000, -3000, 9000 });
        expect (stereo.getMagnitude (0, size) > .01f);
        stereo.addFrom (0, 0, stereo, 1, 0, size, -1.f);
        expect (stereo.getMagnitude (0, 0, size) < 1.e-5f);

        beginTest ("A seek clears pending samples and a muted feed stays silent");
        settings.room = 1;
        master.clear();
        master.setSample (0, size - 1, 1);
        render (master, stereo, settings);
        room.assign (height, -1);
        master.setSample (0, 0, 1);
        {
            juce::UnitTestAllocationChecker guard (*this);
            monitor.reset();
        }
        render (master, stereo, settings);
        expect (stereo.getMagnitude (0, size) < 1.e-7f);
    }

    void checkApple()
    {
        beginTest ("The Apple monitor receives the master and live pose independently of the HRTF room");
        constexpr int size = 512;
        const auto bus = Channels::create5point1();
        const auto result = monitor.prepare (MonitorMode::apple, bus, 48000, size);
        if (! AppleSpatialMixer::available())
        {
            expect (result.failed());
            return;
        }
        expect (result.wasOk(), result.getErrorMessage());
        if (result.failed()) return;

        Buffer master (bus.size(), size), stereo (2, size);
        master.clear();
        const int centre = bus.getChannelIndexForType (Channels::centre);
        master.setSample (centre, 0, .5f);
        Spatial::Settings settings;
        settings.bypassed = true;
        settings.map (OutputLayout::fiveOne, true).assign (centre, -1);
        settings.yaw = -90;
        AppleSpatialMixer native;
        expect (native.prepare (bus, 48000, size).wasOk());
        Buffer reference (2, size);
        for (int i = 0; i < 12; ++i)
        {
            render (master, stereo, settings, { Spatial::TrackingState::tracking, 9000 });
            expect (native.process (master, reference, size, 90, 0, 0));
        }
        expect (stereo.getRMSLevel (0, 0, size) > stereo.getRMSLevel (1, 0, size));
        for (int ear = 0; ear < 2; ++ear)
            stereo.addFrom (ear, 0, reference, ear, 0, size, -.5f);
        expect (stereo.getMagnitude (0, size) < 1.e-6f, "Both ears should retain the native waveform with 6 dB headroom");
    }

    void checkMonitorLevels()
    {
        beginTest ("Switching headphone renderers keeps coherent and independent speaker feeds at comparable levels");
        constexpr int rate = 48000, order = 12, size = 1 << order;
        juce::dsp::FFT fft (order);
        juce::Random random (0x4167);
        Buffer pink (maximumOutputChannels, 2 * size);
        pink.clear();
        for (int ch = 0; ch < maximumOutputChannels; ++ch)
        {
            // Equal energy per octave from 40 Hz to 16 kHz, with independent phases.
            auto* bins = pink.getWritePointer (ch);
            for (int k = (40 * size + rate - 1) / rate; k <= 16000 * size / rate; ++k)
            {
                const float phase = random.nextFloat() * juce::MathConstants<float>::twoPi;
                const float amplitude = 1.0f / std::sqrt (static_cast<float> (k));
                bins[2 * k] = amplitude * std::cos (phase);
                bins[2 * k + 1] = amplitude * std::sin (phase);
            }
            fft.performRealOnlyInverseTransform (bins);
            pink.applyGain (ch, 0, size, .03f / pink.getRMSLevel (ch, 0, size));
        }

        for (const auto layout : { OutputLayout::mono, OutputLayout::stereo, OutputLayout::fiveOne,
                                   OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo, OutputLayout::sevenOneSix,
                                   OutputLayout::nineOneFour, OutputLayout::nineOneSix })
        {
            const auto bus = toAudioChannelSet (layout);
            const int lfe = bus.getChannelIndexForType (Channels::LFE);
            Buffer input (bus.size(), size), apple (2, size), hrtf (2, size);
            MonitorRenderer binaural;
            const auto result = monitor.prepare (MonitorMode::apple, bus, rate, size);
            expect (result.wasOk(), result.getErrorMessage());
            if (result.failed()) continue;
            expect (binaural.prepare (MonitorMode::binaural, bus, rate, size).wasOk());
            const auto compare = [&] (const juce::String& signal, float toleranceDb)
            {
                // Repeat one period to include the full filter response in the second.
                for (int pass = 0; pass < 2; ++pass)
                {
                    render (input, apple, {});
                    expect (binaural.process (input, hrtf, size, {}, {}));
                }
                for (int ear = 0; ear < 2; ++ear)
                {
                    const float ratio = apple.getRMSLevel (ear, 0, size) / hrtf.getRMSLevel (ear, 0, size);
                    expectWithinAbsoluteError (juce::Decibels::gainToDecibels (ratio), 0.f, toleranceDb,
                                               toString (layout) + " " + signal + " ear " + juce::String (ear));
                }
            };
            input.clear();
            for (int ch = 0; ch < bus.size(); ++ch)
                if (ch != lfe) input.copyFrom (ch, 0, pink, ch, 0, size);
            compare ("pink noise", 3.f);
            if (bus.size() == 1) continue;
            for (int ch = 1; ch < bus.size(); ++ch)
                if (ch != lfe) input.copyFrom (ch, 0, pink, 0, 0, size);
            compare ("coherent pink noise", 3.f);
            if (lfe < 0) continue;

            // Five cycles at 58.6 Hz sit inside the native LFE low-pass band.
            input.clear();
            for (int i = 0; i < size; ++i)
                input.setSample (lfe, i, std::sin (juce::MathConstants<float>::twoPi * 5 * static_cast<float> (i) / size));
            compare ("LFE", .5f);
        }
    }

    void checkProfile()
    {
        beginTest ("The monitor applies a personal SOFA profile and crossfades back to KEMAR");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getNonexistentChildFile ("MoonwakeMonitorHrtf", {}, true);
        const auto fixture = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/Hrtf/asymmetric.sofa");
        Spatial::Settings personal, standard;
        personal.speakerAngle = standard.speakerAngle = 90;
        const auto result = Spatial::HrtfProfile::install (root, fixture, personal);
        expect (result.wasOk(), result.getErrorMessage());
        expect (deleteTestDirectory (root));
        if (result.failed()) return;

        constexpr int size = 512;
        expect (monitor.prepare (MonitorMode::binaural, Channels::stereo(), 48000, size).wasOk());
        Buffer input (2, size), stereo (2, size);
        input.clear();
        input.setSample (1, 0, 1);
        render (input, stereo, personal);
        const auto peak = [&] (int ear)
        {
            const auto* samples = stereo.getReadPointer (ear);
            return static_cast<int> (std::max_element (samples, samples + size) - samples);
        };
        expectEquals (peak (0) - peak (1), 12);

        std::fill_n (input.getWritePointer (1), size, .25f);
        render (input, stereo, personal);
        const auto before = stereo.getSample (1, size - 1);
        render (input, stereo, standard);
        const auto after = stereo.getSample (1, size - 1);
        expect (std::abs (before - after) > .01f);
        expectWithinAbsoluteError (stereo.getSample (1, 0), before, .005f);
        monitor.reset();
        render (input, stereo, standard);
        expectWithinAbsoluteError (after, stereo.getSample (1, size - 1), 1.e-6f);
    }
};

MonitorRendererTests monitorRendererTests;
}
