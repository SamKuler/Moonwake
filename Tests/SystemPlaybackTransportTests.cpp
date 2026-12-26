#include "audio/SystemPlaybackTransport.h"
#if JUCE_MAC
 #include "app/RemotePlaybackService.h"
 #include "fixtures/WavServer.h"
 #include "fixtures/TemporaryDirectoryCleanup.h"
#endif

#include <limits>

namespace
{
struct MediaProbe
{
    PreparedSystemMediaStatus status;
    int opens = 0;
    int polls = 0;
    std::weak_ptr<PreparedSystemMedia> lease;
};

class TestPreparedMedia final : public PreparedSystemMedia
{
public:
    explicit TestPreparedMedia (MediaProbe& probeToUse) : probe (probeToUse) {}

    PreparedSystemMediaStatus poll() const override
    {
        ++probe.polls;
        return probe.status;
    }

private:
    MediaProbe& probe;
};

struct BackendProbe
{
    struct Open
    {
        juce::File file;
        SystemPlaybackDevice device;
        double startSeconds;
    };

    std::vector<Open> opens;
    std::vector<double> gains;
    std::vector<double> seeks;
    std::vector<bool> playingRequests;
    std::vector<SystemPlaybackDevice> deviceChanges;
    std::vector<bool> closedWithLiveMedia;
    SystemPlaybackStatus status;
    juce::String openError;
    juce::String deviceError;
    std::weak_ptr<PreparedSystemMedia>* lease = nullptr;
    int creations = 0;
    int polls = 0;

    void publishPosition (double position, double duration, bool ended = false)
    {
        status.ready = true;
        status.positionSeconds = position;
        status.durationSeconds = duration;
        status.ended = ended;
    }
};

class TestSystemPlaybackBackend final : public SystemPlaybackBackend
{
public:
    explicit TestSystemPlaybackBackend (BackendProbe& probeToUse) : probe (probeToUse)
    {
        ++probe.creations;
    }

    juce::Result open (const SystemPlaybackMedia& media, const SystemPlaybackDevice& device, double seconds) override
    {
        probe.opens.push_back ({ media.file, device, seconds });
        probe.status = {};
        return probe.openError.isEmpty() ? juce::Result::ok() : juce::Result::fail (probe.openError);
    }

    void close() override
    {
        probe.closedWithLiveMedia.push_back (probe.lease != nullptr && ! probe.lease->expired());
    }

    void setPlaying (bool playing) override
    {
        probe.playingRequests.push_back (playing);
    }

    bool seek (double seconds) override
    {
        probe.seeks.push_back (seconds);
        probe.status.ready = probe.status.ended = false;
        return true;
    }

    void setGain (double gain) override { probe.gains.push_back (gain); }

    juce::Result setDevice (const SystemPlaybackDevice& device) override
    {
        probe.deviceChanges.push_back (device);
        return probe.deviceError.isEmpty() ? juce::Result::ok() : juce::Result::fail (probe.deviceError);
    }

    SystemPlaybackStatus poll() override
    {
        ++probe.polls;
        return probe.status;
    }

private:
    BackendProbe& probe;
};

class SystemPlaybackTransportTests final : public juce::UnitTest
{
public:
    SystemPlaybackTransportTests() : juce::UnitTest ("SystemPlaybackTransport", "Audio") {}

    void runTest() override
    {
        beginsPausedAndKeepsIntentDuringPreparation();
        advancesAndEditsQueue();
        relaysFailuresAndReleasesMedia();
       #if JUCE_MAC
        triesNextMediaSource();
       #endif
        cancelsMediaPreparation();
    }

private:
    static AudioPlaybackItem preparedItem (const juce::File& file, uint64_t token, MediaProbe& probe)
    {
        AudioPlaybackItem item (file, token);
        item.openSystemMedia = [&probe]
        {
            ++probe.opens;
            auto lease = std::make_shared<TestPreparedMedia> (probe);
            probe.lease = lease;
            return lease;
        };
        return item;
    }

    static auto makeBackend (BackendProbe& probe)
    {
        return [&probe] { return std::make_unique<TestSystemPlaybackBackend> (probe); };
    }

    static juce::File mediaFile (const juce::String& name)
    {
        return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name);
    }

    void beginsPausedAndKeepsIntentDuringPreparation()
    {
        beginTest ("opens original media with the latest paused position, gain and output");
        MediaProbe media;
        BackendProbe backend;
        backend.lease = &media.lease;
        SystemPlaybackTransport transport (makeBackend (backend));
        const auto original = mediaFile ("original-media.m4a");
        const auto device = SystemPlaybackDevice { false, "test-output", "Test output" };
        const auto replacementDevice = SystemPlaybackDevice { false, "alternate-output", "Alternate output" };
        int pcmOpens = 0;
        auto item = preparedItem (mediaFile ("pcm-proxy.wav"), 14, media);
        item.openRemote = [&] (juce::AudioChannelSet) -> std::shared_ptr<PreparedAudioReader>
        {
            ++pcmOpens;
            return {};
        };
        item.knownDurationSeconds = 18.0;

        expect (transport.loadPlan ({ { item }, -1 }, {}, 0.5, 7.0));
        expect (transport.isLoaded() && ! transport.isPlaying() && transport.progress().buffering);
        expectEquals (transport.progress().positionSeconds, 7.0);
        expectEquals (transport.progress().lengthSeconds, 18.0);
        expectEquals (media.opens, 1);
        expectEquals (backend.creations, 0);
        transport.play();
        transport.poll();
        expect (transport.isPlaying() && transport.progress().buffering);
        transport.pause();
        expect (transport.seek (99.0));
        expectEquals (transport.progress().positionSeconds, 18.0);
        expect (transport.seek (11.0));
        expect (transport.setDevice (device).wasOk());
        transport.setGain (0.25);

        media.status = { true, { original, {} }, {} };
        transport.poll();
        transport.poll();
        expectEquals (pcmOpens, 0);
        expectEquals (backend.creations, 1);
        expect (backend.gains == std::vector<double> { 0.25 });
        expect (backend.playingRequests == std::vector<bool> { false });
        expect (backend.opens.size() == 1);
        if (! backend.opens.empty())
        {
            expect (backend.opens.front().file == original);
            expectEquals (backend.opens.front().startSeconds, 11.0);
            expect (! backend.opens.front().device.followsSystemDefault);
            expectEquals (backend.opens.front().device.identifier, device.identifier);
        }

        expect (transport.isLoaded() && ! transport.isPlaying() && transport.progress().buffering);
        expectEquals (transport.progress().token, item.token);
        backend.publishPosition (11.25, 20.0);
        transport.poll();
        expect (! transport.isPlaying() && ! transport.progress().buffering);
        expectEquals (transport.progress().positionSeconds, 11.25);
        expectEquals (transport.progress().lengthSeconds, 20.0);

        expect (transport.setDevice (replacementDevice).wasOk());
        expect (! backend.deviceChanges.empty());
        if (! backend.deviceChanges.empty())
            expectEquals (backend.deviceChanges.back().identifier, replacementDevice.identifier);
        transport.setGain (0.75);
        expect (backend.gains == std::vector<double> { 0.25, 0.75 });

        transport.play();
        backend.status.buffering = true;
        transport.poll();
        expect (transport.isPlaying() && transport.progress().buffering);
        expect (transport.seek (8.0));
        expect (transport.isPlaying());
        expect (backend.seeks == std::vector<double> { 8.0 });
        expect (backend.playingRequests == std::vector<bool> { false, true });

        transport.clear();
        expect (! transport.isLoaded() && ! transport.isPlaying());
        expect (backend.closedWithLiveMedia == std::vector<bool> { true });
        expect (media.lease.expired());
    }

    void advancesAndEditsQueue()
    {
        beginTest ("advances and repeats by sequence while tail edits preserve the current session");
        MediaProbe secondMedia;
        BackendProbe backend;
        SystemPlaybackTransport transport (makeBackend (backend));
        const auto first = AudioPlaybackItem { mediaFile ("first.m4a"), 10 };
        const auto second = preparedItem (mediaFile ("second.m4a"), 12, secondMedia);
        const auto third = AudioPlaybackItem { mediaFile ("third.m4a"), 15 };
        secondMedia.status = { true, { second.file, {} }, {} };
        expect (transport.loadPlan ({ { first, second, third }, 1 }, {}, 0.5, 2.0));
        expectEquals (secondMedia.opens, 0);
        const auto generation = transport.progress().generation;
        transport.play();
        backend.publishPosition (60.0, 60.0, true);
        transport.poll();
        expectEquals (transport.progress().generation, generation);
        expectEquals (transport.progress().token, second.token);
        expectEquals (transport.progress().sequence, uint64_t { 1 });
        expectEquals (secondMedia.opens, 1);
        expect (transport.isPlaying());
        transport.poll();

        backend.publishPosition (30.0, 60.0);
        transport.poll();
        const auto before = transport.progress();
        auto stale = before;
        ++stale.generation;
        expect (! transport.setUpcoming ({ third }, -1, stale));
        stale = before;
        ++stale.sequence;
        expect (! transport.setUpcoming ({ third }, -1, stale));
        stale = before;
        ++stale.token;
        expect (! transport.setUpcoming ({ third }, -1, stale));
        expect (! transport.setUpcoming ({ third }, 2, before));
        expect (transport.setUpcoming ({ third }, 0, before));
        expect (transport.progress().generation != before.generation);
        expectEquals (transport.progress().sequence, uint64_t { 0 });
        expectEquals (transport.progress().token, second.token);
        expectEquals (transport.progress().positionSeconds, before.positionSeconds);
        expect (transport.isPlaying());
        expectEquals (backend.opens.size(), size_t { 2 });
        expectEquals (backend.closedWithLiveMedia.size(), size_t { 1 });
        expect (backend.seeks.empty());

        backend.publishPosition (60.0, 60.0, true);
        transport.poll();
        expectEquals (transport.progress().token, third.token);
        expectEquals (transport.progress().sequence, uint64_t { 1 });
        backend.publishPosition (60.0, 60.0, true);
        transport.poll();
        expectEquals (transport.progress().token, second.token);
        expectEquals (transport.progress().sequence, uint64_t { 2 });
        expectEquals (secondMedia.opens, 2);
        expect (transport.isPlaying() && ! transport.progress().finished);

        expect (transport.setUpcoming ({}, -1, transport.progress()));
        transport.poll();
        backend.publishPosition (60.0, 60.0, true);
        transport.poll();
        expect (transport.progress().finished && ! transport.isPlaying());
        expect (transport.seek (8.0));
        expect (! transport.progress().finished && ! transport.isPlaying());
        expectEquals (transport.progress().positionSeconds, 8.0);
        expect (backend.seeks == std::vector<double> { 8.0 });
        transport.poll();
        expect (! transport.progress().finished);
    }

    void relaysFailuresAndReleasesMedia()
    {
        beginTest ("reports source, open and native playback failures at the current occurrence");
        MediaProbe media;
        BackendProbe backend;
        backend.lease = &media.lease;
        SystemPlaybackTransport transport (makeBackend (backend));
        const auto file = mediaFile ("original.m4a");
        const auto item = preparedItem (file, 33, media);
        const auto upcoming = AudioPlaybackItem { mediaFile ("upcoming.m4a"), 44 };
        const auto invalidPosition = std::numeric_limits<double>::infinity();
        expect (! transport.loadPlan ({ {}, -1 }, {}, 1.0));
        expect (! transport.loadPlan ({ { item }, 1 }, {}, 1.0));
        expect (! transport.loadPlan ({ { item }, -1 }, {}, 1.0, invalidPosition));
        expect (! transport.loadPlan ({ { item }, -1 }, {}, 1.0, -1.0));
        expectEquals (media.opens, 0);

        expect (transport.loadPlan ({ { item, upcoming }, -1 }, {}, 1.0));
        transport.play();
        media.status.error = "Source preparation failed";
        transport.poll();
        expect (transport.isLoaded() && ! transport.isPlaying() && transport.progress().readError);
        expect (! transport.progress().buffering);
        expectEquals (transport.progress().token, item.token);
        expectEquals (transport.error(), media.status.error);
        expect (media.lease.expired());
        expect (backend.opens.empty());

        media.status = { true, { file, {} }, {} };
        backend.openError = "Native open failed";
        expect (transport.loadPlan ({ { item, upcoming }, -1 }, {}, 1.0));
        transport.poll();
        expect (transport.progress().readError);
        expectEquals (transport.error(), backend.openError);
        expect (backend.closedWithLiveMedia == std::vector<bool> { true });
        expect (media.lease.expired());

        backend.openError.clear();
        expect (transport.loadPlan ({ { item, upcoming }, -1 }, {}, 1.0));
        transport.play();
        transport.poll();
        backend.status.error = "Native playback failed";
        transport.poll();
        expect (transport.progress().readError && ! transport.isPlaying());
        expectEquals (transport.error(), backend.status.error);
        expectEquals (transport.progress().token, item.token);
        expect (backend.closedWithLiveMedia == std::vector<bool> { true, true });
        expect (media.lease.expired());
        transport.poll();
        expectEquals (backend.opens.size(), size_t { 2 });
    }

   #if JUCE_MAC
    void triesNextMediaSource()
    {
        beginTest ("Native playback errors reopen a fresh asset at the current time and preserve playing intent");
        const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        const juce::ScopeGuard cleanup ([&] { deleteTestDirectory (directory); });
        WavServer one, two (720000);
        TrackSource track;
        track.kind = TrackSource::Kind::catalog;
        track.provider = "test";
        track.itemId = "one";
        RemotePlaybackService service (directory);
        service.setPlaybackSources ([&] (const juce::String&)
        {
            return std::vector<RemotePlaybackService::PlaybackSource> {
                { "First",  [&] (const auto&, const auto&, auto& out) { out = one.resource(); return juce::Result::ok(); } },
                { "Second", [&] (const auto&, const auto&, auto& out) { out = two.resource(); return juce::Result::ok(); } }
            };
        });
        BackendProbe backend;
        SystemPlaybackTransport transport (makeBackend (backend));
        AudioPlaybackItem item (juce::File {}, 15);
        item.openSystemMedia = service.systemReference (track);
        expect (transport.loadPlan ({ { item }, -1 }, {}, 0.7));
        transport.play();
        const auto pollUntil = [&] (const auto& done)
        {
            const auto end = juce::Time::getMillisecondCounterHiRes() + 4000;
            do
            {
                transport.poll();
                if (done()) return true;
                juce::Thread::sleep (2);
            } while (juce::Time::getMillisecondCounterHiRes() < end);
            return false;
        };
        if (! pollUntil ([&] { return backend.opens.size() == 1; })) { expect (false, transport.error()); return; }
        backend.publishPosition (3.5, 16);
        transport.poll();
        backend.status.error = "Media interrupted";
        expect (pollUntil ([&] { return backend.opens.size() == 2; }), transport.error());
        expect (two.requests > 0 && transport.error().isEmpty() && transport.isPlaying() && backend.playingRequests.back());
        expectWithinAbsoluteError (backend.opens.back().startSeconds, 3.5, 0.00001);
        backend.status.error = "Invalid container";
        expect (pollUntil ([&] { return transport.progress().readError; }));
        const auto errors = juce::StringArray::fromLines (transport.error());
        expect (backend.opens.size() == 2 && errors.size() == 2 && errors[0].contains ("First")
                && errors[0].contains ("Media interrupted") && errors[1].contains ("Second")
                && errors[1].contains ("Invalid container"), transport.error());
    }
   #endif

    void cancelsMediaPreparation()
    {
        beginTest ("replacing a pending source stops polling its lease");
        MediaProbe media;
        BackendProbe backend;
        SystemPlaybackTransport transport (makeBackend (backend));
        const auto pending = preparedItem (mediaFile ("pending.m4a"), 23, media);
        const auto local = AudioPlaybackItem { mediaFile ("local.m4a"), 24 };
        expect (transport.loadPlan ({ { pending }, -1 }, {}, 0.9));
        transport.play();
        transport.poll();
        expect (transport.loadPlan ({ { local }, -1 }, {}, 0.8, 3.5));
        expect (media.lease.expired());
        media.status = { true, { pending.file, {} }, {} };
        transport.poll();

        expectEquals (media.polls, 1);
        expect (! transport.isPlaying());
        expectEquals (transport.progress().token, local.token);
        expectEquals (transport.progress().positionSeconds, 3.5);
        expectEquals (backend.opens.size(), size_t { 1 });
        if (! backend.opens.empty())
        {
            expect (backend.opens.front().file == local.file);
            expectEquals (backend.opens.front().startSeconds, 3.5);
        }
        expect (backend.playingRequests == std::vector<bool> { false });
    }
};

static SystemPlaybackTransportTests systemPlaybackTransportTests;
}
