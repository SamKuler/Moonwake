#include "app/SystemNowPlayingService.h"
#include "ui/CurrentArtwork.h"

namespace
{
class SystemNowPlayingProjectionTests final : public juce::UnitTest
{
public:
    SystemNowPlayingProjectionTests() : UnitTest ("SystemNowPlayingProjection", "media") {}
    void runTest() override
    {
        beginTest ("Automatic selection favours active playback and preserves a useful reason when no session is readable");
        {
            using Status = SystemPlayerStatus;
            expect (SystemPlayers::prefer (Status::playing, Status::paused));
            expect (! SystemPlayers::prefer (Status::paused, Status::playing));
            expect (! SystemPlayers::prefer (Status::playing, Status::playing));
            expect (SystemPlayers::prefer (Status::permissionRequired, Status::notRunning));
            expect (! SystemPlayers::prefer (Status::notRunning, Status::denied));
            expect (SystemPlayers::prefer (Status::paused, Status::permissionRequired));

            SystemNowPlayingProjection projection;
            SystemPlayerUpdate update;
            update.fields.set ("bundleIdentifier", "public.player");
            update.fields.set ("title", "Song");
            update.fields.set ("playing", true);
            update.diagnostics = { Status::noSession, Status::playing };
            const auto media = projection.apply (update);
            expect (media->hasMedia() && media->playing && media->diagnostics.session == Status::noSession
                    && media->diagnostics.publicPlayer == Status::playing);
            update.fields.clear();
            update.diagnostics = { Status::timedOut, Status::permissionRequired };
            const auto blocked = projection.apply (update);
            expect (! blocked->hasMedia() && ! blocked->supports (SystemMediaCommand::togglePlayback)
                    && blocked->diagnostics.session == Status::timedOut
                    && blocked->diagnostics.publicPlayer == Status::permissionRequired);
            expect (blocked->sampledAtSeconds >= media->sampledAtSeconds);
        }

        beginTest ("A command is discarded if that capability disappears after the user clicked");
        {
            struct ReadOnly final : SystemPlayerAdapter
            {
                std::atomic<bool> lockControls { false };
                std::atomic<int> sent { 0 };
                void reset() override {}
                SystemPlayerUpdate read (const juce::String&) override
                {
                    SystemPlayerUpdate update;
                    update.fields.set ("bundleIdentifier", "player");
                    update.fields.set ("title", "Song");
                    update.fields.set ("prohibitsPlayPause", lockControls.load());
                    update.fields.set ("prohibitsSkip", true);
                    update.fields.set ("durationMicros", 10000000);
                    update.fields.set ("prohibitsSeek", false);
                    return update;
                }
                bool send (const SystemNowPlayingSnapshot&, SystemMediaCommand, double) override
                {
                    ++sent;
                    return true;
                }
            };
            auto fake = std::make_unique<ReadOnly>();
            auto* probe = fake.get();
            SystemNowPlayingService service (std::move (fake));
            service.setEnabled (true);
            for (int i = 0; i < 400 && ! service.snapshot()->hasMedia(); ++i) juce::Thread::sleep (5);
            const auto active = service.snapshot();
            expect (active->canPlayPause && active->canSeek && ! active->canSkip);
            expect (! service.sendCommand (SystemMediaCommand::next));
            probe->lockControls = true;
            expect (service.sendCommand (SystemMediaCommand::togglePlayback));
            for (int i = 0; i < 400 && service.snapshot()->canPlayPause; ++i) juce::Thread::sleep (5);
            expect (! service.snapshot()->canPlayPause && probe->sent == 0);
            expect (! service.sendCommand (SystemMediaCommand::togglePlayback));
        }

        beginTest ("Only the selected session can receive commands and a stale seek cannot cross a track change");
        {
            struct FakePlayer final : SystemPlayerAdapter
            {
                juce::WaitableEvent dispatched, allowReturn;
                std::atomic<int> token { 1 }, resetCount { 0 }, seeks { 0 };
                void reset() override { ++resetCount; }
                SystemPlayerUpdate read (const juce::String& player) override
                {
                    SystemPlayerUpdate update;
                    update.fields.set ("bundleIdentifier", player);
                    update.fields.set ("title", juce::String (token.load()));
                    update.fields.set ("durationMicros", 10000000);
                    return update;
                }
                bool send (const SystemNowPlayingSnapshot&, SystemMediaCommand command, double position) override
                {
                    if (command == SystemMediaCommand::seek && position >= 0 && ++seeks == 1)
                    {
                        // Queue the stale seek before this send returns. The worker
                        // must read the new track before dispatching another command.
                        dispatched.signal();
                        return allowReturn.wait (2000);
                    }
                    return true;
                }
            };
            auto fake = std::make_unique<FakePlayer>();
            auto* probe = fake.get();
            SystemNowPlayingService service (std::move (fake));
            const auto waitFor = [&] (const auto& source, const auto& title)
            {
                for (int i = 0; i < 400; ++i)
                {
                    const auto state = service.snapshot();
                    if (state->source == source && state->title == title) return true;
                    juce::Thread::sleep (5);
                }
                return false;
            };
            service.selectPlayer ("first");
            service.setEnabled (true);
            expect (waitFor ("first", "1"));
            const auto old = service.snapshot();
            expect (! service.sendCommand (SystemMediaCommand::toggleShuffle));
            expect (service.seekTo (8, old->identity) && probe->dispatched.wait (2000));
            probe->token = 2;
            expect (service.seekTo (4, old->identity));
            probe->allowReturn.signal();
            expect (waitFor ("first", "2"));
            expectEquals (probe->seeks.load(), 1);
            service.selectPlayer ("second");
            expect (! service.seekTo (6, old->identity));
            expect (waitFor ("second", "2") && probe->resetCount >= 2);
            service.setEnabled (false);
            expect (! service.snapshot()->hasMedia() && ! service.sendCommand (SystemMediaCommand::next));
        }
        const auto event = [] (const juce::var& payload, bool diff)
        {
            return SystemPlayerUpdate { payload.getDynamicObject()->getProperties(), diff, {} };
        };
        beginTest ("A player without elapsed time stays untimed until it supplies a position, including zero");
        {
            SystemNowPlayingProjection clock;
            auto state = clock.apply (event (juce::JSON::parse (
                R"({"bundleIdentifier":"player","title":"Song","playing":true})"), false));
            expect (state->playing && ! state->hasPosition);
            expectWithinAbsoluteError (state->positionAt (state->sampledAtSeconds + 2), 0.0, 0.001);
            state = clock.apply (event (juce::JSON::parse (R"({"elapsedTimeMicros":0})"), true));
            expect (state->hasPosition);
            expectWithinAbsoluteError (state->positionAt (state->sampledAtSeconds + 2), 2.0, 0.001);
            state = clock.apply (event (juce::JSON::parse (R"({"title":"Next song"})"), true));
            expect (! state->hasPosition && state->playing);
        }
        beginTest ("A seek with no new timestamp cannot inherit the age of the old position");
        {
            SystemNowPlayingProjection clock;
            clock.apply (event (juce::JSON::parse (
                R"({"bundleIdentifier":"player","title":"Song","playing":true,"elapsedTimeMicros":1000000,"timestampEpochMicros":1000000})"), false));
            const auto seek = clock.apply (event (juce::JSON::parse (R"({"elapsedTimeMicros":3500000})"), true));
            expectWithinAbsoluteError (seek->positionSeconds, 3.5, 0.001);
            expectWithinAbsoluteError (seek->positionAt (seek->sampledAtSeconds + 0.5), 4.0, 0.001);
        }
        juce::Image image (juce::Image::RGB, 16, 8, true);
        image.clear (image.getBounds(), juce::Colours::red);
        juce::MemoryOutputStream bytes;
        const bool encoded = juce::PNGImageFormat().writeImageToStream (image, bytes);
        for (const auto* key : { "uniqueIdentifier", "contentItemIdentifier" })
        {
            beginTest ("Sparse title corrections reuse the current cover with " + juce::String (key));
            expect (encoded);
            if (! encoded) return;
            SystemNowPlayingProjection projection;
            auto payload = juce::JSON::parse (R"({"bundleIdentifier":"player.a","title":"Working title"})");
            payload.getDynamicObject()->setProperty (key, "one");
            payload.getDynamicObject()->setProperty ("artworkData", juce::var (bytes.getData(), bytes.getDataSize()));
            const auto initial = projection.apply (event (payload, false));
            expect (initial && initial->artwork.isValid());
            if (! initial) continue;
            const auto corrected = projection.apply (event (juce::JSON::parse (R"({"title":"Final title"})"), true));
            expect (corrected && corrected->identity == initial->identity && corrected->artwork == initial->artwork);
            if (! corrected) continue;
            CurrentArtwork artwork ([] (const auto&, bool&) { return juce::Image {}; });
            juce::Image blur;
            juce::String title;
            artwork.onChange = [&] (const auto&, const auto& name, const PreparedArtwork& result) { title = name; blur = result.ambience; };
            artwork.setImage (initial->identity, initial->title, initial->artwork);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000;
            while (blur.isNull() && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            const auto prepared = blur;
            artwork.setImage (corrected->identity, corrected->title, corrected->artwork);
            expect (blur.isValid() && blur == prepared && title == "Final title");

            auto changed = juce::JSON::parse ("{}");
            changed.getDynamicObject()->setProperty (key, "two");
            const auto replacement = projection.apply (event (changed, true));
            expect (replacement && replacement->identity != corrected->identity && replacement->artwork.isNull());
            const auto late = projection.apply (event (payload, true));
            expect (late && late->artwork.isValid());
            const auto cleared = projection.apply (event (juce::JSON::parse (R"({"artworkData":null})"), true));
            expect (cleared && cleared->artwork.isNull());
            projection.apply (event (payload, false));
            const auto otherPlayer = projection.apply (event (juce::JSON::parse (R"({"bundleIdentifier":"player.b","title":"Final title"})"), true));
            expect (otherPlayer && otherPlayer->artwork.isNull());
        }
        beginTest ("Metadata-only players invalidate artwork when a different track is reported");
        SystemNowPlayingProjection projection;
        auto initial = juce::JSON::parse (R"({"bundleIdentifier":"player","title":"One","artist":"Artist"})");
        initial.getDynamicObject()->setProperty ("artworkData", juce::var (bytes.getData(), bytes.getDataSize()));
        const auto first = projection.apply (event (initial, false));
        const auto transport = projection.apply (event (juce::JSON::parse (R"({"playing":true})"), true));
        expect (first && transport && first->artwork.isValid() && transport->artwork == first->artwork);
        const auto next = projection.apply (event (juce::JSON::parse (R"({"title":"Two"})"), true));
        expect (next && next->artwork.isNull() && next->identity != first->identity);
    }
};
static SystemNowPlayingProjectionTests systemNowPlayingProjectionTests;
}
