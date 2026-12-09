#include "app/PlayerController.h"
#include "audio/ObjectScene.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/ObjectAudioProgramme.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "fixtures/WavServer.h"

#if JUCE_MAC && MOONWAKE_OBJECT_AUDIO
namespace
{
class ObjectPlaybackClockTests final : public juce::UnitTest
{
public:
    ObjectPlaybackClockTests() : UnitTest ("Object playback clock", "object-audio") {}

    void runTest() override
    {
        beginTest ("Decoder prefetch leaves the scene at the first consumed sample");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        const auto bytes = ObjectAudioFixture::movingProgramme();
        const auto file = root.getChildFile ("motion.ec3");
        expect (file.replaceWithData (bytes.getData(), bytes.getSize()));
        const auto plain = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/LocalFileVersions/ordinary.m4a");
        TrackMetadataReader metadata;
        const auto motion = metadata.read (file, false), ordinary = metadata.read (plain, false);
        if (! motion.ok || ! ordinary.ok) { expect (false, motion.error + ordinary.error); return; }

        WavServer server (4800);
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        device->addOutput ("Offline 44k", 44100);
        PlayerController player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile ("cache"));
        player.setVolume (1);
        player.importPreparedTracks ({ motion, ordinary }, "all");
        const auto await = [&] (auto condition)
        {
            const auto end = juce::Time::getMillisecondCounterHiRes() + 8000;
            while (! condition() && juce::Time::getMillisecondCounterHiRes() < end)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            const auto done = condition();
            expect (done, player.getLastStatusMessage());
            return done;
        };
        const auto ready = [&] { return ! player.getViewState().loading && player.getObjectScene().available; };
        juce::AudioBuffer<float> output (16, 256);
        const auto render = [&] (int blocks)
        {
            for (int i = 0; i < blocks; ++i)
            {
                juce::UnitTestAllocationChecker allocations (*this);
                device->renderPhysicalOutputs (output);
            }
        };
        const auto checkScene = [&] (double seconds, float left, float depth, float height, bool reset = false)
        {
            const auto scene = player.getObjectScene();
            expectWithinAbsoluteError (scene.positionSeconds, seconds, 1.0 / 44100);
            expectWithinAbsoluteError (scene.positionSeconds, player.getCurrentPositionSeconds(), 1.0 / 48000);
            if (! scene.available || scene.points.size() != 2) { expect (false, "Expected both active objects"); return; }
            expect (scene.points[0].id != scene.points[1].id);
            expect ((scene.points[0].x < .5f) != (scene.points[1].x < .5f));
            for (const auto& point : scene.points)
            {
                expectWithinAbsoluteError (point.x, point.x < 0.5f ? left : 1.0f - left, .002f);
                expectWithinAbsoluteError (point.y, depth, .002f);
                expectWithinAbsoluteError (point.z, height, .002f);
                if (reset) expect (point.trail.empty(), "A seek must discard earlier motion");
            }
        };

        expect (player.playLibraryTracks ({ motion.track.id, ordinary.track.id }));
        if (! await (ready)) return;
        checkScene (0, 0, 18.0f / 62, 0);
        render (10);
        expect (output.getMagnitude (0, 256) > 0.001f);
        checkScene (2560.0 / 48000, 15.0f / 62, 16.0f / 62, 1);
        for (const auto& point : player.getObjectScene().points) expect (! point.trail.empty());

        beginTest ("Pause freezes the consumed clock and paused seeks replace the scene and its trail");
        expect (player.setPlaying (false));
        render (1); // Acknowledge the final fade block.
        const auto stopped = player.getCurrentPositionSeconds();
        render (12);
        expectEquals (player.getCurrentPositionSeconds(), stopped);
        checkScene (stopped, 15.0f / 62, 16.0f / 62, 1);
        const auto seek = [&] (int sample)
        {
            expect (player.seekToSeconds (sample / 48000.0));
            if (player.getViewState().loading) expect (player.getObjectScene().points.empty());
            return await (ready);
        };
        if (! seek (12 * 1536 + 768)) return;
        checkScene (0.40, 15.0f / 62, 0.5f, 1, true);
        // Supersede an in-flight seek before dispatching its completion.
        expect (player.seekToSeconds (0.08));
        if (! seek (4 * 1536 + 768)) return;
        checkScene (0.144, 0, 1, 0, true);
        expect (! player.isPlaying());

        beginTest ("Changing layout and device preserves the scene on the resampled clock");
        expect (player.setOutputLayout (OutputLayout::sevenOneTwo).isEmpty());
        if (! await ([&] { return player.getViewState().outputLayout == OutputLayout::sevenOneTwo && ready(); })) return;
        checkScene (0.144, 0, 1, 0);
        expect (player.selectOutputDevice ("Offline 44k").isEmpty());
        if (! await ([&] { return std::abs (player.getViewState().audioSampleRate - 44100) < 0.01 && ready(); })) return;
        checkScene (0.144, 0, 1, 0);
        if (! seek (960)) return;
        checkScene (0.020, 0, 18.0f / 62, 0, true);
        expect (player.setPlaying (true));
        render (14);
        const auto seconds = 0.020 + 14 * 256.0 / 44100;
        // At this time the source is midway through the 512-sample ramp to top rear.
        const auto fraction = static_cast<float> ((seconds * 48000 - 3 * 1536 + 1) / 513);
        checkScene (seconds, 15.0f / 62, (31 + 15 * fraction) / 62, 1);

        beginTest ("A gapless handoff to plain audio drops objects before controller polling");
        for (int i = 0; i < 160 && player.getLengthInSeconds() > 0.3; ++i)
        {
            render (1);
            juce::Thread::sleep (1);
        }
        expectWithinAbsoluteError (player.getLengthInSeconds(), ordinary.track.durationSeconds, .001,
                                   "The PCM clock must reach the ordinary successor");
        const auto next = player.getObjectScene();
        expect (! next.available && next.points.empty(), "The successor inherited the preceding object scene");
        player.synchronizePlayback();
        const auto& queue = player.getPlaylist();
        const auto* loaded = queue.getTrack (queue.indexOfId (player.getLoadedTrackId()));
        expect (loaded && loaded->libraryId == ordinary.track.id, "The controller must follow the ordinary occurrence");

        beginTest ("Remote JOC can seek beyond retained metadata and back to the first access units");
        server.wav.reset();
        for (int i = 0; i < 44; ++i) server.wav.write (bytes.getData(), bytes.getSize());
        player.setRemotePlaybackResolver ([&server] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
        {
            r = server.resource();
            return juce::Result::ok();
        });
        TrackMetadataResult stream;
        stream.ok = true;
        stream.track.id = stream.track.title = "room-demo";
        stream.track.source.kind = TrackSource::Kind::catalog;
        stream.track.source.provider = "fixture";
        stream.track.source.itemId = stream.track.id;
        player.importPreparedTracks ({ stream }, "all");
        expect (player.playLibraryTracks ({ stream.track.id }));
        if (! await (ready)) return;
        expectWithinAbsoluteError (player.getLengthInSeconds(), 21.12, .001);
        if (! seek (38 * 23040 + 12 * 1536 + 768)) return;
        checkScene (18.64, 15.0f / 62, .5f, 1, true);
        if (! seek (4 * 1536 + 768)) return;
        checkScene (.144, 0, 1, 0, true);
        render (2);
        checkScene (.144 + 512.0 / 44100, 0, 1, 0);
    }
};

ObjectPlaybackClockTests objectPlaybackClockTests;
}
#endif
