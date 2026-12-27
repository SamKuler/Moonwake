#include "audio/VisualiserFrequencyScale.h"
#include "state/VisualiserPreferences.h"
#include "ui/VisualiserPeakStroke.h"
#include "ui/VisualiserEnvelope.h"
#include "ui/VisualiserTrace.h"
#include "ui/AudioVisualiserDisplay.h"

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

std::span<const float> peakBands (const Snapshot& frame, AudioVisualiser::PeakToken token)
{
    for (const auto& peak : frame.peakHolds)
        if (peak.token == token) return peak.bands;
    return {};
}

class AudioVisualiserTests final : public juce::UnitTest
{
public:
    AudioVisualiserTests() : UnitTest ("AudioVisualiser signal analysis", "audio") {}
    void runTest() override
    {
        beginTest ("Real output channels produce independent LR, MS and single-channel subscriptions");
        for (auto layoutMode : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            AudioVisualiser source;
            const auto layout = toAudioChannelSet (layoutMode);
            constexpr double rate = 40960;
            source.prepare (rate, layout);
            const VisualiserChannelPair pair { layout.size() - 2, layout.size() - 1 };
            const std::array modes { VisualiserChannelMode::leftRight, VisualiserChannelMode::midSide,
                VisualiserChannelMode::left, VisualiserChannelMode::right, VisualiserChannelMode::mid, VisualiserChannelMode::side };
            std::array<AudioVisualiser::InputToken, 6> inputs;
            for (size_t i = 0; i < modes.size(); ++i) inputs[i] = source.addInput ({ pair, modes[i] });
            const auto duplicate = source.addInput ({ pair, VisualiserChannelMode::leftRight });
            expectEquals (duplicate, inputs[0]);
            const auto front = source.addInput ({ { 0, 1 }, VisualiserChannelMode::leftRight });
            source.setActive (true);
            juce::AudioBuffer<float> pcm (layout.size(), n);
            for (int ch = 0; ch < layout.size(); ++ch)
                for (int sample = 0; sample < n; ++sample)
                    pcm.setSample (ch, sample, 0.4f * std::sin (juce::MathConstants<float>::twoPi
                        * static_cast<float> ((24 + 12 * ch) * sample) / n));
            source.push (pcm, 0, n, source.beginBlock());
            waitFor (source, n / rate);
            std::array<Snapshot, 6> frames;
            for (size_t i = 0; i < modes.size(); ++i) frames[i] = source.snapshot (inputs[i]);
            const auto leftBin = static_cast<size_t> (24 + 12 * pair.left);
            const auto rightBin = static_cast<size_t> (24 + 12 * pair.right);
            for (size_t mode = 0; mode < frames.size(); ++mode)
            {
                const auto& frame = frames[mode];
                expect (frame.inputAvailable && frame.pair == pair && frame.inputMode == modes[mode]);
                expectEquals (static_cast<int> (frame.history.size()), 1);
                expectEquals (static_cast<int> (frame.raw.size()), n);
                if (frame.raw.size() != n || frame.history.empty()) continue;
                for (int sample : { 0, 1, 19, 317, n - 1 })
                {
                    const auto l = pcm.getSample (pair.left, sample), r = pcm.getSample (pair.right, sample);
                    const auto m = (l + r) * 0.5f, s = (l - r) * 0.5f;
                    const std::array<Snapshot::StereoSample, 6> expected {{{l,r},{m,s},{l,l},{r,r},{m,m},{s,s}}};
                    expectWithinAbsoluteError (frame.raw[static_cast<size_t> (sample)][0], expected[mode][0], 1.e-6f);
                    expectWithinAbsoluteError (frame.raw[static_cast<size_t> (sample)][1], expected[mode][1], 1.e-6f);
                }
                const bool left = mode == 0 || mode == 2, right = mode == 3;
                expectWithinAbsoluteError (frame.spectrumPower[leftBin], left ? 0.16f : right ? 0.f : 0.04f, 0.0002f);
                expectWithinAbsoluteError (frame.spectrumPower[rightBin], right ? 0.16f : left ? 0.f : 0.04f, 0.0002f);
                if (mode == 0)
                {
                    expectWithinAbsoluteError (frame.spectrumPowerSecondary[leftBin], 0.f, 0.0002f);
                    expectWithinAbsoluteError (frame.spectrumPowerSecondary[rightBin], 0.16f, 0.0002f);
                }
                VisualiserFilterBank bank;
                bank.prepare (rate, rate / 2, VisualiserScale::linear, 128);
                std::array<float, 128> primary {}, secondary {};
                bank.project (frame.history.back(), primary);
                bank.project (frame.history.back(), secondary, true);
                expect (*std::max_element (primary.begin(), primary.end()) > 0.03f);
                expect ((*std::max_element (secondary.begin(), secondary.end()) > 0.f) == (mode < 2));
            }
            expect (frames[0].history.back().spectrum == frames[2].history.back().spectrum);
            expect (frames[0].history.back().spectrumSecondary == frames[3].history.back().spectrum);
            expect (frames[1].history.back().spectrum == frames[4].history.back().spectrum);
            expect (frames[1].history.back().spectrumSecondary == frames[5].history.back().spectrum);
            const auto frontFrame = source.snapshot (front);
            expectWithinAbsoluteError (frontFrame.spectrumPower[24], 0.16f, 0.0002f);
            if (layout.size() > 2) expect (frontFrame.spectrumPower[leftBin] < 1.e-7f);
            source.removeInput (duplicate);
            expect (! source.snapshot (inputs[0]).history.empty());
            for (auto token : inputs) source.removeInput (token);
            source.removeInput (front);
        }

        beginTest ("Mid and Side use complex phase and half-sum amplitude semantics");
        for (float phase : { 0.f, juce::MathConstants<float>::halfPi, juce::MathConstants<float>::pi })
        {
            AudioVisualiser source;
            source.prepare (40960, juce::AudioChannelSet::stereo());
            const auto input = source.addInput ({ {0,1}, VisualiserChannelMode::midSide });
            const auto midPeak = source.addPeakHold (VisualiserScale::linear, 20000, 128, 0, input);
            source.setActive (true);
            juce::AudioBuffer<float> pcm (2, n);
            for (int sample = 0; sample < n; ++sample)
            {
                const auto angle = juce::MathConstants<float>::twoPi * 100 * static_cast<float> (sample) / n;
                pcm.setSample (0, sample, 0.5f * std::sin (angle));
                pcm.setSample (1, sample, 0.5f * std::sin (angle + phase));
            }
            source.push (pcm, 0, n, source.beginBlock());
            waitFor (source, n / 40960.0);
            const auto frame = source.capture (input);
            const float mid = 0.125f * (1 + std::cos (phase)), side = 0.125f * (1 - std::cos (phase));
            expectWithinAbsoluteError (frame.spectrumPower[100], mid, 0.0002f);
            expectWithinAbsoluteError (frame.spectrumPowerSecondary[100], side, 0.0002f);
            expectEquals (static_cast<int> (frame.peakHolds.size()), 1);
            if (! frame.peakHolds.empty())
            {
                const auto& peak = frame.peakHolds.front();
                expectWithinAbsoluteError (*std::max_element (peak.bands.begin(), peak.bands.end()), mid, 0.0002f);
                expectWithinAbsoluteError (*std::max_element (peak.bandsSecondary.begin(), peak.bandsSecondary.end()), side, 0.0002f);
            }
            source.removePeakHold (midPeak);
            source.removeInput (input);
        }

        beginTest ("Combined peak subscriptions hold simultaneous pair energy across alternating bursts");
        for (bool switchPhase : { false, true })
        {
            AudioVisualiser source;
            constexpr double rate = 40960;
            source.prepare (rate, juce::AudioChannelSet::stereo());
            const auto lr = source.addInput ({});
            const auto ms = source.addInput ({ {0,1}, VisualiserChannelMode::midSide });
            const auto left = source.addInput ({ {0,1}, VisualiserChannelMode::left });
            const auto combinedLR = source.addPeakHold (VisualiserScale::linear, 20000, 128, 0, lr, true);
            const auto combinedMS = source.addPeakHold (VisualiserScale::linear, 20000, 128, 0, ms, true);
            const auto separateLR = source.addPeakHold (VisualiserScale::linear, 20000, 128, 0, lr);
            const auto separateMS = source.addPeakHold (VisualiserScale::linear, 20000, 128, 0, ms);
            const auto combinedLeft = source.addPeakHold (VisualiserScale::linear, 20000, 128, 0, left, true);
            source.setActive (true);
            int written = 0;
            const auto burst = [&] (float leftGain, float rightGain)
            {
                juce::AudioBuffer<float> pcm (2, n * 3);
                for (int sample = 0; sample < pcm.getNumSamples(); ++sample)
                {
                    const auto value = static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * 100 * sample / n));
                    pcm.setSample (0, sample, leftGain * value);
                    pcm.setSample (1, sample, rightGain * value);
                }
                written += pcm.getNumSamples();
                source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
                waitFor (source, written / rate);
            };
            const auto heldPower = [] (const Snapshot& frame, AudioVisualiser::PeakToken token, bool secondary = false)
            {
                for (const auto& peak : frame.peakHolds)
                    if (peak.token == token)
                    {
                        const auto& bands = secondary ? peak.bandsSecondary : peak.bands;
                        return bands.empty() ? 0.f : *std::max_element (bands.begin(), bands.end());
                    }
                return 0.f;
            };
            burst (0.5f, switchPhase ? 0.5f : 0.f);
            burst (0.f, 0.f);
            burst (switchPhase ? 0.5f : 0.f, switchPhase ? -0.5f : 0.5f);
            const std::array inputs { lr, ms, left };
            const auto frames = source.captureInputs (inputs);
            const float pairPower = switchPhase ? 0.25f : 0.125f;
            expectWithinAbsoluteError (heldPower (frames[0], combinedLR), pairPower, 0.0002f);
            expectWithinAbsoluteError (heldPower (frames[1], combinedMS), pairPower, 0.0002f);
            expectWithinAbsoluteError (heldPower (frames[2], combinedLeft), 0.25f, 0.0002f);
            const auto wrongLR = (heldPower (frames[0], separateLR) + heldPower (frames[0], separateLR, true)) * 0.5f;
            const auto wrongMS = heldPower (frames[1], separateMS) + heldPower (frames[1], separateMS, true);
            if (switchPhase) expect (wrongMS > pairPower * 1.9f);
            else expect (wrongLR > pairPower * 1.9f);

            const auto revision = source.clearPeakHold (combinedLR);
            expectEquals (heldPower (source.snapshot (lr), combinedLR), 0.f);
            expectWithinAbsoluteError (heldPower (source.snapshot (ms), combinedMS), pairPower, 0.0002f);
            burst (0.f, 0.25f);
            expectWithinAbsoluteError (heldPower (source.snapshot (lr), combinedLR), 0.03125f, 0.0002f);
            expectWithinAbsoluteError (heldPower (source.snapshot (ms), combinedMS), pairPower, 0.0002f);
            const auto separateRevision = source.updatePeakHold (combinedLR, VisualiserScale::linear, 20000, 128, false);
            const auto separate = source.snapshot (lr);
            expect (separateRevision > revision);
            expectWithinAbsoluteError (heldPower (separate, combinedLR), 0.f, 0.0002f);
            expectWithinAbsoluteError (heldPower (separate, combinedLR, true), 0.0625f, 0.0002f);
            expect (source.updatePeakHold (combinedLR, VisualiserScale::linear, 20000, 128, true) > separateRevision);
            expectWithinAbsoluteError (heldPower (source.snapshot (lr), combinedLR), 0.03125f, 0.0002f);
            for (auto peak : { combinedLR, combinedMS, separateLR, separateMS, combinedLeft }) source.removePeakHold (peak);
            for (auto input : inputs) source.removeInput (input);
        }

        beginTest ("Layout changes preserve valid channel identity and mark removed inputs unavailable");
        {
            AudioVisualiser source;
            source.prepare (48000, toAudioChannelSet (OutputLayout::sevenOneTwo));
            const auto front = source.addInput ({});
            const auto height = source.addInput ({ {8,9}, VisualiserChannelMode::leftRight });
            source.setActive (true);
            juce::AudioBuffer<float> pcm (10, n);
            for (int ch = 0; ch < 10; ++ch) std::fill_n (pcm.getWritePointer (ch), n, 0.02f * static_cast<float> (ch + 1));
            source.push (pcm, 0, n, source.beginBlock());
            waitFor (source, n / 48000.0);
            const auto before = source.snapshot (front);
            source.prepare (48000, toAudioChannelSet (OutputLayout::sevenOneTwo));
            expect (source.snapshot (front).epoch == before.epoch && source.snapshot (front).history.size() == before.history.size());
            source.prepare (48000, juce::AudioChannelSet::stereo());
            const auto retained = source.snapshot (front), missing = source.snapshot (height);
            expect (retained.inputAvailable && retained.epoch == before.epoch && retained.history.size() == before.history.size());
            expect (! missing.inputAvailable && missing.pair == VisualiserChannelPair {8,9});
            expect (missing.history.empty() && missing.raw.empty());
            source.prepare (48000, toAudioChannelSet (OutputLayout::sevenOneTwo));
            expect (source.snapshot (height).inputAvailable);
            expect (source.snapshot (height).history.empty());
            source.removeInput (height);
            source.removeInput (front);
        }

        beginTest ("More than 32 distinct inputs share history bins and release retired signal storage");
        {
            AudioVisualiser source;
            source.prepare (48000, toAudioChannelSet (OutputLayout::sevenOneTwo));
            std::array<AudioVisualiser::InputToken, 48> inputs;
            for (int i = 0; i < static_cast<int> (inputs.size()); ++i)
                inputs[static_cast<size_t> (i)] = source.addInput ({ {i / 9, (i / 9 + i % 9 + 1) % 10}, VisualiserChannelMode::midSide });
            source.setActive (true);
            juce::AudioBuffer<float> pcm (10, n);
            for (int ch = 0; ch < 10; ++ch) std::fill_n (pcm.getWritePointer (ch), n, 0.025f * static_cast<float> (ch + 1));
            source.push (pcm, 0, n, source.beginBlock());
            waitFor (source, n / 48000.0);
            std::weak_ptr<const VisualiserHistoryRow::Spectrum> retired;
            {
                const auto frozen = source.snapshot (inputs.back());
                expect (! frozen.history.empty());
                if (! frozen.history.empty()) retired = frozen.history.front().spectrum;
                for (auto token : inputs) source.removeInput (token);
                expect (! retired.expired());
            }
            expect (retired.expired());
            // Retiring each selection releases its signal storage before the next subscription.
            for (int i = 0; i < 128; ++i)
            {
                const auto token = source.addInput ({ {i % 9, i % 9 + 1}, VisualiserChannelMode::side });
                source.removeInput (token);
            }
        }

        beginTest ("Polar coordinates retain channel direction and absolute amplitude");
        {
            constexpr float radians = 180.f / juce::MathConstants<float>::pi;
            for (auto [left, right, angle] : std::initializer_list<std::array<float, 3>> {
                    { 0.8f, 0.f, -45.f }, { 0.f, 0.8f, 45.f }, { 0.8f, 0.8f, 0.f },
                    { 0.8f, -0.8f, -90.f }, { -0.8f, 0.8f, 90.f } })
            {
                const auto p = VisualiserPolarHistory::project (left, right);
                const auto quiet = VisualiserPolarHistory::project (left * 0.5f, right * 0.5f);
                expectWithinAbsoluteError (p.angle * radians, angle, 0.0001f);
                expectWithinAbsoluteError (quiet.radius, p.radius * 0.5f, 1.e-6f);
                expectWithinAbsoluteError (quiet.angle, p.angle, 1.e-6f);
            }
            for (float amplitude : { 0.8f, 0.4f })
            {
                VisualiserPolarHistory history;
                Snapshot frame;
                frame.sampleRate = 48000;
                frame.raw.assign (1440, { amplitude, amplitude });
                frame.rawEndSeconds = 1439.0 / frame.sampleRate;
                history.update (frame, 0);
                expectWithinAbsoluteError (*std::max_element (history.levels().begin(), history.levels().end()), amplitude, 1.e-6f);
                const auto trace = history.sampleTrace();
                expect (! trace.empty());
                if (trace.empty()) continue;
                expectWithinAbsoluteError (trace.back().side, 0.f, 1.e-6f);
                expectWithinAbsoluteError (trace.back().mid, amplitude, 1.e-6f);
                expectWithinAbsoluteError (trace.back().intensity, 1.f, 1.e-6f);
            }
        }

        beginTest ("Auto tracks channel peaks on the sample clock and preserves each dot's scale");
        for (const auto rate : { 48000, 96000 })
        {
            Snapshot frame;
            frame.sampleRate = rate;
            frame.raw = { { 0.25f, 0.f }, { 0.5f, 0.5f } };
            frame.rawEndSeconds = 1.0 / rate;
            VisualiserPolarHistory history;
            history.update (frame, 0);
            frame.raw.assign (static_cast<size_t> (rate / 4), {});
            frame.raw.back() = { 0.f, -0.125f };
            frame.rawEndSeconds += 0.25;
            history.update (frame, 0.3);
            const auto trace = history.sampleTrace();
            expectEquals (trace.size(), size_t { 3 });
            if (trace.size() != 3) continue;
            const auto radius = [] (const auto& point, bool automatic)
            {
                const auto [x, y] = point.position (true, automatic);
                return std::hypot (x, y);
            };
            expectWithinAbsoluteError (radius (trace.front(), true), 1.f, 1.e-6f);
            expectWithinAbsoluteError (radius (trace.front(), false), 0.25f, 1.e-6f);
            const auto [side, mid] = trace.front().position (false, true);
            expectEquals (side, -0.5f);
            expectEquals (mid, 0.5f);
            const auto expected = 0.25f * std::exp (1.25f * 0.25f);
            expectWithinAbsoluteError (radius (trace.back(), true), expected, 1.e-6f);
            const auto [x, y] = trace.back().position (true, true);
            expect (x > 0.f && y > 0.f && trace.back().position (false, true)[1] < 0.f);
            history.reset();
            history.update (frame, 0.4);
            expectWithinAbsoluteError (radius (history.sampleTrace().back(), true), 1.f, 1.e-6f);
        }

        beginTest ("Overloads preserve direction on the diamond and semicircle in both scales");
        {
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw = { { -1.5f, 0.75f }, { 1.f, 0.f } };
            VisualiserPolarHistory history;
            history.update (frame, 0);
            const auto points = history.sampleTrace();
            expect (points.front().clipped && ! points.back().clipped);
            for (const auto automatic : { false, true })
            {
                const auto [s, m] = points.front().position (false, automatic);
                expectEquals (s, 0.75f);
                expectEquals (m, -0.25f);
                const auto [x, y] = points.front().position (true, automatic);
                expectWithinAbsoluteError (std::hypot (x, y), 1.f, 1.e-6f);
                expectWithinAbsoluteError (x, -3.f * y, 1.e-6f);
            }
        }

        beginTest ("Polar Level separates pan and relative polarity from the instantaneous sample trajectory");
        for (auto detector : { PolarDetection::peak, PolarDetection::rms, PolarDetection::envelope })
        {
            for (const auto& [right, phase, degrees] : { std::array { 0.45, 60., 90. }, std::array { 0.45, 100., 0. },
                                                        std::array { 0.25, 0., 74. }, std::array { -0.25, 0., 16. },
                                                        std::array { 0., 0., 45. } })
            {
                Snapshot frame;
                frame.sampleRate = 48000;
                for (int i = 0; i < 4800; ++i)
                {
                    const auto angle = juce::MathConstants<double>::twoPi * i / 120;
                    frame.raw.push_back ({ static_cast<float> (0.45 * std::sin (angle)),
                                           static_cast<float> (right * std::sin (angle + juce::degreesToRadians (phase))) });
                }
                frame.rawEndSeconds = 4799.0 / frame.sampleRate;
                VisualiserPolarHistory history;
                history.update (frame, frame.raw, 0, detector);
                const auto& levels = history.levels();
                const auto strongest = *std::ranges::max_element (levels);
                float outside = 0;
                for (size_t i = 0; i < levels.size(); ++i)
                {
                    const auto distance = std::abs (180.0 * static_cast<double> (i) / (VisualiserPolarHistory::bands - 1) - degrees);
                    if (std::min (distance, 180.0 - distance) > 3.0) outside = std::max (outside, levels[i]);
                }
                expect (strongest > 0.2f && outside < 0.1f * strongest, "Target angle " + juce::String (degrees));
                if (phase == 100.) expectWithinAbsoluteError (levels.front(), levels.back(), 1.e-5f);
                if (phase == 60.)
                {
                    // The next period begins with only one channel at a zero crossing.
                    frame.raw.push_back (frame.raw.front());
                    frame.rawEndSeconds += 1.0 / frame.sampleRate;
                    history.update (frame, frame.raw, 1.0 / frame.sampleRate, detector);
                    const auto relative = history.levels (PolarScale::relative);
                    expect (relative[3 * (relative.size() - 1) / 4] < 0.01f);
                }
            }
        }

        beginTest ("Relative Polar Level responds to a new signal and lets the previous direction recede slowly");
        {
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw.assign (1600, { 0.08f, 0.08f });
            VisualiserPolarHistory history;
            constexpr size_t centre = VisualiserPolarHistory::bands / 2;
            const auto centreRadius = [&] { return history.levels (PolarScale::relative)[centre]; };
            for (int i = 1; i <= 110; ++i)
            {
                frame.rawEndSeconds = (1600 * i - 1) / frame.sampleRate;
                history.update (frame, i / 30.0);
                if (i == 15) expect (centreRadius() > 0.95f);
            }
            const auto sustained = centreRadius();
            expectWithinAbsoluteError (sustained, 0.87f, 0.08f);
            const auto secondsSincePeak = (110 * 1600 % 480) / frame.sampleRate;
            const auto expectedPeak = 0.08 * std::pow (10.0, -24.0 * secondsSincePeak / 20.0);
            expectWithinAbsoluteError (history.levels (PolarScale::linear)[centre], static_cast<float> (expectedPeak), 1.e-6f);
            frame.raw.assign (1600, { 0.08f, 0.f });
            for (int i = 111; i <= 302; ++i)
            {
                frame.rawEndSeconds = (1600 * i - 1) / frame.sampleRate;
                history.update (frame, i / 30.0);
                if (i == 140) expectWithinAbsoluteError (centreRadius() / sustained, 0.94f, 0.04f);
            }
            expectWithinAbsoluteError (centreRadius() / sustained, 0.69f, 0.04f);
            expect (history.levels (PolarScale::relative)[centre / 2] > centreRadius());
        }

        beginTest ("Relative Polar Level shares recent power across directions and preserves absolute peaks");
        {
            constexpr size_t centre = VisualiserPolarHistory::bands / 2;
            const auto response = [&] (float prior, float amplitude, int blockSize)
            {
                VisualiserPolarHistory history;
                Snapshot frame;
                frame.sampleRate = 48000;
                int position = 0;
                const auto feed = [&] (float left, float right, int seconds)
                {
                    frame.raw.assign (static_cast<size_t> (blockSize), { left, right });
                    for (int i = 0; i < seconds * 48000; i += blockSize)
                    {
                        position += blockSize;
                        frame.rawEndSeconds = (position - 1) / frame.sampleRate;
                        history.update (frame, position / frame.sampleRate);
                    }
                };
                feed (prior, -prior, 4);
                expectEquals (history.levels (PolarScale::relative)[centre], 0.f);
                feed (amplitude, amplitude, 1);
                const auto onset = history.levels (PolarScale::relative)[centre];
                expectWithinAbsoluteError (history.levels (PolarScale::linear)[centre], amplitude, 1.e-6f);
                feed (amplitude, amplitude, 7);
                return std::array { onset, history.levels (PolarScale::relative)[centre] };
            };
            const auto loud = response (0.8f, 0.08f, 1600);
            const auto quiet = response (0.008f, 0.08f, 1600);
            expectWithinAbsoluteError (loud[0], 0.42f, 0.03f);
            expect (quiet[0] > 0.95f);
            expectWithinAbsoluteError (loud[1], 0.90f, 0.01f);
            const auto batched = response (0.8f, 0.08f, 4800);
            expectWithinAbsoluteError (batched[0], loud[0], 1.e-5f);
            expectWithinAbsoluteError (batched[1], loud[1], 1.e-5f);
            expectWithinAbsoluteError (response (0.004f, 0.004f, 4800)[1], 0.667f, 0.01f);
            expectWithinAbsoluteError (response (0.04f, 0.04f, 4800)[1], 0.839f, 0.01f);
        }

        beginTest ("Polar Level keeps a slow outline around a faster fill after silence");
        {
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw.assign (48000, { 0.0008f, 0.0008f });
            frame.rawEndSeconds = 47999.0 / frame.sampleRate;
            VisualiserPolarHistory history;
            history.update (frame, 0);
            constexpr size_t centre = VisualiserPolarHistory::bands / 2;
            const auto radius = history.levels (PolarScale::relative)[centre];
            expect (radius > 0.5f);
            expectWithinAbsoluteError (history.fillLevels (PolarScale::relative)[centre], radius, 0.001f);
            history.update (frame, 3);
            expectWithinAbsoluteError (history.levels (PolarScale::relative)[centre] / radius, 0.84f, 0.01f);
            expectWithinAbsoluteError (history.fillLevels (PolarScale::relative)[centre] / radius, 0.5f, 0.01f);
            history.reset();
            expectEquals (history.fillLevels (PolarScale::relative)[centre], 0.f);
        }

        beginTest ("Sustained overload leaves the rim as soon as the signal ends");
        {
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw.assign (48000, { 1.2f, 1.2f });
            frame.rawEndSeconds = 47999.0 / frame.sampleRate;
            VisualiserPolarHistory history;
            history.update (frame, 0);
            constexpr size_t centre = VisualiserPolarHistory::bands / 2;
            expectEquals (history.levels (PolarScale::relative)[centre], 1.f);
            history.update (frame, 1);
            expectWithinAbsoluteError (history.levels (PolarScale::relative)[centre], 0.944f, 0.001f);
            expectWithinAbsoluteError (history.fillLevels (PolarScale::relative)[centre], 0.794f, 0.001f);
        }

        beginTest ("A peak pair split across snapshots produces one stable direction");
        {
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw.resize (1920);
            frame.raw[1599] = { 1.2f, 0.f };
            frame.raw[1600] = { 0.f, 1.2f };
            VisualiserPolarHistory history, single;
            frame.rawEndSeconds = 1599.0 / frame.sampleRate;
            history.update (frame, std::span (frame.raw).first (1600), 0);
            expectEquals (*std::ranges::max_element (history.levels()), 0.f);
            frame.rawEndSeconds = 1919.0 / frame.sampleRate;
            history.update (frame, 320.0 / frame.sampleRate);
            single.update (frame, 0);
            for (auto scale : { PolarScale::relative, PolarScale::linear })
            {
                const auto levels = history.levels (scale);
                expect (levels == single.levels (scale) && levels[levels.size() / 2] > 0.f);
                expect (history.fillLevels (scale) == single.fillLevels (scale));
            }
        }

        beginTest ("A small pan across a direction boundary moves the relative contour continuously");
        {
            const auto at = [] (double degrees)
            {
                Snapshot frame;
                frame.sampleRate = 48000;
                const auto side = 0.1f * static_cast<float> (std::tan (juce::degreesToRadians (degrees)));
                frame.raw.assign (4800, { 0.1f - side, 0.1f + side });
                frame.rawEndSeconds = 4799.0 / frame.sampleRate;
                VisualiserPolarHistory history;
                history.update (frame, 0);
                return history.levels (PolarScale::relative);
            };
            const auto before = at (0.69), after = at (0.72);
            float movement = 0;
            for (size_t i = 0; i < before.size(); ++i)
                movement = std::max (movement, std::abs (after[i] - before[i]));
            expect (movement > 0.f && movement < 0.02f, juce::String (movement));
        }

        beginTest ("Polar history consumes snapshots once and releases by elapsed time");
        {
            VisualiserPolarHistory history;
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw.assign (4800, { 0.5f, 0.5f });
            frame.rawEndSeconds = 4799.0 / frame.sampleRate;
            history.update (frame, 0);
            history.update (frame, 0);
            expectWithinAbsoluteError (history.levels()[VisualiserPolarHistory::bands / 2], 0.5f, 1.e-6f);
            expectEquals (history.sampleTrace().size(), frame.raw.size());
            expectWithinAbsoluteError (history.sampleTrace().back().intensity, 1.f, 1.e-6f);
            history.update (frame, 0.25);
            const auto released = 0.5f * std::pow (10.f, -6.f / 20.f);
            expectWithinAbsoluteError (history.levels()[VisualiserPolarHistory::bands / 2], released, 1.e-6f);
            expect (history.fillLevels (PolarScale::linear)[VisualiserPolarHistory::bands / 2] < released);
            history.update (frame, 0.45);
            expectWithinAbsoluteError (history.sampleTrace().back().intensity, 0.5f, 1.e-6f);
            const auto frozenPeak = history.levels()[VisualiserPolarHistory::bands / 2];
            history.resume (100);
            frame.raw.assign (4800, {});
            frame.rawEndSeconds += 100;
            history.update (frame, 100);
            expectWithinAbsoluteError (history.levels()[VisualiserPolarHistory::bands / 2], frozenPeak, 1.e-6f);
            expectWithinAbsoluteError (history.sampleTrace().back().intensity, 0.5f, 1.e-6f);
            history.update (frame, 104);
            expect (history.sampleTrace().empty());
            expect (*std::max_element (history.levels().begin(), history.levels().end()) < 0.00001f);
        }

        beginTest ("Polar detection separates a transient, sustained RMS and the released history contour");
        {
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw.assign (4800, { 0.25f, 0.25f });
            frame.rawEndSeconds = 4799.0 / frame.sampleRate;
            constexpr size_t centre = VisualiserPolarHistory::bands / 2;
            VisualiserPolarHistory history;
            history.update (frame, 0);
            frame.raw.back() = { 1.f, 1.f };
            frame.rawEndSeconds += 0.1;
            history.update (frame, 0.1);
            expectEquals (history.levels()[centre], 1.f);
            expectWithinAbsoluteError (history.fillLevels (PolarScale::linear)[centre], 1.f, 1.e-6f);
            history.update (frame, frame.raw, 0.1, PolarDetection::rms);
            expectWithinAbsoluteError (history.levels()[centre], std::sqrt ((1599 * 0.0625f + 1.f) / 1600), 1.e-6f);
            history.update (frame, frame.raw, 0.1, PolarDetection::envelope);
            const auto transient = history.levels()[centre];
            expect (transient > 0.25f && transient < 1.f);
            frame.raw.assign (4800, { 1.f, 1.f });
            frame.rawEndSeconds += 0.1;
            history.update (frame, frame.raw, 0.2, PolarDetection::envelope);
            expect (history.levels()[centre] > 0.99f);
            history.reset();
            expectEquals (history.fillLevels (PolarScale::linear)[centre], 0.f);
        }

        beginTest ("Changing persistence reweights the same sample without replaying it");
        {
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw.push_back ({ -0.5f, -0.5f });
            VisualiserPolarHistory history;
            history.update (frame, 0);
            history.update (frame, frame.raw, 0.45, PolarDetection::peak, 900);
            const auto trace = history.sampleTrace();
            expect (trace.size() == 1 && trace.front().mid < 0);
            if (! trace.empty()) expectWithinAbsoluteError (trace.front().intensity, std::sqrt (0.5f), 1.e-6f);
        }

        beginTest ("Polar reset boundaries discard the previous stream");
        for (int boundary : { 0, 1, 2 })
        {
            VisualiserPolarHistory history;
            Snapshot frame;
            frame.sampleRate = 48000;
            frame.raw.assign (1600, { 0.5f, 0.5f });
            frame.rawEndSeconds = 1599.0 / frame.sampleRate;
            history.update (frame, 0);
            frame.raw.assign (1600, {});
            if (boundary == 0) ++frame.epoch;
            if (boundary == 1) ++frame.droppedFrames;
            if (boundary == 2) frame.sampleRate = 96000;
            history.update (frame, 0.1);
            expect (juce::exactlyEqual (*std::max_element (history.levels().begin(), history.levels().end()), 0.f));
            expect (history.sampleTrace().empty());
        }

        beginTest ("Polar consumes early transients from production snapshots at high sample rates");
        for (double rate : { 48000.0, 192000.0, 384000.0 })
        {
            AudioVisualiser source;
            source.prepare (rate, juce::AudioChannelSet::stereo());
            source.setActive (true);
            const auto interval = static_cast<int> (std::ceil (rate / Snapshot::framesPerSecond));
            juce::AudioBuffer<float> pcm (2, interval);
            pcm.clear();
            pcm.setSample (0, 0, 0.5f);
            source.push (pcm, 0, interval, source.beginBlock());
            Snapshot frame;
            for (int i = 0; i < 500; ++i)
            {
                frame = source.snapshot();
                if (frame.raw.size() == static_cast<size_t> (interval)) break;
                juce::Thread::sleep (2);
            }
            expectEquals (static_cast<int> (frame.raw.size()), interval);
            expectEquals (static_cast<int> (frame.droppedFrames), 0);
            expectWithinAbsoluteError (frame.rawEndSeconds, (interval - 1.0) / rate, 1.e-9);
            VisualiserPolarHistory history;
            history.update (frame, 0);
            const auto peak = std::max_element (history.levels().begin(), history.levels().end());
            expectEquals (static_cast<int> (peak - history.levels().begin()), (VisualiserPolarHistory::bands - 1) / 4);
            const auto amplitude = std::sqrt (0.125) * std::pow (10.0, -VisualiserPolarHistory::levelReleaseDbPerSecond * (interval - 1.0) / rate / 20.0);
            expectWithinAbsoluteError (*peak, static_cast<float> (amplitude), 1.e-6f);
            expect (history.sampleTrace().size() == 1 && history.sampleTrace().front().intensity > 0.94f);
        }

        beginTest ("Shared Polar display freezes, resumes and clears through the existing lifecycle");
        {
            AudioVisualiser source;
            source.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay display (feed);
            struct Consumer : AudioVisualiserDisplay::Consumer { void displayChanged() override {} } consumer;
            auto options = display.options();
            options.stereo = StereoMode::polarSample;
            display.setOptions (options);
            display.setVisible (consumer, true);
            juce::AudioBuffer<float> pcm (2, n);
            for (int ch = 0; ch < 2; ++ch) std::fill_n (pcm.getWritePointer (ch), n, 0.5f);
            source.push (pcm, 0, n, source.beginBlock());
            waitFor (source, n / 48000.0);
            feed.poll();
            display.setFrozen (true);
            display.setFrozen (false);
            display.setFrozen (true);
            const auto peak = *std::max_element (display.polarHistory().levels().begin(), display.polarHistory().levels().end());
            expect (peak > 0.49f);
            const auto revision = display.polarHistory().revision();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
            expectEquals (display.polarHistory().revision(), revision);
            options.stereo = StereoMode::polarLevel;
            display.setOptions (options);
            expectEquals (display.polarHistory().revision(), revision);
            display.clear();
            expect (juce::exactlyEqual (*std::max_element (display.polarHistory().levels().begin(), display.polarHistory().levels().end()), 0.f));
            expect (display.polarHistory().sampleTrace().empty());
            display.setVisible (consumer, false);
            expect (source.beginBlock() == 0);
        }

        beginTest ("Stereo modes retain their stored identities across reloads");
        for (int stored = 0; stored < 6; ++stored)
        {
            VisualiserOptions options;
            options.stereo = static_cast<StereoMode> (stored);
            options.tap = stored % 2 == 0 ? VisualiserTap::input : VisualiserTap::output;
            const auto tree = storeVisualiserPreferences (options);
            expect (readVisualiserPreferences (tree) == options);
        }

        beginTest ("Screen-column reduction preserves transients and sample order");
        {
            std::array<float, 33> signal {};
            signal[3] = 0.9f;
            signal[4] = -0.8f;
            signal[21] = -0.7f;
            signal[24] = 0.6f;
            for (size_t columns : { 1u, 3u, 100u })
            {
                std::vector<size_t> emitted;
                VisualiserTrace::forEachExtremum (signal.size(), columns, [&] (size_t i) { return signal[i]; },
                    [&] (size_t i) { emitted.push_back (i); });
                expect (std::is_sorted (emitted.begin(), emitted.end()));
                expect (emitted.front() == 0 && emitted.back() == signal.size() - 1);
                const auto step = std::max<size_t> (1, (signal.size() + columns - 1) / columns);
                for (size_t i = 1; i < signal.size(); i += step)
                {
                    auto first = signal.begin() + static_cast<ptrdiff_t> (i);
                    auto last = signal.begin() + static_cast<ptrdiff_t> (std::min (signal.size(), i + step));
                    for (auto wanted : { *std::min_element (first, last), *std::max_element (first, last) })
                        expect (std::any_of (emitted.begin(), emitted.end(), [&] (size_t sample)
                            { return sample >= i && sample < std::min (signal.size(), i + step) && juce::exactlyEqual (signal[sample], wanted); }));
                }
            }
        }

        beginTest ("All continuous scales project 1024 bands and retain their peaks after silence");
        for (auto scale : { VisualiserScale::linear, VisualiserScale::logarithmic, VisualiserScale::mel })
        {
            AudioVisualiser source;
            source.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay display (feed);
            struct Consumer : AudioVisualiserDisplay::Consumer { void displayChanged() override {} } consumer;
            auto options = display.options();
            options.spectrumFrequency.scale = scale;
            options.peakHold = true;
            display.setOptions (options);
            display.setVisible (consumer, true);
            juce::AudioBuffer<float> pcm (2, n * 4);
            pcm.clear();
            for (int i = 0; i < n; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    pcm.setSample (ch, i, 0.5f * std::sin (juce::MathConstants<float>::twoPi * 768.f * static_cast<float> (i) / n));
            source.push (pcm, 0, n, source.beginBlock());
            const auto loud = waitFor (source, n / 48000.0);
            feed.poll();
            display.setFrozen (true);
            display.setFrozen (false);
            const auto bands = static_cast<int> (display.spectrum().size());
            expectEquals (bands, 1024);
            VisualiserFilterBank bank;
            bank.prepare (48000, 20000, scale, bands);
            std::vector<float> expected (static_cast<size_t> (bands));
            bank.project (loud.spectrumPower, expected);
            expect (std::equal (expected.begin(), expected.end(), display.spectrum().begin()));
            const auto peak = static_cast<size_t> (std::max_element (expected.begin(), expected.end()) - expected.begin());
            expect (expected[peak] > 0.05f);
            expectWithinAbsoluteError (display.peakSpectrum()[peak], expected[peak], 1.e-6f);
            pcm.clear();
            source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
            waitFor (source, (n + 10 * 1600) / 48000.0);
            feed.poll();
            display.setFrozen (true);
            display.setFrozen (false);
            expect (display.spectrum()[peak] < 1.e-9f);
            expectWithinAbsoluteError (display.peakSpectrum()[peak], expected[peak], 1.e-6f);
            display.setVisible (consumer, false);
        }

        beginTest ("Switching frequency measurements reprojects a frozen spectrum and reconfigures the held peaks");
        {
            AudioVisualiser source;
            source.prepare (48000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (source);
            AudioVisualiserDisplay display (feed);
            struct Consumer : AudioVisualiserDisplay::Consumer { void displayChanged() override {} } consumer;
            auto options = display.options();
            options.spectrum = SpectrumMode::bars;
            options.bands = 64;
            options.spectrumFrequency = { VisualiserScale::linear, 0, 90, BandMeasure::peak };
            options.peakHold = true;
            display.setOptions (options);
            display.setVisible (consumer, true);
            juce::AudioBuffer<float> pcm (2, n * 3);
            pcm.clear();
            for (int ch = 0; ch < 2; ++ch) pcm.setSample (ch, n / 2, 1.f);
            source.push (pcm, 0, n, source.beginBlock());
            waitFor (source, n / 48000.0);
            feed.poll();
            display.setFrozen (true);
            const auto peak = display.spectrum()[2];
            expect (peak > 0.f);
            options.spectrumFrequency.measure = BandMeasure::energy;
            display.setOptions (options);
            const auto energy = display.spectrum()[2];
            expectWithinAbsoluteError (energy / peak, 32.f * (n - 1) / (1.5f * n), 1.e-4f);
            pcm.clear();
            source.push (pcm, 0, n * 3, source.beginBlock());
            waitFor (source, (n + 7 * 1600) / 48000.0);
            feed.poll();
            display.setFrozen (false);
            expectEquals (display.spectrum()[2], 0.f);
            expectWithinAbsoluteError (display.peakSpectrum()[2], energy, 1.e-10f);
            display.setVisible (consumer, false);
        }

        beginTest ("All signal palettes persist independently with stable legacy choices");
        for (auto palette : { SignalPalette::theme, SignalPalette::monochrome, SignalPalette::ice, SignalPalette::ember,
                              SignalPalette::violet, SignalPalette::inferno, SignalPalette::viridis, SignalPalette::phosphor })
        {
            VisualiserOptions options;
            options.palettes.fill (palette);
            expect (readVisualiserPreferences (storeVisualiserPreferences (options)) == options);
        }

        beginTest ("A strong interval at the left edge leaves the visible waveform and automatic scale together");
        {
            AudioVisualiser analyser;
            analyser.prepare (48000, juce::AudioChannelSet::stereo());
            analyser.setActive (true);
            juce::AudioBuffer<float> pcm (2, 5696);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < pcm.getNumSamples(); ++i) pcm.setSample (c, i, i % 2 ? 0.9f : -0.9f);
            analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 1600; ++i) pcm.setSample (c, i, i % 2 ? 0.2f : -0.2f);
            for (int i = 0; i < 30; ++i)
            {
                analyser.push (pcm, 0, 1600, analyser.beginBlock());
                const auto frame = waitFor (analyser, (5696 + (i + 1) * 1600) / 48000.);
                if (i < 28) continue;
                const auto envelope = VisualiserEnvelope::visible (frame, 1);
                expectWithinAbsoluteError (envelope.peak(), i == 28 ? 0.9f : 0.2f, 1.e-6f);
                expect (! envelope.rows.empty() && envelope.rows.front().seconds > envelope.beginning);
            }
        }
        beginTest ("Hann overlap bounds the effect of shifting a one millisecond burst between observations");
        for (const auto rate : { 48000, 96000, 192000 })
        {
            const auto burst = [rate] (int offset)
            {
                AudioVisualiser source;
                source.prepare (rate, juce::AudioChannelSet::stereo());
                source.setActive (true);
                const auto hold = source.addPeakHold (VisualiserScale::linear, 0, 128);
                const int hop = rate / Snapshot::framesPerSecond;
                const int size = n + 4 * hop;
                juce::AudioBuffer<float> pcm (2, size);
                pcm.clear();
                const int length = rate / 1000, centre = n / 2 + 2 * hop + offset;
                for (int i = 0; i < length; ++i)
                    pcm.setSample (0, centre - length / 2 + i, static_cast<float> (std::sin (
                        juce::MathConstants<double>::twoPi * 4000.0 * i / rate)));
                source.push (pcm, 0, size, source.beginBlock());
                const auto frame = waitFor (source, static_cast<double> (size) / rate);
                const auto peak = peakBands (frame, hold);
                return peak.empty() ? 0.f : *std::ranges::max_element (peak);
            };
            const auto centred = burst (0);
            for (int offset : { 800, 1600 })
                expect (centred > 0.f && burst (offset) > 0.4f * centred);
        }

        beginTest ("High-rate history and peak hold include a short tone between display frames");
        for (const auto rate : { 192000, 384000 })
        {
            AudioVisualiser analyser;
            analyser.prepare (rate, juce::AudioChannelSet::stereo());
            analyser.setActive (true);
            const auto hold = analyser.addPeakHold (VisualiserScale::linear, 0, 128);
            const int hop = rate / 30;
            juce::AudioBuffer<float> pcm (2, n + hop);
            pcm.clear();
            for (int i = 0; i < 1280; ++i)
                pcm.setSample (0, n + 128 + i, static_cast<float> (0.8 * std::sin (juce::MathConstants<double>::twoPi * 7500 * i / rate)));
            analyser.push (pcm, 0, pcm.getNumSamples(), analyser.beginBlock());
            const auto frame = waitFor (analyser, static_cast<double> (n + hop) / rate);
            expectEquals (frame.history.size(), size_t { 2 });
            if (frame.history.size() != 2) continue;
            const auto& row = frame.history.back();
            expectEquals (static_cast<int> (row.sampleCount), hop);
            expect (row.maximum[0] > 0.79f && row.minimum[0] < -0.79f);
            const auto peak = peakBands (frame, hold);
            const auto band = static_cast<size_t> (7500 * 256 / rate);
            expect (peak.size() > band && peak[band] > 0.001f, "Peak hold missed the tone at " + juce::String (rate));
            const auto bin = static_cast<size_t> (7500 * n / rate);
            expect (frame.spectrumPower[bin] > 0.0001f, "Live spectrum missed the tone at " + juce::String (rate));
            expect (row.spectrum && (*row.spectrum)[bin] > 0,
                    "Spectrogram missed the tone at " + juce::String (rate));
            expect (row.spectrumSecondary && std::ranges::all_of (*row.spectrumSecondary, [] (auto v) { return v == 0; }));
        }

        beginTest ("Clear excludes overlapping high-rate windows from live levels, history and reconfigured peaks");
        {
            AudioVisualiser analyser;
            analyser.prepare (192000, juce::AudioChannelSet::stereo());
            AudioVisualiserFeed feed (analyser);
            AudioVisualiserDisplay display (feed);
            struct Consumer : AudioVisualiserDisplay::Consumer { void displayChanged() override {} } consumer;
            display.setVisible (consumer, true);
            juce::AudioBuffer<float> pcm (2, 6400);
            pcm.clear();
            for (int i = 0; i < n; ++i)
                pcm.setSample (0, i, static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * i / 32)));
            analyser.push (pcm, 0, n, analyser.beginBlock());
            waitFor (analyser, n / 192000.0);
            feed.poll();
            display.clear();
            pcm.clear();
            analyser.push (pcm, 0, 6400, analyser.beginBlock());
            const auto latest = waitFor (analyser, (n + 6400) / 192000.0);
            expectEquals (latest.history.size(), size_t { 2 });
            feed.poll();
            auto options = display.options();
            options.peakHold = true;
            display.setOptions (options);
            feed.poll();
            expect (display.history().empty());
            expectEquals (*std::ranges::max_element (display.spectrum()), 0.f);
            expectEquals (*std::ranges::max_element (display.peakSpectrum()), 0.f);
            analyser.push (pcm, 0, 6400, analyser.beginBlock());
            waitFor (analyser, (n + 12800) / 192000.0);
            feed.poll();
            expectEquals (display.history().size(), size_t { 1 });
            display.setVisible (consumer, false);
        }

        beginTest ("Live bass resolves two close tones, preserves M/S power and clears independently of history");
        {
            constexpr double rate = 48000;
            constexpr int samples = n + 8 * 1600;
            AudioVisualiser source;
            source.prepare (rate, juce::AudioChannelSet::stereo());
            const auto ms = source.addInput ({ { 0, 1 }, VisualiserChannelMode::midSide });
            source.setActive (true);
            juce::AudioBuffer<float> pcm (2, samples);
            for (int i = 0; i < samples; ++i)
            {
                const auto phase = juce::MathConstants<double>::twoPi * i / Snapshot::bassFftSize;
                const auto mid = .3f * static_cast<float> (std::sin (14 * phase));
                const auto side = .3f * static_cast<float> (std::sin (18 * phase));
                pcm.setSample (0, i, mid + side);
                pcm.setSample (1, i, mid - side);
            }
            source.push (pcm, 0, samples, source.beginBlock());
            const auto lr = waitFor (source, samples / rate);
            const auto split = source.snapshot (ms);
            expectWithinAbsoluteError (split.bassPower[0][14], .09f, .0001f);
            expectWithinAbsoluteError (split.bassPower[1][18], .09f, .0001f);
            expect (split.bassPower[0][18] < 1.e-8f && split.bassPower[1][14] < 1.e-8f);
            for (const auto scale : { VisualiserScale::logarithmic, VisualiserScale::mel })
            {
                const bool mel = scale == VisualiserScale::mel;
                constexpr int count = Snapshot::curveBands;
                constexpr double limit = 20000;
                VisualiserFilterBank bank;
                bank.prepare (rate, limit, scale, count);
                std::array<float, count> bands;
                bank.projectCombined (lr.spectrumPower, lr.spectrumPowerSecondary, bands, lr.inputMode,
                                      lr.bass (0, 0), lr.bass (1, 0));
                const auto power = [&] (int bin)
                {
                    const auto x = visualiserPosition (bin * rate / Snapshot::bassFftSize, limit, scale);
                    return bands[static_cast<size_t> (std::lround (x * (count + (mel ? 1 : 0)) - (mel ? 1. : .5)))];
                };
                const auto floor = std::min (power (14), power (18));
                expect (floor > .035f && power (16) < floor * .35f, mel ? "Mel" : "Log");
            }
            const auto peak = source.addPeakHold (VisualiserScale::logarithmic, 20000, Snapshot::curveBands, 0, 0, true);
            const auto captured = source.capture();
            const auto held = peakBands (captured, peak);
            expect (! held.empty() && *std::max_element (held.begin(), held.end()) > .085f);
            pcm.clear();
            source.push (pcm, 0, 4800, source.beginBlock());
            const auto quiet = waitFor (source, (samples + 4800) / rate);
            expect (quiet.bass (0, captured.nextInputSample).empty());
            juce::ignoreUnused (source.clearPeakHold (peak));
            const auto afterClear = source.snapshot();
            const auto clean = peakBands (afterClear, peak);
            expect (! clean.empty() && *std::max_element (clean.begin(), clean.end()) < 1.e-10f);
        }

        beginTest ("Peak, RMS and energy measure the same two bins with distinct bandwidth scaling");
        {
            VisualiserFilterBank bank;
            std::array<float, n / 2 + 1> bins {};
            bins[81] = 0.25f;
            bins[90] = 1.f;
            std::array<float, 64> levels;
            const auto bandPower = [&] (BandMeasure measure)
            {
                bank.prepare (48000, 24000, VisualiserScale::linear, 64, measure);
                bank.project (bins, levels);
                return levels[2];
            };
            expectEquals (bandPower (BandMeasure::peak), 1.f);
            expectWithinAbsoluteError (bandPower (BandMeasure::rms), 1.25f / 32.f, 1.e-6f);
            expectWithinAbsoluteError (bandPower (BandMeasure::energy), 1.25f * (n - 1) / (1.5f * n), 1.e-6f);
        }

        beginTest ("Narrow Mel filters resolve broadband power without empty stripes");
        for (const auto rate : { 48000, 192000, 384000 })
        {
            std::array<float, n / 2 + 1> bins {};
            std::fill_n (bins.begin(), 2000 * n / rate + 1, 1.f);
            VisualiserFilterBank bank;
            std::array<float, Snapshot::curveBands> levels;
            bank.prepare (rate, 2000, VisualiserScale::mel, Snapshot::curveBands);
            bank.project (bins, levels);
            const auto holes = std::ranges::count_if (levels, [] (float v) { return v <= 0.0f; });
            expectEquals (static_cast<int> (holes), 0, "Unmeasured bands at " + juce::String (rate));
            float sum = 0;
            for (const auto power : levels) sum += power;
            const auto expected = static_cast<float> (2000.0 * n / rate / 1.5);
            expectWithinAbsoluteError (sum, expected, expected * 0.02f);
            bank.prepare (rate, 2000, VisualiserScale::mel, Snapshot::curveBands, BandMeasure::rms);
            bank.project (bins, levels);
            expect (std::ranges::all_of (levels, [] (float v) { return std::abs (v - 1.f) < 1.e-5f; }));
        }

        beginTest ("Interpolated bins respect the selected frequency limits");
        {
            std::array<float, n / 2 + 1> bins {};
            bins[0] = 1.0f;
            bins[43] = 1.0f; // 2015.625 Hz at 192 kHz.
            std::array<float, 1024> display;
            VisualiserFilterBank bank;
            bank.prepare (192000, 2000, VisualiserScale::logarithmic, 1024);
            bank.project (bins, display);
            expectEquals (display.front(), 0.0f);
            expectEquals (display.back(), 0.0f);
        }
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

        beginTest ("Mel centres align with the axis and weak broadband power survives history quantisation");
        {
            constexpr double rate = 48000, maximum = 20000;
            const VisualiserBandAxis axis { VisualiserScale::mel, 32 };
            for (int b : { 0, 31 })
            {
                const auto expected = 700.0 * (std::pow (1.0 + maximum / 700, (b + 1) / 33.0) - 1);
                expectWithinAbsoluteError (visualiserFrequency (axis.centre (b), maximum, axis.scale), expected, 1.e-8);
            }
            AudioVisualiser source;
            source.prepare (rate, juce::AudioChannelSet::stereo());
            source.setActive (true);
            VisualiserFilterBank bank;
            bank.prepare (rate, maximum, VisualiserScale::mel, 256);
            for (float binDb : { -119.9f, -125.f, -161.f })
            {
                source.reset();
                juce::AudioBuffer<float> pcm (2, n);
                pcm.clear();
                // An impulse at the Hann maximum produces the same magnitude in each interior bin.
                const auto impulse = std::pow (10.f, binDb / 20) * (n - 1) / 4.f;
                for (int ch = 0; ch < 2; ++ch) pcm.setSample (ch, n / 2, impulse);
                source.push (pcm, 0, n, source.beginBlock());
                const auto frame = waitFor (source, n / rate);
                expect (! frame.history.empty());
                if (frame.history.empty()) continue;
                std::array<float, 256> live {}, replay {};
                bank.project (frame.spectrumPower, live);
                bank.project (frame.history.back(), replay);
                const auto liveDb = 10 * std::log10 (live[254]);
                if (binDb > -160.f)
                {
                    expect (liveDb > -120 && replay[254] > 0);
                    expectWithinAbsoluteError (10.f * std::log10 (replay[254]), liveDb, 0.316f);
                }
                else expect (juce::exactlyEqual (replay[254], 0.f) && liveDb < -120);
            }
        }

        beginTest ("FIFO gaps restart contiguous FFT samples while retaining measured history and peaks");
        {
            constexpr double rate = 48000;
            AudioVisualiser source;
            source.prepare (rate, juce::AudioChannelSet::stereo());
            source.setActive (true);
            const auto peakToken = source.addPeakHold (VisualiserScale::mel, 20000, 32);
            const auto otherPeak = source.addPeakHold (VisualiserScale::linear, 16000, 64);
            (void) source.capture();
            juce::AudioBuffer<float> pcm (2, n * 6);
            pcm.clear();
            for (int i = 0; i < n; ++i)
                for (int ch = 0; ch < 2; ++ch)
                {
                    pcm.setSample (ch, i, static_cast<float> (0.5 * std::sin (juce::MathConstants<double>::twoPi * 10125 * i / rate)));
                    pcm.setSample (ch, 2 * n + i, static_cast<float> (0.5 * std::sin (juce::MathConstants<double>::twoPi * 10500 * i / rate)));
                }
            source.push (pcm, 0, pcm.getNumSamples(), source.beginBlock());
            const auto frame = waitFor (source, (n + 12 * 1600) / rate);
            expect (frame.history.size() >= 13);
            VisualiserFilterBank bank;
            bank.prepare (rate, 20000, VisualiserScale::mel, 32);
            std::array<float, 32> expected {}, projected {};
            for (const auto& row : frame.history)
            {
                bank.project (row, projected);
                for (size_t b = 0; b < expected.size(); ++b) expected[b] = std::max (projected[b], expected[b]);
            }
            const size_t b = static_cast<size_t> (std::max_element (expected.begin(), expected.end()) - expected.begin());
            expect (expected[b] > 0.05f && juce::exactlyEqual (frame.spectrumPower[864], 0.f));
            expectWithinAbsoluteError (10.f * std::log10 (peakBands (frame, peakToken)[b] / expected[b]), 0.f, 0.316f);

            // An oversized callback fills the bounded FIFO before the worker can finish its FFTs.
            juce::AudioBuffer<float> flood (2, n * 256);
            for (int ch = 0; ch < 2; ++ch) std::fill_n (flood.getWritePointer (ch), flood.getNumSamples(), 0.25f);
            source.push (flood, 0, flood.getNumSamples(), source.beginBlock());
            auto prev = source.snapshot().rawEndSeconds;
            for (int attempt = 0; attempt < 100; ++attempt)
            {
                juce::Thread::sleep (10);
                const auto end = source.snapshot().rawEndSeconds;
                if (juce::exactlyEqual (end, prev)) break;
                prev = end;
            }
            pcm.clear();
            source.push (pcm, 0, 64, source.beginBlock());
            auto after = source.snapshot();
            for (int attempt = 0; after.droppedFrames == 0 && attempt < 200; ++attempt)
            {
                juce::Thread::sleep (2);
                after = source.snapshot();
            }
            expect (after.droppedFrames > 0 && after.raw.size() == 64 && ! after.history.empty());
            if (! after.history.empty() && ! frame.history.empty())
            {
                expectEquals (after.history.front().seconds, frame.history.front().seconds);
                expect (after.history.front().spectrum == frame.history.front().spectrum);
            }
            expect (peakBands (after, peakToken)[b] >= peakBands (frame, peakToken)[b]);
            expect (juce::exactlyEqual (after.correlation, 0.f) && juce::exactlyEqual (*std::max_element (after.spectrumPower.begin(), after.spectrumPower.end()), 0.f));
            expect (std::all_of (after.raw.begin(), after.raw.end(), [] (const auto& x) { return juce::exactlyEqual (x[0], 0.f) && juce::exactlyEqual (x[1], 0.f); }));
            (void) source.capture();
            (void) source.clearPeakHold (peakToken);
            (void) source.clearPeakHold (otherPeak);
            after = source.snapshot();
            expect (juce::exactlyEqual (*std::max_element (peakBands (after, peakToken).begin(), peakBands (after, peakToken).end()), 0.f));
            expect (juce::exactlyEqual (*std::max_element (peakBands (after, otherPeak).begin(), peakBands (after, otherPeak).end()), 0.f));
        }

        beginTest ("Waveform limits round-trip at the quietest automatic scales");
        for (int exponent = -6; exponent <= 4; ++exponent)
        {
            const auto limit = std::exp2 (static_cast<float> (exponent));
            expectEquals (visualiserAmplitudeLabel (limit).substring (1).getFloatValue(), limit);
        }

        beginTest ("Stored plot settings survive reload and invalid fields retain their defaults");
        {
            VisualiserOptions options;
            options.palettes[2] = SignalPalette::violet;
            options.waveform = WaveformMode::scope;
            options.amplitude = 0.25f;
            options.peakHold = options.overlay = true;
            options.spectrumFrequency.scale = VisualiserScale::mel;
            auto tree = storeVisualiserPreferences (options);
            auto xml = tree.createXml();
            expect (xml != nullptr);
            if (xml) expect (readVisualiserPreferences (juce::ValueTree::fromXml (*xml)) == options);
            tree.setProperty ("peakHold", "2", nullptr);
            tree.setProperty ("overlay", "-1", nullptr);
            options.peakHold = options.overlay = false;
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
                    const float value = juce::exactlyEqual (polarity, 0.f) ? 0 : static_cast<float> (0.5 * std::sin (
                        juce::MathConstants<double>::twoPi * 1000 * i / rate));
                    input.setSample (pair.left, i + 16, value);
                    input.setSample (pair.right, i + 16, value * polarity);
                }
                analyser.push (input, 16, n, analyser.beginBlock());
                const auto s = waitFor (analyser, n / rate);
                expect (s.channelLabels.size() == layout.size() && s.pair == pair && s.history.size() == 1);
                if (s.history.empty()) continue;
                expectWithinAbsoluteError (s.correlation, polarity, 0.001f);
                expectWithinAbsoluteError (s.spectrumPower[100], juce::exactlyEqual (polarity, 0.f) ? 0.0f : 0.25f, 0.001f);
                if (! juce::exactlyEqual (polarity, 0.f))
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
                else expect (*std::max_element (s.history.back().spectrum->begin(), s.history.back().spectrum->end()) == 0);
            }
            const auto old = analyser.beginBlock();
            analyser.prepare (48000, juce::AudioChannelSet::mono());
            juce::AudioBuffer<float> stale (layout.size(), n);
            stale.clear();
            analyser.push (stale, 0, n, old);
            auto s = analyser.snapshot();
            expect (juce::exactlyEqual (s.sampleRate, 48000.0) && s.history.empty() && s.pair == pair && ! s.inputAvailable);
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
            for (const auto& xy : frame.raw)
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

        beginTest ("Each waveform envelope interval contains precisely the samples contributing its extrema");
        {
            constexpr double rate = 44117;
            constexpr int total = n + 8824;
            AudioVisualiser source;
            source.prepare (rate, juce::AudioChannelSet::stereo());
            source.setActive (true);
            juce::AudioBuffer<float> pcm (2, total);
            for (int j = 0; j < total; ++j)
            {
                pcm.setSample (0, j, static_cast<float> (j) / total);
                pcm.setSample (1, j, -static_cast<float> (j) / total);
            }
            source.push (pcm, 0, total, source.beginBlock());
            const auto frame = waitFor (source, (n + std::round (6 * rate / 30)) / rate);
            expectEquals (static_cast<int> (frame.history.size()), 7);
            int first = 0;
            for (const auto& row : frame.history)
            {
                const int end = juce::roundToInt (row.seconds * rate);
                expectEquals (static_cast<int> (row.sampleCount), end - first);
                expectEquals (row.minimum[0], pcm.getSample (0, first));
                expectEquals (row.maximum[0], pcm.getSample (0, end - 1));
                expectEquals (row.minimum[1], pcm.getSample (1, end - 1));
                expectEquals (row.maximum[1], pcm.getSample (1, first));
                for (int channel : { 0, 1 })
                    expectWithinAbsoluteError (row.rms[static_cast<size_t> (channel)], pcm.getRMSLevel (channel, first, end - first), 1.e-6f);
                first = end;
            }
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
        if (! s.trail.empty())
        {
            expectEquals (s.trail.front().position, static_cast<uint64_t> (frames - Snapshot::trailCapacity));
            expectEquals (s.trail.back().position, static_cast<uint64_t> (frames - 1));
        }
    }
};
static AudioVisualiserTests audioVisualiserTests;

class VisualiserPeakGeometryTests final : public juce::UnitTest
{
public:
    VisualiserPeakGeometryTests() : UnitTest ("Visualiser peak geometry", "audio") {}
    void runTest() override
    {
        beginTest ("Schroeder-phase PCM bounds the expanded peak stroke at maximum focused size");
        constexpr double rate = 48000, maximumHz = 20000;
        constexpr int tones = 128, bands = 256;
        AudioVisualiser analyser;
        analyser.prepare (rate, juce::AudioChannelSet::stereo());
        analyser.setActive (true);
        const auto peakToken = analyser.addPeakHold (VisualiserScale::linear, maximumHz, bands);
        juce::AudioBuffer<float> pcm (2, n);
        pcm.clear();
        for (int j = 0; j < tones; ++j)
        {
            const auto bin = std::round ((2 * j + 0.5) * maximumHz * n / (bands * rate));
            const auto phase = juce::MathConstants<double>::pi * j * (j - 1) / tones;
            for (int i = 0; i < n; ++i)
                pcm.addSample (0, i, static_cast<float> (std::cos (juce::MathConstants<double>::twoPi * bin * i / n + phase) / 19.0));
        }
        pcm.copyFrom (1, 0, pcm, 0, 0, n);
        const float amplitude = pcm.getMagnitude (0, 0, n);
        expect (amplitude > 0.9f && amplitude < 1.0f);
        analyser.push (pcm, 0, n, analyser.beginBlock());
        const auto frame = waitFor (analyser, n / rate);
        expectEquals (static_cast<int> (frame.history.size()), 1);
        const VisualiserBandAxis axis { VisualiserScale::linear, bands };
        for (const float height : { 48.f, 2500.f, 8192.f })
        {
            juce::Path curve;
            for (int i = 0; i < bands; ++i)
            {
                const auto power = peakBands (frame, peakToken)[static_cast<size_t> (i)];
                const float db = juce::Decibels::gainToDecibels (std::sqrt (power), -120.f);
                const float y = height * std::clamp (-db / 120.f, 0.f, 1.f);
                const float x = (height == 48.f ? 1024.f : 8192.f) * static_cast<float> (axis.centre (i));
                if (i == 0) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
            }
            const auto outline = VisualiserPeakStroke::create (curve, 1.f);
            if (height == 48.f)
            {
                const float originalPattern[] { 3, 3 };
                juce::Path original;
                juce::PathStrokeType (1.f).createDashedStroke (original, curve, originalPattern, 2);
                expect (outline == original, "The ordinary 3-point pattern should remain identical");
            }
            else
            {
                const auto length = curve.getLength();
                expect (length > height * 190, "The real spectrum must exercise long alternating peaks");
                int contours = 0, words = 0;
                constexpr std::array wordsPerElement { 3, 3, 5, 7, 1 }; // Command marker plus coordinate pairs.
                juce::Path::Iterator commands (outline);
                while (commands.next())
                {
                    if (commands.elementType == juce::Path::Iterator::startNewSubPath) ++contours;
                    words += wordsPerElement[static_cast<size_t> (commands.elementType)];
                }
                expect (contours > 0 && contours <= VisualiserPeakStroke::maximumDashes);
                expect (static_cast<size_t> (words) * sizeof (float) < 192 * 1024);
                logMessage ("Height " + juce::String (height, 0) + " pt, span " + juce::String (length, 1)
                    + " pt, " + juce::String (contours) + " drawn dashes, "
                    + juce::String (words * static_cast<int> (sizeof (float))) + " outline bytes");
            }
        }
    }
};
static VisualiserPeakGeometryTests visualiserPeakGeometryTests;
}
