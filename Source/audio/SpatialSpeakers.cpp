#include "SpatialSpeakers.h"
#include "SpatialHeadphones.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace Spatial
{
namespace
{
// Increasing bearings within each ring keep the VBAP neighbours in order.
using C = juce::AudioChannelSet;
struct Direction { C::ChannelType type; Position position; };
constexpr Direction directions[] {
    { C::leftSurroundRear, { -135, 0 } },
    { C::leftSurround, { -110, 0 } },
    { C::leftSurroundSide, { -90, 0 } },
    { C::wideLeft, { -60, 0 } },
    { C::left, { -30, 0 } },
    { C::centre, { 0, 0 } },
    { C::right, { 30, 0 } },
    { C::wideRight, { 60, 0 } },
    { C::rightSurroundSide, { 90, 0 } },
    { C::rightSurround, { 110, 0 } },
    { C::rightSurroundRear, { 135, 0 } },
    { C::centreSurround, { 180, 0 } },
    { C::topRearLeft, { -135, 45 } },
    { C::topSideLeft, { -90, 45 } },
    { C::topFrontLeft, { -45, 45 } },
    { C::topFrontRight, { 45, 45 } },
    { C::topSideRight, { 90, 45 } },
    { C::topRearRight, { 135, 45 } }
};

float inverseLength (const auto& gains) noexcept
{
    return 1.0f / std::sqrt (std::inner_product (gains.begin(), gains.end(), gains.begin(), 0.0f));
}

void normalise (auto& gains) noexcept
{
    const auto scale = inverseLength (gains);
    for (auto& gain : gains)
        gain *= scale;
}
}

Position speakerPosition (C::ChannelType type) noexcept
{
    for (const auto& speaker : directions)
        if (speaker.type == type) return speaker.position;
    return { 0, 0, 0 };
}

FieldSource fieldSource (const Settings& settings, OutputLayout layout, int slot, Position nominal, bool before, double seconds) noexcept
{
    int feed = slot;
    if (before)
    {
        const auto& entry = settings.map (layout, true).slots[static_cast<size_t> (slot)];
        feed = entry.input (slot);
        if (layout == OutputLayout::stereo) nominal.azimuth = slot == 0 ? -settings.speakerAngle : settings.speakerAngle;
        nominal = entry.position (nominal);
    }
    if (feed >= 0)
        nominal = settings.field (layout).resolve (static_cast<size_t> (feed), nominal, seconds);
    return { feed, nominal };
}

Trajectory MotionTarget::read (const Settings& settings) const
{
    if (channel < 0) return settings;
    if (const auto* track = settings.field (layout).find (static_cast<size_t> (channel))) return *track;

    const auto channels = toAudioChannelSet (layout);
    Trajectory result;
    result.centre = speakerPosition (channels.getTypeOfChannel (channel));
    if (before)
        for (int slot = 0; slot < channels.size(); ++slot)
        {
            const auto voice = fieldSource (settings, layout, slot, speakerPosition (channels.getTypeOfChannel (slot)), true, 0);
            if (voice.feed != channel) continue;
            result.centre = voice.position;
            break;
        }
    return result;
}

void Speakers::prepare (const juce::AudioChannelSet& layout)
{
    channels = static_cast<size_t> (layout.size());
    bed = heights = {};
    drivers = {};
    edits = {};
    for (const auto& [type, position] : directions)
    {
        if (const int i = layout.getChannelIndexForType (type); i >= 0)
        {
            auto& ring = position.elevation > 0 ? heights : bed;
            const auto azimuth = position.azimuth;
            const auto index = static_cast<size_t> (i);
            ring.speakers[ring.size++] = { index, azimuth };
            drivers[index].nominal = position;
        }
    }
    bed.preparePole (bed.frontOnly());
    heights.preparePole (true);
    updateDirections();
    reset();
}

void Speakers::setPositions (const SpeakerMap& map) noexcept
{
    if (edits == map) return;
    edits = map;
    updateDirections();
}

void Speakers::updateDirections() noexcept
{
    custom = false;
    for (size_t ch = 0; ch < channels; ++ch)
    {
        auto& driver = drivers[ch];
        if (driver.nominal.distance <= 0) continue;
        auto p = edits.slots[ch].position (driver.nominal);
        if (p.azimuth <= -180.0f) p.azimuth += 360.0f;
        custom |= p != driver.nominal;
        driver.axis = toCartesian (p);
        // The default front pair is at x = +/-0.5. Blend reflections through
        // the centre plane as a speaker crosses it or approaches a pole.
        driver.roomMix = std::clamp (0.5f + driver.axis.x, 0.0f, 1.0f);
    }
}

void Speakers::Ring::preparePole (bool uniform) noexcept
{
    // Mean value coordinates of the listener. On irregular surround rings
    // equal speaker amplitudes would pull vertical images towards the front.
    float total = 0.0f;
    for (size_t i = 0; i < size; ++i)
    {
        auto& a = speakers[i];
        auto& b = speakers[(i + 1) % size];
        const auto gap = b.azimuth - a.azimuth + (i + 1 == size ? 360.0f : 0.0f);
        const auto weight = uniform ? 1.0f : std::tan (juce::degreesToRadians (gap * 0.5f));
        a.weight += weight;
        b.weight += weight;
        total += 2.0f * weight;
    }
    for (size_t i = 0; i < size; ++i)
        speakers[i].weight /= total;
}

void Speakers::reset() noexcept
{
    voices = {};
}

// Two-dimensional VBAP. Keep the resultant vector at unit length until the
// vertical component has been shared between the two speaker rings.
Speakers::Ring::Pair Speakers::Ring::pair (float azimuth) const noexcept
{
    size_t i = 0;
    if (frontOnly())
    {
        // Fold rear directions onto the front arc for stereo and LCR.
        const auto folded = std::min (std::abs (azimuth), 180.0f - std::abs (azimuth));
        azimuth = std::copysign (std::min (folded, speakers[size - 1].azimuth), azimuth);
        i = 1;
    }
    while (i < size && speakers[i].azimuth < azimuth)
        ++i;
    const auto left = speakers[i == 0 ? size - 1 : i - 1];
    const auto right = speakers[i == size ? 0 : i];
    const auto fromLeft = azimuth - left.azimuth + (i == 0 ? 360.0f : 0.0f);
    const auto toRight = right.azimuth - azimuth + (i == size ? 360.0f : 0.0f);
    const auto scale = 1.0f / std::sin (juce::degreesToRadians (fromLeft + toRight));
    return { left.output, right.output, std::sin (juce::degreesToRadians (toRight)) * scale,
                                        std::sin (juce::degreesToRadians (fromLeft)) * scale };
}

void Speakers::Ring::distribute (Gains& gains, float amplitude) const noexcept
{
    for (size_t i = 0; i < size; ++i)
        gains[speakers[i].output] += amplitude * speakers[i].weight;
}

Speakers::Gains Speakers::distanceGains (Cartesian source) const noexcept
{
    // Inverse-square chord distance on the unit sphere works for arbitrary
    // directions, including coplanar arrays and speakers below the listener.
    Gains gains {}, hits {};
    bool direct = false;
    for (size_t ch = 0; ch < channels; ++ch)
    {
        const auto& driver = drivers[ch];
        if (driver.nominal.distance <= 0) continue;
        const auto x = source.x - driver.axis.x;
        const auto y = source.y - driver.axis.y;
        const auto z = source.z - driver.axis.z;
        const auto squared = x * x + y * y + z * z;
        // Share an exact hit across coincident speakers, allowing for
        // round-off at +/-180 degrees and the poles.
        if (squared < 1.0e-16f)
        {
            hits[ch] = 1.0f;
            direct = true;
        }
        else
            gains[ch] = 1.0f / squared;
    }
    if (direct) gains = hits;
    normalise (gains);
    return gains;
}

Speakers::Gains Speakers::gainsFor (float azimuth, float elevation) const noexcept
{
    if (custom) return distanceGains (toCartesian ({ azimuth, elevation }));

    Gains gains {};
    if (bed.size == 1)
    {
        gains[bed.speakers[0].output] = 1.0f;
        return gains;
    }

    const auto angle = juce::degreesToRadians (elevation);
    const auto up = std::sin (angle);
    auto horizontal = std::max (0.0f, std::cos (angle));
    if (up <= 0.0f || heights.size == 0)
    {
        // Image a missing vertical pole across the ear-level speakers.
        bed.distribute (gains, std::abs (up));
    }
    else if (heights.size == 2)
    {
        // At 45 degrees the top sides can reproduce equal amounts of lateral
        // and vertical displacement. The bed carries all front/back displacement.
        const auto bearing = juce::degreesToRadians (azimuth);
        const auto x = horizontal * std::sin (bearing);
        const auto front = horizontal * std::cos (bearing);
        const auto lateral = std::clamp (x, -up, up);
        gains[heights.speakers[0].output] = (up - lateral) / std::numbers::sqrt2_v<float>;
        gains[heights.speakers[1].output] = (up + lateral) / std::numbers::sqrt2_v<float>;
        horizontal = std::hypot (x - lateral, front);
        azimuth = juce::radiansToDegrees (std::atan2 (x - lateral, front));
    }
    else
    {
        // Each height vector contributes 1/sqrt(2) along both axes. Above
        // the ring, a symmetric mix adds height with zero horizontal component.
        const auto p = heights.pair (azimuth);
        const auto span = std::min (horizontal, up / (p.a + p.b));
        gains[p.left] = std::numbers::sqrt2_v<float> * span * p.a;
        gains[p.right] = std::numbers::sqrt2_v<float> * span * p.b;
        heights.distribute (gains, std::numbers::sqrt2_v<float> * std::max (0.0f, up - span * (p.a + p.b)));
        horizontal -= span;
    }

    const auto p = bed.pair (azimuth);
    gains[p.left] += horizontal * p.a;
    gains[p.right] += horizontal * p.b;
    normalise (gains);
    return gains;
}

void Speakers::render (int voice, const float* mono, int count, float azimuth, float elevation,
                       float* const* outputs) noexcept
{
    auto& v = voices[static_cast<size_t> (voice)];
    const auto target = gainsFor (azimuth, elevation);
    if (! v.active)
    {
        v.current = v.target = target;
        v.active = true;
    }
    else if (target != v.target)
    {
        v.target = target;
        v.remaining = 128;
    }

    // Interpolate in gain space across callbacks. Re-normalising each sample
    // avoids a 3 dB dip when the two directions have no speakers in common.
    const auto ramp = std::min (v.remaining, count);
    if (ramp > 0)
    {
        Gains step {};
        for (size_t ch = 0; ch < channels; ++ch)
            step[ch] = (v.target[ch] - v.current[ch]) / static_cast<float> (v.remaining);
        for (int i = 0; i < ramp; ++i)
        {
            for (size_t ch = 0; ch < channels; ++ch)
                v.current[ch] += step[ch];
            const auto value = mono[i] * inverseLength (v.current);
            for (size_t ch = 0; ch < channels; ++ch)
                outputs[ch][i] += value * v.current[ch];
        }
        v.remaining -= ramp;
        if (v.remaining == 0)
            v.current = v.target;
    }

    if (count > ramp)
        for (size_t ch = 0; ch < channels; ++ch)
            if (v.current[ch] > 0.0f)
                juce::FloatVectorOperations::addWithMultiply (outputs[ch] + ramp, mono + ramp, v.current[ch], count - ramp);
}
}
