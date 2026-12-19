#include "SourceScriptResult.h"
#include "platform/StrictUtf8.h"
#import <Foundation/Foundation.h>
#include <array>
#include <charconv>
#include <cmath>

namespace sourceScriptResult
{
namespace
{
constexpr size_t chunkBytes = 16 * 1024;

juce::Result preflight (std::string_view text, const Job& job, size_t remainingNodes)
{
    // Count every container, scalar and property name before Foundation builds its tree.
    // The system decoder independently validates grouping, escaping and JSON grammar.
    std::array<size_t, sourceScriptLimits::jsonDepth> fields {};
    size_t depth = 0, nextCheck = 0;
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (i >= nextCheck)
        {
            if (auto status = job.check(); status.failed()) return status;
            nextCheck = i + chunkBytes;
        }
        const char ch = text[i];
        if (quoted)
        {
            if (escaped)
            {
                if (text.substr (i, 5) == "u0000") return juce::Result::fail ("NUL in source result.");
                escaped = false;
            }
            else if (ch == '\\') escaped = true;
            else if (ch == '"') quoted = false;
            continue;
        }
        switch (ch)
        {
            case ' ': case '\t': case '\r': case '\n': case ',': continue;
            case ':':
                if (depth == 0 || ++fields[depth - 1] > 512) return juce::Result::fail ("Invalid source result field count.");
                continue;
            case '}': case ']':
                if (depth == 0) return juce::Result::fail ("Invalid source result nesting.");
                --depth;
                continue;
            case '{': case '[':
                if (depth >= fields.size()) return juce::Result::fail ("Invalid source result nesting.");
                fields[depth++] = 0;
                break;
            case '"': quoted = true; break;
            default:
            {
                const auto window = text.substr (i, 129);
                const auto token = window.substr (0, window.find_first_of (",]}: \r\n\t"));
                if (token != "null" && token != "true" && token != "false")
                {
                    // JSON.stringify emits short numeric tokens even for subnormal doubles.
                    if (token.size() > 128 || token.find_first_not_of ("0123456789+-.eE") != token.npos)
                        return juce::Result::fail ("Invalid source JSON number.");
                    if (token.find_first_of (".eE") == token.npos)
                    {
                        std::int64_t integer;
                        const auto last = token.data() + token.size();
                        const auto converted = std::from_chars (token.data(), last, integer);
                        if (converted.ec != std::errc() || converted.ptr != last)
                            return juce::Result::fail ("Source JSON integer exceeds the signed 64-bit range.");
                    }
                }
                i += token.size() - 1;
                break;
            }
        }
        if (remainingNodes == 0) return juce::Result::fail ("Source JSON exceeds its total node limit.");
        --remainingNodes;
    }
    if (depth || quoted) return juce::Result::fail ("Invalid source result nesting.");
    return job.check();
}

juce::Result convert (id value, const Job& job, juce::var& result)
{
    if (auto status = job.check(); status.failed()) return status;
    if ([value isKindOfClass:NSDictionary.class])
    {
        auto* fields = new juce::DynamicObject;
        result = fields;
        for (NSString* key in (NSDictionary*) value)
        {
            if (key.length == 0) return juce::Result::fail ("Empty source result field name.");
            juce::var member;
            if (auto status = convert (value[key], job, member); status.failed()) return status;
            fields->setProperty (juce::Identifier (juce::String::fromCFString ((__bridge CFStringRef) key)), member);
        }
    }
    else if ([value isKindOfClass:NSArray.class])
    {
        juce::Array<juce::var> array;
        array.ensureStorageAllocated (static_cast<int> ([(NSArray*) value count]));
        for (id element in (NSArray*) value)
        {
            juce::var item;
            if (auto status = convert (element, job, item); status.failed()) return status;
            array.add (std::move (item));
        }
        result = std::move (array);
    }
    else if ([value isKindOfClass:NSString.class])
    {
        result = juce::String::fromCFString ((__bridge CFStringRef) value);
    }
    else if ([value isKindOfClass:NSNumber.class])
    {
        NSNumber* number = value;
        if (CFGetTypeID ((__bridge CFTypeRef) value) == CFBooleanGetTypeID()) result = static_cast<bool> (number.boolValue);
        else if (CFNumberIsFloatType ((__bridge CFNumberRef) number))
        {
            const double fractional = number.doubleValue;
            if (! std::isfinite (fractional)) return juce::Result::fail ("Source JSON number must be finite.");
            result = fractional;
        }
        else
        {
            const auto integer = number.longLongValue;
            // Match JUCE's small integer representation while preserving both int64 boundaries.
            result = integer >= INT_MIN && integer <= INT_MAX ? juce::var (static_cast<int> (integer))
                                                               : juce::var (static_cast<juce::int64> (integer));
        }
    }
    else if (value != NSNull.null) return juce::Result::fail ("Invalid source JSON value.");
    return juce::Result::ok();
}
}

juce::Result read (FILE* input, size_t bytes, const Job& job, juce::var& output, size_t nodeLimit)
{
    @autoreleasepool
    {
        if (auto status = job.check(); status.failed()) return status;
        if (bytes == 0 || bytes > sourceScriptLimits::json) return juce::Result::fail ("Invalid source result size.");
        std::string text (bytes, '\0');
        for (size_t offset = 0; offset < bytes;)
        {
            const auto size = std::min (bytes - offset, chunkBytes);
            if (std::fread (text.data() + offset, 1, size, input) != size)
                return juce::Result::fail ("Could not read the source result.");
            offset += size;
            if (auto status = job.check(); status.failed()) return status;
        }
        return decode (text, job, output, nodeLimit);
    }
}

juce::Result decode (std::string_view text, const Job& job, juce::var& output, size_t nodeLimit)
{
    @autoreleasepool
    {
        if (text.empty() || text.size() > sourceScriptLimits::json) return juce::Result::fail ("Invalid source result size.");
        if (! moonwake::isStrictUtf8 (text)) return juce::Result::fail ("Invalid source result UTF-8.");
        if (auto status = preflight (text, job, nodeLimit); status.failed()) return status;
        // Bound input bytes, nodes, object width and nesting before this synchronous system call.
        auto* data = [NSData dataWithBytesNoCopy:const_cast<char*> (text.data()) length:text.size() freeWhenDone:NO];
        id tree = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
        if (auto status = job.check(); status.failed()) return status;
        if (! tree) return juce::Result::fail ("Invalid source result JSON.");
        juce::var decoded;
        if (auto status = convert (tree, job, decoded); status.failed()) return status;
        if (auto status = job.check(); status.failed()) return status;
        output = std::move (decoded);
        return juce::Result::ok();
    }
}
}
