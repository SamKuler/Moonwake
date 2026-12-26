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
        lastWindow = window = {};
        accumulated = current = previous = {};
        overloads.fill (0);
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
            accumulated = current;
            lastWindow = window = {};
            envelope.reset();
            referencePeak = 0;
        }

        // Integrate channels together before assigning a direction. Window boundaries
        // follow the audio stream even if the UI delivers several windows at once.
        const auto length = detector == PolarDetection::rms ? interval : std::max (1, juce::roundToInt (rate * 0.010));
        const auto weight = static_cast<float> (-std::expm1 (-static_cast<double> (length) / (integrationSeconds * rate)));
        previous = current;
        for (auto sample = first; sample <= end; ++sample)
        {
            const auto [left, right] = rawSamples[static_cast<size_t> (sample - beginning)];
            const auto age = static_cast<double> (end - sample) / rate;
            addSample (left, right, age);
            if (window.count == length)
            {
                window.record (accumulated, detector, rate, age, weight);
                if (end - sample >= interval) previous = accumulated;
                lastWindow = window;
                window = {};
            }
        }
        current = accumulated;
        // Incomplete windows borrow the preceding measurements for a stable direction
        // at zero crossings. Only complete windows enter the persistent contour.
        if (window.count > 0)
        {
            auto preview = window;
            preview.prepend (lastWindow);
            const auto fraction = lastWindow.count == 0 ? 1.f : static_cast<float> (window.count) / static_cast<float> (length);
            preview.record (current, detector, rate, 0, weight * fraction);
        }
        lastSample = end;
    }

    std::span<const TracePoint> sampleTrace() const { return trace; }
    uint64_t sampleTraceEpoch() const { return traceEpoch; }
    const Levels& levels() const { return current.linear; }
    const Levels& previousLevels() const { return previous.linear; }
    Levels levels (PolarScale scale) const { return current.radii (scale); }
    Levels previousLevels (PolarScale scale) const { return previous.radii (scale); }
    const Levels& clipMarkers() const { return overloads; }
    uint64_t revision() const { return generation; }

private:
    static constexpr double peakReleaseSeconds = 0.8;
    static constexpr double clipHoldSeconds = 0.5;
    static constexpr double integrationSeconds = 2.0, radiusHalfLife = 10.0;
    static constexpr float compression = 0.4f;
    static constexpr double activityHalfLife = radiusHalfLife * compression;
    static constexpr float referenceLevel = 0.075f;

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

        void decay (double elapsed)
        {
            const auto gain = release (elapsed);
            const auto fade = static_cast<float> (std::exp2 (-elapsed / activityHalfLife));
            for (auto& value : linear) value *= gain;
            for (auto& value : activity) value *= fade;
        }

        Levels radii (PolarScale scale) const
        {
            if (scale == PolarScale::linear) return linear;
            Levels result;
            for (size_t i = 0; i < bands; ++i)
                result[i] = std::pow (std::min (1.f, activity[i] / referenceLevel), compression);
            return result;
        }
    };

    struct Window
    {
        int count = 0;
        double cross = 0, squareLeft = 0, squareRight = 0;
        float peakLeft = 0, peakRight = 0;
        int peakSample = 0;

        void prepend (const Window& prefix)
        {
            cross += prefix.cross;
            squareLeft += prefix.squareLeft;
            squareRight += prefix.squareRight;
            count += prefix.count;
            peakSample = std::max (peakLeft, peakRight) >= std::max (prefix.peakLeft, prefix.peakRight)
                ? prefix.count + peakSample : prefix.peakSample;
            peakLeft = std::max (peakLeft, prefix.peakLeft);
            peakRight = std::max (peakRight, prefix.peakRight);
        }

        void record (Contour& contour, PolarDetection method, double sampleRate, double age, float weight) const
        {
            const bool rms = method == PolarDetection::rms;
            const auto left = rms ? static_cast<float> (std::sqrt (squareLeft / count)) : peakLeft;
            const auto right = rms ? static_cast<float> (std::sqrt (squareRight / count)) : peakRight;
            const auto point = project (left, cross < 0 ? -right : right);
            if (juce::exactlyEqual (point.radius, 0.f)) return;
            const auto position = direction (point);
            const auto i = static_cast<size_t> (std::lround (position));
            const auto delay = rms ? 0.0 : (count - peakSample) / sampleRate;
            contour.linear[i] = std::max (contour.linear[i], point.radius * release (age + delay));
            if (i == 0 || i == bands - 1) contour.linear[bands - 1 - i] = contour.linear[i];

            // A raised cosine spans neighbouring directions and wraps across the Anti axis.
            const auto amplitude = point.radius * static_cast<float> (std::exp2 (-age / activityHalfLife));
            const auto first = static_cast<int> (position) - 1;
            for (int j = first; j < first + 4; ++j)
            {
                const auto offset = position - static_cast<float> (j);
                const auto gain = 0.5f + 0.5f * std::cos (offset * juce::MathConstants<float>::halfPi);
                auto& activity = contour.activity[static_cast<size_t> ((j + bands - 1) % (bands - 1))];
                activity += weight * std::max (0.f, amplitude * gain * gain - activity);
            }
            contour.activity.back() = contour.activity.front();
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
        if (level > 1.f && age < clipHoldSeconds)
            overloads[static_cast<size_t> (std::lround (direction (project (left, right))))] = static_cast<float> (clipHoldSeconds - age);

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
        for (auto& value : overloads) value = std::max (0.f, value - static_cast<float> (elapsed));
        accumulated.decay (elapsed);
        current.decay (elapsed);
        previous.decay (elapsed);
    }

    Window lastWindow, window;
    Contour accumulated, current, previous;
    Levels overloads {};
    std::vector<TracePoint> trace;
    PolarDetection detector = PolarDetection::peak;
    juce::dsp::BallisticsFilter<float> envelope;
    std::optional<int64_t> lastSample;
    double lastUpdate = 0, rate = 0, halfLife = 0.45;
    double referencePeak = 0, peakRelease = 0;
    uint64_t epoch = 0, dropped = 0, generation = 0, traceEpoch = 0;
    bool skipBacklog = false;
};
