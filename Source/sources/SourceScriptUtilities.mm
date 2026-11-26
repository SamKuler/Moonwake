#include "SourceScriptUtilities.h"
#include "SourceScriptLimits.h"
#import <CommonCrypto/CommonCryptor.h>
#import <CommonCrypto/CommonDigest.h>
#import <Security/Security.h>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <zlib.h>

namespace sourceScript
{
NSString* boundedString (JSValue* value, NSUInteger maximum)
{
    if (! value.isString) return nil;
    auto str = JSValueToStringCopy (value.context.JSGlobalContextRef, value.JSValueRef, nullptr);
    if (! str) return nil;
    NSString* text = JSStringGetLength (str) <= maximum
        ? CFBridgingRelease (JSStringCopyCFString (nullptr, str)) : nil;
    JSStringRelease (str);
    return text;
}

NSData* readBytes (JSValue* value, size_t maximum)
{
    auto ctx = value.context.JSGlobalContextRef;
    if (! value.isObject || JSValueGetTypedArrayType (ctx, value.JSValueRef, nullptr) != kJSTypedArrayTypeUint8Array)
        return nil;
    auto object = JSValueToObject (ctx, value.JSValueRef, nullptr);
    const auto length = JSObjectGetTypedArrayByteLength (ctx, object, nullptr);
    if (length > maximum) return nil;
    const auto offset = JSObjectGetTypedArrayByteOffset (ctx, object, nullptr);
    auto buffer = JSObjectGetTypedArrayBuffer (ctx, object, nullptr);
    if (! buffer) return nil;
    auto* base = static_cast<const uint8_t*> (JSObjectGetArrayBufferBytesPtr (ctx, buffer, nullptr));
    return length == 0 ? [NSData data] : base ? [NSData dataWithBytes:base + offset length:length] : nil;
}

JSValue* makeBytes (JSContext* context, NSData* bytes)
{
    if (! bytes) return nil;
    const auto ctx = context.JSGlobalContextRef;
    auto object = JSObjectMakeTypedArray (ctx, kJSTypedArrayTypeUint8Array, bytes.length, nullptr);
    if (! object) return nil;
    if (bytes.length != 0)
    {
        auto* destination = JSObjectGetTypedArrayBytesPtr (ctx, object, nullptr);
        if (! destination) return nil;
        std::memcpy (destination, bytes.bytes, bytes.length);
    }
    return [JSValue valueWithJSValueRef:object inContext:context];
}

JSValue* raise (NSString* message)
{
    auto* context = [JSContext currentContext];
    context.exception = [JSValue valueWithNewErrorFromMessage:message inContext:context];
    return nil;
}

namespace
{
NSString* hex (NSData* data)
{
    static constexpr char digits[] = "0123456789abcdef";
    const auto* bytes = static_cast<const uint8_t*> (data.bytes);
    std::string out (data.length * 2, '\0');
    for (NSUInteger i = 0; i < data.length; ++i)
    {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 15];
    }
    return [[NSString alloc] initWithBytes:out.data() length:out.size() encoding:NSASCIIStringEncoding];
}

NSData* crypt (NSData* bytes, NSString* mode, NSData* key, NSData* iv)
{
    const bool ecb = [mode isEqualToString:@"aes-128-ecb"];
    if ((! ecb && ! [mode isEqualToString:@"aes-128-cbc"]) || ! bytes || key.length != kCCKeySizeAES128
        || (! ecb && iv.length != kCCBlockSizeAES128)) return nil;
    NSMutableData* output = [NSMutableData dataWithLength:bytes.length + kCCBlockSizeAES128];
    size_t written = 0;
    auto status = CCCrypt (kCCEncrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding | (ecb ? kCCOptionECBMode : 0),
        key.bytes, key.length, ecb ? nullptr : iv.bytes, bytes.bytes, bytes.length,
        output.mutableBytes, output.length, &written);
    if (status != kCCSuccess) return nil;
    output.length = written;
    return output;
}

NSData* rsa (NSData* bytes, NSString* pem)
{
    if (! bytes || ! pem) return nil;
    NSMutableString* encoded = [NSMutableString string];
    for (NSString* line in [pem componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet])
        if (! [line hasPrefix:@"-----"]) [encoded appendString:line];
    auto* data = [[NSData alloc] initWithBase64EncodedString:encoded options:0];
    if (! data) return nil;
    NSDictionary* attrs = @{ (__bridge id) kSecAttrKeyType: (__bridge id) kSecAttrKeyTypeRSA,
                             (__bridge id) kSecAttrKeyClass: (__bridge id) kSecAttrKeyClassPublic };
    auto key = SecKeyCreateWithData ((__bridge CFDataRef) data, (__bridge CFDictionaryRef) attrs, nullptr);
    if (! key) return nil;
    const auto algorithm = kSecKeyAlgorithmRSAEncryptionPKCS1;
    NSData* result = nil;
    if (SecKeyIsAlgorithmSupported (key, kSecKeyOperationTypeEncrypt, algorithm))
        result = CFBridgingRelease (SecKeyCreateEncryptedData (key, algorithm, (__bridge CFDataRef) bytes, nullptr));
    CFRelease (key);
    return result;
}

NSData* zlibData (NSData* input, bool expand)
{
    if (! input) return nil;
    z_stream stream {};
    stream.next_in = const_cast<Bytef*> (static_cast<const Bytef*> (input.bytes));
    stream.avail_in = static_cast<uInt> (input.length);
    const auto initial = expand ? inflateInit (&stream) : deflateInit (&stream, Z_DEFAULT_COMPRESSION);
    if (initial != Z_OK) return nil;
    NSMutableData* output = [NSMutableData data];
    std::array<Bytef, 32768> chunk;
    int status;
    do
    {
        stream.next_out = chunk.data();
        stream.avail_out = static_cast<uInt> (chunk.size());
        status = expand ? ::inflate (&stream, Z_NO_FLUSH) : ::deflate (&stream, Z_FINISH);
        size_t length = chunk.size() - stream.avail_out;
        if (length > sourceScriptLimits::inflated - output.length) { status = Z_MEM_ERROR; break; }
        [output appendBytes:chunk.data() length:length];
    } while (status == Z_OK);
    const bool complete = status == Z_STREAM_END && stream.avail_in == 0;
    if (expand) inflateEnd (&stream); else deflateEnd (&stream);
    return complete ? output : nil;
}
}

NSDictionary* utilityFunctions()
{
    using namespace sourceScriptLimits;
    return @{
        @"encode": ^JSValue* (JSValue* input, JSValue* format)
        {
            auto* text = boundedString (input, inflated);
            auto* encoding = boundedString (format, 16);
            if (! text) return raise (@"Expected bounded text.");
            NSData* data = nil;
            if ([encoding isEqualToString:@"utf8"]) data = [text dataUsingEncoding:NSUTF8StringEncoding];
            else if ([encoding isEqualToString:@"base64"]) data = [[NSData alloc] initWithBase64EncodedString:text options:0];
            else if ([encoding isEqualToString:@"hex"])
            {
                if (text.length % 2) return raise (@"Invalid hex length.");
                auto* converted = [NSMutableData dataWithLength:text.length / 2];
                auto* target = static_cast<uint8_t*> (converted.mutableBytes);
                for (NSUInteger i = 0; i < text.length; ++i)
                {
                    auto digit = [text characterAtIndex:i];
                    int n = digit >= '0' && digit <= '9' ? digit - '0' : (digit | 32) - 'a' + 10;
                    if (n < 0 || n > 15 || (digit > '9' && (digit | 32) < 'a') || digit < '0')
                        return raise (@"Invalid hex digit.");
                    if (i % 2) target[i / 2] |= n; else target[i / 2] = static_cast<uint8_t> (n << 4);
                }
                data = converted;
            }
            if (! data || data.length > inflated) return raise (@"Invalid encoding or byte limit.");
            return makeBytes ([JSContext currentContext], data);
        },
        @"decode": ^id (JSValue* input, JSValue* format)
        {
            auto* bytes = readBytes (input, inflated);
            auto* encoding = boundedString (format, 16);
            if (! bytes) return raise (@"Expected bounded bytes.");
            if ([encoding isEqualToString:@"hex"]) return hex (bytes);
            if ([encoding isEqualToString:@"base64"]) return [bytes base64EncodedStringWithOptions:0];
            if ([encoding isEqualToString:@"utf8"])
            {
                auto* text = [[NSString alloc] initWithData:bytes encoding:NSUTF8StringEncoding];
                if (text) return text;
            }
            return raise (@"Unsupported encoding or invalid UTF-8.");
        },
        @"aes": ^JSValue* (JSValue* input, JSValue* mode, JSValue* key, JSValue* iv)
        {
            auto* result = crypt (readBytes (input, json), boundedString (mode, 32),
                                  readBytes (key, 32), readBytes (iv, 16));
            return result ? makeBytes ([JSContext currentContext], result) : raise (@"Invalid AES input, mode, key or IV.");
        },
        @"md5": ^id (JSValue* input)
        {
            auto* bytes = readBytes (input, json);
            if (! bytes) return raise (@"Invalid MD5 input.");
            unsigned char digest[CC_MD5_DIGEST_LENGTH];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            CC_MD5 (bytes.bytes, static_cast<CC_LONG> (bytes.length), digest);
#pragma clang diagnostic pop
            return hex ([NSData dataWithBytes:digest length:sizeof digest]);
        },
        @"random": ^JSValue* (JSValue* length)
        {
            const auto n = length.toDouble;
            if (! length.isNumber || ! std::isfinite (n) || std::trunc (n) != n || n < 0 || n > json)
                return raise (@"Invalid random byte count.");
            auto* data = [NSMutableData dataWithLength:static_cast<NSUInteger> (n)];
            if (data.length && SecRandomCopyBytes (kSecRandomDefault, data.length, data.mutableBytes) != errSecSuccess)
                return raise (@"Could not generate random bytes.");
            return makeBytes ([JSContext currentContext], data);
        },
        @"rsa": ^JSValue* (JSValue* input, JSValue* key)
        {
            auto* data = rsa (readBytes (input, 16384), boundedString (key, 32768));
            return data ? makeBytes ([JSContext currentContext], data) : raise (@"Invalid RSA public key or message size.");
        },
        @"zlib": ^JSValue* (JSValue* input, bool expand)
        {
            auto* data = zlibData (readBytes (input, inflated), expand);
            return data ? makeBytes ([JSContext currentContext], data) : raise (@"Invalid zlib stream or 16 MiB output limit.");
        }
    };
}
}
