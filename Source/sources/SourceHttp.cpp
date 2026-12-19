#include "SourceHttp.h"

#if JUCE_MAC
 #import <Foundation/Foundation.h>
 #import <CFNetwork/CFNetwork.h>
 #include <curl/curl.h>

 #include <chrono>
 #include <condition_variable>
 #include <mutex>
#endif

namespace
{
bool hasHttpAuthority (const juce::String& text, bool allowQuery)
{
    const auto separator = text.indexOf ("://");
    if (separator < 0 || text.containsAnyOf ("#\r\n\t \\") || (! allowQuery && text.containsChar ('?')))
        return false;
    const auto scheme = text.substring (0, separator);
    if (! scheme.equalsIgnoreCase ("http") && ! scheme.equalsIgnoreCase ("https"))
        return false;
    const auto authority = text.substring (separator + 3).upToFirstOccurrenceOf ("/", false, false)
                                                       .upToFirstOccurrenceOf ("?", false, false);
    return authority.isNotEmpty() && ! authority.containsChar ('@');
}

SourceHttpResponse failure (juce::String message)
{
    SourceHttpResponse response;
    response.error = std::move (message);
    return response;
}

#if JUCE_MAC
NSString* nativeString (const juce::String& value)
{
    return [NSString stringWithUTF8String:value.toRawUTF8()];
}

NSURL* nativeUrl (const juce::URL& value, bool allowQuery = true)
{
    const auto text = value.toString (true);
    if (value.getAnchorString().isNotEmpty() || ! hasHttpAuthority (text, allowQuery)) return nil;
    auto* components = [NSURLComponents componentsWithString:nativeString (text)];
    if (components.host.length == 0 || components.user != nil || components.password != nil
        || components.fragment != nil || (components.port != nil
            && (components.port.integerValue < 1 || components.port.integerValue > 65535)))
        return nil;
    return components.URL;
}

NSInteger effectivePort (NSURL* url)
{
    if (url.port != nil) return url.port.integerValue;
    return [url.scheme.lowercaseString isEqualToString:@"https"] ? 443 : 80;
}

bool sameNativeOrigin (NSURL* a, NSURL* b)
{
    NSString* scheme = b.scheme;
    NSString* host = b.host;
    return a != nil && b != nil && scheme != nil && host != nil
        && [a.scheme caseInsensitiveCompare:scheme] == NSOrderedSame
        && [a.host caseInsensitiveCompare:host] == NSOrderedSame
        && effectivePort (a) == effectivePort (b);
}

bool transportUnavailable (NSError* error)
{
    if (! [error.domain isEqualToString:NSURLErrorDomain]) return false;
    switch (error.code)
    {
        case NSURLErrorTimedOut:
        case NSURLErrorCannotFindHost:
        case NSURLErrorCannotConnectToHost:
        case NSURLErrorNetworkConnectionLost:
        case NSURLErrorNotConnectedToInternet:
            return true;
        default: return false;
    }
}

juce::String networkError (NSError* error)
{
    if ([error.domain isEqualToString:NSURLErrorDomain])
    {
        if (error.code == NSURLErrorTimedOut) return "The source request timed out.";
        if (error.code == NSURLErrorCancelled) return "The source request was cancelled.";
        if (error.code == NSURLErrorAppTransportSecurityRequiresSecureConnection)
            return "macOS requires an HTTPS URL for this request.";
    }
    return "The source request failed (network error "
        + juce::String (static_cast<int> (error.code)) + ").";
}

bool redirectStatus (int code)
{
    return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
}

juce::String redirectFailure (int status, const char* reason)
{
    return "The source returned an unsupported redirect (HTTP " + juce::String (status) + "). " + reason;
}

NSMutableURLRequest* approvedRedirect (NSURLRequest* original, NSURL* originalUrl, NSURL* from,
                                      NSURLRequest* proposed, int status, int& redirectCount, juce::String& error)
{
    const auto reject = [&] (const char* reason) -> NSMutableURLRequest*
    {
        error = redirectFailure (status, reason);
        return nil;
    };
    if (! proposed.URL) return reject ("The destination is invalid.");
    // Fragments are client-side only. Preserve the encoded path and signed query as supplied.
    const auto text = juce::String (proposed.URL.absoluteString.UTF8String).upToFirstOccurrenceOf ("#", false, false);
    auto* target = nativeUrl (juce::URL::createWithoutParsing (text));
    if (! target) return reject ("The destination is invalid.");
    if ([from.scheme.lowercaseString isEqualToString:@"https"] && [target.scheme.lowercaseString isEqualToString:@"http"])
        return reject ("An HTTPS request cannot continue over HTTP.");
    if (++redirectCount > 10) return reject ("The source redirected more than ten times.");
    const auto sameOrigin = sameNativeOrigin (originalUrl, target);
    // A POST can become a GET. Only the outgoing retrieval request may cross origins.
    const bool retrieval = [proposed.HTTPMethod isEqualToString:@"GET"] || [proposed.HTTPMethod isEqualToString:@"HEAD"];
    if (! sameOrigin && ! retrieval) return reject ("The request body cannot be sent to another server.");
    NSMutableURLRequest* next = nil;
    if (sameOrigin) next = [proposed mutableCopy];
    else
    {
        next = [NSMutableURLRequest requestWithURL:target];
        if ([proposed.HTTPMethod isEqualToString:@"HEAD"]) next.HTTPMethod = @"HEAD";
        for (NSString* name in @[ @"Accept", @"Accept-Encoding", @"Range", @"If-Range" ])
            if (NSString* value = [original valueForHTTPHeaderField:name]) [next setValue:value forHTTPHeaderField:name];
    }
    next.URL = target;
    next.HTTPShouldHandleCookies = NO;
    return next;
}

void setRepresentationUrl (SourceHttpResponse& result, NSURL* effective)
{
    auto* representation = effective;
    if (const auto location = result.headers["Content-Location"]; location.isNotEmpty())
    {
        auto* declared = [NSURL URLWithString:nativeString (location) relativeToURL:effective].absoluteURL;
        if (declared != nil && sameNativeOrigin (effective, declared)
            && declared.user == nil && declared.password == nil && declared.fragment == nil)
            representation = declared;
    }
    result.representationUrl = juce::URL::createWithoutParsing (juce::String (representation.absoluteString.UTF8String));
}

bool containsHeaderBreak (const juce::String& text)
{
    return text.containsAnyOf ("\r\n");
}

bool validToken (const juce::String& text)
{
    return text.isNotEmpty()
        && text.containsOnly ("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz!#$%&'*+-.^`_|~");
}
#endif
}

#if JUCE_MAC
@interface MoonwakeSourceHttpDelegate : NSObject<NSURLSessionDataDelegate>
{
@public
    std::mutex completionMutex;
    std::condition_variable completed;
    bool done;
    SourceHttpResponse result;
    size_t byteLimit, bytesReceived;
    SourceHttpSink sink;
    int redirectCount;
    bool rejectRedirects;
    NSURL* originalUrl;
}
@end

@implementation MoonwakeSourceHttpDelegate

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
    newRequest:(NSURLRequest*)proposed completionHandler:(void (^)(NSURLRequest*))handler
{
    juce::ignoreUnused (session);
    const int status = static_cast<int> (response.statusCode);
    if (rejectRedirects) result.error = redirectFailure (status, "This request requires a direct connection.");
    handler (rejectRedirects ? nil : approvedRedirect (task.originalRequest, originalUrl, response.URL, proposed,
                                                       status, redirectCount, result.error));
}

- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)task
    didReceiveResponse:(NSURLResponse*)response
    completionHandler:(void (^)(NSURLSessionResponseDisposition))handler
{
    juce::ignoreUnused (session, task);
    if (! [response isKindOfClass:[NSHTTPURLResponse class]])
    {
        result.error = "The source did not return an HTTP response.";
        handler (NSURLSessionResponseCancel);
        return;
    }
    auto* http = static_cast<NSHTTPURLResponse*> (response);
    result.status = static_cast<int> (http.statusCode);
    for (NSString* key in http.allHeaderFields)
    {
        auto* value = [http.allHeaderFields[key] description];
        result.headers.set (juce::String (key.UTF8String), juce::String (value.UTF8String));
    }
    if (redirectStatus (result.status) && result.error.isEmpty())
        result.error = redirectFailure (result.status, "The source supplied no usable Location header.");
    setRepresentationUrl (result, http.URL);
    if (result.error.isEmpty() && sink.begin) result.error = sink.begin (result);
    handler (result.error.isEmpty() ? NSURLSessionResponseAllow : NSURLSessionResponseCancel);
}

- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)task didReceiveData:(NSData*)data
{
    juce::ignoreUnused (session);
    if (result.error.isNotEmpty()) return;
    if (data.length > byteLimit - bytesReceived)
    {
        result.error = "The source response exceeded its byte limit.";
        [task cancel];
        return;
    }
    bytesReceived += data.length;
    if (sink.write)
    {
        result.error = sink.write (data.bytes, data.length);
        if (result.error.isNotEmpty()) [task cancel];
    }
    else result.bytes.append (data.bytes, data.length);
}

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error
{
    juce::ignoreUnused (session, task);
    {
        const std::lock_guard lock (completionMutex);
        if (error != nil && result.error.isEmpty())
        {
            result.error = networkError (error);
            result.transportUnavailable = transportUnavailable (error);
        }
        if (result.error.isNotEmpty()) result.bytes.reset();
        done = true;
    }
    completed.notify_one();
}

@end

namespace
{
struct HttpDeadline
{
    using Clock = std::chrono::steady_clock;
    std::chrono::milliseconds timeout;
    std::atomic<Clock::time_point> expiry { Clock::now() + timeout };
    void renew() { expiry = Clock::now() + timeout; }
};
using HttpCancellation = std::function<bool()>;

SourceHttpResponse nativeRequest (const SourceHttpRequest& request, NSURLRequest* message,
                                  NSURL* originalUrl, int redirectCount, const HttpDeadline& deadline,
                                  const HttpCancellation& isCancelled, SourceHttpSink sink)
{
    auto* configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    configuration.HTTPCookieStorage = nil;
    configuration.HTTPShouldSetCookies = NO;
    configuration.URLCredentialStorage = nil;
    configuration.URLCache = nil;
    configuration.timeoutIntervalForRequest = std::max (0.001, std::chrono::duration<double> (deadline.expiry.load() - std::chrono::steady_clock::now()).count());
    if (! request.timeoutOnInactivity)
        configuration.timeoutIntervalForResource = configuration.timeoutIntervalForRequest;

    auto* delegate = [MoonwakeSourceHttpDelegate new];
    delegate->sink = std::move (sink);
    delegate->byteLimit = request.maxResponseBytes;
    delegate->originalUrl = originalUrl;
    delegate->redirectCount = redirectCount;
    delegate->rejectRedirects = request.rejectRedirects;
    auto* session = [NSURLSession sessionWithConfiguration:configuration delegate:delegate delegateQueue:nil];
    auto* task = [session dataTaskWithRequest:message];
    using namespace std::chrono;
    [task resume];
    std::unique_lock lock (delegate->completionMutex);
    while (! delegate->done)
    {
        const auto now = steady_clock::now();
        const auto stopping = isCancelled();
        if (stopping || now >= deadline.expiry.load())
        {
            lock.unlock();
            [session invalidateAndCancel];
            lock.lock();
            delegate->completed.wait (lock, [&] { return delegate->done; });
            auto result = failure (stopping ? "The source request was cancelled." : "The source request timed out.");
            // Keep an HTTP rejection authoritative even when its body stalls.
            result.transportUnavailable = ! stopping && delegate->result.status < 300;
            return result;
        }
        delegate->completed.wait_until (lock, std::min (deadline.expiry.load(), now + milliseconds (20)));
    }
    auto result = std::move (delegate->result);
    lock.unlock();
    [session finishTasksAndInvalidate];
    return result;
}

juce::String applySystemProxy (CURL* handle, NSURL* url)
{
    NSDictionary* settings = CFBridgingRelease (CFNetworkCopySystemProxySettings());
    if (settings == nil) return "Unable to read the macOS system proxy settings.";
    // curl's environment proxy variables must not override macOS proxy selection or exceptions.
    curl_easy_setopt (handle, CURLOPT_PROXY, "");
    curl_easy_setopt (handle, CURLOPT_NOPROXY, "");
    NSArray* proxies = CFBridgingRelease (CFNetworkCopyProxiesForURL ((__bridge CFURLRef) url,
                                                                     (__bridge CFDictionaryRef) settings));
    if (proxies.count == 0) return "Unable to resolve the macOS system proxy for this source.";
    NSDictionary* proxy = proxies[0];
    NSString* type = proxy[(__bridge NSString*) kCFProxyTypeKey];
    if ([type isEqualToString:(__bridge NSString*) kCFProxyTypeNone])
    {
        if ([settings[(__bridge NSString*) kCFNetworkProxiesProxyAutoDiscoveryEnable] boolValue])
            return "HTTP sources cannot use automatic proxy discovery. Use an HTTPS source or a manual system proxy.";
        return {};
    }
    if ([type isEqualToString:(__bridge NSString*) kCFProxyTypeAutoConfigurationURL]
        || [type isEqualToString:(__bridge NSString*) kCFProxyTypeAutoConfigurationJavaScript])
        return "HTTP sources cannot use the system automatic proxy configuration (PAC). Use an HTTPS source or a manual system proxy.";
    const auto socks = [type isEqualToString:(__bridge NSString*) kCFProxyTypeSOCKS];
    const auto tunnel = [type isEqualToString:(__bridge NSString*) kCFProxyTypeHTTPS];
    if (! socks && ! tunnel && ! [type isEqualToString:(__bridge NSString*) kCFProxyTypeHTTP])
        return "The system proxy type is unsupported for HTTP sources. Use an HTTPS source or an HTTP/SOCKS system proxy.";
    NSString* host = proxy[(__bridge NSString*) kCFProxyHostNameKey];
    NSNumber* port = proxy[(__bridge NSString*) kCFProxyPortNumberKey];
    curl_easy_setopt (handle, CURLOPT_PROXY, host.UTF8String);
    curl_easy_setopt (handle, CURLOPT_PROXYPORT, port.longValue);
    curl_easy_setopt (handle, CURLOPT_PROXYTYPE, static_cast<long> (socks ? CURLPROXY_SOCKS5_HOSTNAME : CURLPROXY_HTTP));
    curl_easy_setopt (handle, CURLOPT_HTTPPROXYTUNNEL, tunnel ? 1L : 0L);
    curl_easy_setopt (handle, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
    if (NSString* user = proxy[(__bridge NSString*) kCFProxyUsernameKey])
        curl_easy_setopt (handle, CURLOPT_PROXYUSERNAME, user.UTF8String);
    if (NSString* password = proxy[(__bridge NSString*) kCFProxyPasswordKey])
        curl_easy_setopt (handle, CURLOPT_PROXYPASSWORD, password.UTF8String);
    return {};
}

struct CurlResponse
{
    SourceHttpResponse result;
    const SourceHttpSink& sink;
    NSURL* url;
    size_t byteLimit;
    size_t bytesReceived = 0;
    bool headersComplete = false;
    bool redirect = false;

    static size_t header (char* data, size_t size, size_t count, void* context)
    {
        auto& self = *static_cast<CurlResponse*> (context);
        const auto length = size * count;
        const auto line = juce::String::fromUTF8 (data, static_cast<int> (length)).trimEnd();
        if (line.startsWith ("HTTP/"))
        {
            self.result.status = line.fromFirstOccurrenceOf (" ", false, false).getIntValue();
            self.result.headers.clear();
            self.headersComplete = false;
        }
        else if (line.isEmpty() && ! self.headersComplete && self.result.status >= 200)
        {
            self.headersComplete = true;
            const auto status = self.result.status;
            self.redirect = redirectStatus (status);
            if (self.redirect) return 0; // Inspect each redirect before contacting its next authority.
            setRepresentationUrl (self.result, self.url);
            if (self.sink.begin) self.result.error = self.sink.begin (self.result);
            if (self.result.error.isNotEmpty()) return 0;
        }
        else if (! self.headersComplete && line.containsChar (':'))
            self.result.headers.set (line.upToFirstOccurrenceOf (":", false, false),
                                     line.fromFirstOccurrenceOf (":", false, false).trim());
        return length;
    }

    static size_t write (char* data, size_t size, size_t count, void* context)
    {
        auto& self = *static_cast<CurlResponse*> (context);
        const auto length = size * count;
        if (length > self.byteLimit - self.bytesReceived)
            self.result.error = "The source response exceeded its byte limit.";
        else
        {
            self.bytesReceived += length;
            if (self.sink.write) self.result.error = self.sink.write (data, length);
            else self.result.bytes.append (data, length);
        }
        return self.result.error.isEmpty() ? length : 0;
    }
};

SourceHttpResponse plainHttpRequest (const SourceHttpRequest& request, NSURLRequest* original,
                                    const HttpDeadline& deadline, const HttpCancellation& isCancelled, SourceHttpSink sink)
{
    static const auto initialised = curl_global_init (CURL_GLOBAL_DEFAULT);
    if (initialised != CURLE_OK) return failure ("Unable to initialise HTTP source transport.");
    NSURLRequest* message = original;
    int redirectCount = 0;
    for (;;)
    {
        if (isCancelled()) return failure ("The source request was cancelled.");
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds> (deadline.expiry.load() - std::chrono::steady_clock::now()).count();
        if (remaining <= 0) return failure ("The source request timed out.");
        if ([message.URL.scheme.lowercaseString isEqualToString:@"https"])
            return nativeRequest (request, message, original.URL, redirectCount, deadline, isCancelled, std::move (sink));
        const std::unique_ptr<CURL, decltype (&curl_easy_cleanup)> handle (curl_easy_init(), curl_easy_cleanup);
        const std::unique_ptr<CURLM, decltype (&curl_multi_cleanup)> multi (curl_multi_init(), curl_multi_cleanup);
        if (! handle || ! multi) return failure ("Unable to initialise HTTP source transport.");
        if (const auto error = applySystemProxy (handle.get(), message.URL); error.isNotEmpty()) return failure (error);
        CurlResponse response { {}, sink, message.URL, request.maxResponseBytes };
        curl_easy_setopt (handle.get(), CURLOPT_URL, message.URL.absoluteString.UTF8String);
        curl_easy_setopt (handle.get(), CURLOPT_PROTOCOLS_STR, "http");
        curl_easy_setopt (handle.get(), CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt (handle.get(), CURLOPT_PATH_AS_IS, 1L);
        curl_easy_setopt (handle.get(), CURLOPT_NOSIGNAL, 1L);
        if (! request.timeoutOnInactivity)
            curl_easy_setopt (handle.get(), CURLOPT_TIMEOUT_MS, static_cast<long> (remaining));
        curl_easy_setopt (handle.get(), CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt (handle.get(), CURLOPT_HEADERFUNCTION, CurlResponse::header);
        curl_easy_setopt (handle.get(), CURLOPT_HEADERDATA, &response);
        curl_easy_setopt (handle.get(), CURLOPT_WRITEFUNCTION, CurlResponse::write);
        curl_easy_setopt (handle.get(), CURLOPT_WRITEDATA, &response);
        if (message.HTTPBody != nil)
        {
            curl_easy_setopt (handle.get(), CURLOPT_POSTFIELDS, message.HTTPBody.bytes);
            curl_easy_setopt (handle.get(), CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t> (message.HTTPBody.length));
        }
        curl_easy_setopt (handle.get(), CURLOPT_CUSTOMREQUEST, message.HTTPMethod.UTF8String);
        if ([message.HTTPMethod isEqualToString:@"HEAD"]) curl_easy_setopt (handle.get(), CURLOPT_NOBODY, 1L);
        curl_slist* headers = nullptr;
        for (NSString* name in message.allHTTPHeaderFields)
        {
            NSString* value = message.allHTTPHeaderFields[name];
            NSString* line = value.length == 0 ? [name stringByAppendingString:@";"]
                                               : [NSString stringWithFormat:@"%@: %@", name, value];
            headers = curl_slist_append (headers, line.UTF8String);
        }
        const std::unique_ptr<curl_slist, decltype (&curl_slist_free_all)> ownedHeaders (headers, curl_slist_free_all);
        curl_easy_setopt (handle.get(), CURLOPT_HTTPHEADER, headers);
        auto multiStatus = curl_multi_add_handle (multi.get(), handle.get());
        int running = 0;
        CURLcode transferStatus = CURLE_OK;
        while (multiStatus == CURLM_OK)
        {
            if (isCancelled()) { response.result.error = "The source request was cancelled."; break; }
            if (std::chrono::steady_clock::now() >= deadline.expiry.load()) { response.result.error = "The source request timed out."; break; }
            multiStatus = curl_multi_perform (multi.get(), &running);
            if (multiStatus != CURLM_OK || running == 0) break;
            multiStatus = curl_multi_poll (multi.get(), nullptr, 0, 20, nullptr);
        }
        int messages = 0;
        while (auto* completion = curl_multi_info_read (multi.get(), &messages))
            if (completion->msg == CURLMSG_DONE) transferStatus = completion->data.result;
        curl_multi_remove_handle (multi.get(), handle.get());
        if (response.result.error.isEmpty() && ! response.redirect)
        {
            if (transferStatus == CURLE_OPERATION_TIMEDOUT) response.result.error = "The source request timed out.";
            else if (multiStatus != CURLM_OK || transferStatus != CURLE_OK)
                response.result.error = "The source request failed (HTTP transport error " + juce::String (static_cast<int> (transferStatus)) + ").";
        }
        if (response.result.error.isNotEmpty()) { response.result.bytes.reset(); return std::move (response.result); }
        if (! response.redirect) return std::move (response.result);
        const auto status = response.result.status;
        if (request.rejectRedirects) return failure (redirectFailure (status, "This request requires a direct connection."));
        const auto location = response.result.headers["Location"];
        if (location.isEmpty()) return failure (redirectFailure (status, "The source supplied no usable Location header."));
        NSMutableURLRequest* proposed = [message mutableCopy];
        auto* destination = [NSURL URLWithString:nativeString (location) relativeToURL:message.URL].absoluteURL;
        if (! destination) return failure (redirectFailure (status, "The destination is invalid."));
        proposed.URL = destination;
        if (((status == 301 || status == 302) && [message.HTTPMethod isEqualToString:@"POST"])
            || (status == 303 && ! [message.HTTPMethod isEqualToString:@"HEAD"]))
        {
            proposed.HTTPMethod = @"GET";
            proposed.HTTPBody = nil;
            [proposed setValue:nil forHTTPHeaderField:@"Content-Length"];
            [proposed setValue:nil forHTTPHeaderField:@"Content-Type"];
            [proposed setValue:nil forHTTPHeaderField:@"Transfer-Encoding"];
        }
        message = approvedRedirect (original, original.URL, message.URL, proposed, status, redirectCount, response.result.error);
        if (message == nil) return failure (response.result.error);
    }
}
}

#endif

bool SourceHttp::isHttpUrl (const juce::URL& url, bool allowQuery)
{
#if JUCE_MAC
    @autoreleasepool { return nativeUrl (url, allowQuery) != nil; }
#else
    return url.getAnchorString().isEmpty() && hasHttpAuthority (url.toString (true), allowQuery);
#endif
}

bool SourceHttp::sameOrigin (const juce::URL& a, const juce::URL& b)
{
#if JUCE_MAC
    @autoreleasepool { return sameNativeOrigin (nativeUrl (a), nativeUrl (b)); }
#else
    const auto port = [] (const juce::URL& url)
    {
        if (url.getPort() != 0) return url.getPort();
        return url.getScheme().equalsIgnoreCase ("https") ? 443 : 80;
    };
    return isHttpUrl (a) && isHttpUrl (b) && a.getScheme().equalsIgnoreCase (b.getScheme())
        && a.getDomain().equalsIgnoreCase (b.getDomain()) && port (a) == port (b);
#endif
}

SourceHttpResponse SourceHttp::request (const SourceHttpRequest& request, const std::atomic_bool* cancelled, SourceHttpSink sink)
{
    const auto isCancelled = [&] { return (cancelled && cancelled->load()) || (request.cancelled && request.cancelled->load()); };
    if (isCancelled()) return failure ("The source request was cancelled.");
#if JUCE_MAC
    @autoreleasepool
    {
        auto* url = nativeUrl (request.url);
        if (url == nil || ! validToken (request.method) || request.timeoutMs <= 0)
            return failure ("Invalid HTTP source request.");
        auto* message = [NSMutableURLRequest requestWithURL:url];
        message.HTTPMethod = nativeString (request.method);
        message.HTTPShouldHandleCookies = NO;
        if (! request.body.isEmpty())
            message.HTTPBody = [NSData dataWithBytes:request.body.getData() length:request.body.getSize()];
        const auto& keys = request.headers.getAllKeys();
        const auto& values = request.headers.getAllValues();
        for (int index = 0; index < keys.size(); ++index)
        {
            if (! validToken (keys[index]) || containsHeaderBreak (values[index]))
                return failure ("Invalid HTTP source request header.");
            [message setValue:nativeString (values[index]) forHTTPHeaderField:nativeString (keys[index])];
        }

        HttpDeadline deadline { std::chrono::milliseconds (request.timeoutMs) };
        if (request.timeoutOnInactivity)
        {
            if (! sink.write) return failure ("Streaming timeouts require a response sink.");
            message.timeoutInterval = request.timeoutMs / 1000.0;
            sink.begin = [&deadline, begin = std::move (sink.begin)] (const SourceHttpResponse& head)
            {
                deadline.renew();
                return begin ? begin (head) : juce::String {};
            };
            sink.write = [&deadline, write = std::move (sink.write)] (const void* data, size_t size)
            {
                deadline.renew();
                return write (data, size);
            };
        }
        if (request.allowInsecureHttp && [url.scheme.lowercaseString isEqualToString:@"http"])
            return plainHttpRequest (request, message, deadline, isCancelled, std::move (sink));
        return nativeRequest (request, message, url, 0, deadline, isCancelled, std::move (sink));
    }
#else
    juce::ignoreUnused (request, sink);
    return failure ("HTTP music sources are unavailable on this platform.");
#endif
}
