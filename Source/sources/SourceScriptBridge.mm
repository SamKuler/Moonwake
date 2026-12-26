#include "SourceScriptBridge.h"
#include "SourceScriptUtilities.h"
#include "SourceScriptLimits.h"
#include "SourceHttp.h"
#include "MoonwakeSourceBridgeResource.h"
#include <chrono>
#include <future>
#include <map>
#include <unistd.h>

namespace
{
using namespace sourceScript;
using namespace std::chrono_literals;

NSData* errorResult (NSString* message)
{
    return [NSJSONSerialization dataWithJSONObject:@{ @"error":message ?: @"Source script failed." } options:0 error:nil];
}

bool cleanText (NSString* value)
{
    return [value isKindOfClass:NSString.class] && [value rangeOfString:@"\0"].location == NSNotFound;
}

bool writeAudio (const void* data, size_t count)
{
    auto* bytes = static_cast<const uint8_t*> (data);
    while (count != 0)
    {
        const auto n = ::write (sourceScriptLimits::audioDescriptor, bytes, count);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        bytes += n;
        count -= static_cast<size_t> (n);
    }
    return true;
}

struct Pending
{
    std::shared_ptr<std::atomic_bool> cancelled;
    std::future<SourceHttpResponse> response;
    JSValue* callback;
};

// All JSValue references remain on the JSC owner thread. A worker owns just the
// copied HTTP request and cancellation flag. Shutdown signals every worker before joining.
class Network
{
public:
    explicit Network (bool allowHttp) : allowInsecureHttp (allowHttp) {}
    ~Network()
    {
        for (auto& [id, job] : jobs) job.cancelled->store (true);
        jobs.clear();
    }

    JSValue* start (JSValue* metadata, JSValue* body, JSValue* callback)
    {
        if (jobs.size() >= sourceScriptLimits::httpJobs) return raise (@"Four HTTP requests are already active.");
        auto* options = boundedString (metadata, 65536);
        auto* payload = readBytes (body, sourceScriptLimits::json);
        if (! options || ! payload) return raise (@"Invalid HTTP request size.");
        NSDictionary* fields = [NSJSONSerialization JSONObjectWithData:[options dataUsingEncoding:NSUTF8StringEncoding]
            options:0 error:nil];
        if (! [fields isKindOfClass:NSDictionary.class] || ! cleanText (fields[@"url"]) || ! cleanText (fields[@"method"])
            || ! [fields[@"headers"] isKindOfClass:NSDictionary.class] || ! [fields[@"timeout"] isKindOfClass:NSNumber.class])
            return raise (@"Invalid HTTP request options.");
        NSDictionary* headers = fields[@"headers"];
        if (headers.count > 128) return raise (@"Too many HTTP request headers.");
        SourceHttpRequest request;
        request.allowInsecureHttp = allowInsecureHttp;
        request.url = juce::URL::createWithoutParsing (juce::String ([fields[@"url"] UTF8String]));
        request.method = juce::String ([fields[@"method"] UTF8String]);
        const auto timeout = [fields[@"timeout"] doubleValue];
        if (! std::isfinite (timeout) || timeout < 1) return raise (@"Invalid HTTP timeout.");
        request.timeoutMs = static_cast<int> (std::min (timeout, 20000.0));
        for (NSString* key in headers)
        {
            if (! cleanText (key) || ! cleanText (headers[key])) return raise (@"Invalid HTTP header.");
            request.headers.set (juce::String (key.UTF8String), juce::String ([headers[key] UTF8String]));
        }
        request.body = juce::MemoryBlock (payload.bytes, payload.length);
        auto token = std::make_shared<std::atomic_bool> (false);
        auto future = std::async (std::launch::async, [request = std::move (request), token]
        {
            return SourceHttp::request (request, token.get());
        });
        const auto id = nextId++;
        jobs.emplace (id, Pending { token, std::move (future), callback });
        return [JSValue valueWithInt32:id inContext:callback.context];
    }

    void cancel (int id)
    {
        if (auto it = jobs.find (id); it != jobs.end()) it->second.cancelled->store (true);
    }

    void deliver()
    {
        for (auto it = jobs.begin(); it != jobs.end();)
        {
            if (it->second.response.wait_for (0ms) != std::future_status::ready) { ++it; continue; }
            auto completed = std::move (it->second);
            it = jobs.erase (it);
            const auto result = completed.response.get();
            if (result.error.isNotEmpty() || completed.cancelled->load())
            {
                NSString* message = completed.cancelled->load() ? @"Source HTTP request cancelled."
                    : [NSString stringWithUTF8String:result.error.toRawUTF8()];
                [completed.callback callWithArguments:@[ message, @0, @{}, NSNull.null ]];
                continue;
            }
            NSMutableDictionary* headers = [NSMutableDictionary dictionary];
            const auto& keys = result.headers.getAllKeys();
            for (auto& key : keys)
                headers[[NSString stringWithUTF8String:key.toRawUTF8()]] =
                    [NSString stringWithUTF8String:result.headers[key].toRawUTF8()];
            auto* bytes = [NSData dataWithBytes:result.bytes.getData() length:result.bytes.getSize()];
            auto* array = makeBytes (completed.callback.context, bytes);
            [completed.callback callWithArguments:@[ NSNull.null, @(result.status), headers, array ]];
        }
    }

private:
    const bool allowInsecureHttp;
    std::map<int, Pending> jobs;
    int nextId = 1;
};
}

NSData* runSourceScript (NSString* source, NSString* job)
{
    NSDictionary* hostJob = [NSJSONSerialization JSONObjectWithData:[job dataUsingEncoding:NSUTF8StringEncoding]
        options:0 error:nil];
    if (! [hostJob isKindOfClass:NSDictionary.class]) return errorResult (@"Invalid source job.");
    JSContext* context = [JSContext new];
    // Capture host policy before JavaScript can modify its request object or built-ins.
    Network network ([hostJob[@"allowInsecureHttp"] isEqual:@YES]);
    const bool accountJob = [hostJob[@"action"] isEqual:@"$account"];
    auto* networkPtr = &network;
    __block NSString* uncaught = nil;
    context.exceptionHandler = ^(JSContext*, JSValue* exception)
    {
        if (uncaught) return;
        uncaught = @"Source script raised an exception.";
        JSValue* detail = exception.isObject ? exception[@"message"] : exception;
        NSString* message = sourceScript::boundedString (detail, 1024);
        if (message.length) uncaught = message;
    };
    NSMutableDictionary* host = [sourceScript::utilityFunctions() mutableCopy];
    host[@"apiVersion"] = @MOONWAKE_SOURCE_API_VERSION;
    host[@"now"] = ^double ()
        { return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now().time_since_epoch()).count(); };
    host[@"http"] = ^JSValue* (JSValue* metadata, JSValue* bytes, JSValue* callback)
    {
        if (accountJob) return sourceScript::raise (@"Account adapters run offline.");
        return networkPtr->start (metadata, bytes, callback);
    };
    host[@"cancel"] = ^(int id) { networkPtr->cancel (id); };
    if ([hostJob[@"audioOutput"] isEqual:@YES])
    {
        host[@"audioChunk"] = @(sourceScriptLimits::audioChunk);
        host[@"beginAudio"] = ^(JSValue* metadata)
        {
            auto* text = sourceScript::boundedString (metadata, sourceScriptLimits::json);
            auto* data = [text dataUsingEncoding:NSUTF8StringEncoding];
            const auto length = static_cast<uint32_t> (data.length);
            if (! length || length > sourceScriptLimits::json || ! writeAudio (&length, sizeof length)
                || ! writeAudio (data.bytes, length))
                sourceScript::raise (@"Could not open the audio stream.");
        };
        host[@"writeAudio"] = ^(JSValue* value)
        {
            @autoreleasepool
            {
                auto* data = sourceScript::readBytes (value, sourceScriptLimits::audioChunk);
                if (! data || ! writeAudio (data.bytes, data.length))
                    sourceScript::raise (@"Could not write the audio stream.");
            }
        };
    }

    auto* bootstrap = [[NSString alloc] initWithBytes:MoonwakeSourceBridgeResource::SourceScriptBridge_js
        length:MoonwakeSourceBridgeResource::SourceScriptBridge_jsSize encoding:NSUTF8StringEncoding];
    JSValue* install = [context evaluateScript:bootstrap];
    auto* request = [context[@"JSON"] invokeMethod:@"parse" withArguments:@[ job ]];
    auto* poll = [install callWithArguments:@[ host, source, request ]];
    if (! uncaught) [context evaluateScript:source];
    while (! uncaught)
    {
        @autoreleasepool
        {
            network.deliver();
            if (uncaught) break;
            auto* value = [poll callWithArguments:@[]];
            if (uncaught) break;
            if (! value.isUndefined)
            {
                auto* text = sourceScript::boundedString (value, sourceScriptLimits::json);
                if (! text || [text lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > sourceScriptLimits::json)
                    return errorResult (@"Source result exceeds 8 MiB.");
                return [text dataUsingEncoding:NSUTF8StringEncoding];
            }
        }
        std::this_thread::sleep_for (2ms);
    }
    return errorResult (uncaught);
}
