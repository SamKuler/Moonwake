#include "app/RemotePlaybackService.h"
#include "fixtures/WavServer.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include <juce_events/juce_events.h>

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
        RemotePlaybackService service (root.getChildFile ("cache"));
        WavServer server (48000);
        service.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        { resource = server.resource(); return juce::Result::ok(); });
        TrackSource remote; remote.kind = TrackSource::Kind::catalog; remote.provider = "fixture"; remote.itemId = "original";

        beginTest ("System preparation copies original container bytes and releases its temporary file with the lease");
        auto lease = service.systemReference (remote)();
        expect (lease != nullptr);
        if (! lease) return;
        expect (waitForSystemMedia ([&] { const auto s = lease->poll(); return s.ready || s.error.isNotEmpty(); }));
        auto ready = lease->poll();
        expect (ready.ready, ready.error);
        juce::MemoryBlock bytes;
        expect (ready.file.loadFileAsData (bytes));
        expect (bytes == juce::MemoryBlock (server.wav.getData(), server.wav.getDataSize()));
        lease.reset();
        expect (waitForSystemMedia ([&] { return ! ready.file.existsAsFile(); }));

        beginTest ("Native preparation keeps the existing HTTPS and local-network boundary");
        service.setResolver ([] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        { resource.url = juce::URL ("http://example.com/audio.wav"); resource.identity = "insecure"; return juce::Result::ok(); });
        auto rejected = service.systemReference (remote)();
        expect (waitForSystemMedia ([&] { return rejected->poll().error.isNotEmpty(); }));
        expect (! rejected->poll().ready);
        expect (! rejected->poll().file.existsAsFile());
        rejected.reset();
    }
};
SystemPlaybackSourceTests systemPlaybackSourceTests;
}
#endif
