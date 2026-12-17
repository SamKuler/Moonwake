#include "SpatialBinaural.h"
#include "HrtfProfile.h"
#include <juce_dsp/juce_dsp.h>
#include <numeric>

#if JUCE_MAC || JUCE_IOS
 #include <Accelerate/Accelerate.h>
#endif

namespace Spatial
{
namespace
{
constexpr int nativeLength = HrtfProfile::length;
constexpr double nativeRate = HrtfProfile::rate;
using Ear = HrtfProfile::Ear;
using Measurement = Ear[2];
struct Ring { int offset, directions; };

#include "../../ThirdParty/mit-kemar/KemarDiffuse.inc"

using Neighbour = HrtfProfile::Neighbour;

std::array<Neighbour, 4> neighbours (float azimuth, float elevation) noexcept
{
    const auto angle = std::remainder (azimuth, 360.0f);
    std::array<Neighbour, 4> result;
    const auto sampleRing = [&] (int row, float weight, Neighbour* points)
    {
        const auto [offset, directions] = rings[row];
        const auto position = std::abs (angle) * static_cast<float> (directions) / 360.0f;
        const auto first = static_cast<int> (position);
        const auto fraction = position - static_cast<float> (first);
        for (int i = 0; i < 2; ++i)
        {
            // The 50-degree ring has 45 directions. Its rear interval crosses into the mirrored half.
            const auto index = (first + i) % directions;
            const auto mirrored = index > directions / 2;
            const auto& pair = measurements[offset + (mirrored ? directions - index : index)];
            points[i] = { pair, (angle < 0) != mirrored, weight * (i == 0 ? 1 - fraction : fraction) };
        }
    };

    if (elevation < -40)
    {
        // Below the measured range, converge to the symmetric front/back mean at the nadir.
        const auto weight = (elevation + 90) / 50;
        sampleRing (0, weight, result.data());
        result[2] = { measurements[0], 0, (1 - weight) * 0.5f };
        result[3] = { measurements[rings[0].directions / 2], 0, (1 - weight) * 0.5f };
    }
    else
    {
        const auto row = (elevation + 40) / 10;
        const auto lower = std::min (static_cast<int> (row), static_cast<int> (std::size (rings)) - 2);
        const auto fraction = row - static_cast<float> (lower);
        sampleRing (lower, 1 - fraction, result.data());
        sampleRing (lower + 1, fraction, result.data() + 2);
    }
    return result;
}

void convolve (const float* history, const std::vector<float>& reversed, float* out, int frames) noexcept
{
   #if JUCE_MAC || JUCE_IOS
    vDSP_conv (history, 1, reversed.data(), 1, out, 1, static_cast<vDSP_Length> (frames), reversed.size());
   #else
    juce::FloatVectorOperations::clear (out, frames);
    for (size_t tap = 0; tap < reversed.size(); ++tap)
        juce::FloatVectorOperations::addWithMultiply (out, history + tap, reversed[tap], frames);
   #endif
}
}

void Binaural::prepare (double sampleRate, size_t voiceCount)
{
    sourceStep = nativeRate / sampleRate;
    fadeFrames = juce::roundToInt (0.004 * sampleRate);
    const auto length = static_cast<size_t> (std::ceil (nativeLength / sourceStep));
    voices.resize (voiceCount);
    for (auto& voice : voices)
    {
        for (auto& ear : voice.current) ear.resize (length);
        for (auto& ear : voice.target) ear.resize (length);
        voice.history.resize (length - 1 + blockSize);
    }

    phases = HrtfKernel::create (nativeRate, sampleRate, 1.0 / 32768);
    reset();
}

HrtfKernel::Bank HrtfKernel::create (double inputRate, double outputRate, double gain)
{
    const auto cutoff = static_cast<float> (0.5 * std::min (inputRate, outputRate));
    const auto sinc = juce::dsp::FilterDesign<float>::designFIRLowpassWindowMethod (
        cutoff, inputRate * phaseCount, width * phaseCount, juce::dsp::WindowingFunction<float>::hann);
    Bank phases (phaseCount);
    for (size_t phase = 0; phase < phases.size(); ++phase)
    {
        auto& coefficients = phases[phase];
        for (size_t i = 0; i < width; ++i)
            coefficients[i] = sinc->getRawCoefficients()[(i + 1) * phaseCount - phase];

        // Preserve frequency-response gain when changing the number of impulse samples.
        const auto sum = std::accumulate (coefficients.begin(), coefficients.end(), 0.0);
        for (auto& c : coefficients) c *= static_cast<float> (gain * (inputRate / outputRate) / sum);
    }
    return phases;
}

void Binaural::reset() noexcept
{
    for (auto& voice : voices)
    {
        voice.remaining = voice.tailFrames = 0;
        std::fill (voice.history.begin(), voice.history.end(), 0.0f);
    }
}

void Binaural::interpolate (Filter& filter, float azimuth, float elevation, const HrtfProfile* profile) const noexcept
{
    constexpr int width = HrtfKernel::width, phaseCount = HrtfKernel::phaseCount;
    const auto points = profile ? profile->neighbours (azimuth, elevation) : neighbours (azimuth, elevation);
    for (size_t ear = 0; ear < 2; ++ear)
    {
        auto& taps = filter[ear];
        std::fill (taps.begin(), taps.end(), 0.0f);

        // Interpolate each ear's arrival separately. Mixing unaligned wavefronts causes comb filtering.
        float arrival = 0;
        for (auto point : points)
            arrival += point.weight * point.pair[ear ^ point.swap].arrival;

        for (auto point : points)
        {
            if (point.weight <= 0) continue;
            const auto& response = point.pair[ear ^ point.swap];
            constexpr auto padding = nativeLength + width / 2;
            float padded[padding * 2 + nativeLength] {};
            std::copy_n (response.samples, nativeLength, padded + padding);
            // The centre of phase zero lies at width / 2 - 1 in the interpolation window.
            auto position = padding - (width / 2 - 1) + static_cast<double> (response.arrival - arrival);
            auto* reversed = taps.data();
            for (auto n = taps.size(); n > 0; --n, position += sourceStep)
            {
                const auto index = static_cast<size_t> (position * phaseCount + 0.5);
                const auto* samples = padded + index / phaseCount;
                const auto* coefficients = phases[index % phaseCount].data();
               #if JUCE_MAC || JUCE_IOS
                float value;
                vDSP_dotpr (coefficients, 1, samples, 1, &value, width);
               #else
                const auto value = std::inner_product (coefficients, coefficients + width, samples, 0.0f);
               #endif
                reversed[n - 1] += point.weight * value;
            }
        }
    }
}

void Binaural::render (int voice, const float* mono, int count, float azimuth, float elevation,
                       float* left, float* right, const HrtfProfile* profile) noexcept
{
    auto& state = voices[static_cast<size_t> (voice)];
    // Unused object slots and quiet height channels need only drain their last impulse.
    const bool active = state.tailFrames > 0;
    const bool silent = mono == nullptr
        || std::all_of (mono, mono + count, [] (float x) { return juce::exactlyEqual (x, 0.0f); });
    if (silent && ! active) return;

    const auto tail = state.current.front().size() - 1;
    state.tailFrames = silent ? std::max (0, state.tailFrames - count) : static_cast<int> (tail);
    const bool moved = ! juce::exactlyEqual (azimuth, state.azimuth) || ! juce::exactlyEqual (elevation, state.elevation);
    const auto revision = profile ? profile->revision() : 0;
    if (! silent && (! active || (state.remaining == 0 && (moved || state.profile != revision))))
    {
        interpolate (active ? state.target : state.current, azimuth, elevation, profile);
        state.profile = revision;
        state.remaining = active ? fadeFrames : 0;
        state.azimuth = azimuth;
        state.elevation = elevation;
    }

    auto* history = state.history.data();
    if (silent)
        juce::FloatVectorOperations::clear (history + tail, count);
    else
        std::copy_n (mono, count, history + tail);
    for (size_t ear = 0; ear < 2; ++ear)
    {
        auto* output = ear == 0 ? left : right;
        float current[blockSize], target[blockSize];
        convolve (history, state.current[ear], current, count);
        if (state.remaining > 0)
        {
            convolve (history, state.target[ear], target, count);
            for (int i = 0; i < count; ++i)
            {
                const auto mix = 1 - static_cast<float> (std::max (0, state.remaining - i - 1)) / static_cast<float> (fadeFrames);
                output[i] += current[i] + mix * (target[i] - current[i]);
            }
        }
        else
            juce::FloatVectorOperations::add (output, current, count);
    }
    if (state.remaining > 0)
    {
        state.remaining = std::max (0, state.remaining - count);
        if (state.remaining == 0) state.current.swap (state.target);
    }
    std::memmove (history, history + count, tail * sizeof (float));
}
}
