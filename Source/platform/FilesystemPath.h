#pragma once

#include <juce_core/juce_core.h>

#include <filesystem>

namespace nativeFilesystem
{
[[nodiscard]] inline std::filesystem::path toNativePath (const juce::File& file)
{
#if JUCE_WINDOWS
    return std::filesystem::path (file.getFullPathName().toWideCharPointer());
#else
    return std::filesystem::path (file.getFullPathName().toRawUTF8());
#endif
}

[[nodiscard]] inline juce::File fromNativePath (const std::filesystem::path& path)
{
#if JUCE_WINDOWS
    return juce::File (juce::String (path.c_str()));
#else
    return juce::File (juce::String::fromUTF8 (path.c_str()));
#endif
}

[[nodiscard]] inline std::filesystem::file_status fileStatus (const juce::File& file)
{
    std::error_code error;
    return std::filesystem::status (toNativePath (file), error);
}

[[nodiscard]] inline bool isRegularFile (const juce::File& file)
{
    return std::filesystem::is_regular_file (fileStatus (file));
}
} // namespace nativeFilesystem
