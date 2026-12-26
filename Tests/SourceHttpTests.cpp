#include "sources/SourceHttp.h"
#include "fixtures/LoopbackHttp.h"

#if JUCE_MAC
#include "sources/SourceHttp_mac.h"
#include <sys/socket.h>

// Simulate the HTTPS origin within one session. Only the HTTP transport can reach the loopback server.
@interface MoonwakeRedirectOrigin : NSURLProtocol
@end

@implementation MoonwakeRedirectOrigin
+ (BOOL)canInitWithRequest:(NSURLRequest*)request { return request.URL != nil; }
+ (NSURLRequest*)canonicalRequestForRequest:(NSURLRequest*)request { return request; }
- (void)startLoading
{
    NSURL* url = self.request.URL;
    if (! [url.scheme isEqualToString:@"https"])
    {
        [self.client URLProtocol:self didFailWithError:[NSError errorWithDomain:NSURLErrorDomain
                       code:NSURLErrorAppTransportSecurityRequiresSecureConnection userInfo:nil]];
        return;
    }
    auto* destination = [NSURLComponents componentsWithURL:url resolvingAgainstBaseURL:NO];
    destination.scheme = @"http";
    NSString* location = destination.string;
    auto* response = [[NSHTTPURLResponse alloc] initWithURL:url statusCode:302 HTTPVersion:@"HTTP/1.1"
                                              headerFields:@{ @"Location": location }];
    NSMutableURLRequest* proposed = [self.request mutableCopy];
    proposed.URL = destination.URL;
    [self.client URLProtocol:self wasRedirectedToRequest:proposed redirectResponse:response];
    [self.client URLProtocol:self didReceiveResponse:response cacheStoragePolicy:NSURLCacheStorageNotAllowed];
    [self.client URLProtocolDidFinishLoading:self];
}
- (void)stopLoading {}
@end

namespace
{
SourceHttpRequest httpRequest (const juce::String& address)
{
    SourceHttpRequest request;
    request.url = juce::URL::createWithoutParsing (address);
    request.allowInsecureHttp = true;
    return request;
}

// A bounded two-hop origin exercises method/body preservation without relying on external servers.
class SameOriginRedirect
{
public:
    explicit SameOriginRedirect (juce::String status)
    {
        listener.createListener (0, "127.0.0.1");
        address = "http://127.0.0.1:" + juce::String (listener.getBoundPort());
        worker = std::thread ([this, code = std::move (status)]
        {
            for (int hop = 0; hop < 2; ++hop)
            {
                const std::unique_ptr<juce::StreamingSocket> connection (listener.waitForNextConnection());
                if (! connection) return;
                std::string request;
                while (connection->waitUntilReady (true, 1000) == 1)
                {
                    char buffer[4096];
                    const auto size = connection->read (buffer, sizeof (buffer), false);
                    if (size <= 0) break;
                    request.append (buffer, static_cast<size_t> (size));
                    const auto end = request.find ("\r\n\r\n");
                    if (end != std::string::npos)
                    {
                        const auto bodyLength = juce::String (request.substr (0, end)).toLowerCase()
                            .fromFirstOccurrenceOf ("\r\ncontent-length:", false, false).getIntValue();
                        if (request.size() >= end + 4 + static_cast<size_t> (bodyLength)) break;
                    }
                }
                if (hop == 0) LoopbackHttp::reply (code, {}, "Location: /next\r\n") (*connection);
                else
                {
                    received.set_value (juce::String (request));
                    LoopbackHttp::reply ("200 OK", "ready") (*connection);
                }
            }
        });
    }

    ~SameOriginRedirect() { listener.close(); if (worker.joinable()) worker.join(); }
    juce::String waitForRequest()
    {
        auto result = received.get_future();
        return result.wait_for (std::chrono::seconds (3)) == std::future_status::ready ? result.get() : juce::String {};
    }
    juce::String address;

private:
    juce::StreamingSocket listener;
    std::thread worker;
    std::promise<juce::String> received;
};

class SourceHttpTests final : public juce::UnitTest
{
public:
    SourceHttpTests() : UnitTest ("SourceHttp", "Sources") {}

    void runTest() override
    {
        std::async (std::launch::async, [this]
        {
            methodsAndStreams();
            redirects();
            @autoreleasepool { httpsRedirects(); }
            boundsAndCancellation();
        }).get();
    }

private:
    void methodsAndStreams()
    {
        beginTest ("Opt-in HTTP preserves signed URLs, headers, methods, request bodies and non-2xx responses");
        LoopbackHttp server (LoopbackHttp::reply ("418 Tea", "answer", "X-Response: preserved\r\n"));
        auto request = httpRequest (server.address() + "/a/../signed%2fpath?token=a%2Bb&x=1&x=2");
        request.method = "PUT";
        request.body.append ("payload", 7);
        request.headers.set ("X-Request", "preserved");
        const auto response = SourceHttp::request (request);
        expect (response.error.isEmpty(), response.error);
        expectEquals (response.status, 418);
        expectEquals (response.bytes.toString(), juce::String ("answer"));
        expectEquals (response.headers["X-Response"], juce::String ("preserved"));
        const auto received = server.waitForRequest();
        expect (received.startsWith ("PUT /a/../signed%2fpath?token=a%2Bb&x=1&x=2 HTTP/"), received);
        expect (received.containsIgnoreCase ("X-Request: preserved\r\n"));
        expect (received.endsWith ("\r\n\r\npayload"));

        beginTest ("Streaming ranges begin once before writes and expose the same-origin representation");
        LoopbackHttp range (LoopbackHttp::reply ("206 Partial Content", "cde",
            "Content-Range: bytes 2-4/10\r\nContent-Location: /canonical\r\n"));
        request = httpRequest (range.address());
        request.headers.set ("Range", "bytes=2-4");
        request.headers.set ("If-Range", "\"recording\"");
        juce::MemoryBlock streamed;
        int begins = 0;
        const auto partial = SourceHttp::request (request, nullptr, {
            [&] (const SourceHttpResponse& head)
            {
                ++begins;
                expectEquals (head.status, 206);
                expectEquals (head.headers["Content-Range"], juce::String ("bytes 2-4/10"));
                return juce::String {};
            },
            [&] (const void* data, size_t size)
            {
                expectEquals (begins, 1);
                streamed.append (data, size);
                return juce::String {};
            }
        });
        expect (partial.error.isEmpty(), partial.error);
        expectEquals (begins, 1);
        expectEquals (streamed.toString(), juce::String ("cde"));
        expect (partial.bytes.isEmpty());
        expectEquals (partial.representationUrl.toString (true), range.address() + "/canonical");
        const auto rangeHeaders = range.waitForRequest();
        expect (rangeHeaders.containsIgnoreCase ("Range: bytes=2-4\r\n"));
        expect (rangeHeaders.containsIgnoreCase ("If-Range: \"recording\"\r\n"));

        beginTest ("Compressed HTTP responses decode before enforcing the response byte limit");
        juce::MemoryOutputStream packed;
        {
            juce::GZIPCompressorOutputStream gzip (&packed, 6, false, 31);
            gzip.writeText ("decoded payload", false, false, nullptr);
        }
        const auto compressedReply = [&] (juce::StreamingSocket& socket)
        {
            const auto headers = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Encoding: gzip\r\nContent-Length: "
                               + juce::String (packed.getDataSize()) + "\r\n\r\n";
            socket.write (headers.toRawUTF8(), static_cast<int> (headers.getNumBytesAsUTF8()));
            socket.write (packed.getData(), static_cast<int> (packed.getDataSize()));
        };
        LoopbackHttp compressed (compressedReply);
        const auto decoded = SourceHttp::request (httpRequest (compressed.address()));
        expect (decoded.error.isEmpty(), decoded.error);
        expectEquals (decoded.bytes.toString(), juce::String ("decoded payload"));
        LoopbackHttp compressedLimit (compressedReply);
        request = httpRequest (compressedLimit.address());
        request.maxResponseBytes = 4;
        expect (SourceHttp::request (request).error.contains ("byte limit"));

        beginTest ("HEAD has headers and a single sink begin with no body");
        LoopbackHttp head (LoopbackHttp::reply ("200 OK", {}));
        request = httpRequest (head.address());
        request.method = "HEAD";
        begins = 0;
        const auto empty = SourceHttp::request (request, nullptr, {
            [&] (const SourceHttpResponse&) { ++begins; return juce::String {}; },
            [&] (const void*, size_t) { expect (false, "HEAD produced a body"); return juce::String {}; }
        });
        expect (empty.error.isEmpty(), empty.error);
        expectEquals (begins, 1);
        expect (head.waitForRequest().startsWith ("HEAD / HTTP/"));
    }

    void redirects()
    {
        beginTest ("Cross-origin HTTP redirects keep range headers while stripping all private headers");
        LoopbackHttp destination (LoopbackHttp::reply ("200 OK", "next", "Content-Location: https://example.invalid/private\r\n"));
        LoopbackHttp redirect (LoopbackHttp::reply ("302 Found", "ignored", "Location: " + destination.address() + "/next\r\n"));
        auto request = httpRequest (redirect.address());
        for (const auto* name : { "Authorization", "Cookie", "X-Api-Key", "Referer" }) request.headers.set (name, "private");
        request.headers.set ("Accept", "audio/*");
        request.headers.set ("Range", "bytes=0-3");
        request.headers.set ("If-Range", "\"version\"");
        int begins = 0;
        const auto response = SourceHttp::request (request, nullptr, {
            [&] (const SourceHttpResponse&) { ++begins; return juce::String {}; }, {}
        });
        expect (response.error.isEmpty(), response.error);
        expectEquals (response.bytes.toString(), juce::String ("next"));
        expectEquals (begins, 1);
        expectEquals (response.representationUrl.toString (true), destination.address() + "/next");
        expect (redirect.waitForRequest().containsIgnoreCase ("Authorization: private"));
        const auto forwarded = destination.waitForRequest();
        for (const auto* name : { "Authorization:", "Cookie:", "X-Api-Key:", "Referer:" })
            expect (! forwarded.containsIgnoreCase (name), forwarded);
        expect (forwarded.containsIgnoreCase ("Accept: audio/*"));
        expect (forwarded.containsIgnoreCase ("Range: bytes=0-3"));
        expect (forwarded.containsIgnoreCase ("If-Range: \"version\""));

        beginTest ("POST to an audio CDN follows a 302 as a clean GET on both transports");
        for (const bool useCurl : { false, true })
        {
            LoopbackHttp cdn (LoopbackHttp::reply ("206 Partial Content", "song", "Content-Range: bytes 0-3/4\r\n"));
            LoopbackHttp gateway (LoopbackHttp::reply ("302 Found", "discard",
                "Location: " + cdn.address() + "/stream?sig=a%2Bb%3D#player\r\n"));
            auto audio = httpRequest (gateway.address());
            audio.allowInsecureHttp = useCurl;
            audio.method = "POST";
            audio.body.append ("private", 7);
            audio.headers.set ("Authorization", "private");
            audio.headers.set ("X-Source-Key", "private");
            audio.headers.set ("Range", "bytes=0-3");
            int streams = 0;
            const auto final = SourceHttp::request (audio, nullptr, {
                [&] (const SourceHttpResponse& head)
                {
                    ++streams;
                    expectEquals (head.status, 206);
                    return juce::String {};
                }, {}
            });
            expect (final.error.isEmpty(), final.error);
            expectEquals (streams, 1);
            expectEquals (final.bytes.toString(), juce::String ("song"));
            expect (gateway.waitForRequest().endsWith ("private"));
            const auto get = cdn.waitForRequest();
            expect (get.startsWith ("GET /stream?sig=a%2Bb%3D HTTP/") && get.containsIgnoreCase ("Range: bytes=0-3"));
            expect (! get.contains ("private") && ! get.containsIgnoreCase ("Authorization:") && ! get.containsIgnoreCase ("X-Source-Key:"));

            LoopbackHttp missing (LoopbackHttp::reply ("302 Found", "discard"));
            audio.url = juce::URL::createWithoutParsing (missing.address());
            const auto failed = SourceHttp::request (audio, nullptr, {
                [&] (const SourceHttpResponse&) { ++streams; return juce::String ("Unexpected audio response."); }, {}
            });
            expect (failed.error.isNotEmpty() && failed.bytes.isEmpty());
            expectEquals (streams, 1);
        }

        beginTest ("Cross-origin body-bearing redirects are rejected before contacting the target");
        LoopbackHttp target (LoopbackHttp::reply ("200 OK", "unexpected"));
        LoopbackHttp postRedirect (LoopbackHttp::reply ("307 Temporary Redirect", {}, "Location: " + target.address() + "\r\n"));
        request = httpRequest (postRedirect.address());
        request.method = "POST";
        request.body.append ("private", 7);
        expect (SourceHttp::request (request).error.contains ("unsupported redirect"));
        expect (target.waitForRequest().isEmpty());

        beginTest ("Same-origin redirects retain private headers and preserve or convert POST according to status");
        for (const auto preserveBody : { false, true })
        {
            SameOriginRedirect same (preserveBody ? "307 Temporary Redirect" : "303 See Other");
            request = httpRequest (same.address);
            request.method = "POST";
            request.body.append ("payload", 7);
            request.headers.set ("Authorization", "private");
            const auto resolved = SourceHttp::request (request);
            expect (resolved.error.isEmpty(), resolved.error);
            expectEquals (resolved.bytes.toString(), juce::String ("ready"));
            const auto next = same.waitForRequest();
            expect (next.startsWith (preserveBody ? "POST /next HTTP/" : "GET /next HTTP/"));
            expect (next.containsIgnoreCase ("Authorization: private"));
            expect (next.endsWith ("payload") == preserveBody);
        }

        beginTest ("Redirects to non-HTTP schemes are rejected");
        LoopbackHttp invalid (LoopbackHttp::reply ("302 Found", {}, "Location: file:///etc/hosts\r\n"));
        expect (SourceHttp::request (httpRequest (invalid.address())).error.contains ("unsupported redirect"));
    }

    void httpsRedirects()
    {
        auto* configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        configuration.protocolClasses = @[ MoonwakeRedirectOrigin.class ];
        beginTest ("Only opt-in HTTPS redirects reach HTTP and stream the final range without private headers");
        {
            LoopbackHttp cdn (LoopbackHttp::reply ("206 Partial Content", "cde", "Content-Range: bytes 2-4/10\r\n"));
            const auto path = "/audio?sig=a%2Bb%3D&x=1&x=2";
            auto request = httpRequest (cdn.address().replace ("http://", "https://") + path);
            request.headers.set ("Range", "bytes=2-4");
            request.headers.set ("If-Range", "\"recording\"");
            request.headers.set ("Authorization", "private");
            request.headers.set ("Cookie", "private");
            request.headers.set ("X-Source-Key", "private");
            int starts = 0;
            juce::MemoryBlock body;
            const auto fetch = [&]
            {
                return sourceHttp::requestWithConfiguration (request, configuration, [] { return false; }, {
                    [&] (const SourceHttpResponse& head)
                    {
                        ++starts;
                        expectEquals (head.status, 206);
                        return juce::String {};
                    },
                    [&] (const void* data, size_t size) { body.append (data, size); return juce::String {}; }
                });
            };
            request.allowInsecureHttp = false;
            const auto blocked = fetch();
            expect (blocked.status == 302 && blocked.error.isNotEmpty());
            request.allowInsecureHttp = true;
            request.rejectRedirects = true;
            const auto direct = fetch();
            expect (direct.status == 302 && direct.error.isNotEmpty());
            expectEquals (starts, 0);
            request.rejectRedirects = false;
            const auto response = fetch();
            expect (response.error.isEmpty(), response.error);
            expectEquals (starts, 1);
            expectEquals (body.toString(), juce::String ("cde"));
            expectEquals (response.representationUrl.toString (true), cdn.address() + path);
            const auto sent = cdn.waitForRequest();
            expect (sent.startsWith ("GET " + juce::String (path) + " HTTP/"), sent);
            expect (sent.containsIgnoreCase ("Range: bytes=2-4\r\n") && sent.containsIgnoreCase ("If-Range: \"recording\"\r\n"));
            expect (! sent.contains ("private"), sent);
        }

        beginTest ("HTTP and HTTPS redirects share a ten-hop limit");
        for (const auto hops : { 10, 11 })
        {
            LoopbackHttp last (LoopbackHttp::reply ("200 OK", "done"));
            auto address = last.address();
            std::vector<std::unique_ptr<LoopbackHttp>> chain;
            for (int i = 0; i < hops; ++i)
            {
                if (i == hops / 2)
                {
                    address = address.replace ("http://", "https://");
                    continue;
                }
                chain.push_back (std::make_unique<LoopbackHttp> (LoopbackHttp::reply ("302 Found", {}, "Location: " + address + "\r\n")));
                address = chain.back()->address();
            }
            const auto resolved = sourceHttp::requestWithConfiguration (httpRequest (address), configuration, [] { return false; }, {});
            if (hops == 10)
            {
                expect (resolved.error.isEmpty(), resolved.error);
                expectEquals (resolved.bytes.toString(), juce::String ("done"));
            }
            else
            {
                expect (resolved.error.isNotEmpty() && resolved.bytes.isEmpty());
                expect (last.waitForRequest().isEmpty());
            }
        }
    }

    void boundsAndCancellation()
    {
        beginTest ("HTTP enforces body limits and clears partial buffered responses");
        LoopbackHttp oversized (LoopbackHttp::reply ("200 OK", "four"));
        auto request = httpRequest (oversized.address());
        request.maxResponseBytes = 3;
        const auto response = SourceHttp::request (request);
        expect (response.error.contains ("byte limit"), response.error);
        expect (response.bytes.isEmpty());

        beginTest ("A sink rejection stops HTTP and preserves its error");
        LoopbackHttp rejected (LoopbackHttp::reply ("200 OK", "body"));
        const auto rejection = SourceHttp::request (httpRequest (rejected.address()), nullptr, {
            [] (const SourceHttpResponse&) { return juce::String ("Range rejected"); },
            [&] (const void*, size_t) { expect (false, "Rejected headers delivered body bytes"); return juce::String {}; }
        });
        expectEquals (rejection.error, juce::String ("Range rejected"));

        beginTest ("Streaming timeouts renew with received data and stop stalled transfers");
        for (const bool curl : { false, true })
        {
            LoopbackHttp slow ([] (juce::StreamingSocket& socket)
            {
                const int yes = 1;
                setsockopt (socket.getRawSocketHandle(), SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof (yes));
                const juce::String head = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 65536\r\n\r\n";
                socket.write (head.toRawUTF8(), static_cast<int> (head.getNumBytesAsUTF8()));
                const std::array<char, 8192> buffer {};
                for (int i = 0; i < 8; ++i)
                {
                    juce::Thread::sleep (60);
                    if (socket.write (buffer.data(), static_cast<int> (buffer.size())) <= 0) break;
                }
            });
            request = httpRequest (slow.address());
            request.allowInsecureHttp = curl;
            request.timeoutOnInactivity = true;
            request.timeoutMs = 300;
            size_t bytes = 0;
            SourceHttpSink sink { {}, [&] (const void*, size_t size) { bytes += size; return juce::String {}; } };
            const auto streaming = SourceHttp::request (request, nullptr, sink);
            expect (streaming.error.isEmpty(), streaming.error);
            expectEquals (static_cast<int> (bytes), 65536);
            LoopbackHttp idle ([] (juce::StreamingSocket&) { juce::Thread::sleep (300); });
            request.url = juce::URL (idle.address());
            request.timeoutMs = 80;
            expect (SourceHttp::request (request, nullptr, sink).error.contains ("timed out"));
        }

        beginTest ("A stalled HTTP response respects its deadline and either cancellation flag");
        const auto stalled = [] (juce::StreamingSocket&) { juce::Thread::sleep (250); };
        LoopbackHttp timeout (stalled);
        request = httpRequest (timeout.address());
        request.timeoutMs = 40;
        expect (SourceHttp::request (request).error.contains ("timed out"));
        for (const auto perRequest : { false, true })
        {
            LoopbackHttp server (stalled);
            request = httpRequest (server.address());
            std::atomic_bool cancelled { false };
            if (perRequest) request.cancelled = &cancelled;
            auto pending = std::async (std::launch::async, [&]
            {
                return SourceHttp::request (request, perRequest ? nullptr : &cancelled);
            });
            expect (server.waitForRequest().isNotEmpty());
            cancelled = true;
            expect (pending.wait_for (std::chrono::milliseconds (150)) == std::future_status::ready);
            expect (pending.get().error.contains ("cancelled"));
        }
    }
};

static SourceHttpTests sourceHttpTests;
}
#endif
