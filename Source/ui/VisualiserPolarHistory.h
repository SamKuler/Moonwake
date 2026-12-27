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
    struct TracePoint
    {
        float side, mid, intensity, reference, polarFactor;
        bool clipped;

        std::array<float, 2> position (bool polar, bool automatic) const
        {
            const auto divisor = automatic ? reference : 1.f;
            const auto factor = polar ? polarFactor : 1.f;
            return { (side / divisor) * factor, (mid / divisor) * factor };
        }
    };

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
        referencePeak = 0;
        ++traceEpoch;
        window = {};
        outerContour = innerContour = {};
        referencePower = initialPower;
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
        if (! lastSample || epoch != frame.epoch || dropped != frame.droppedFrames
            || ! juce::exactlyEqual (rate, frame.sampleRate) || detector != detection)
        {
            reset();
            epoch = frame.epoch;
            dropped = frame.droppedFrames;
            rate = frame.sampleRate;
            peakRelease = rate > 0 ? std::exp (-1.0 / (peakReleaseSeconds * rate)) : 0;
            lastUpdate = now;
            detector = detection;
            if (detector == PolarDetection::envelope && rate > 0)
            {
                envelope.prepare ({ rate, 1, 2 });
                envelope.setAttackTime (10.f);
                envelope.setReleaseTime (150.f);
            }
        }
        const auto elapsed = std::max (0.0, now - lastUpdate);
        lastUpdate = now;
        fade (elapsed, persistenceMs * 0.001);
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
        if (lastSample && first != *lastSample + 1)
        {
            window = {};
            envelope.reset();
            referencePeak = 0;
            referencePower = initialPower;
        }

        // Integrate channels together before assigning a direction. Window boundaries
        // follow the audio stream even if the UI delivers several windows at once.
        const auto length = detector == PolarDetection::rms ? interval : std::max (1, juce::roundToInt (rate * 0.010));
        const auto weight = -std::expm1 (-static_cast<double> (length) / (referenceSeconds * rate));
        for (auto sample = first; sample <= end; ++sample)
        {
            const auto [left, right] = rawSamples[static_cast<size_t> (sample - beginning)];
            const auto age = static_cast<double> (end - sample) / rate;
            addSample (left, right, age);
            // A partial window can change direction when the other channel peaks.
            if (window.count == length)
            {
                window.record (outerContour, innerContour, detector, rate, age, referencePower, weight);
                window = {};
            }
        }
        lastSample = end;
    }

    std::span<const TracePoint> sampleTrace() const { return trace; }
    uint64_t sampleTraceEpoch() const { return traceEpoch; }
    const Levels& levels() const { return outerContour.linear; }
    const Levels& levels (PolarScale scale) const { return outerContour.radii (scale); }
    const Levels& fillLevels (PolarScale scale) const { return innerContour.radii (scale); }
    uint64_t revision() const { return generation; }

private:
    static constexpr double peakReleaseSeconds = 0.8;
    static constexpr double fillReleaseRatio = 2.0;
    static constexpr double outlineHalfLife = 12.0, fillHalfLife = 3.0;
    static constexpr double referenceSeconds = 0.72, initialPower = 1.e-6; // -60 dBFS

    static float release (double seconds)
    {
        return static_cast<float> (std::pow (10.0, -levelReleaseDbPerSecond * seconds / 20.0));
    }

    static float direction (const Point& point)
    {
        return (point.angle / juce::MathConstants<float>::pi + 0.5f) * (bands - 1);
    }

    struct Contour
    {
        Levels linear {}, activity {};

        void decay (double elapsed, double activityHalfLife, double releaseRatio)
        {
            const auto gain = release (elapsed * releaseRatio);
            const auto fade = static_cast<float> (std::exp2 (-elapsed / activityHalfLife));
            for (auto& value : linear) value *= gain;
            for (auto& value : activity) value *= fade;
        }

        const Levels& radii (PolarScale scale) const
        {
            return scale == PolarScale::linear ? linear : activity;
        }
    };

    struct Window
    {
        int count = 0;
        double cross = 0, squareLeft = 0, squareRight = 0;
        float peakLeft = 0, peakRight = 0;
        int peakSample = 0;

        void record (Contour& outline, Contour& fill, PolarDetection method, double sampleRate, double age,
                     double& sharedPower, double weight) const
        {
            const bool rms = method == PolarDetection::rms;
            const auto left = rms ? static_cast<float> (std::sqrt (squareLeft / count)) : peakLeft;
            const auto right = rms ? static_cast<float> (std::sqrt (squareRight / count)) : peakRight;
            const auto point = project (left, cross < 0 ? -right : right);
            // All angles share one power estimate. Advance it once per audio
            // window, including silence, independently of display refresh rate.
            const auto power = static_cast<double> (point.radius) * point.radius;
            if (juce::exactlyEqual (point.radius, 0.f))
            {
                sharedPower += weight * (initialPower - sharedPower);
                return;
            }
            sharedPower += weight * (power - sharedPower);
            const auto position = direction (point);
            const auto i = static_cast<size_t> (std::lround (position));
            const auto delay = rms ? 0.0 : (count - peakSample) / sampleRate;
            const auto peak = point.radius * release (age + delay);
            outline.linear[i] = std::max (outline.linear[i], peak);
            fill.linear[i] = std::max (fill.linear[i], point.radius * release ((age + delay) * fillReleaseRatio));
            if (i == 0 || i == bands - 1)
            {
                outline.linear[bands - 1 - i] = outline.linear[i];
                fill.linear[bands - 1 - i] = fill.linear[i];
            }

            // The steady radius changes by a factor of 10^0.1 per 20 dB.
            // A change in level also changes the contrast against recent audio.
            const auto steady = 0.9 * std::pow (point.radius / 0.08, 0.1);
            const auto contrast = std::pow (power / sharedPower, 0.225);
            const auto radius = static_cast<float> (std::min (1.0, steady * contrast));
            const auto outer = radius * static_cast<float> (std::exp2 (-age / outlineHalfLife));
            const auto inner = radius * static_cast<float> (std::exp2 (-age / fillHalfLife));

            // Interpolate neighbouring directions and wrap across the Anti axis.
            const auto first = static_cast<int> (position) - 1;
            for (int j = first; j < first + 4; ++j)
            {
                const auto offset = position - static_cast<float> (j);
                const auto gain = 0.5f + 0.5f * std::cos (offset * juce::MathConstants<float>::halfPi);
                const auto bin = static_cast<size_t> ((j + bands - 1) % (bands - 1));
                const auto spread = gain * std::sqrt (gain);
                outline.activity[bin] = std::max (outline.activity[bin], outer * spread);
                fill.activity[bin] = std::max (fill.activity[bin], inner * spread);
            }
            outline.activity.back() = outline.activity.front();
            fill.activity.back() = fill.activity.front();
        }
    };

    void addSample (float left, float right, double age)
    {
        // The same per-sample peak defines the M/S diamond and the polar radius.
        // Keep the reference at arrival so a later transient cannot move older dots.
        const auto level = std::max (std::abs (left), std::abs (right));
        referencePeak = std::max (referencePeak * peakRelease, std::min (1.0, static_cast<double> (level)));
        const auto side = (right - left) * 0.5f, mid = (left + right) * 0.5f;
        const auto radius = std::hypot (side, mid);
        if (radius > 0.f)
        {
            const auto scale = std::max (1.f, level);
            const auto fold = (mid < 0.f ? -level : level) / radius;
            trace.push_back ({ side / scale, mid / scale, static_cast<float> (std::exp2 (-age / halfLife)),
                               static_cast<float> (referencePeak), fold, level > 1.f });
        }

        ++window.count;
        window.cross += static_cast<double> (left) * right;
        if (detector == PolarDetection::rms)
        {
            window.squareLeft += static_cast<double> (left) * left;
            window.squareRight += static_cast<double> (right) * right;
            return;
        }
        if (detector == PolarDetection::envelope)
        {
            left = envelope.processSample (0, left);
            right = envelope.processSample (1, right);
        }
        const auto a = std::abs (left), b = std::abs (right);
        if (std::max (a, b) >= std::max (window.peakLeft, window.peakRight)) window.peakSample = window.count;
        window.peakLeft = std::max (window.peakLeft, a);
        window.peakRight = std::max (window.peakRight, b);
    }

    void fade (double elapsed, double newHalfLife)
    {
        const auto sampleDecay = static_cast<float> (std::exp2 (-elapsed / newHalfLife));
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
        outerContour.decay (elapsed, outlineHalfLife, 1.0);
        innerContour.decay (elapsed, fillHalfLife, fillReleaseRatio);
    }

    Window window;
    Contour outerContour, innerContour;
    std::vector<TracePoint> trace;
    PolarDetection detector = PolarDetection::peak;
    juce::dsp::BallisticsFilter<float> envelope;
    std::optional<int64_t> lastSample;
    double lastUpdate = 0, rate = 0, halfLife = 0.45;
    double referencePower = initialPower;
    double referencePeak = 0, peakRelease = 0;
    uint64_t epoch = 0, dropped = 0, generation = 0, traceEpoch = 0;
    bool skipBacklog = false;
};
