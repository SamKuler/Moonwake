#include "SpatialHeadphones.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Spatial
{
Position relativeToListener (Position p, float yaw, float pitch, float roll) noexcept
{
    p.azimuth = std::remainder (p.azimuth - yaw, 360.0f);
    if (juce::exactlyEqual (pitch, 0.0f) && juce::exactlyEqual (roll, 0.0f)) return p;

    // Undo pitch about the listener's local right axis after undoing yaw.
    const auto v = toCartesian (p);
    const auto angle = juce::degreesToRadians (pitch);
    const auto c = std::cos (angle), s = std::sin (angle);
    const auto up = c * v.y + s * v.z;
    const auto tilt = juce::degreesToRadians (roll);
    const auto cr = std::cos (tilt), sr = std::sin (tilt);
    auto relative = fromCartesian ({ cr * v.x - sr * up, sr * v.x + cr * up, c * v.z - s * v.y });
    relative.distance = p.distance;
    return relative;
}

void Headphones::prepare (double sampleRate, int maxVoices)
{
    ears.prepare (sampleRate, static_cast<size_t> (maxVoices));
    juce::Reverb::Parameters parameters;
    parameters.roomSize = 0.42f;
    parameters.damping = 0.65f;
    parameters.dryLevel = 0.0f;
    reflections.setParameters (parameters);
    reflections.setSampleRate (sampleRate);
    room.reset (sampleRate, 0.005);
    reset();
}

void Headphones::reset() noexcept
{
    ears.reset();
    reflections.reset();
    initial = true;
}

void Headphones::render (std::span<const Voice> voices, int count, const Parameters& settings,
                         float* left, float* right, float roll) noexcept
{
    // Keep the mix separate from the input planes until both ears have consumed every slot.
    float a[Binaural::blockSize] {}, b[Binaural::blockSize] {};
    for (size_t i = 0; i < voices.size(); ++i)
    {
        const auto& voice = voices[i];
        if (voice.lfe) continue;
        // The per-voice filter crossfade smooths source motion and listener motion together.
        const auto p = voice.samples == nullptr ? Position {}
            : relativeToListener ({ voice.azimuth, voice.elevation }, settings.yaw, settings.pitch, roll);
        ears.render (static_cast<int> (i), voice.samples, count, p.azimuth, p.elevation, a, b);
    }

    if (initial)
    {
        room.setCurrentAndTargetValue (settings.room);
        initial = false;
    }
    room.setTargetValue (settings.room);
    if (room.isSmoothing() || room.getCurrentValue() > 0)
    {
        float wetL[Binaural::blockSize], wetR[Binaural::blockSize];
        std::copy_n (a, count, wetL);
        std::copy_n (b, count, wetR);
        reflections.processStereo (wetL, wetR, count);
        for (int i = 0; i < count; ++i)
        {
            const auto amount = room.getNextValue() / std::numbers::sqrt2_v<float>;
            a[i] += amount * wetL[i];
            b[i] += amount * wetR[i];
        }
        if (room.getCurrentValue() <= 0) reflections.reset();
    }

    // Match the stereo LFE fold and keep it out of both HRTF and room processing.
    using Ops = juce::FloatVectorOperations;
    for (const auto& voice : voices)
        if (voice.lfe && voice.samples != nullptr)
        {
            Ops::addWithMultiply (a, voice.samples, 0.5f, count);
            Ops::addWithMultiply (b, voice.samples, 0.5f, count);
        }

    // Fixed 6 dB near-ear headroom preserves relative programme levels as slots go quiet.
    Ops::copyWithMultiply (left, a, 0.5f, count);
    Ops::copyWithMultiply (right, b, 0.5f, count);
}
}
