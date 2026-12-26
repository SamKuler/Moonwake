// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <bit>
#include <cstdint>

namespace ooa::time {

// Positive seconds per tick. The cross products of two bases fit in int64_t.
struct Base {
    std::int32_t num, den;
};

enum class Round { down, up, nearest };

namespace detail {
struct Division {
    std::uint64_t whole, remainder;
};

// Compute ticks * multiplier / divisor with its exact remainder. Most packets
// need only one machine-word product. For long timelines, accumulate each
// binary prefix as whole ticks and a fraction, including on 64-bit MSVC.
inline Division divide(std::int64_t value, std::int64_t num, std::int64_t den) noexcept {
    const auto ticks = static_cast<std::uint64_t>(value);
    const auto multiplier = static_cast<std::uint64_t>(num);
    const auto divisor = static_cast<std::uint64_t>(den);
    if (!ticks || multiplier <= UINT64_MAX / ticks) {
        const auto product = ticks * multiplier;
        return {product / divisor, product % divisor};
    }
    const Division step{multiplier / divisor, multiplier % divisor};
    Division result{};
    const auto add = [&](Division term) {
        result.whole += term.whole;
        result.remainder += term.remainder; // divisor <= INT64_MAX
        if (result.remainder >= divisor) {
            result.remainder -= divisor;
            ++result.whole;
        }
    };
    for (auto bit = std::bit_floor(ticks); bit; bit >>= 1) {
        // A further doubling will exceed the signed output range. Before
        // this point, doubling and adding step both fit in uint64_t.
        if (result.whole > INT64_MAX / 2) return {UINT64_MAX, 0};
        add(result);
        if (ticks & bit) add(step);
    }
    return result;
}
} // namespace detail

// INT64_MIN denotes an unrepresentable result. The demuxer reserves the
// same value for missing timestamps, so the input magnitude stops at INT64_MAX.
inline std::int64_t rescale(std::int64_t ticks, std::int64_t multiplier, std::int64_t divisor,
                            Round mode) noexcept {
    if (divisor <= 0 || multiplier < 0) return INT64_MIN;
    if (ticks == INT64_MIN) ticks = -INT64_MAX;
    auto [whole, remainder] = detail::divide(ticks < 0 ? -ticks : ticks, multiplier, divisor);
    const bool increase = mode == Round::nearest ? remainder * 2 >= static_cast<std::uint64_t>(divisor)
                                                 : mode == (ticks < 0 ? Round::down : Round::up);
    if (remainder && increase) ++whole;
    if (whole > INT64_MAX) return INT64_MIN;
    const auto value = static_cast<std::int64_t>(whole);
    return ticks < 0 ? -value : value;
}

inline std::int64_t rescale(std::int64_t ticks, Base from, Base to, Round mode) noexcept {
    return rescale(ticks, std::int64_t{from.num} * to.den, std::int64_t{from.den} * to.num, mode);
}

inline std::int64_t samples_from_ns(std::int64_t ns, int rate) noexcept {
    return rescale(ns, rate, 1'000'000'000, Round::nearest);
}

// Compare against a nonnegative PCM frame count before rounding, even when
// the timestamp is too large to represent in whole samples.
inline int compare_samples(std::int64_t ticks, Base clock, std::int64_t samples, Base pcm) noexcept {
    if (ticks < 0) return -1;
    const auto [whole, remainder] = detail::divide(ticks, std::int64_t{clock.num} * pcm.den,
                                                  std::int64_t{clock.den} * pcm.num);
    const auto count = static_cast<std::uint64_t>(samples);
    if (whole != count) return whole < count ? -1 : 1;
    return remainder != 0;
}

inline std::int64_t saturating_add(std::int64_t a, std::int64_t b) noexcept {
    if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
    if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
    return a + b;
}

inline std::int64_t saturating_sub(std::int64_t a, std::int64_t b) noexcept {
    if (b > 0 && a < INT64_MIN + b) return INT64_MIN;
    if (b < 0 && a > INT64_MAX + b) return INT64_MAX;
    return a - b;
}

} // namespace ooa::time
