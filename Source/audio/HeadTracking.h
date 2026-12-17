#pragma once

#include "SpatialMotion.h"
#include <atomic>
#include <cstdint>
#include <memory>

namespace juce { class String; }

namespace Spatial
{
enum class TrackingState : int16_t { off, waiting, permission, tracking, denied, hidDenied, unavailable, failed, noSensor };

// One lock-free snapshot shared by the 3D view and both binaural paths.
// Signed hundredths of a degree cover a full turn on each axis.
struct HeadPose
{
    TrackingState state = TrackingState::off;
    int16_t yaw = 0, pitch = 0, roll = 0;
    bool live() const noexcept { return state == TrackingState::tracking; }
    float yawDegrees() const noexcept { return yaw * .01f; }
    float pitchDegrees() const noexcept { return pitch * .01f; }
    float rollDegrees() const noexcept { return roll * .01f; }
    bool operator== (const HeadPose&) const = default;

    float apply (Parameters& current) const noexcept
    {
        if (! live() || ! current.headphones) return 0;
        current.yaw = yawDegrees();
        current.pitch = pitchDegrees();
        return rollDegrees();
    }
};
static_assert (std::atomic<HeadPose>::is_always_lock_free);

class HeadTracking
{
public:
    HeadPose read() const noexcept { return pose.load (std::memory_order_relaxed); }

   #if defined (__APPLE__)
    HeadTracking();
    ~HeadTracking();
    void start (const juce::String& outputUID);
    void stop();
    void recenter();
    [[nodiscard]] juce::String diagnostics() const;

   #else
    void start (const juce::String&) {}
    void stop() {}
    void recenter() {}
   #endif

private:
    std::atomic<HeadPose> pose {};
   #if defined (__APPLE__)
    struct Device;
    std::unique_ptr<Device> device;
    friend class HeadTrackingTests;
   #endif
};
}
