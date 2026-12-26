// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>

namespace ooa {

// Callers establish the field width before reading or writing. Byte access
// permits unaligned fields in headers and on-disk records.
template<std::unsigned_integral T>
inline T read_le(const std::uint8_t* bytes) noexcept {
    T value{};
    for (std::size_t i = sizeof(T); i; --i)
        value = static_cast<T>((value << 8) | bytes[i - 1]);
    return value;
}

template<std::unsigned_integral T>
inline T read_be(const std::uint8_t* bytes) noexcept {
    T value{};
    for (std::size_t i = 0; i < sizeof(T); ++i)
        value = static_cast<T>((value << 8) | bytes[i]);
    return value;
}

inline std::uint32_t read_be24(const std::uint8_t* bytes) noexcept {
    return (std::uint32_t{bytes[0]} << 16) | read_be<std::uint16_t>(bytes + 1);
}

template<std::unsigned_integral T>
inline void write_le(std::uint8_t* bytes, T value) noexcept {
    for (std::size_t i = 0; i < sizeof(T); ++i)
        bytes[i] = static_cast<std::uint8_t>(value >> (8 * i));
}

} // namespace ooa
