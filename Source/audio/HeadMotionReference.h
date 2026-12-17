#pragma once

#include "HeadTracking.h"

#include <simd/simd.h>
#include <cmath>
#include <optional>
#include <mutex>
#include <numbers>

namespace Spatial
{
// Both motion sources use +X right, +Y forward, +Z up. Express the measured head
// basis in the calibrated frame before extracting Moonwake's clockwise yaw.
class HeadMotionReference
{
public:
    void reset() noexcept { reference.reset(); }

    HeadPose measure (simd_quatd sample) noexcept
    {
        if (! reference) reference = simd_inverse (sample);
        const auto basis = simd_matrix3x3 (simd_mul (*reference, sample));
        const auto front = basis.columns[1];
        const auto flat = std::hypot (front.x, front.y);
        const auto angle = [] (double x, double y)
        {
            return static_cast<int16_t> (std::lround (std::atan2 (x, y) * 18000 / std::numbers::pi));
        };
        const bool vertical = flat < 1.e-7;
        return { TrackingState::tracking,
                 vertical ? angle (-basis.columns[0].y, basis.columns[0].x) : angle (front.x, front.y),
                 angle (front.z, flat),
                 vertical ? int16_t {} : angle (-basis.columns[0].z, basis.columns[2].z) };
    }

private:
    std::optional<simd_quatd> reference;
};

// A sensor callback can finish delivering a sample after cancellation.
// Only the message thread and the motion queue take this mutex.
struct MotionReceiver
{
    explicit MotionReceiver (std::atomic<HeadPose>& destination) : sink (&destination) {}

    std::mutex mutex;
    std::atomic<HeadPose>* sink;
    Spatial::HeadMotionReference reference;
    double latest = 0;
    std::optional<simd_quatd> published;
    uint8_t frame = 0;
    bool connected = true;
    static constexpr double timeLimit = .5;

    struct Statistics
    {
        uint64_t samples = 0, updates = 0, invalid = 0, timeouts = 0, disconnects = 0;
        double maxGap = 0, maxAge = 0;
    } stats;

    Statistics statistics()
    {
        const std::lock_guard lock (mutex);
        return stats;
    }

    void stop()
    {
        const std::lock_guard lock (mutex);
        sink = nullptr;
    }

    void clear (TrackingState status)
    {
        reference.reset();
        published.reset();
        latest = 0;
        if (sink) sink->store ({ status });
    }

    void connection (bool present)
    {
        const std::lock_guard lock (mutex);
        if (connected && ! present) ++stats.disconnects;
        connected = present;
        if (! sink || sink->load().state == TrackingState::denied) return;
        if (! present) clear (TrackingState::noSensor);
        else if (sink->load().state == TrackingState::noSensor) clear (TrackingState::waiting);
    }

    void recenter()
    {
        const std::lock_guard lock (mutex);
        reference.reset();
        published.reset();
        if (sink && sink->load().live()) sink->store ({ TrackingState::tracking });
    }

    void check (double now, TrackingState authorization)
    {
        const std::lock_guard lock (mutex);
        if (authorization == TrackingState::denied)
            clear (TrackingState::denied);
        else if (latest > 0 && now - latest > timeLimit)
        {
            ++stats.timeouts;
            clear (TrackingState::waiting);
        }
        else if (sink && sink->load().state == TrackingState::permission && authorization == TrackingState::waiting)
            clear (TrackingState::waiting);
    }

    void fail (TrackingState reason)
    {
        const std::lock_guard lock (mutex);
        if (connected) clear (reason);
    }

    void receive (simd_quatd attitude, double timestamp, double now, uint8_t referenceFrame = 0)
    {
        const std::lock_guard lock (mutex);
        if (! sink || ! connected || sink->load().state == TrackingState::denied || timestamp <= latest) return;
        const double length = simd_length (attitude);
        if (! std::isfinite (timestamp) || ! std::isfinite (length) || length < 1.e-8)
        {
            ++stats.invalid;
            return;
        }
        stats.maxAge = std::max (stats.maxAge, now - timestamp);
        if (now - timestamp > timeLimit) return;
        ++stats.samples;
        const double gap = latest > 0 ? timestamp - latest : 0.;
        stats.maxGap = std::max (stats.maxGap, gap);
        if (gap > timeLimit) ++stats.timeouts;
        if (frame != referenceFrame || gap > timeLimit)
        {
            reference.reset();
            published.reset();
        }
        frame = referenceFrame;
        latest = timestamp;
        // Measure from the last published orientation so slow turns accumulate.
        // q and -q represent the same rotation, including at the yaw seam.
        attitude = simd_normalize (attitude);
        constexpr auto halfAngle = .1 * std::numbers::pi / 360.;
        if (published && std::abs (simd_dot (published->vector, attitude.vector)) > std::cos (halfAngle)) return;
        published = attitude;
        ++stats.updates;
        sink->store (reference.measure (attitude), std::memory_order_relaxed);
    }
};
}
