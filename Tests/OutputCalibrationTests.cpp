#include "audio/OutputCalibrationProcessor.h"
#include "audio/ConsoleStripProcessor.h"

#include <juce_core/juce_core.h>
#include <cmath>

namespace
{
class OutputCalibrationTests final : public juce::UnitTest
{
public:
    OutputCalibrationTests() : UnitTest ("OutputCalibration", "audio") {}
    void runTest() override
    {
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                   OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo,
                                   OutputLayout::nineOneSix })
        {
            beginTest ("calibration applies independent speaker gain polarity and delay in " + toString (layout));
            const auto speakers = toAudioChannelSet (layout);
            auto settings = defaultOutputCalibration();
            for (auto& setting : settings)
                if (const auto index = speakers.getChannelIndexForType (setting.channel); index >= 0)
                {
                    setting.trimDb = index % 2 == 0 ? -6.0206f : 6.0206f;
                    setting.delayMs = static_cast<double> (index);
                    setting.inverted = index % 2 != 0;
                }
            OutputCalibrationProcessor processor;
            processor.setCalibration (speakers, settings);
            processor.prepare (48000.0);
            juce::AudioBuffer<float> block (speakers.size(), 1024);
            block.clear();
            for (int channel = 0; channel < speakers.size(); ++channel)
                block.setSample (channel, 0, 0.25f);
            {
                juce::UnitTestAllocationChecker allocations (*this);
                processor.process (block);
            }
            for (int channel = 0; channel < speakers.size(); ++channel)
                for (int sample = 0; sample < block.getNumSamples(); ++sample)
                    expectWithinAbsoluteError (block.getSample (channel, sample),
                        sample == channel * 48 ? (channel % 2 == 0 ? 0.125f : -0.5f) : 0.0f,
                        0.00001f);
        }

        beginTest ("fractional delay splits an impulse across the adjacent samples");
        {
            OutputCalibrationProcessor processor;
            processor.setCalibration (juce::AudioChannelSet::stereo(),
                { { juce::AudioChannelSet::left, 0.0f, 0.01, false } });
            processor.prepare (48000.0);
            juce::AudioBuffer<float> block (2, 256);
            block.clear();
            block.setSample (0, 0, 1.0f);
            processor.process (block);
            expectWithinAbsoluteError (block.getSample (0, 0), 0.52f, 0.00001f);
            expectWithinAbsoluteError (block.getSample (0, 1), 0.48f, 0.00001f);
            expectEquals (block.getMagnitude (0, 2, 254), 0.0f);
        }

        beginTest ("repeated test stop preserves maximum music delay across callback blocks without repeats");
        {
            OutputCalibrationProcessor processor;
            processor.setCalibration (juce::AudioChannelSet::stereo(),
                { { juce::AudioChannelSet::left, 0.0f, 200.0, false } });
            processor.prepare (48000.0);
            juce::AudioBuffer<float> block (2, 256);
            for (int callback = 0; callback < 80; ++callback)
            {
                block.clear();
                if (callback == 0) block.setSample (0, 0, 1.0f);
                {
                    juce::UnitTestAllocationChecker allocations (*this);
                    processor.stopTestSignal();
                    static_cast<void> (processor.renderTestSignal (block));
                    processor.process (block);
                }
                for (int sample = 0; sample < 256; ++sample)
                    expectEquals (block.getSample (0, sample), callback * 256 + sample == 9600 ? 1.0f : 0.0f);
            }
        }

        beginTest ("changing trim and polarity ramps through zero without a discontinuity");
        {
            OutputCalibrationProcessor processor;
            auto settings = defaultOutputCalibration();
            processor.setCalibration (juce::AudioChannelSet::stereo(), settings);
            processor.prepare (48000.0);
            for (auto& setting : settings)
                if (setting.channel == juce::AudioChannelSet::left) setting.inverted = true;
            processor.setCalibration (juce::AudioChannelSet::stereo(), settings);
            juce::AudioBuffer<float> block (2, 1024);
            for (int channel = 0; channel < 2; ++channel)
                std::fill_n (block.getWritePointer (channel), 1024, 0.25f);
            processor.process (block);
            expect (block.getSample (0, 0) > 0.24f);
            expectWithinAbsoluteError (block.getSample (0, 1023), -0.25f, 0.00001f);
            for (int sample = 1; sample < 1024; ++sample)
                expect (std::abs (block.getSample (0, sample) - block.getSample (0, sample - 1)) < 0.001f);
        }

        beginTest ("pink noise is bounded and isolates the selected speaker including LFE");
        {
            OutputCalibrationProcessor processor;
            processor.setCalibration (juce::AudioChannelSet::create5point1(), {});
            processor.prepare (48000.0);
            juce::AudioBuffer<float> block (6, 256);
            for (const auto speaker : { juce::AudioChannelSet::left, juce::AudioChannelSet::LFE })
            {
                processor.setTestSignal ({ CalibrationTestSignal::Kind::pinkNoise, speaker, -30.0f, 1000.0 });
                for (int callback = 0; callback < 10; ++callback)
                {
                    juce::UnitTestAllocationChecker allocations (*this);
                    expect (processor.renderTestSignal (block));
                    processor.process (block);
                }
                for (int channel = 0; channel < 6; ++channel)
                {
                    const auto selected = channel == (speaker == juce::AudioChannelSet::left ? 0 : 3);
                    const auto peak = block.getMagnitude (channel, 0, 256);
                    expect (selected ? peak > 0.0001f && peak < 0.032f : peak == 0.0f);
                }
            }
        }

        beginTest ("stopped test signal fades over resumed music without clearing its input");
        {
            OutputCalibrationProcessor processor;
            processor.prepare (48000.0);
            processor.setTestSignal ({ CalibrationTestSignal::Kind::sine,
                juce::AudioChannelSet::left, -30.0f, 1000.0 });
            juce::AudioBuffer<float> block (2, 512);
            for (int pass = 0; pass < 4; ++pass)
            {
                expect (processor.renderTestSignal (block));
                processor.process (block);
            }
            const auto lastTestSample = block.getSample (0, 511);
            processor.stopTestSignal();
            for (int channel = 0; channel < 2; ++channel)
                std::fill_n (block.getWritePointer (channel), 512, 0.1f);
            {
                juce::UnitTestAllocationChecker allocations (*this);
                static_cast<void> (processor.renderTestSignal (block));
                processor.process (block);
            }
            for (int sample = 0; sample < 512; ++sample)
            {
                const auto fade = sample < 240 ? lastTestSample * static_cast<float> (240 - sample) / 240.0f : 0.0f;
                expectWithinAbsoluteError (block.getSample (0, sample), 0.1f + fade, 0.000001f);
                expectEquals (block.getSample (1, sample), 0.1f);
            }
        }

        beginTest ("test signal isolates one speaker and stopping discards delayed test history");
        {
            OutputCalibrationProcessor processor;
            auto settings = defaultOutputCalibration();
            for (auto& setting : settings)
                if (setting.channel == juce::AudioChannelSet::left) setting.delayMs = 200.0;
            processor.setCalibration (juce::AudioChannelSet::stereo(), settings);
            processor.prepare (48000.0);
            processor.setTestSignal ({ CalibrationTestSignal::Kind::sine, juce::AudioChannelSet::left, -30.0f, 1000.0 });
            juce::AudioBuffer<float> block (2, 256);
            for (int iteration = 0; iteration < 45; ++iteration)
            {
                block.clear();
                expect (processor.renderTestSignal (block));
                processor.process (block);
            }
            expect (block.getMagnitude (0, 0, 256) > 0.02f);
            expectEquals (block.getMagnitude (1, 0, 256), 0.0f);
            processor.stopTestSignal();
            for (int iteration = 0; iteration < 45; ++iteration)
            {
                block.clear();
                {
                    juce::UnitTestAllocationChecker allocations (*this);
                    static_cast<void> (processor.renderTestSignal (block));
                    processor.process (block);
                }
                expectEquals (block.getMagnitude (0, iteration == 0 ? 240 : 0, iteration == 0 ? 16 : 256), 0.0f);
            }
        }
    }
} outputCalibrationTests;

class ChannelStripAudioTests final : public juce::UnitTest
{
public:
    ChannelStripAudioTests() : UnitTest ("ChannelStripAudio", "audio") {}

    void runTest() override
    {
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                  OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo,
                                  OutputLayout::nineOneSix })
        {
            beginTest ("per-speaker boost and bypass in " + toString (layout));
            const auto speakers = toAudioChannelSet (layout);
            const auto index = speakers.size() - 1;
            OutputChannelCalibration calibration { speakers.getTypeOfChannel (index) };
            calibration.equalizer.bands[4].gainDb = 12.0;
            OutputCalibrationProcessor processor;
            processor.setCalibration (speakers, { calibration });
            processor.prepare (48000.0);
            juce::AudioBuffer<float> block (speakers.size(), 4800);
            const auto runTone = [&]
            {
                fillTone (block, 1000.0);
                juce::UnitTestAllocationChecker allocations (*this);
                processor.process (block);
            };
            runTone();
            constexpr auto dryRms = 0.03535534f;
            const auto boostedRms = dryRms * juce::Decibels::decibelsToGain (12.0f);
            expectWithinAbsoluteError (block.getRMSLevel (index, 2400, 2400), boostedRms, 0.00005f);
            for (int channel = 0; channel < index; ++channel)
                expectWithinAbsoluteError (block.getRMSLevel (channel, 2400, 2400), dryRms, 0.000001f);

            calibration.equalizer.bypassed = true;
            processor.setCalibration (speakers, { calibration });
            runTone();
            expectWithinAbsoluteError (block.getSample (index, 12), boostedRms * std::sqrt (2.0f), 0.003f);
            expectWithinAbsoluteError (block.getRMSLevel (index, 1200, 3600), dryRms, 0.000001f);
            for (int sample = 960; sample < block.getNumSamples(); ++sample)
                expectEquals (block.getSample (index, sample), block.getSample (0, sample));
        }

        beginTest ("shelves alter their frequency regions and leave the opposite ends flat");
        {
            const auto measure = [] (size_t band, double frequency, double gain, double stimulus)
            {
                OutputChannelCalibration calibration { juce::AudioChannelSet::left };
                calibration.equalizer.bands[band].frequencyHz = frequency;
                calibration.equalizer.bands[band].gainDb = gain;
                OutputCalibrationProcessor processor;
                processor.setCalibration (juce::AudioChannelSet::stereo(), { calibration });
                processor.prepare (48000.0);
                juce::AudioBuffer<float> block (2, 4800);
                fillTone (block, stimulus);
                processor.process (block);
                return juce::Decibels::gainToDecibels (block.getRMSLevel (0, 2400, 2400)
                    / block.getRMSLevel (1, 2400, 2400));
            };
            expectWithinAbsoluteError (measure (0, 500.0, -12.0, 60.0), -12.0f, 0.05f);
            expectWithinAbsoluteError (measure (0, 500.0, -12.0, 12000.0), 0.0f, 0.05f);
            expectWithinAbsoluteError (measure (7, 3000.0, 9.0, 12000.0), 9.0f, 0.05f);
            expectWithinAbsoluteError (measure (7, 3000.0, 9.0, 60.0), 0.0f, 0.05f);
        }

        beginTest ("the displayed EQ response uses the device Nyquist limit and bypass is flat");
        {
            OutputEqualizer settings;
            settings.bands[4] = { 20000.0, 6.0, 0.707, OutputEqType::highShelf };
            const auto response = calculateOutputEqualizerResponse (settings, 32000.0);
            expectEquals (response.nyquistHz, 16000.0);
            expectWithinAbsoluteError (response.points.front().gainDb, 0.0f, 0.0001f);
            expectWithinAbsoluteError (response.points.back().gainDb, 6.0f, 0.0001f);
            settings.bypassed = true;
            const auto bypassed = calculateOutputEqualizerResponse (settings, 32000.0);
            for (const auto& point : bypassed.points) expectEquals (point.gainDb, 0.0f);
        }

        beginTest ("a narrow high-frequency band shows its full boost at the effective center");
        {
            OutputEqualizer settings;
            settings.bands[2] = { 20000.0, 18.0, 10.0 };
            const auto response = calculateOutputEqualizerResponse (settings, 32000.0);
            const auto peak = std::ranges::max_element (response.points, {}, &OutputEqualizerResponse::Point::gainDb);
            expectWithinAbsoluteError (peak->frequencyHz, 15680.0, 0.001);
            expectWithinAbsoluteError (peak->gainDb, 18.0f, 0.001f);
        }

        beginTest ("All pass-filter slopes track their cutoff and roll-off across live multichannel updates");
        for (const auto width : { 2, 6, 8, 10 })
        {
            ConsoleChannelState channel;
            ConsoleStripProcessor strip (width, 48000.0, channel);
            juce::AudioBuffer<float> tone (width, 4800);
            auto& pass = channel.equalizer.bands.back();
            for (auto type : { OutputEqType::lowPass, OutputEqType::highPass })
            {
                pass = { 1000.0, 8.0, 0.707, type };
                for (int slope : { 6, 12, 18, 24, 36, 48 })
                {
                    pass.slopeDbPerOctave = slope;
                    strip.setParameters (channel, 48000.0);
                    const auto plot = calculateOutputEqualizerResponse (channel.equalizer, 48000.0);
                    for (const double frequency : { 1000.0, type == OutputEqType::highPass ? 500.0 : 2000.0 })
                    {
                        const auto responseDb = [&] (double hz)
                        {
                            auto ratio = std::tan (juce::MathConstants<double>::pi * hz / 48000.0)
                                       / std::tan (juce::MathConstants<double>::pi * 1000.0 / 48000.0);
                            if (type == OutputEqType::highPass) ratio = 1.0 / ratio;
                            return static_cast<float> (-10.0 * std::log10 (1.0 + std::pow (ratio, slope / 3)));
                        };
                        const auto nearest = std::ranges::min_element (plot.points, {}, [frequency] (const auto& point)
                            { return std::abs (point.frequencyHz - frequency); });
                        expectWithinAbsoluteError (nearest->gainDb, responseDb (nearest->frequencyHz), 0.01f);
                        fillTone (tone, frequency);
                        const auto dry = tone.getRMSLevel (0, 2400, 2400);
                        {
                            juce::UnitTestAllocationChecker allocations (*this);
                            strip.processEq (tone, false);
                        }
                        for (int ch = 0; ch < width; ++ch)
                            expectWithinAbsoluteError (juce::Decibels::gainToDecibels (tone.getRMSLevel (ch, 2400, 2400) / dry),
                                                       responseDb (frequency), 0.01f);
                    }
                }
            }
        }

        beginTest ("Eight simultaneous eighth-order filters retain all stages and independent bypass");
        {
            OutputEqualizer eq;
            for (auto& band : eq.bands) band = { 1000.0, 0, 0.707, OutputEqType::lowPass, false, 48 };
            OutputEqualizerProcessor processor;
            processor.prepare ({ eq, 48000.0 }, 48000.0);
            juce::AudioBuffer<float> tone (1, 4800);
            for (const int count : { 8, 7 })
            {
                fillTone (tone, 1000.0);
                const auto dry = tone.getRMSLevel (0, 2400, 2400);
                processor.process (tone.getWritePointer (0), tone.getNumSamples());
                expectWithinAbsoluteError (tone.getRMSLevel (0, 2400, 2400) / dry, static_cast<float> (std::pow (0.707, count)), 0.0001f);
                eq.bands.back().bypassed = true;
                processor.update ({ eq, 48000.0 });
            }
        }

        beginTest ("Live filter types and individual bypass agree in the strip, room and response curve");
        {
            ConsoleChannelState channel;
            ConsoleStripProcessor strip (1, 48000.0, channel);
            OutputChannelCalibration speaker { juce::AudioChannelSet::left };
            OutputCalibrationProcessor room;
            room.prepare (48000.0);
            juce::AudioBuffer<float> tone (1, 4800);
            const auto check = [&] (double frequency, float expectedDb)
            {
                speaker.equalizer = channel.equalizer;
                room.setCalibration (juce::AudioChannelSet::stereo(), { speaker });
                strip.setParameters (channel, 48000.0);
                const auto response = calculateOutputEqualizerResponse (channel.equalizer, 48000.0);
                const auto nearest = std::ranges::min_element (response.points, {}, [frequency] (const auto& point)
                    { return std::abs (point.frequencyHz - frequency); });
                expectWithinAbsoluteError (nearest->gainDb, expectedDb, 0.04f);
                const auto measure = [&] (auto process)
                {
                    fillTone (tone, frequency);
                    const auto dry = tone.getRMSLevel (0, 2400, 2400);
                    {
                        juce::UnitTestAllocationChecker allocations (*this);
                        process();
                    }
                    const auto measured = juce::Decibels::gainToDecibels (tone.getRMSLevel (0, 2400, 2400) / dry);
                    expectWithinAbsoluteError (measured, expectedDb, 0.04f);
                };
                measure ([&] { room.process (tone); });
                for (const bool dry : { false, true })
                    measure ([&] { strip.processEq (tone, dry); });
            };
            auto& band = channel.equalizer.bands[1];
            band = { 1000.0, 12.0, 0.707, OutputEqType::lowShelf };
            check (100.0, 12.0f);
            band.type = OutputEqType::highShelf;
            check (100.0, 0.0f);
            check (10000.0, 12.0f);
            band = { 1000.0, 0.0, 0.707, OutputEqType::highPass };
            check (1000.0, -3.01f);
            check (10000.0, 0.0f);
            band.type = OutputEqType::lowPass;
            check (1000.0, -3.01f);
            check (100.0, 0.0f);
            channel.equalizer.bands[0] = { 1000.0, 6.0, 0.707, OutputEqType::peak };
            check (1000.0, 2.99f);
            band.bypassed = true;
            check (1000.0, 6.0f);
            channel.equalizer.bypassed = true;
            check (1000.0, 0.0f);
            channel.equalizer.bypassed = false;
            check (1000.0, 6.0f);
        }

        beginTest ("Changing filter type fades the old tail without feeding it into the new filter");
        {
            ConsoleChannelState channel;
            channel.equalizer.bands[3] = { 18000.0, 0.0, 0.707, OutputEqType::lowPass };
            ConsoleStripProcessor strip (2, 48000.0, channel);
            juce::AudioBuffer<float> samples (2, 2048);
            samples.clear();
            samples.setSample (0, 2047, 0.5f);
            strip.processEq (samples, false);
            channel.equalizer.bands[3] = { 20.0, 0.0, 0.707, OutputEqType::highPass };
            strip.setParameters (channel, 48000.0);
            samples.clear();
            {
                juce::UnitTestAllocationChecker allocations (*this);
                strip.processEq (samples, false);
            }
            const auto tail = samples.getMagnitude (0, 0, 960);
            expect (tail > 0.0f && tail < 0.5f);
            expectEquals (samples.getMagnitude (0, 960, 1088), 0.0f);
            expectEquals (samples.getMagnitude (1, 0, 2048), 0.0f);
        }

        beginTest ("live trim and EQ boosts keep sine and pink noise tests below full scale");
        for (const auto kind : { CalibrationTestSignal::Kind::sine, CalibrationTestSignal::Kind::pinkNoise })
        {
            const auto speakers = juce::AudioChannelSet::stereo();
            OutputChannelCalibration calibration { juce::AudioChannelSet::left };
            OutputCalibrationProcessor processor;
            processor.setCalibration (speakers, { calibration });
            processor.prepare (48000.0);
            processor.setTestSignal ({ kind, calibration.channel, -12.0f, 1000.0 });
            juce::AudioBuffer<float> block (2, 4800);
            expect (processor.renderTestSignal (block));
            processor.process (block);

            calibration.trimDb = 12.0f;
            for (auto& band : calibration.equalizer.bands)
                band = { 1000.0, 18.0, 0.707 };
            processor.setCalibration (speakers, { calibration });
            for (int pass = 0; pass < 3; ++pass)
            {
                {
                    juce::UnitTestAllocationChecker allocations (*this);
                    expect (processor.renderTestSignal (block));
                    processor.process (block);
                }
                const auto peak = block.getMagnitude (0, 0, block.getNumSamples());
                expect (peak <= 1.0f && peak > 0.95f);
                expectEquals (block.getMagnitude (1, 0, block.getNumSamples()), 0.0f);
            }

            processor.stopTestSignal();
            fillTone (block, 1000.0);
            expect (! processor.renderTestSignal (block));
            processor.process (block);
            expect (block.getMagnitude (0, 2400, 2400) > 1.0f);
        }

        beginTest ("test tone follows speaker EQ and switching back to music clears the filter tail");
        {
            OutputChannelCalibration calibration { juce::AudioChannelSet::left };
            calibration.equalizer.bands[4].gainDb = 12.0;
            OutputCalibrationProcessor processor;
            processor.setCalibration (juce::AudioChannelSet::stereo(), { calibration });
            processor.prepare (48000.0);
            processor.setTestSignal ({ CalibrationTestSignal::Kind::sine, calibration.channel, -30.0f, 1000.0 });
            juce::AudioBuffer<float> block (2, 4800);
            expect (processor.renderTestSignal (block));
            processor.process (block);
            expectWithinAbsoluteError (block.getRMSLevel (0, 2400, 2400),
                juce::Decibels::decibelsToGain (-18.0f) / std::sqrt (2.0f), 0.00005f);
            expectEquals (block.getMagnitude (1, 0, 4800), 0.0f);

            processor.stopTestSignal();
            block.clear();
            expect (! processor.renderTestSignal (block));
            processor.process (block);
            expectEquals (block.getMagnitude (0, 240, 4560), 0.0f);
        }
    }

private:
    static void fillTone (juce::AudioBuffer<float>& buffer, double frequency)
    {
        const auto phaseStep = juce::MathConstants<double>::twoPi * frequency / 48000.0;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
                buffer.setSample (channel, sample, static_cast<float> (0.05 * std::sin (phaseStep * sample)));
    }
} channelStripAudioTests;
}
