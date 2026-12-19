#pragma once

#include <juce_core/juce_core.h>

#include <atomic>

struct SourceHttpRequest
{
    juce::URL url;
    juce::String method = "GET";
    juce::StringPairArray headers;
    juce::MemoryBlock body;
    int timeoutMs = 10000;
    size_t maxResponseBytes = 8 * 1024 * 1024;
    // Optional per-read cancellation in addition to the owning operation. Valid for request().
    const std::atomic_bool* cancelled = nullptr;
    bool allowInsecureHttp = false;
    // For streaming transfers, reset timeoutMs when response headers or body bytes arrive.
    bool timeoutOnInactivity = false;
    bool rejectRedirects = false;
};

struct SourceHttpResponse
{
    int status = 0;
    juce::StringPairArray headers;
    juce::MemoryBlock bytes;
    juce::String error;
    // Effective HTTP resource, or its explicitly declared same-origin representation URL.
    juce::URL representationUrl;
    // Set by the transport for connection failures and timeouts.
    bool transportUnavailable = false;
};

struct SourceHttpSink
{
    std::function<juce::String(const SourceHttpResponse&)> begin;
    std::function<juce::String(const void*, size_t)> write;
};

class SourceHttp
{
public:
    // Preserve the original octets of signed URLs with URL::createWithoutParsing.
    [[nodiscard]] static bool isHttpUrl (const juce::URL&, bool allowQuery = true);
    [[nodiscard]] static bool sameOrigin (const juce::URL&, const juce::URL&);

    // Run on a background thread. A completed HTTP response retains its status, including errors.
    [[nodiscard]] static SourceHttpResponse request (
        const SourceHttpRequest&, const std::atomic_bool* cancelled = nullptr, SourceHttpSink sink = {});
};
