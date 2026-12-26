// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "audio_file.hpp"

namespace ooa::container {

// QuickTime can precede the movie with a media or padding atom and omit ftyp.
[[nodiscard]] bool recognizes_iso_audio(std::span<const std::uint8_t> prefix) noexcept;
[[nodiscard]] bool recognizes_iso_audio(std::uint64_t size, const ReadAt& read);

// TS 102 114 E.2.2.3. A validated ddts contains at least 20 bytes.
// LBRDurationMod extends the declared FrameDuration by half.
[[nodiscard]] inline unsigned dts_frame_samples(std::span<const std::uint8_t> ddts) noexcept {
    const auto nominal = 512u << (ddts[13] >> 6);
    return ddts[19] & 0x40 ? nominal * 3 / 2 : nominal;
}

} // namespace ooa::container
