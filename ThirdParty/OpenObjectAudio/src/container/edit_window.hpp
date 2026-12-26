// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace ooa::mp4 {

struct Window {
    std::int64_t begin, end;
};

// A media start and a movie duration, both converted to PCM sample units.
// Keep the remainders for an exact half-open endpoint. The media scale is
// at most INT32_MAX and the movie scale at most UINT32_MAX.
struct SampleTime {
    std::int64_t ceiling;
    std::uint64_t remainder, scale;
};

inline Window edit_interval(SampleTime start, SampleTime duration, unsigned rate,
                            std::int64_t* minimum_frames = nullptr) {
    const auto [first, a, scale] = start;
    const auto [length, b, clock] = duration;
    // ceil(x + y) falls one below ceil(x) + ceil(y) when both have
    // fractions and the fractions sum to at most one.
    const bool adjust = a && b && a * clock <= (clock - b) * scale;
    if (first < 0 || length < 0 || length - adjust > INT64_MAX - first)
        throw std::runtime_error("MP4 edit exceeds PCM sample clock");
    const auto end = first + (length - adjust);
    if (minimum_frames) {
        // A muxer can round the duration up to a whole movie tick. The
        // track must extend strictly past (start + duration - one tick).
        const auto denominator = scale * clock;
        const auto fraction = (a * clock + b * scale) % denominator;
        const auto rounding = fraction ? denominator - fraction : 0;
        const auto slack = static_cast<std::int64_t>((rounding + rate * scale - 1) / denominator);
        *minimum_frames = std::max(first + (first < end), end - slack);
    }
    return {first, end};
}

} // namespace ooa::mp4
