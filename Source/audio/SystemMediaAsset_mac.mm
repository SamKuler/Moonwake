#include "SystemMediaAsset_mac.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <array>
#include <atomic>
#include <unordered_map>

@implementation MoonwakeSystemMediaLoader
{
    std::shared_ptr<SystemMediaStream> source;
    dispatch_queue_t queue;
    NSURL* assetURL;
    NSString* contentType;
    std::atomic_bool stopped;
    std::unordered_map<void*, std::shared_ptr<std::atomic_bool>> requests;
}
- (instancetype)initWithStream:(std::shared_ptr<SystemMediaStream>)stream
{
    if ((self = [super init]))
    {
        source = std::move (stream);
        stopped = false;
        queue = dispatch_queue_create ("com.samkuler.moonwake.media-ranges", DISPATCH_QUEUE_SERIAL);
        assetURL = [NSURL URLWithString:[NSString stringWithFormat:@"moonwake-media://%@/audio", NSUUID.UUID.UUIDString]];
        NSString* mime = [NSString stringWithUTF8String:source->mimeType().toRawUTF8()];
        UTType* type = mime.length > 0 ? [UTType typeWithMIMEType:mime] : nil;
        if (type == nil || [type isEqual:UTTypeData])
        {
            NSString* extension = [NSString stringWithUTF8String:source->fileExtension().toRawUTF8()];
            if (extension.length > 0) type = [UTType typeWithFilenameExtension:extension];
        }
        contentType = type.identifier;
    }
    return self;
}
- (AVURLAsset*)makeAsset
{
    AVURLAsset* asset = [AVURLAsset URLAssetWithURL:assetURL options:@{
        AVURLAssetReferenceRestrictionsKey: @(AVAssetReferenceRestrictionForbidAll) }];
    [asset.resourceLoader setDelegate:self queue:queue];
    return asset;
}
- (void)cancel
{
    stopped.store (true);
    dispatch_async (queue, ^{
        for (const auto& entry : self->requests) *entry.second = true;
        self->requests.clear();
    });
}
- (BOOL)resourceLoader:(AVAssetResourceLoader*)loader
    shouldWaitForLoadingOfRequestedResource:(AVAssetResourceLoadingRequest*)request
{
    (void)loader;
    if (stopped || ! [request.request.URL isEqual:assetURL]) return NO;
    auto cancelled = std::make_shared<std::atomic_bool> (false);
    requests[(__bridge void*)request] = cancelled;
    const auto stream = source;
    if (auto* info = request.contentInformationRequest)
    {
        info.contentType = contentType;
        info.contentLength = stream->length();
        info.byteRangeAccessSupported = YES;
    }
    auto* dataRequest = request.dataRequest;
    const auto offset = dataRequest ? dataRequest.currentOffset : 0;
    const auto requested = dataRequest ? dataRequest.requestedOffset : 0;
    const auto length = stream->length();
    const auto end = dataRequest
        ? (dataRequest.requestsAllDataToEndOfResource ? length
           : requested + juce::jmin (juce::jmax (juce::int64 {}, length - requested),
                                     static_cast<juce::int64> (dataRequest.requestedLength))) : 0;
    dispatch_async (dispatch_get_global_queue (QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool
        {
            auto position = offset;
            juce::String error;
            std::array<char, 65536> buffer;
            while (! self->stopped && ! *cancelled && position < end)
            {
                const auto wanted = static_cast<int> (juce::jmin (end - position, juce::int64 (buffer.size())));
                const auto count = stream->readAt (position, buffer.data(), wanted, cancelled.get());
                if (count <= 0)
                {
                    error = stream->error();
                    if (error.isEmpty()) error = "The original media ended before the requested range.";
                    break;
                }
                // NSData owns its bytes; one queued delivery per reader bounds host-side buffering.
                NSData* bytes = [NSData dataWithBytes:buffer.data() length:static_cast<NSUInteger> (count)];
                dispatch_sync (self->queue, ^{
                    if (! self->stopped && ! *cancelled) [request.dataRequest respondWithData:bytes];
                });
                position += count;
            }
            dispatch_async (self->queue, ^{
                self->requests.erase ((__bridge void*)request);
                if (self->stopped || *cancelled) return;
                if (error.isEmpty()) [request finishLoading];
                else [request finishLoadingWithError:[NSError errorWithDomain:@"MoonwakeSystemMedia" code:1
                    userInfo:@{ NSLocalizedDescriptionKey: [NSString stringWithUTF8String:error.toRawUTF8()] }]];
            });
        }
    });
    return YES;
}
- (void)resourceLoader:(AVAssetResourceLoader*)loader didCancelLoadingRequest:(AVAssetResourceLoadingRequest*)request
{
    (void)loader;
    const auto found = requests.find ((__bridge void*)request);
    if (found != requests.end()) { *found->second = true; requests.erase (found); }
}
@end
