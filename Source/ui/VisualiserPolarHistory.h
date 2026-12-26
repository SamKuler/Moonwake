#pragma once

#include "app/VisualiserOptions.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

// Per-display history, updated on the message thread with a monotonic clock.
class VisualiserPolarHistory
{
public:
    static constexpr int bands = 129;
    static constexpr double levelReleaseDbPerSecond = 24.0;
    using Levels = std::array<float, bands>;
    struct Point { float side, mid, radius, angle; };
    struct TracePoint { float side, mid, intensity; };

    static Point project (float left, float right)
    {
        const auto mid = (left + right) * 0.5f, side = (right - left) * 0.5f;
        // Preserve both half-cycles for M/S. Polar angles share the upper half-plane.
        const auto angle = mid < 0 ? std::atan2 (-side, -mid) : std::atan2 (side, mid);
        return { side, mid, std::hypot (mid, side), angle };
    }

    void reset()
    {
        trace.clear();
        current.fill (0);
        previous.fill (0);
        lastSample.reset();
        skipBacklog = false;
        ++generation;
    }

    void resume (double now)
    {
        lastUpdate = now;
        skipBacklog = true;
    }

    void update (const AudioVisualiserSnapshot& frame, double now) { update (frame, frame.raw, now); }

    void update (const AudioVisualiserSnapshot& frame,
                 std::span<const AudioVisualiserSnapshot::StereoSample> rawSamples, double now,
                 PolarDetection detection = PolarDetection::peak, int persistenceMs = 450)
    {
        const auto newHalfLife = persistenceMs * 0.001;
        if (! lastSample || epoch != frame.epoch || dropped != frame.droppedFrames
            || ! juce::exactlyEqual (rate, frame.sampleRate) || detector != detection)
        {
            reset();
            epoch = frame.epoch;
            dropped = frame.droppedFrames;
            rate = frame.sampleRate;
            lastUpdate = now;
            detector = detection;
            if (detector == PolarDetection::envelope && rate > 0)
            {
                envelopeHop = std::max (1, juce::roundToInt (rate * 0.001));
                envelope.prepare ({ rate / envelopeHop, 1, bands });
                envelope.setAttackTime (10.f);
                envelope.setReleaseTime (150.f);
            }
        }
        const auto elapsed = std::max (0.0, now - lastUpdate);
        lastUpdate = now;
        const auto sampleDecay = static_cast<float> (std::exp2 (-elapsed / newHalfLife));
        const auto levelDecay = release (elapsed);
        const bool retime = ! juce::exactlyEqual (halfLife, newHalfLife);
        auto next = trace.begin();
        for (auto point : trace)
        {
            if (retime) point.intensity = std::pow (point.intensity, static_cast<float> (halfLife / newHalfLife));
            point.intensity *= sampleDecay;
            if (point.intensity >= 1.f / 255.f) *next++ = point;
        }
        trace.erase (next, trace.end());
        halfLife = newHalfLife;
        for (auto& value : current) value *= levelDecay;
        for (auto& value : previous) value *= levelDecay;
        ++generation;
        if (rawSamples.empty() || rate <= 0) return;

        const auto end = static_cast<int64_t> (std::llround (frame.rawEndSeconds * rate));
        const auto beginning = end - static_cast<int64_t> (rawSamples.size()) + 1;
        const auto interval = static_cast<int64_t> (std::ceil (rate / AudioVisualiserSnapshot::framesPerSecond));
        auto first = std::max (beginning, lastSample ? *lastSample + 1 : beginning);
        if (skipBacklog)
        {
            first = std::max (first, end - interval + 1);
            skipBacklog = false;
        }
        if (first > end) return;

        // The fill follows the released contour before the most recent display interval.
        previous = current;
        const auto hop = detector == PolarDetection::envelope ? envelopeHop : interval;
        for (auto start = first; start <= end;)
        {
            const auto stop = std::min (end + 1, start + hop);
            const auto age = static_cast<double> (end + 1 - stop) / rate;
            std::array<double, bands> sumSquares {};
            std::array<int, bands> hits {};
            Levels maxima {};
            for (auto sample = start; sample < stop; ++sample)
            {
                const auto& raw = rawSamples[static_cast<size_t> (sample - beginning)];
                const auto point = project (raw[0], raw[1]);
                if (juce::exactlyEqual (point.radius, 0.f)) continue;
                const double seconds = static_cast<double> (end - sample) / rate;
                const auto scale = std::max (1.f, point.radius);
                trace.push_back ({ point.side / scale, point.mid / scale, static_cast<float> (std::exp2 (-seconds / halfLife)) });
                const auto index = (point.angle / juce::MathConstants<float>::pi + 0.5f) * (bands - 1);
                const auto band = static_cast<size_t> (std::lround (index));
                if (detector == PolarDetection::peak)
                    record (band, point.radius * release (seconds), end - sample >= interval);
                else if (detector == PolarDetection::rms)
                {
                    sumSquares[band] += static_cast<double> (point.radius) * point.radius;
                    ++hits[band];
                }
                else maxima[band] = std::max (maxima[band], point.radius);
            }
            if (detector != PolarDetection::peak)
            {
                const auto gain = release (age);
                for (size_t b = 0; b < bands; ++b)
                {
                    const auto value = detector == PolarDetection::envelope
                        ? envelope.processSample (static_cast<int> (b), maxima[b])
                        : hits[b] > 0 ? static_cast<float> (std::sqrt (sumSquares[b] / hits[b])) : 0.f;
                    record (b, value * gain, end + 1 - stop >= interval);
                }
            }
            start = stop;
        }
        lastSample = end;
    }

    std::span<const TracePoint> sampleTrace() const { return trace; }
    const Levels& levels() const { return current; }
    const Levels& previousLevels() const { return previous; }
    uint64_t revision() const { return generation; }

private:
    static float release (double seconds)
    {
        return static_cast<float> (std::pow (10.0, -levelReleaseDbPerSecond * seconds / 20.0));
    }

    void record (size_t band, float value, bool historical)
    {
        current[band] = std::max (current[band], value);
        if (historical) previous[band] = std::max (previous[band], value);
    }

    std::vector<TracePoint> trace;
    Levels current {}, previous {};
    PolarDetection detector = PolarDetection::peak;
    juce::dsp::BallisticsFilter<float> envelope;
    int envelopeHop = 1;
    std::optional<int64_t> lastSample;
    double lastUpdate = 0, rate = 0, halfLife = 0.45;
    uint64_t epoch = 0, dropped = 0, generation = 0;
    bool skipBacklog = false;
};
