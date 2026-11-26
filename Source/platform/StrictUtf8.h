#pragma once

#include <juce_core/juce_core.h>
#include <string_view>

namespace moonwake
{
// JUCE validates scalar values and sequence length. Check continuation prefixes and NUL
// before constructing a JUCE string, whose decoder assumes well-formed, terminated text.
inline bool isStrictUtf8 (std::string_view bytes)
{
    if (bytes.empty()) return true;
    if (bytes.size() > static_cast<size_t> (INT_MAX) || bytes.find ('\0') != bytes.npos
        || ! juce::CharPointer_UTF8::isValidString (bytes.data(), static_cast<int> (bytes.size()))) return false;
    for (size_t index = 0; index < bytes.size(); ++index)
    {
        const auto lead = static_cast<unsigned char> (bytes[index]);
        if (lead < 0x80) continue;
        const auto count = lead >= 0xf0 ? 3 : lead >= 0xe0 ? 2 : 1;
        for (int continuation = 0; continuation < count; ++continuation)
            if (++index >= bytes.size() || (static_cast<unsigned char> (bytes[index]) & 0xc0) != 0x80)
                return false;
    }
    return true;
}
}
