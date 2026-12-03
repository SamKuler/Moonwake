#include "SourceCredentials.h"
#include "app/ProductIdentity.h"

#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace
{
NSMutableDictionary* queryFor (const juce::String& id)
{
    const auto service = juce::String (MoonwakeIdentity::appBundleId) + ".source-credentials";
    NSString* serviceName = [NSString stringWithUTF8String:service.toRawUTF8()];
    NSString* accountName = [NSString stringWithUTF8String:id.toRawUTF8()];
    return [@{ (__bridge NSString*) kSecClass : (__bridge NSString*) kSecClassGenericPassword,
               (__bridge NSString*) kSecAttrService : (serviceName != nil ? serviceName : @""),
               (__bridge NSString*) kSecAttrAccount : (accountName != nil ? accountName : @"") } mutableCopy];
}

juce::Result keychainResult (OSStatus status)
{
    if (status == errSecSuccess) return juce::Result::ok();
    if (status == errSecItemNotFound) return juce::Result::fail ("Source credential was not found in Keychain.");
    return juce::Result::fail ("Keychain could not access the source credential ("
                              + juce::String (static_cast<int> (status)) + ").");
}
}

juce::Result SourceCredentials::read (const juce::String& id, juce::String& password) const
{
    password.clear();
    if (id.isEmpty()) return juce::Result::fail ("Source credential ID is missing.");
    @autoreleasepool
    {
        auto* query = queryFor (id);
        query[(__bridge NSString*) kSecReturnData] = @YES;
        query[(__bridge NSString*) kSecMatchLimit] = (__bridge NSString*) kSecMatchLimitOne;
        CFTypeRef data = nullptr;
        const auto status = SecItemCopyMatching ((__bridge CFDictionaryRef) query, &data);
        if (status != errSecSuccess) return keychainResult (status);
        NSData* bytes = CFBridgingRelease (data);
        NSString* value = [[NSString alloc] initWithData:bytes encoding:NSUTF8StringEncoding];
        if (value == nil) return juce::Result::fail ("Keychain source credential contains invalid text.");
        password = juce::String (value.UTF8String);
        return juce::Result::ok();
    }
}

juce::Result SourceCredentials::write (const juce::String& id, const juce::String& password) const
{
    if (id.isEmpty()) return juce::Result::fail ("Source credential ID is missing.");
    @autoreleasepool
    {
        auto* query = queryFor (id);
        auto* data = [NSData dataWithBytes:password.toRawUTF8() length:password.getNumBytesAsUTF8()];
        auto* values = @{ (__bridge NSString*) kSecValueData : data };
        auto status = SecItemUpdate ((__bridge CFDictionaryRef) query, (__bridge CFDictionaryRef) values);
        if (status == errSecItemNotFound)
        {
            NSMutableDictionary* entry = [query mutableCopy];
            [entry addEntriesFromDictionary:values];
            status = SecItemAdd ((__bridge CFDictionaryRef) entry, nullptr);
            if (status == errSecDuplicateItem)
                status = SecItemUpdate ((__bridge CFDictionaryRef) query, (__bridge CFDictionaryRef) values);
        }
        return keychainResult (status);
    }
}

juce::Result SourceCredentials::remove (const juce::String& id) const
{
    if (id.isEmpty()) return juce::Result::fail ("Source credential ID is missing.");
    @autoreleasepool
    {
        const auto status = SecItemDelete ((__bridge CFDictionaryRef) queryFor (id));
        return keychainResult (status == errSecItemNotFound ? errSecSuccess : status);
    }
}
