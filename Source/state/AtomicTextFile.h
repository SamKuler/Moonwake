#pragma once

#include <juce_core/juce_core.h>
#include <functional>

namespace Moonwake
{
using StagedFileWriter = std::function<juce::Result (const juce::File&)>;

#if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
[[nodiscard]] juce::Result writeFileAtomically (const juce::File&, const StagedFileWriter&, int temporaryFlags = 0);
#else
[[nodiscard]] inline juce::Result writeFileAtomically (const juce::File& file, const StagedFileWriter& write,
                                                       int temporaryFlags = 0)
{
    juce::TemporaryFile temporary (file, temporaryFlags);
    if (auto result = write (temporary.getFile()); result.failed()) return result;
    return temporary.overwriteTargetFileWithTemporary() ? juce::Result::ok()
        : juce::Result::fail (juce::String::fromUTF8 ("Could not replace the destination file “")
                              + file.getFileName() + juce::String::fromUTF8 ("”."));
}
#endif

[[nodiscard]] inline juce::Result writeBytesAtomically (const juce::File& file, const void* bytes, size_t size,
                                                        int temporaryFlags = 0)
{
    return writeFileAtomically (file, [&] (const juce::File& staged) -> juce::Result
    {
        juce::FileOutputStream out (staged);
        if (out.failedToOpen()) return out.getStatus();
        const bool written = out.write (bytes, size);
        out.flush();
        if (out.getStatus().failed()) return out.getStatus();
        if (! written || staged.getSize() != static_cast<juce::int64> (size))
            return juce::Result::fail ("The file was not written completely.");
        return juce::Result::ok();
    }, temporaryFlags);
}

inline bool writeTextAtomically (const juce::File& file, const juce::String& content)
{
    return writeBytesAtomically (file, content.toRawUTF8(), content.getNumBytesAsUTF8()).wasOk();
}
}
