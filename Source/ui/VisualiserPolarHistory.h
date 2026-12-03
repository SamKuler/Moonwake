#pragma once

#include "audio/AudioVisualiser.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>

// Per-display history, updated on the message thread with a monotonic clock.
class VisualiserPolarHistory
{
public:
    static constexpr int width = 513, height = 257, bands = 129;
    static constexpr double sampleHalfLifeSeconds = 0.45, levelReleaseDbPerSecond = 24.0;
    struct Point { float side, mid, radius, angle; };

    static Point project (float left, float right)
    {
        float mid = (left + right) * 0.5f, side = (right - left) * 0.5f;
        if (mid < 0) { mid = -mid; side = -side; }
        return { side, mid, std::hypot (mid, side), std::atan2 (side, mid) };
    }

    void reset()
    {
        samples.fill (0);
        peaks.fill (0);
        initialised = false;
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
                 std::span<const AudioVisualiserSnapshot::StereoSample> rawSamples, double now)
    {
        if (! initialised || epoch != frame.epoch || dropped != frame.droppedFrames || ! juce::exactlyEqual (rate, frame.sampleRate))
        {
            reset();
            epoch = frame.epoch;
            dropped = frame.droppedFrames;
            rate = frame.sampleRate;
            lastUpdate = now;
            initialised = true;
        }
        const auto elapsed = std::max (0.0, now - lastUpdate);
        lastUpdate = now;
        const auto sampleDecay = static_cast<float> (std::exp2 (-elapsed / sampleHalfLifeSeconds));
        const auto levelDecay = static_cast<float> (std::pow (10.0, -levelReleaseDbPerSecond * elapsed / 20.0));
        for (auto& value : samples)
        {
            value *= sampleDecay;
            if (value < 1.f / 255.f) value = 0;
        }
        for (auto& value : peaks) value *= levelDecay;
        ++generation;
        if (rawSamples.empty() || rate <= 0) return;

        const auto end = static_cast<int64_t> (std::llround (frame.rawEndSeconds * rate));
        const auto beginning = end - static_cast<int64_t> (rawSamples.size()) + 1;
        auto first = std::max (beginning, lastSample ? *lastSample + 1 : beginning);
        if (skipBacklog)
        {
            // Resume from one live display interval; frozen history starts ageing from resume.
            first = std::max (first, end - static_cast<int64_t> (std::ceil (rate / AudioVisualiserSnapshot::framesPerSecond)) + 1);
            skipBacklog = false;
        }
        constexpr float pi = juce::MathConstants<float>::pi;
        for (auto sample = first; sample <= end; ++sample)
        {
            const auto& raw = rawSamples[static_cast<size_t> (sample - beginning)];
            const auto point = project (raw[0], raw[1]);
            if (juce::exactlyEqual (point.radius, 0.0f)) continue;
            const double age = static_cast<double> (end - sample) / rate;
            const auto band = static_cast<size_t> (std::clamp (std::lround ((point.angle / pi + 0.5f) * (bands - 1)), 0l, static_cast<long> (bands - 1)));
            peaks[band] = std::max (peaks[band], point.radius * static_cast<float> (std::pow (10.0, -levelReleaseDbPerSecond * age / 20.0)));

            const auto scale = std::max (1.f, point.radius);
            const auto x = std::clamp (std::lround ((point.side / scale * 0.5f + 0.5f) * (width - 1)), 0l, static_cast<long> (width - 1));
            const auto y = std::clamp (std::lround ((1.f - point.mid / scale) * (height - 1)), 0l, static_cast<long> (height - 1));
            auto& pixel = samples[static_cast<size_t> (y * width + x)];
            pixel = std::max (pixel, static_cast<float> (std::exp2 (-age / sampleHalfLifeSeconds)));
        }
        lastSample = end;
    }

    const auto& sampleIntensities() const { return samples; }
    const auto& levels() const { return peaks; }
    uint64_t revision() const { return generation; }

private:
    std::array<float, width * height> samples {};
    std::array<float, bands> peaks {};
    std::optional<int64_t> lastSample;
    double lastUpdate = 0, rate = 0;
    uint64_t epoch = 0, dropped = 0, generation = 0;
    bool initialised = false, skipBacklog = false;
};
