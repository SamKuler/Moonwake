#include "audio/AudioVisualiser.h"

namespace
{
using Snapshot = AudioVisualiserSnapshot;
constexpr int n = Snapshot::fftSize;

Snapshot waitFor (AudioVisualiser& analyser, double seconds)
{
    const auto until = juce::Time::getMillisecondCounterHiRes() + 3000;
    do
    {
        auto s = analyser.snapshot();
        if (! s.history.empty() && s.history.back().seconds + 0.00001 >= seconds) return s;
        juce::Thread::sleep (2);
    } while (juce::Time::getMillisecondCounterHiRes() < until);
    return analyser.snapshot();
}

class AudioVisualiserTests final : public juce::UnitTest
{
public:
    AudioVisualiserTests() : UnitTest ("AudioVisualiser", "audio") {}
    void runTest() override
    {
        beginTest ("Selected logical pairs retain energy and polarity across output layouts");
        for (auto mode : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            const auto layout = toAudioChannelSet (mode);
            AudioVisualiser analyser;
            constexpr double rate = 40960.0;
            analyser.prepare (rate, layout);
            analyser.setActive (true);
            const VisualiserChannelPair pair { layout.size() - 2, layout.size() - 1 };
            analyser.configure (pair, 15);
            for (float polarity : { 1.0f, -1.0f, 0.0f })
            {
                analyser.reset();
                juce::AudioBuffer<float> input (layout.size(), n + 16);
                input.clear();
                for (int i = 0; i < n; ++i)
                {
                    const float value = polarity == 0 ? 0 : static_cast<float> (0.5 * std::sin (
                        juce::MathConstants<double>::twoPi * 1000 * i / rate));
                    input.setSample (pair.left, i + 16, value);
                    input.setSample (pair.right, i + 16, value * polarity);
                }
                analyser.push (input, 16, n, analyser.beginBlock());
                const auto s = waitFor (analyser, n / rate);
                expect (s.channelLabels.size() == layout.size() && s.pair == pair && s.history.size() == 1);
                if (s.history.empty()) continue;
                expectWithinAbsoluteError (s.correlation, polarity, 0.001f);
                expectWithinAbsoluteError (s.spectrumPower[100], polarity == 0 ? 0.0f : 0.25f, 0.001f);
                if (polarity != 0)
                {
                    expect (std::max_element (s.spectrumPower.begin(), s.spectrumPower.end()) - s.spectrumPower.begin() == 100);
                    expectWithinAbsoluteError (s.history.back().minimum[0], -0.5f, 0.001f);
                    expectWithinAbsoluteError (s.history.back().maximum[1], 0.5f, 0.001f);
                }
                else expect (*std::max_element (s.history.back().spectrum.begin(), s.history.back().spectrum.end()) == 0);
            }
            const auto old = analyser.beginBlock();
            analyser.prepare (48000, juce::AudioChannelSet::mono());
            juce::AudioBuffer<float> stale (layout.size(), n);
            stale.clear();
            analyser.push (stale, 0, n, old);
            auto s = analyser.snapshot();
            expect (s.sampleRate == 48000 && s.history.empty() && s.pair.left == 0 && s.pair.right == 0);
            analyser.setActive (false);
            expect (analyser.beginBlock() == 0);
            analyser.release();
            expectEquals (analyser.snapshot().sampleRate, 0.0);
        }
        beginTest ("History wraps chronologically at sixty seconds");
        AudioVisualiser analyser;
        analyser.prepare (3000, juce::AudioChannelSet::stereo());
        analyser.configure ({ 0, 1 }, 100);
        analyser.setActive (true);
        juce::AudioBuffer<float> silence (2, n);
        silence.clear();
        constexpr int frames = 62 * 3000 + n;
        for (int pos = 0; pos < frames; pos += n)
        {
            const int count = std::min (n, frames - pos);
            analyser.push (silence, 0, count, analyser.beginBlock());
            const double latest = (n + (pos + count - n) / 100 * 100) / 3000.0;
            if (waitFor (analyser, latest).history.empty()) { expect (false, "analysis timed out"); break; }
        }
        const auto s = analyser.snapshot();
        expectEquals (static_cast<int> (s.history.size()), 1800);
        if (! s.history.empty()) expectWithinAbsoluteError (s.history.back().seconds - s.history.front().seconds, 1799 / 30.0, 0.001);
        expect (s.droppedFrames == 0);
    }
};
static AudioVisualiserTests audioVisualiserTests;
}
