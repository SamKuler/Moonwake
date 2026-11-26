#include "SourceScriptBridge.h"
#include "SourceScriptLimits.h"
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <vector>

int main()
{
    @autoreleasepool
    {
        struct stat info {};
        uint32_t scriptSize = 0;
        if (fstat (STDIN_FILENO, &info) != 0 || std::fread (&scriptSize, sizeof scriptSize, 1, stdin) != 1
            || ! scriptSize || scriptSize > sourceScriptLimits::script) return 2;
        const auto payloadSize = info.st_size - static_cast<off_t> (sizeof scriptSize + scriptSize);
        if (payloadSize <= 0 || payloadSize > static_cast<off_t> (sourceScriptLimits::json)) return 2;
        const auto readText = [] (size_t size) -> NSString*
        {
            std::vector<char> data (size);
            if (std::fread (data.data(), 1, size, stdin) != size) return nil;
            return [[NSString alloc] initWithBytes:data.data() length:size encoding:NSUTF8StringEncoding];
        };
        auto* source = readText (scriptSize);
        auto* request = readText (static_cast<size_t> (payloadSize));
        if (! source || ! request) return 2;
        auto* output = runSourceScript (source, request);
        if (! output || output.length > sourceScriptLimits::json) return 3;
        return std::fwrite (output.bytes, 1, output.length, stdout) == output.length && ! std::fflush (stdout) ? 0 : 3;
    }
}
