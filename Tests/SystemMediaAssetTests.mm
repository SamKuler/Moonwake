#include "app/RemotePlaybackService.h"
#include "audio/SystemMediaAsset_mac.h"
#include "fixtures/WavServer.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include <juce_events/juce_events.h>

namespace
{
class SystemMediaAssetTests final : public juce::UnitTest
{
public:
    SystemMediaAssetTests() : UnitTest ("SystemPlaybackAsset", "sources") {}
    void runTest() override
    {
        for (const auto mimeMode : { 0, 1, 2 })
        @autoreleasepool
        {
            beginTest ("AVAssetReader decodes exact PCM from cached ranges before the complete remote file arrives");
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            expect (root.createDirectory().wasOk());
            juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
            WavServer server (3000000);
            server.mime = mimeMode != 1;
            server.genericMime = mimeMode == 2;
            RemotePlaybackService service (root.getChildFile ("cache"));
            service.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            { resource = server.resource(); return juce::Result::ok(); });
            TrackSource remote; remote.kind = TrackSource::Kind::catalog; remote.provider = "fixture"; remote.itemId = "native";
            auto lease = service.systemReference (remote)();
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
            while (! lease->poll().ready && lease->poll().error.isEmpty()
                   && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            auto ready = lease->poll();
            expect (ready.ready, ready.error);
            if (! ready.ready) return;
            MoonwakeSystemMediaLoader* loader = [[MoonwakeSystemMediaLoader alloc] initWithStream:ready.media.stream];
            AVURLAsset* asset = [loader makeAsset];
            juce::ScopeGuard cancel { [&] { [asset cancelLoading]; [loader cancel]; lease.reset(); } };
            __block NSArray<AVAssetTrack*>* tracks;
            __block NSError* trackError;
            auto loaded = dispatch_semaphore_create (0);
            [asset loadTracksWithMediaType:AVMediaTypeAudio completionHandler:^(NSArray<AVAssetTrack*>* value, NSError* error)
            {
                tracks = value; trackError = error; dispatch_semaphore_signal (loaded);
            }];
            const auto loadResult = dispatch_semaphore_wait (loaded, dispatch_time (DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC));
            expectEquals (loadResult, static_cast<long> (0));
            if (loadResult != 0) return;
            expect (tracks.count > 0, juce::String (trackError.localizedDescription.UTF8String));
            if (tracks.count == 0) return;
            NSError* error;
            AVAssetReader* reader = [[AVAssetReader alloc] initWithAsset:asset error:&error];
            AVAssetReaderTrackOutput* output = [[AVAssetReaderTrackOutput alloc] initWithTrack:tracks[0] outputSettings:@{
                AVFormatIDKey: @(kAudioFormatLinearPCM), AVLinearPCMBitDepthKey: @32,
                AVLinearPCMIsFloatKey: @YES, AVLinearPCMIsNonInterleaved: @NO }];
            [reader addOutput:output];
            reader.timeRange = CMTimeRangeMake (kCMTimeZero, CMTimeMake (4800, 48000));
            expect ([reader startReading], juce::String (reader.error.localizedDescription.UTF8String));
            CMSampleBufferRef buffer = [output copyNextSampleBuffer];
            expect (buffer != nullptr, juce::String (reader.error.localizedDescription.UTF8String));
            if (buffer)
            {
                const auto samples = CMSampleBufferGetNumSamples (buffer);
                const auto data = CMSampleBufferGetDataBuffer (buffer);
                std::vector<float> pcm (static_cast<size_t> (samples));
                expect (samples > 0);
                expect (data != nullptr);
                if (data != nullptr)
                {
                    expectEquals (CMBlockBufferCopyDataBytes (static_cast<CMBlockBufferRef _Nonnull> (data), 0, pcm.size() * sizeof (float), pcm.data()), static_cast<OSStatus> (noErr));
                    for (size_t i = 0; i < pcm.size(); ++i)
                        expectWithinAbsoluteError (pcm[i], WavServer::sample (static_cast<int> (i)) / 32768.0f, 0.00001f);
                }
                logMessage ("Native first PCM after " + juce::String (server.bytes.load()) + " / "
                    + juce::String (static_cast<juce::int64> (server.wav.getDataSize())) + " transferred bytes.");
                expect (server.bytes < static_cast<int> (server.wav.getDataSize()) / 2);
                CFRelease (buffer);
            }
            [reader cancelReading];
        }
    }
};
SystemMediaAssetTests systemMediaAssetTests;
}
