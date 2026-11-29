#include "SourceHttp.h"

#if JUCE_MAC
 #import <Foundation/Foundation.h>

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

juce::String networkError (NSError* error)
{
    if ([error.domain isEqualToString:NSURLErrorDomain])
    {
        if (error.code == NSURLErrorTimedOut) return "The source request timed out.";
        if (error.code == NSURLErrorCancelled) return "The source request was cancelled.";
        if (error.code == NSURLErrorAppTransportSecurityRequiresSecureConnection)
            return "macOS requires an HTTPS URL for this source.";
    }
    return "The source request failed (network error "
        + juce::String (static_cast<int> (error.code)) + ").";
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
    NSURL* originalUrl;
}
@end

@implementation MoonwakeSourceHttpDelegate

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
    newRequest:(NSURLRequest*)proposed completionHandler:(void (^)(NSURLRequest*))handler
{
    juce::ignoreUnused (session);
    auto* target = nativeUrl (juce::URL::createWithoutParsing (juce::String (proposed.URL.absoluteString.UTF8String)));
    const auto sameOrigin = sameNativeOrigin (originalUrl, target);
    const auto secure = [response.URL.scheme.lowercaseString isEqualToString:@"https"];
    const auto downgrade = secure && [target.scheme.lowercaseString isEqualToString:@"http"];
    const auto safeMethod = [task.originalRequest.HTTPMethod isEqualToString:@"GET"]
                         || [task.originalRequest.HTTPMethod isEqualToString:@"HEAD"];
    if (target == nil || downgrade || ++redirectCount > 10 || (! sameOrigin && ! safeMethod))
    {
        result.error = "The source returned an unsupported redirect.";
        handler (nil);
        return;
    }

    NSMutableURLRequest* request = nil;
    if (sameOrigin)
    {
        request = [proposed mutableCopy];
    }
    else
    {
        // A fresh request keeps the previous authority's private headers and body out.
        request = [NSMutableURLRequest requestWithURL:target];
        if ([task.originalRequest.HTTPMethod isEqualToString:@"HEAD"]) request.HTTPMethod = @"HEAD";
        for (NSString* name in @[ @"Accept", @"Accept-Encoding", @"Range", @"If-Range" ])
            if (NSString* value = [task.originalRequest valueForHTTPHeaderField:name])
                [request setValue:value forHTTPHeaderField:name];
    }
    request.HTTPShouldHandleCookies = NO;
    handler (request);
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
    auto* representation = http.URL;
    if (const auto location = result.headers["Content-Location"]; location.isNotEmpty())
    {
        auto* declared = [NSURL URLWithString:nativeString (location) relativeToURL:http.URL].absoluteURL;
        if (declared != nil && sameNativeOrigin (http.URL, declared)
            && declared.user == nil && declared.password == nil && declared.fragment == nil)
            representation = declared;
    }
    result.representationUrl = juce::URL::createWithoutParsing (juce::String (representation.absoluteString.UTF8String));
    if (sink.begin) result.error = sink.begin (result);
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
        if (error != nil && result.error.isEmpty()) result.error = networkError (error);
        if (result.error.isNotEmpty()) result.bytes.reset();
        done = true;
    }
    completed.notify_one();
}

@end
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

        auto* configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        configuration.HTTPCookieStorage = nil;
        configuration.HTTPShouldSetCookies = NO;
        configuration.URLCredentialStorage = nil;
        configuration.URLCache = nil;
        configuration.timeoutIntervalForRequest = request.timeoutMs / 1000.0;
        configuration.timeoutIntervalForResource = configuration.timeoutIntervalForRequest;

        auto* delegate = [MoonwakeSourceHttpDelegate new];
        delegate->sink = std::move (sink);
        delegate->byteLimit = request.maxResponseBytes;
        delegate->originalUrl = url;
        auto* session = [NSURLSession sessionWithConfiguration:configuration delegate:delegate delegateQueue:nil];
        auto* task = [session dataTaskWithRequest:message];
        using namespace std::chrono;
        const auto deadline = steady_clock::now() + milliseconds (request.timeoutMs);
        [task resume];
        std::unique_lock lock (delegate->completionMutex);
        while (! delegate->done)
        {
            const auto now = steady_clock::now();
            const auto stopping = isCancelled();
            if (stopping || now >= deadline)
            {
                lock.unlock();
                [session invalidateAndCancel];
                lock.lock();
                delegate->completed.wait (lock, [&] { return delegate->done; });
                return failure (stopping ? "The source request was cancelled." : "The source request timed out.");
            }
            delegate->completed.wait_until (lock, (cancelled || request.cancelled) ? std::min (deadline, now + milliseconds (20)) : deadline);
        }
        auto result = std::move (delegate->result);
        lock.unlock();
        [session finishTasksAndInvalidate];
        return result;
    }
#else
    juce::ignoreUnused (request, sink);
    return failure ("HTTP music sources are unavailable on this platform.");
#endif
}
