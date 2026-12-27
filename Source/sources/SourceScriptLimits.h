#pragma once
#include <chrono>
#include <cstddef>

namespace sourceScriptLimits
{
inline constexpr size_t script = 2 * 1024 * 1024, json = 8 * 1024 * 1024, inflated = 16 * 1024 * 1024;
inline constexpr int httpJobs = 4, helperJobs = 2, seconds = 20, jsonDepth = 64;
inline constexpr auto searchProviderTimeout = std::chrono::milliseconds (2500);
inline constexpr auto searchTimeout = std::chrono::seconds (6);
inline constexpr int audioDescriptor = 3;
inline constexpr size_t audioChunk = 256 * 1024;
inline constexpr size_t resident = 256 * 1024 * 1024;
}
