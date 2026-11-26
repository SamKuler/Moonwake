#include "audio/VisualiserFrequencyScale.h"
#include "state/VisualiserPreferences.h"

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
        beginTest ("Frequency coordinates and Mel filter power");
        for (double maximum : { 1500.0, 20000.0, 22050.0 })
            for (auto scale : { VisualiserScale::linear, VisualiserScale::logarithmic, VisualiserScale::mel })
                for (double position : { 0.0, 0.1, 0.5, 0.98, 1.0 })
                    expectWithinAbsoluteError (visualiserPosition (visualiserFrequency (position, maximum, scale), maximum, scale), position, 1.0e-10);
        {
            constexpr int count = 64;
            constexpr double rate = 40960;
            constexpr double maximum = 20000;
            std::array<float, n / 2 + 1> impulse {};
            std::array<float, count> energy {};
            VisualiserFilterBank bank;
            bank.prepare (rate, maximum, VisualiserScale::mel, count);
            impulse[100] = 1;
            bank.project (impulse, energy);
            const auto mel = [] (double hz) { return 2595.0 * std::log10 (1 + hz / 700.0); };
            const auto edge = [&] (int i) { return 700 * (std::pow (10.0, i * mel (maximum) / (count + 1) / 2595) - 1); };
            for (int i = 0; i < count; ++i)
            {
                const auto weight = std::max (0.0, std::min ((1000 - edge (i)) / (edge (i + 1) - edge (i)),
                                        (edge (i + 2) - 1000) / (edge (i + 2) - edge (i + 1))));
                expectWithinAbsoluteError (energy[static_cast<size_t> (i)], static_cast<float> (weight * (n - 1) / (1.5 * n)), 1.e-6f);
            }
            bank.prepare (rate, maximum, VisualiserScale::linear, count);
            impulse.fill (0);
            impulse[2000] = 0.25f;
            bank.project (impulse, energy);
            expectEquals (energy.back(), 0.25f);
        }

        beginTest ("Stored plot settings survive reload and invalid fields retain their defaults");
        {
            VisualiserOptions options;
            options.palettes[2] = SignalPalette::violet;
            options.waveform = WaveformMode::scope;
            options.amplitude = 0.25f;
            options.spectrumFrequency.scale = VisualiserScale::mel;
            auto tree = storeVisualiserPreferences (options);
            auto xml = tree.createXml();
            expect (xml != nullptr);
            if (xml) expect (readVisualiserPreferences (juce::ValueTree::fromXml (*xml)) == options);
            tree.setProperty ("spectrum", "unknown", nullptr);
            tree.setProperty ("scope", 999, nullptr);
            tree.setProperty ("palette2", -5, nullptr);
            options.palettes[2] = SignalPalette::theme;
            expect (readVisualiserPreferences (tree) == options);
        }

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
                    expectEquals (static_cast<int> (s.raw.size()), n);
                    if (s.raw.size() == n)
                        for (int i : { 0, 10, 20, 40, 1024, n - 1 })
                        {
                            expectWithinAbsoluteError (s.raw[static_cast<size_t> (i)][0], input.getSample (pair.left, i + 16), 1.e-6f);
                            expectWithinAbsoluteError (s.raw[static_cast<size_t> (i)][1], input.getSample (pair.right, i + 16), 1.e-6f);
                        }
                    VisualiserFilterBank bank;
                    std::array<float, 64> live {}, historical {};
                    bank.prepare (rate, rate / 2, VisualiserScale::mel, 64);
                    bank.project (s.spectrumPower, live);
                    bank.project (s.history.back(), historical);
                    float sum = 0, saved = 0;
                    for (size_t i = 0; i < live.size(); ++i) { sum += live[i]; saved += historical[i]; }
                    expectWithinAbsoluteError (sum, 0.25f, 0.001f);
                    expectWithinAbsoluteError (sum, saved, 0.014f);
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
        beginTest ("A 3 kHz tone spans the phase display at both polarities");
        for (const int polarity : { -1, 1 })
        {
            AudioVisualiser phaseScope;
            phaseScope.prepare (48000, juce::AudioChannelSet::stereo());
            phaseScope.setActive (true);
            juce::AudioBuffer<float> tone (2, n);
            for (int i = 0; i < n; ++i)
            {
                const auto value = static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * (i % 16) / 16.0));
                tone.setSample (0, i, value);
                tone.setSample (1, i, value * static_cast<float> (polarity));
            }
            phaseScope.push (tone, 0, n, phaseScope.beginBlock());
            const auto frame = waitFor (phaseScope, n / 48000.0);
            float low = 1, high = -1, offAxis = 0;
            for (const auto& xy : frame.xy)
            {
                const auto side = xy[1] * static_cast<float> (polarity);
                low = std::min (low, (xy[0] + side) / 2);
                high = std::max (high, (xy[0] + side) / 2);
                offAxis = std::max (offAxis, std::abs (xy[0] - side));
            }
            expect (high - low > 1.9f && offAxis < 0.0001f, "XY samples must span the phase axis");
        }

        beginTest ("Two independent tones and broadband noise retain stereo power");
        for (bool noise : { false, true })
        {
            constexpr double rate = 40960;
            AudioVisualiser source;
            source.prepare (rate, juce::AudioChannelSet::stereo());
            source.setActive (true);
            juce::AudioBuffer<float> pcm (2, n);
            juce::Random random (212);
            double squareSum = 0;
            for (int i = 0; i < n; ++i)
                for (int ch = 0; ch < 2; ++ch)
                {
                    const auto value = noise ? (random.nextFloat() - 0.5f) * 0.8f
                        : 0.5f * static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * (ch == 0 ? 1000 : 3400) * i / rate));
                    pcm.setSample (ch, i, value);
                    squareSum += value * value;
                }
            source.push (pcm, 0, n, source.beginBlock());
            auto frame = waitFor (source, n / rate);
            VisualiserFilterBank bank;
            bank.prepare (rate, rate / 2, VisualiserScale::mel, 64);
            std::array<float, 64> levels {};
            bank.project (frame.spectrumPower, levels);
            double total = 0;
            for (auto level : levels) total += level;
            expectWithinAbsoluteError (total, squareSum / n, noise ? 0.012 : 0.001);
        }
        beginTest ("Non-finite effect output stays outside measurement and finite overs retain their sign");
        {
            AudioVisualiser source;
            source.prepare (48000, juce::AudioChannelSet::stereo());
            source.setActive (true);
            juce::AudioBuffer<float> pcm (2, n);
            pcm.clear();
            pcm.setSample (0, 0, std::numeric_limits<float>::quiet_NaN());
            pcm.setSample (1, 1, std::numeric_limits<float>::infinity());
            pcm.setSample (0, 2, std::numeric_limits<float>::max());
            pcm.setSample (1, 3, -1.75f);
            source.push (pcm, 0, n, source.beginBlock());
            const auto frame = waitFor (source, n / 48000.0);
            expect (frame.raw.size() == n && std::isfinite (frame.correlation));
            if (frame.raw.size() == n)
            {
                expectEquals (frame.raw[0][0], 0.f);
                expectEquals (frame.raw[1][1], 0.f);
                expectEquals (frame.raw[3][1], -1.75f);
            }
            expect (std::all_of (frame.spectrumPower.begin(), frame.spectrumPower.end(), [] (float p) { return std::isfinite (p); }));
            expect (std::isnan (pcm.getSample (0, 0)));
        }

        beginTest ("Above-full-scale waveforms retain both extrema");
        {
            AudioVisualiser scope;
            scope.prepare (48000, juce::AudioChannelSet::stereo());
            scope.setActive (true);
            juce::AudioBuffer<float> input (2, n);
            std::fill_n (input.getWritePointer (0), n, 1.25f);
            std::fill_n (input.getWritePointer (1), n, -1.5f);
            scope.push (input, 0, n, scope.beginBlock());
            const auto frame = waitFor (scope, n / 48000.0);
            expect (! frame.history.empty());
            if (! frame.history.empty())
            {
                expectEquals (frame.history.back().minimum[0], 1.25f);
                expectEquals (frame.history.back().maximum[1], -1.5f);
            }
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
        expectEquals (static_cast<int> (s.raw.size()), Snapshot::rawCapacity);
        expectEquals (static_cast<int> (s.trail.size()), Snapshot::trailCapacity);
        expectWithinAbsoluteError (s.rawEndSeconds, (frames - 1) / 3000.0, 1.e-8);
        expect (s.rawEndSeconds - s.trailEndSeconds < s.trailStride / 3000.0);
    }
};
static AudioVisualiserTests audioVisualiserTests;
}
