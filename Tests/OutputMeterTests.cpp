#include "audio/OutputMeter.h"

#include <juce_core/juce_core.h>

#include <cmath>

namespace
{
constexpr double testRate = 48000.0;

bool awaitSeconds (OutputMeter& meter, double seconds)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
    while (juce::Time::getMillisecondCounterHiRes() < deadline)
    {
        const auto value = meter.getReadings();
        if (value.measurementInterrupted) return false;
        if (value.measuredSeconds + 0.5 / testRate >= seconds) return true;
        juce::Thread::sleep (1);
    }
    return false;
}

bool feedTone (OutputMeter& meter, const juce::AudioChannelSet& layout,
               double seconds, float amplitude = 0.1f, int onlyChannel = -1,
               double frequency = 1000.0, double phase = 0.0,
               double rate = testRate)
{
    const auto readyDeadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
    while (! meter.getReadings().available)
    {
        if (juce::Time::getMillisecondCounterHiRes() >= readyDeadline) return false;
        juce::Thread::sleep (1);
    }
    const auto startSeconds = meter.getReadings().measuredSeconds;
    const auto totalFrames = static_cast<int> (std::llround (seconds * rate));
    juce::AudioBuffer<float> block (layout.size(), 4096);
    for (int start = 0; start < totalFrames;)
    {
        const auto frames = juce::jmin (block.getNumSamples(), totalFrames - start);
        block.clear();
        for (int channel = 0; channel < layout.size(); ++channel)
            if (onlyChannel < 0 || channel == onlyChannel)
                for (int i = 0; i < frames; ++i)
                    block.setSample (channel, i, amplitude * static_cast<float> (
                        std::sin (juce::MathConstants<double>::twoPi * frequency
                                  * static_cast<double> (start + i) / rate + phase)));
        meter.push (block, 0, frames, meter.beginBlock());
        start += frames;
        if (! awaitSeconds (meter, startSeconds + static_cast<double> (start) / rate)) return false;
    }
    return true;
}

class OutputMeterTests final : public juce::UnitTest
{
public:
    OutputMeterTests() : UnitTest ("OutputMeter", "audio") {}

    void runTest() override
    {
        beginTest ("known 1 kHz sine measures mono and stereo loudness, RMS and linear peaks");
        for (const auto& layout : { juce::AudioChannelSet::mono(), juce::AudioChannelSet::stereo() })
        {
            OutputMeter meter;
            meter.prepare (testRate, layout);
            expect (feedTone (meter, layout, 3.2));
            const auto reading = meter.getReadings();
            const auto expected = -23.0 + 10.0 * std::log10 (static_cast<double> (layout.size()));
            expect (reading.available);
            expectWithinAbsoluteError (reading.momentaryLufs, expected, 0.12);
            expectWithinAbsoluteError (reading.shortTermLufs, expected, 0.12);
            expectWithinAbsoluteError (reading.integratedLufs, expected, 0.12);
            expectWithinAbsoluteError (reading.samplePeak[0], 0.1f, 0.0001f);
            expectWithinAbsoluteError (reading.rms[0], 0.1f / std::sqrt (2.0f), 0.0001f);
            expect (reading.truePeak[0] >= reading.samplePeak[0]);
            expectWithinAbsoluteError (reading.measuredSeconds, 3.2, 0.0001);
        }

        beginTest ("VU follows the rectified signal with its own rise and overshoot at multiple rates");
        for (const int rate : { 44100, 48000, 96000, 192000 })
        {
            OutputMeter meter;
            const auto stereo = juce::AudioChannelSet::stereo();
            meter.prepare (rate, stereo);
            const auto advance = [&] (double seconds)
            {
                expect (feedTone (meter, stereo, seconds, 0.5f, 0, 1000.0, 0.0, rate));
                const auto reading = meter.getReadings();
                expectEquals (reading.vu[1], 0.0f);
                return reading.vu[0] / 0.5f;
            };
            const float attack = advance (0.03);
            expect (attack > 0.05f && attack < 0.09f);
            expectWithinAbsoluteError (advance (0.27), 0.99f, 0.004f);
            const float peak = advance (0.10);
            expect (peak > 1.009f && peak < 1.016f);
            expectWithinAbsoluteError (advance (0.60), 1.f, 0.002f);
            expectWithinAbsoluteError (meter.getReadings().rms[0], 0.5f / std::sqrt (2.f), 0.00001f);
            meter.reset();
            expect (feedTone (meter, stereo, 0.03, 0.0f, 0, 1000.0, 0.0, rate));
            expectEquals (meter.getReadings().vu[0], 0.f);
        }

        beginTest ("A high sine tone retains its VU indication across sampling phases");
        for (const auto rate : { 44100, 48000, 96000 })
        {
            const auto layout = juce::AudioChannelSet::mono();
            OutputMeter meter;
            meter.prepare (rate, layout);
            for (const double phase : { 0.0, juce::MathConstants<double>::pi / 4.0 })
            {
                meter.reset();
                expect (feedTone (meter, layout, 1.0, 0.5f, 0, 12000, phase, rate));
                const auto reading = meter.getReadings();
                expectWithinAbsoluteError (juce::Decibels::gainToDecibels (reading.vu[0] / 0.5f), 0.0f, 0.15f);
            }
        }

        beginTest ("Equal RMS sine and square waves give distinct VU readings");
        {
            OutputMeter meter;
            meter.prepare (testRate, juce::AudioChannelSet::stereo());
            juce::AudioBuffer<float> block (2, 4800);
            for (int i = 0; i < block.getNumSamples(); ++i)
            {
                block.setSample (0, i, 0.5f * static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * i / 48)));
                // At 100 Hz the band-limited square's edges contribute little to the mean absolute value.
                block.setSample (1, i, (i % 480 < 240 ? 0.5f : -0.5f) / std::sqrt (2.0f));
            }
            for (int i = 0; i < 10; ++i) meter.push (block, 0, block.getNumSamples(), meter.beginBlock());
            expect (awaitSeconds (meter, 1.0));
            const auto value = meter.getReadings();
            expectWithinAbsoluteError (value.rms[0], value.rms[1], 1.e-6f);
            expectWithinAbsoluteError (value.vu[0], 0.5f, 0.001f);
            expectWithinAbsoluteError (value.vu[1], 0.55536f, 0.001f);
        }

        beginTest ("RMS recovers after invalid samples and retains quiet audio after a loud window");
        {
            OutputMeter meter;
            const auto mono = juce::AudioChannelSet::mono();
            meter.prepare (testRate, mono);
            juce::AudioBuffer<float> samples (1, 14400);
            std::fill_n (samples.getWritePointer (0), samples.getNumSamples(), 1.f);
            meter.push (samples, 0, samples.getNumSamples(), meter.beginBlock());
            expect (feedTone (meter, mono, 0.6, 1.e-6f));
            expect (awaitSeconds (meter, 0.9));
            expectWithinAbsoluteError (meter.getReadings().rms[0], 1.e-6f / std::sqrt (2.f), 0.001e-6f);
            samples.setSample (0, 0, std::numeric_limits<float>::quiet_NaN());
            samples.setSample (0, 1, std::numeric_limits<float>::infinity());
            meter.push (samples, 0, 2, meter.beginBlock());
            expect (feedTone (meter, mono, 1.0, 0.1f));
            expect (awaitSeconds (meter, 1.9 + 2.0 / testRate));
            const auto active = meter.getReadings();
            expectWithinAbsoluteError (active.rms[0], 0.1f / std::sqrt (2.f), 1.e-6f);
            expectWithinAbsoluteError (active.vu[0], 0.1f, 0.001f);
            expectWithinAbsoluteError (active.momentaryLufs, -23.0, 0.12);
        }

        beginTest ("momentary and short-term require complete windows; silent input has no finite LUFS");
        {
            OutputMeter meter;
            const auto layout = juce::AudioChannelSet::mono();
            meter.prepare (testRate, layout);
            expect (feedTone (meter, layout, 0.2));
            expect (std::isinf (meter.getReadings().momentaryLufs));
            expect (feedTone (meter, layout, 0.5));
            expect (std::isfinite (meter.getReadings().momentaryLufs));
            expect (std::isinf (meter.getReadings().shortTermLufs));
            meter.reset();
            expect (feedTone (meter, layout, 3.2, 0.0f));
            const auto reading = meter.getReadings();
            expect (std::isinf (reading.momentaryLufs) && reading.momentaryLufs < 0.0);
            expect (std::isinf (reading.shortTermLufs) && reading.shortTermLufs < 0.0);
            expect (std::isinf (reading.integratedLufs) && reading.integratedLufs < 0.0);
            expectEquals (reading.rms[0], 0.0f);
        }

        beginTest ("gated integrated loudness rejects a sustained very quiet section");
        {
            OutputMeter meter;
            const auto layout = juce::AudioChannelSet::mono();
            meter.prepare (testRate, layout);
            expect (feedTone (meter, layout, 3.2));
            const auto loud = meter.getReadings().integratedLufs;
            expect (feedTone (meter, layout, 3.2, 0.001f));
            const auto quiet = meter.getReadings();
            expectWithinAbsoluteError (quiet.momentaryLufs, -63.0, 0.12);
            expectWithinAbsoluteError (quiet.integratedLufs, loud, 0.25);
        }

        beginTest ("LFE is excluded from LUFS while all LFE level measurements remain active");
        {
            OutputMeter meter;
            const auto layout = juce::AudioChannelSet::create5point1();
            const auto lfe = layout.getChannelIndexForType (juce::AudioChannelSet::LFE);
            meter.prepare (testRate, layout);
            expect (feedTone (meter, layout, 3.2, 0.25f, lfe));
            const auto reading = meter.getReadings();
            expect (std::isinf (reading.integratedLufs));
            expect (std::isinf (reading.momentaryLufs));
            expectWithinAbsoluteError (reading.samplePeak[static_cast<size_t> (lfe)], 0.25f, 0.0001f);
            expectWithinAbsoluteError (reading.rms[static_cast<size_t> (lfe)], 0.25f / std::sqrt (2.0f), 0.0001f);
            expect (reading.maxTruePeak[static_cast<size_t> (lfe)] >= 0.25f);
        }

        beginTest ("all output layouts retain JUCE channel order including height and 16-channel output");
        for (const auto& description : outputLayouts())
        {
            const auto& layout = description.channels;
            OutputMeter meter;
            meter.prepare (testRate, layout);
            // The last channel reaches the meter independently of the first pair.
            const auto channel = layout.size() - 1;
            expect (feedTone (meter, layout, 0.6, 0.2f, channel), description.name);
            const auto reading = meter.getReadings();
            expectEquals (reading.channels, layout.size(), description.name);
            expectWithinAbsoluteError (reading.samplePeak[static_cast<size_t> (channel)], 0.2f, 0.0001f);
            if (channel > 0) expectEquals (reading.samplePeak[0], 0.0f);
            const auto type = layout.getTypeOfChannel (channel);
            if (type != juce::AudioChannelSet::LFE)
                expect (std::isfinite (reading.momentaryLufs), description.name);
        }

        beginTest ("side surround weighting and upper-channel weighting follow their EBU positions");
        {
            OutputMeter meter;
            const auto layout = juce::AudioChannelSet::create7point1point6();
            for (const auto type : { juce::AudioChannelSet::leftSurroundSide,
                                     juce::AudioChannelSet::topSideLeft,
                                     juce::AudioChannelSet::topRearRight })
            {
                meter.prepare (testRate, layout);
                expect (feedTone (meter, layout, 0.6, 0.1f, layout.getChannelIndexForType (type)));
                const auto weighting = type == juce::AudioChannelSet::leftSurroundSide
                                           ? 10.0 * std::log10 (1.41) : 0.0;
                expectWithinAbsoluteError (meter.getReadings().momentaryLufs, -23.0 + weighting, 0.12);
            }
        }

        beginTest ("inter-sample true peak exceeds sample peak across block boundaries at 48 and 96 kHz");
        for (const double rate : { 48000.0, 96000.0 })
        {
            OutputMeter meter;
            const auto layout = juce::AudioChannelSet::mono();
            meter.prepare (rate, layout);
            expect (feedTone (meter, layout, 0.6, 0.9f, 0, rate / 4.0,
                              juce::MathConstants<double>::pi / 4.0, rate));
            const auto reading = meter.getReadings();
            expectWithinAbsoluteError (reading.samplePeak[0], 0.9f / std::sqrt (2.0f), 0.0001f);
            expect (reading.truePeak[0] > reading.samplePeak[0] * 1.3f);
            expect (reading.maxTruePeak[0] >= reading.truePeak[0]);
        }

        beginTest ("reset invalidates queued audio and a block rendered before the reset");
        {
            OutputMeter meter;
            const auto layout = juce::AudioChannelSet::mono();
            meter.prepare (testRate, layout);
            expect (feedTone (meter, layout, 0.6, 0.8f));
            const auto oldEpoch = meter.beginBlock();
            juce::AudioBuffer<float> oldBlock (1, 8192);
            for (int i = 0; i < oldBlock.getNumSamples(); ++i) oldBlock.setSample (0, i, 1.0f);
            meter.push (oldBlock, 0, oldBlock.getNumSamples(), oldEpoch);
            meter.reset();
            expectEquals (meter.getReadings().maxTruePeak[0], 0.0f);
            meter.push (oldBlock, 0, oldBlock.getNumSamples(), oldEpoch);
            expect (feedTone (meter, layout, 0.6, 0.1f));
            const auto reading = meter.getReadings();
            expectWithinAbsoluteError (reading.measuredSeconds, 0.6, 0.0001);
            expect (reading.maxTruePeak[0] < 0.12f);
            expectWithinAbsoluteError (reading.integratedLufs, -23.0, 0.12);
        }

        beginTest ("RMS tracks the last 300 ms and peak hold survives silence until reset");
        {
            OutputMeter meter;
            const auto layout = juce::AudioChannelSet::mono();
            meter.prepare (testRate, layout);
            expect (feedTone (meter, layout, 0.6, 0.4f));
            const auto peak = meter.getReadings().maxTruePeak[0];
            expect (feedTone (meter, layout, 0.6, 0.0f));
            const auto reading = meter.getReadings();
            expectWithinAbsoluteError (reading.rms[0], 0.0f, 0.000001f);
            expectWithinAbsoluteError (reading.samplePeak[0], 0.4f * std::pow (10.0f, -0.6f), 0.001f);
            expectEquals (reading.maxTruePeak[0], peak);
        }

        beginTest ("callback copies only the active region with no JUCE allocations and pads missing channels");
        {
            OutputMeter meter;
            meter.prepare (testRate, juce::AudioChannelSet::stereo());
            juce::AudioBuffer<float> block (1, 4800 + 32);
            for (int i = 0; i < block.getNumSamples(); ++i) block.setSample (0, i, 1.0f);
            block.clear (0, 16, 4800);
            {
                juce::UnitTestAllocationChecker allocationChecker (*this);
                meter.push (block, 16, 4800, meter.beginBlock());
            }
            expect (awaitSeconds (meter, 0.1));
            const auto reading = meter.getReadings();
            expectEquals (reading.samplePeak[0], 0.0f);
            expectEquals (reading.samplePeak[1], 0.0f);
        }

        beginTest ("bounded queue overflow exposes interruption and manual reset starts clean measurement");
        {
            OutputMeter meter;
            const auto layout = juce::AudioChannelSet::create9point1point6();
            meter.prepare (testRate, layout);
            juce::AudioBuffer<float> burst (layout.size(), 512 * 1024);
            burst.clear();
            meter.push (burst, 0, burst.getNumSamples(), meter.beginBlock());
            const auto interrupted = meter.getReadings();
            expect (interrupted.measurementInterrupted);
            expect (interrupted.droppedFrames > 0);
            meter.reset();
            expect (! meter.getReadings().measurementInterrupted);
            expectEquals (meter.getReadings().droppedFrames, uint64_t { 0 });
            expect (feedTone (meter, layout, 0.6, 0.1f, 0));
            expectWithinAbsoluteError (meter.getReadings().integratedLufs, -23.0, 0.12);
        }
    }
};

OutputMeterTests outputMeterTests;

class OutputTruePeakTests final : public juce::UnitTest
{
public:
    OutputTruePeakTests() : UnitTest ("OutputTruePeak", "audio") {}

    void runTest() override
    {
        beginTest ("A 20 dB/s peak release follows elapsed audio time across callback sizes");
        for (int chunk : { 16, 127, 512 })
        {
            OutputMeter meter;
            meter.prepare (testRate, juce::AudioChannelSet::mono());
            juce::AudioBuffer<float> signal (1, 2400);
            signal.clear();
            signal.setSample (0, 0, 1.0f);
            for (int i = 0; i < signal.getNumSamples(); i += chunk)
                meter.push (signal, i, juce::jmin (chunk, signal.getNumSamples() - i), meter.beginBlock());
            expect (awaitSeconds (meter, 0.05));
            const auto result = meter.getReadings();
            expectWithinAbsoluteError (juce::Decibels::gainToDecibels (result.samplePeak[0]), -1.0f, 0.03f);
            expectWithinAbsoluteError (juce::Decibels::gainToDecibels (result.truePeak[0]), -1.0f, 0.03f);
            expectEquals (result.maxTruePeak[0], 1.0f);
        }

        beginTest ("A true peak cannot fall below its sample peak at a release boundary");
        for (const auto rate : { 48000, 192000 })
        {
            OutputMeter meter;
            meter.prepare (rate, juce::AudioChannelSet::mono());
            const int boundary = rate / 1000;
            juce::AudioBuffer<float> signal (1, boundary + 1);
            signal.clear();
            signal.setSample (0, boundary - 1, 1.001f);
            meter.push (signal, 0, signal.getNumSamples(), meter.beginBlock());
            expect (awaitSeconds (meter, static_cast<double> (signal.getNumSamples()) / rate));
            const auto result = meter.getReadings();
            expectEquals (result.maxTruePeak[0], 1.001f);
            expect (result.truePeak[0] >= result.samplePeak[0] && result.maxTruePeak[0] >= result.truePeak[0]);
        }

        beginTest ("Inter-sample overs spanning callbacks stay on their original output");
        for (const auto rate : { 44100, 96000 })
        {
            const auto layout = toAudioChannelSet (rate == 44100 ? OutputLayout::fiveOne : OutputLayout::sevenOneTwo);
            const int channel = rate == 44100 ? layout.getChannelIndexForType (juce::AudioChannelSet::LFE) : layout.size() - 1;
            OutputMeter meter;
            meter.prepare (rate, layout);
            juce::AudioBuffer<float> signal (layout.size(), 1024);
            signal.clear();
            signal.setSample (channel, 511, 0.9f);
            signal.setSample (channel, 512, 0.9f);
            meter.push (signal, 0, 512, meter.beginBlock());
            meter.push (signal, 512, 512, meter.beginBlock());
            expect (awaitSeconds (meter, 1024.0 / rate));
            const auto result = meter.getReadings();
            const auto c = static_cast<size_t> (channel);
            expect (result.samplePeak[c] <= 0.9f && result.truePeak[c] > 1.0f);
            expect (result.maxTruePeak[c] > 1.1f && result.maxTruePeak[c] >= result.truePeak[c]);
            for (int i = 0; i < layout.size(); ++i)
                if (i != channel) expectEquals (result.maxTruePeak[static_cast<size_t> (i)], 0.0f);
        }

        beginTest ("Non-finite samples cannot poison held peaks or mask a later finite over");
        {
            OutputMeter meter;
            meter.prepare (testRate, juce::AudioChannelSet::stereo());
            juce::AudioBuffer<float> signal (2, 1024);
            signal.clear();
            signal.setSample (0, 0, std::numeric_limits<float>::infinity());
            signal.setSample (0, 1, std::numeric_limits<float>::quiet_NaN());
            signal.setSample (1, 0, 0.75f);
            signal.setSample (0, 513, 1.25f);
            meter.push (signal, 0, signal.getNumSamples(), meter.beginBlock());
            expect (awaitSeconds (meter, 1024.0 / testRate));
            const auto result = meter.getReadings();
            expect (result.truePeak[0] > 1.0f && result.truePeak[0] <= 1.25f);
            expectEquals (result.maxTruePeak[0], 1.25f);
            expectEquals (result.maxTruePeak[1], 0.75f);
        }
    }
};

OutputTruePeakTests outputTruePeakTests;
} // namespace
