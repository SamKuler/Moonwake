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

// The operation queue can finish delivering a sample after cancellation.
// Only the message thread and the motion queue take this mutex.
struct MotionReceiver
{
    explicit MotionReceiver (std::atomic<HeadPose>& destination) : sink (&destination) {}

    std::mutex mutex;
    std::atomic<HeadPose>* sink;
    Spatial::HeadMotionReference reference;
    double latest = 0;
    uint8_t frame = 0;
    bool connected = true;
    static constexpr double timeLimit = .5;

    void stop()
    {
        const std::lock_guard lock (mutex);
        sink = nullptr;
    }

    void clear (TrackingState status)
    {
        reference.reset();
        latest = 0;
        if (sink) sink->store ({ status });
    }

    void connection (bool present)
    {
        const std::lock_guard lock (mutex);
        connected = present;
        if (! present && sink && sink->load().state != TrackingState::denied) clear (TrackingState::waiting);
    }

    void recenter()
    {
        const std::lock_guard lock (mutex);
        reference.reset();
        if (sink && sink->load().live()) sink->store ({ TrackingState::tracking });
    }

    void check (double now, TrackingState authorization)
    {
        const std::lock_guard lock (mutex);
        if (authorization == TrackingState::denied)
            clear (TrackingState::denied);
        else if (latest > 0 && now - latest > timeLimit)
            clear (TrackingState::waiting);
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
        if (! sink || ! connected || sink->load().state == TrackingState::denied
            || timestamp <= latest || now - timestamp > timeLimit) return;
        if (frame != referenceFrame || (latest > 0 && timestamp - latest > timeLimit)) reference.reset();
        frame = referenceFrame;
        latest = timestamp;
        sink->store (reference.measure (attitude), std::memory_order_relaxed);
    }
};
}
