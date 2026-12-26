// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "audio_file.hpp"
#include <bit>
#include <cstddef>

namespace ooa::container::matroska {

// Includes any header-stripping prefix restored for this frame.
inline constexpr std::size_t prefix_byte_limit = 4096;
inline constexpr std::size_t packet_byte_limit = 64u << 20;
constexpr std::uint32_t segment = 0x18538067, tracks = 0x1654ae6b, cluster = 0x1f43b675, info = 0x1549a966;

// Only siblings terminate an unknown-sized Cluster inside a Segment.
// Void and CRC-32 are global and may occur within the Cluster (RFC 8794 §6.2).
constexpr bool segment_child(std::uint32_t id) {
    return id == cluster || id == tracks || id == info || id == 0x1c53bb6b ||
           id == 0x1254c367 || id == 0x114d9b74 || id == 0x1941a469 || id == 0x1043a770;
}

struct Vint {
    std::uint64_t value;
    unsigned bits; // Width after removing the marker.
    bool all_ones() const { return value == (std::uint64_t{1} << bits) - 1; }
};

// The caller bounds each read to the current element. Only IDs keep their
// marker. The all-ones pattern denotes "unknown" only in Element Data Size.
inline std::optional<Vint> read_vint(auto next, bool id = false) {
    const std::uint8_t first = next();
    const auto extra = static_cast<unsigned>(std::countl_zero(first));
    if (!first || (id && extra >= 4)) return {};
    std::uint64_t value = id ? first : first ^ (0x80u >> extra);
    for (unsigned i = 0; i < extra; ++i) value = (value << 8) | next();
    return Vint{value, 7 * (extra + 1)};
}

inline std::uint64_t integer(unsigned width, auto next, bool sign = false) {
    std::uint64_t value{};
    for (unsigned i = 0; i < width; ++i) value = (value << 8) | next();
    if (sign && width && width < 8 && (value >> (width * 8 - 1)))
        value |= UINT64_MAX << (width * 8);
    return value;
}
} // namespace ooa::container::matroska

namespace ooa::container {
[[nodiscard]] inline bool recognizes_matroska(std::span<const std::uint8_t> prefix) noexcept {
    return prefix.size() >= 4 && prefix[0] == 0x1a && prefix[1] == 0x45 && prefix[2] == 0xdf && prefix[3] == 0xa3;
}
} // namespace ooa::container
