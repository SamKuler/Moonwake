// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <string_view>

namespace ooa::container {

// Track metadata is also exposed as null-terminated UTF-8 to C callers.
// Accept Unicode scalar values, including noncharacters, without embedded NUL.
inline bool valid_utf8(std::string_view value) noexcept {
    while (!value.empty()) {
        const auto c = static_cast<unsigned char>(value.front());
        if (!c) return false;
        if (c < 0x80) {
            value.remove_prefix(1);
            continue;
        }
        const unsigned width = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (c < 0xc2 || c > 0xf4 || width > value.size()) return false;
        for (unsigned i = 1; i < width; ++i)
            if ((value[i] & 0xc0) != 0x80) return false;
        const auto next = static_cast<unsigned char>(value[1]);
        if ((c == 0xe0 && next < 0xa0) || (c == 0xed && next > 0x9f) ||
            (c == 0xf0 && next < 0x90) || (c == 0xf4 && next > 0x8f)) return false;
        value.remove_prefix(width);
    }
    return true;
}

} // namespace ooa::container
