#include "app/RemotePlaybackService.h"
#include "fixtures/WavServer.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include <juce_events/juce_events.h>
#include <future>

#if JUCE_MAC
namespace
{
bool waitForSystemMedia (const std::function<bool()>& predicate)
{
    const auto end = juce::Time::getMillisecondCounterHiRes() + 5000.0;
    while (! predicate() && juce::Time::getMillisecondCounterHiRes() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return predicate();
}
class SystemPlaybackSourceTests final : public juce::UnitTest
{
public:
    SystemPlaybackSourceTests() : UnitTest ("SystemPlaybackSource", "sources") {}
    void runTest() override
    {
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        WavServer server (3000000);
        RemotePlaybackService service (root.getChildFile ("cache"));
        service.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        { resource = server.resource(); return juce::Result::ok(); });
        TrackSource remote; remote.kind = TrackSource::Kind::catalog; remote.provider = "fixture"; remote.itemId = "original";

        beginTest ("Original media becomes ready after a small range, preserving the container and MIME type");
        auto lease = service.systemReference (remote)();
        expect (lease != nullptr);
        if (! lease) return;
        expect (waitForSystemMedia ([&] { const auto s = lease->poll(); return s.ready || s.error.isNotEmpty(); }));
        auto ready = lease->poll();
        expect (ready.ready, ready.error);
        auto stream = ready.media.stream;
        expect (stream != nullptr);
        if (! stream) return;
        expectEquals (stream->length(), static_cast<juce::int64> (server.wav.getDataSize()));
        expect (stream->mimeType().containsIgnoreCase ("wav"), stream->mimeType());
        expect (server.bytes > 0 && server.bytes < static_cast<int> (server.wav.getDataSize()) / 4);
        expect (ready.media.file == juce::File {});
        auto matchesRange = [&] (juce::int64 start)
        {
            std::array<char, 2048> bytes;
            return stream->readAt (start, bytes.data(), static_cast<int> (bytes.size())) == static_cast<int> (bytes.size())
                && std::memcmp (bytes.data(), static_cast<const char*> (server.wav.getData()) + start, bytes.size()) == 0;
        };
        expect (matchesRange (0));

        beginTest ("Seeking fetches only the distant range and reuses cached original bytes");
        expect (matchesRange (4000123));
        expect (server.bytes < static_cast<int> (server.wav.getDataSize()) / 4);
        const auto cached = server.bytes.load();
        expect (matchesRange (4000123));
        expectEquals (server.bytes.load(), cached);
        auto first = std::async (std::launch::async, [&] { return matchesRange (900135); });
        auto second = std::async (std::launch::async, [&] { return matchesRange (2000246); });
        expect (first.get()); expect (second.get());

        beginTest ("Cancelling a stalled range permits a new seek without failing the playback lease");
        const auto requestsBeforeStall = server.requests.load();
        server.hold = true;
        std::atomic_bool cancelledRead { false };
        auto stalled = std::async (std::launch::async, [&]
        {
            char byte {};
            return stream->readAt (5000123, &byte, 1, &cancelledRead);
        });
        expect (waitForSystemMedia ([&] { return server.requests.load() > requestsBeforeStall; }));
        cancelledRead = true;
        const bool cancelledPromptly = stalled.wait_for (std::chrono::seconds (2)) == std::future_status::ready;
        server.hold = false;
        expect (cancelledPromptly);
        expectEquals (stalled.get(), -1);
        expect (stream->error().isEmpty(), stream->error());
        expect (matchesRange (5000123));

        beginTest ("Releasing the playback lease cancels retained readers");
        lease.reset();
        char value {};
        expectEquals (stream->readAt (0, &value, 1), -1);
        expect (stream->error().isNotEmpty());
        ready = {}; stream.reset();

        beginTest ("Original range reads renew expired addresses without replacing or mixing the media");
        for (const bool changeVersion : { false, true })
        {
            WavServer renewing (3000000);
            renewing.canonical = true;
            renewing.expiredStatus = 403;
            std::atomic_int calls {};
            std::atomic_bool holdRenewal {};
            juce::WaitableEvent renewalStarted, releaseRenewal;
            RemotePlaybackService renewService (root.getChildFile (juce::Uuid().toString()));
            renewService.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            {
                resource = renewing.resource();
                const auto generation = calls++;
                if (generation > 0 && holdRenewal)
                {
                    renewalStarted.signal();
                    releaseRenewal.wait (5000);
                }
                resource.url = resource.url.withParameter ("generation", juce::String (generation));
                if (changeVersion && generation > 0) renewing.changed = true;
                return juce::Result::ok();
            });
            auto renewal = renewService.systemReference (remote)();
            expect (waitForSystemMedia ([&] { return renewal->poll().ready || renewal->poll().error.isNotEmpty(); }));
            const auto input = renewal->poll().media.stream;
            expect (input != nullptr);
            if (! input) continue;
            if (! changeVersion)
            {
                ++renewing.minimumGeneration;
                holdRenewal = true;
                std::atomic_bool cancelledRange {};
                auto obsolete = std::async (std::launch::async, [&]
                {
                    char byte {};
                    return input->readAt (5000021, &byte, 1, &cancelledRange);
                });
                expect (renewalStarted.wait (2000));
                cancelledRange = true;
                const auto stopped = obsolete.wait_for (std::chrono::seconds (2)) == std::future_status::ready;
                holdRenewal = false;
                releaseRenewal.signal();
                expect (stopped);
                expectEquals (obsolete.get(), -1);
                char header {};
                expectEquals (input->readAt (0, &header, 1), 1);
            }
            for (const auto offset : { 1000021, 2000033, 3000047 })
            {
                ++renewing.minimumGeneration;
                std::array<char, 32> bytes;
                const auto count = input->readAt (offset, bytes.data(), static_cast<int> (bytes.size()));
                if (changeVersion)
                {
                    expectEquals (count, -1);
                    expect (input->error().isNotEmpty());
                    break;
                }
                expectEquals (count, static_cast<int> (bytes.size()));
                expect (std::memcmp (bytes.data(), static_cast<const char*> (renewing.wav.getData()) + offset, bytes.size()) == 0);
                expectEquals (calls.load(), renewing.minimumGeneration.load() + 1);
            }
        }

        beginTest ("Concurrent cached header reads do not replenish a permanently denied range's renewal budget");
        {
            WavServer denied;
            denied.canonical = true;
            denied.expiredStatus = 401;
            std::atomic_int resolutions {};
            RemotePlaybackService denial (root.getChildFile ("denial"));
            denial.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            {
                ++resolutions;
                resource = denied.resource();
                resource.url = resource.url.withParameter ("signature", "expired");
                return juce::Result::ok();
            });
            auto deniedLease = denial.systemReference (remote)();
            expect (waitForSystemMedia ([&] { return deniedLease->poll().ready || deniedLease->poll().error.isNotEmpty(); }));
            const auto input = deniedLease->poll().media.stream;
            expect (input != nullptr);
            if (input)
            {
                std::atomic_bool finished {};
                auto cachedHeaders = std::async (std::launch::async, [&]
                {
                    char byte {};
                    while (! finished)
                    {
                        input->readAt (0, &byte, 1);
                        juce::Thread::sleep (1);
                    }
                });
                char byte {};
                expectEquals (input->readAt (1000031, &byte, 1), -1);
                finished = true;
                cachedHeaders.get();
                expectEquals (resolutions.load(), 3);
                expect (input->error().isNotEmpty());
            }
        }

        beginTest ("Native preparation keeps the existing HTTPS and local-network boundary");
        service.setResolver ([] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        { resource.url = juce::URL ("http://example.com/audio.wav"); resource.identity = "insecure"; return juce::Result::ok(); });
        auto rejected = service.systemReference (remote)();
        expect (waitForSystemMedia ([&] { return rejected->poll().error.isNotEmpty(); }));
        expect (! rejected->poll().ready);
        rejected.reset();
    }
};
SystemPlaybackSourceTests systemPlaybackSourceTests;
}
#endif
