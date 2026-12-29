#include "app/PlayerController.h"
#include "audio/ObjectAudioReader.h"
#include "audio/AppleSpatialMixer.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "fixtures/WavServer.h"
#include "fixtures/ObjectAudioProgramme.h"

#if JUCE_MAC
namespace
{
class ObjectAudioPlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return { { "synthetic-input", "Offline fixture", 2, false } }; }
};

bool await (const std::function<bool()>& done)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 8000;
    while (! done() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return done();
}

class ObjectAudioPlaybackTests final : public juce::UnitTest
{
public:
    ObjectAudioPlaybackTests() : UnitTest ("Object audio playback", "object-audio") {}
    void runTest() override
    {
        beginTest ("Programme metadata identifies the source before speaker rendering");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        juce::MemoryOutputStream frame, programme;
        expect (juce::Base64::convertFromBase64 (frame, ObjectAudioFixture::frameBase64));
        for (int n = 0; n < 20; ++n) programme.write (frame.getData(), frame.getDataSize());
        auto file = root.getChildFile ("bed.ec3");
        expect (file.replaceWithData (programme.getData(), programme.getDataSize()));
        const auto local = TrackMetadataReader().read (file, false);
        expect (local.ok, local.error);
        expectEquals (local.track.formatName, juce::String ("E-AC-3 JOC"));
        expectEquals (local.track.channelCount, 5);
        expectWithinAbsoluteError (local.track.durationSeconds, 30720.0 / 48000.0, 1.0e-8);

#if MOONWAKE_OOA_HAS_916
        testWideAndHeightOutput (root);
#endif
        testLocalFileReplacement (root);
        testRepeatedSoundtrack (root);
        testOutputPreparationOrder (root, frame);

        WavServer server (4800);
        const juce::MemoryBlock ordinary (server.wav.getData(), server.wav.getDataSize());
        server.wav.reset();
        server.wav.write (programme.getData(), programme.getDataSize());
        testProgrammeReopen (root, server);
        for (bool remote : { false, true })
        {
            beginTest (remote ? "Remote range cache to physical output" : "Local library to physical output");
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            device->addOutput ("Offline 44k", 44100);
            auto scanner = fixtureScanner (root);
            ObjectAudioPlayer player (std::move (backend), scanner, root.getChildFile ("covers"), root.getChildFile ("cache"));
            const auto presets = root.getChildFile (remote ? "remote-presets" : "local-presets");
            expect (presets.createDirectory().wasOk());
            expect (player.loadState (presets.getChildFile ("state.xml"), presets.getChildFile ("plugins.xml")));
            if (! insertGain (player)) continue;
            player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            { resource = server.resource(); return juce::Result::ok(); });
            auto track = local;
            if (remote)
            {
                track.track.file = juce::File {};
                track.track.formatName.clear();
                track.track.sampleRate = 0;
                track.track.channelCount = 0;
                track.track.source.kind = TrackSource::Kind::catalog;
                track.track.source.provider = "fixture";
                track.track.source.itemId = "room";
            }
            player.importPreparedTracks ({ track }, "all");
            expect (player.playLibraryTracks ({ track.track.id }));
            if (! expectReady (player)) continue;
            using Kind = PlayerController::PresetKind;
            expect (player.savePreset (Kind::listening, "Stereo reference").wasOk());
            const auto stereoPreset = player.getActiveListeningPresetId();
            for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo, OutputLayout::sevenOneFour })
            {
                const auto target = toAudioChannelSet (layout);
                const auto width = target.size();
                expect (player.setOutputLayout (layout).isEmpty());
                if (! await ([&] { return player.getViewState().outputLayout == layout; }))
                { expect (false, player.getLastStatusMessage()); break; }
                if (auto* effect = player.getEffectPluginForEditor (0))
                {
                    expectEquals (effect->getTotalNumInputChannels(), width);
                    expectEquals (effect->getTotalNumOutputChannels(), width);
                    expect (effect->getBusesLayout().getMainInputChannelSet() == target);
                    expect (effect->getBusesLayout().getMainOutputChannelSet() == target);
                }
                else expect (false, "Expected the native gain fixture after output preparation.");
                if (remote)
                {
                    const auto* catalog = player.getLibrary().getTrack (track.track.id);
                    expect (catalog && catalog->channelCount == 5 && juce::approximatelyEqual (catalog->sampleRate, 48000.0));
                    const auto view = player.getViewState();
                    expectEquals (view.selectedTrackChannelCount, 5);
                    expectWithinAbsoluteError (view.selectedTrackSampleRate, 48000.0, 0.001);
                }
                expect (player.seekToSeconds (4099.0 / 48000));
                if (! expectReady (player)) break;
                player.setVolume (1);
                std::vector<int> ports;
                for (int i = 0; i < width; ++i) ports.push_back (15 - i);
                expect (player.setOutputRouting (ports).isEmpty());
                const auto topRearRight = target.getChannelIndexForType (juce::AudioChannelSet::topRearRight);
                const auto mixedChannel = topRearRight >= 0 ? topRearRight : width - 1;
                const auto mixedRole = target.getTypeOfChannel (mixedChannel);
                expect (player.setOutputChannelMix (mixedRole, 0.5f, false, false));
                expect (player.setPlaying (true));
                juce::AudioFormatManager formats;
                formats.registerBasicFormats();
                auto ref = ObjectAudio::open (formats, file.createInputStream(), target);
                if (! ref.reader) { expect (false, ref.error); break; }
                juce::AudioBuffer<float> physical (16, 256), expected (width, 256);
                float delta = 0, peak = 0, mixedPeak = 0;
                for (int block = 0; block < 10; ++block)
                {
                    {
                        juce::UnitTestAllocationChecker allocations (*this);
                        device->renderPhysicalOutputs (physical);
                    }
                    if (block < 6) continue;
                    expect (ref.reader->read (&expected, 0, 256, 4099 + block * 256, true, true));
                    for (int i = 0; i < 16; ++i)
                    {
                        const int ch = 15 - i;
                        for (int n = 0; n < 256; ++n)
                        {
                            const auto sample = ch < width ? expected.getSample (ch, n) * 0.5f * (ch == mixedChannel ? 0.5f : 1.0f) : 0;
                            peak = std::max (peak, std::abs (sample));
                            if (ch == mixedChannel) mixedPeak = std::max (mixedPeak, std::abs (sample));
                            delta = std::max (delta, std::abs (physical.getSample (i, n) - sample));
                        }
                    }
                }
                expect (peak > 0.001f, "Rendered bed is silent.");
                expect (mixedPeak > 0.001f, "The channel-mix check needs an audible source channel.");
                expectWithinAbsoluteError (delta, 0.0f, 0.00002f, "Physical PCM differs at " + toString (layout));
                player.resetOutputChannelMix();
                expect (player.setPlaying (false));
            }
            const auto old = player.getViewState().outputLayout;
            expect (player.setOutputLayout (OutputLayout::quad).isEmpty());
            expect (await ([&] { return player.getLastStatusMessage().containsIgnoreCase ("unsupported"); }));
            expect (player.getViewState().outputLayout == old);
            expect (player.takeAudioOutputError().isNotEmpty(), "A failed async layout change must reach the player notification");
            expect (player.takeAudioOutputError().isEmpty());
            const auto position = player.getCurrentPositionSeconds();
            std::optional<bool> applied;
            expect (player.applyPreset (Kind::listening, stereoPreset, [&] (bool ok, const juce::String& message)
            { expect (ok, message); applied = ok; }).wasOk());
            expect (await ([&] { return applied.has_value(); }));
            expect (applied.value_or (false) && ! player.isPresetApplyRunning());
            expect (player.getViewState().outputLayout == OutputLayout::stereo);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 1.0 / 48000);

            expect (player.selectOutputDevice ("Offline 44k").isEmpty());
            expect (await ([&] { return std::abs (player.getViewState().audioSampleRate - 44100.0) < 0.01; }), player.getLastStatusMessage());
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 1.0 / 44100);
            expect (player.setPlaying (true));
            juce::AudioBuffer<float> converted (2, 256);
            device->render (converted);
            expect (converted.getMagnitude (0, 256) > 0.001f);
            expect (player.setPlaying (false));

            expect (player.selectSystemDefaultOutput().isEmpty());
            expect (await ([&] { return std::abs (player.getViewState().audioSampleRate - 48000.0) < 0.01; }));
            device->changeSystemDefault ("Offline 44k");
            player.synchronizePlayback();
            expect (await ([&] { return std::abs (player.getViewState().audioSampleRate - 44100.0) < 0.01; }));
            expect (! player.isPlaying());
        }
        beginTest ("A playing Listening preset delivers the first stereo block on device reattachment");
        {
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            ObjectAudioPlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile ("preset-cache"));
            auto dir = root.getChildFile ("playing-presets");
            expect (dir.createDirectory().wasOk());
            expect (player.loadState (dir.getChildFile ("state.xml"), dir.getChildFile ("plugins.xml")));
            using Kind = PlayerController::PresetKind;
            expect (player.savePreset (Kind::listening, "Stereo").wasOk());
            const auto stereo = player.getActiveListeningPresetId();
            expect (player.setOutputLayout (OutputLayout::quad).isEmpty());
            expect (player.savePreset (Kind::listening, "Quad").wasOk());
            const auto quad = player.getActiveListeningPresetId();
            expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());
            player.importPreparedTracks ({ local }, "all");
            expect (player.playLibraryTracks ({ local.track.id }));
            if (expectReady (player))
            {
                player.setVolume (1);
                juce::AudioBuffer<float> physical (16, 256), first (16, 256), reference (2, 512);
                for (int i = 0; i < 8; ++i) device->renderPhysicalOutputs (physical);
                expect (physical.getMagnitude (0, 256) > 0.001f && player.isPlaying());
                std::optional<bool> applied;
                const auto apply = [&] (const juce::String& id)
                {
                    applied.reset();
                    expect (player.applyPreset (Kind::listening, id, [&] (bool ok, const juce::String&) { applied = ok; }).wasOk());
                    return await ([&] { return applied.has_value(); }) && *applied;
                };
                expect (! apply (quad));
                expect (player.isPlaying() && player.getViewState().outputLayout == OutputLayout::fiveOne);
                device->renderPhysicalOutputs (physical);
                expect (physical.getMagnitude (0, 256) > 0.001f);
                const auto position = static_cast<juce::int64> (std::llround (48000 * player.getCurrentPositionSeconds()));
                first.clear();
                device->captureOnNextAttachment = &first;
                expect (apply (stereo), player.getLastStatusMessage());
                expect (device->captureOnNextAttachment == nullptr && player.isPlaying());
                device->captureOnNextAttachment = nullptr;
                device->renderPhysicalOutputs (physical);
                juce::AudioFormatManager formats;
                formats.registerBasicFormats();
                auto ref = ObjectAudio::open (formats, file, juce::AudioChannelSet::stereo());
                if (ref.reader && ref.reader->read (&reference, 0, 512, position, true, true))
                {
                    expect (reference.getMagnitude (0, 256) > 0.001f && reference.getMagnitude (256, 256) > 0.001f);
                    float delta = 0;
                    for (int ch = 0; ch < 2; ++ch)
                        for (int n = 0; n < 256; ++n)
                        {
                            delta = std::max (delta, std::abs (first.getSample (ch, n) - reference.getSample (ch, n)));
                            delta = std::max (delta, std::abs (physical.getSample (ch, n) - reference.getSample (ch, n + 256)));
                        }
                    expectWithinAbsoluteError (delta, 0.0f, 2.0e-5f);
                }
                else expect (false, "Could not render the independent stereo reference.");
            }
        }
        enum class Selection { changedProvider, unrelatedProvider, sameRepresentation, rotatedCredential };
        for (const bool pending : {false, true})
        {
            for (const auto selection : { Selection::changedProvider, Selection::unrelatedProvider, Selection::sameRepresentation, Selection::rotatedCredential })
            {
                const bool changed = selection == Selection::changedProvider;
                beginTest (juce::String (pending ? "A suspended pending seek" : "A suspended published occurrence")
                    + (selection == Selection::rotatedCredential ? " retains its SHA when credentials rotate on the same URL"
                       : changed ? " follows an explicit provider change from JOC to WAV"
                       : selection == Selection::unrelatedProvider ? " retains its SHA across another provider's edit"
                                                                   : " retains its SHA on an ordinary reopen"));
                WavServer replacement (changed ? 96000 : 0);
                if (! changed)
                {
                    juce::MemoryOutputStream other;
                    juce::Base64::convertFromBase64 (other, ObjectAudioFixture::nextFrameBase64);
                    replacement.wav.reset();
                    for (int n = 0; n < 20; ++n) replacement.wav.write (other.getData(), other.getDataSize());
                }
                if (selection == Selection::rotatedCredential)
                {
                    replacement.alternate.replaceAll (replacement.wav.getData(), replacement.wav.getDataSize());
                    replacement.wav.reset();
                    replacement.wav.write (programme.getData(), programme.getDataSize());
                }
                std::atomic_bool useReplacement {};
                ObjectAudioPlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"),
                                          root.getChildFile (juce::Uuid().toString()));
                const auto resolve = [&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
                {
                    const bool newer = useReplacement.load();
                    if (selection == Selection::rotatedCredential)
                    {
                        resource = replacement.resource();
                        resource.url = resource.url.withParameter ("signature", newer ? "renewed" : "original");
                        replacement.changed = replacement.alternateAudio = newer;
                    }
                    else
                    {
                        resource = (newer ? replacement : server).resource();
                        resource.version = newer ? "replacement" : "original";
                    }
                    return juce::Result::ok();
                };
                player.setRemotePlaybackResolver (resolve);
                auto entry = catalogTrack ("held");
                player.importPreparedTracks ({entry}, "all");
                expect (player.playLibraryTracks ({entry.track.id}));
                if (! expectReady (player)) continue;
                if (pending) expect (player.seekToSeconds (0.125));
                expect (player.selectAudioInput ("synthetic-input").isEmpty());
                useReplacement = true;
                if (selection == Selection::changedProvider || selection == Selection::unrelatedProvider)
                    player.setRemotePlaybackResolver (resolve, [changed] (const TrackSource& source)
                    { return source.provider == (changed ? "fixture" : "other-provider"); });
                expect (player.selectAudioInput ({}).isEmpty());
                expect (await ([&] { return ! player.getViewState().loading; }));
                if (changed)
                {
                    expect (player.isPlaying() && player.getViewState().remotePlaybackError.isEmpty(), player.getLastStatusMessage());
                    expectWithinAbsoluteError (player.getLengthInSeconds(), 2.0, 1.0e-8);
                    if (pending) expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 0.125, 1.0 / 48000);
                }
                else
                    expect (! player.isPlaying() && player.getViewState().remotePlaybackError.contains ("changed"), player.getLastStatusMessage());
            }
        }
        beginTest ("A cursor rejects changed payload bytes before decoding the indexed group");
        {
            juce::MemoryOutputStream other;
            juce::Base64::convertFromBase64 (other, ObjectAudioFixture::nextFrameBase64);
            juce::MemoryBlock bytes;
            for (int i = 0; i < 256; ++i) bytes.append (frame.getData(), frame.getDataSize());
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            juce::String diagnostic;
            auto active = ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (bytes, false),
                juce::AudioChannelSet::stereo(), {}, [&] (juce::String e) { diagnostic = e; });
            if (active.reader && frame.getDataSize() == other.getDataSize())
            {
                for (int i = 150; i < 256; ++i)
                    std::memcpy (static_cast<char*> (bytes.getData()) + static_cast<size_t> (i) * frame.getDataSize(),
                                 other.getData(), other.getDataSize());
                juce::AudioBuffer<float> block (2, 512);
                expect (! active.reader->read (&block, 0, 512, 220 * 1536, true, true));
                expect (diagnostic.contains ("representation changed"), diagnostic);
            }
            else expect (false, active.error);
        }
        beginTest ("A prepared output crosses a gapless boundary before controller polling");
        {
            WavServer plain (96000);
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            ObjectAudioPlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile ("gapless-cache"));
            player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            { resource = plain.resource(); return juce::Result::ok(); });
            auto next = catalogTrack ("ordinary");
            next.track.formatName = "WAV";
            expectEquals (next.track.channelCount, 0);
            player.importPreparedTracks ({local, next}, "all");
            expect (player.playLibraryTracks ({local.track.id, next.track.id}));
            if (expectReady (player))
            {
                expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());
                juce::AudioBuffer<float> block (16, 256);
                for (int i = 0; i < 360 && player.getLengthInSeconds() < 1; ++i)
                { device->renderPhysicalOutputs (block); juce::Thread::sleep (1); }
                expectWithinAbsoluteError (player.getLengthInSeconds(), 2.0, 1.0e-8);
                expect (await ([&] { return player.getViewState().outputLayout == OutputLayout::fiveOne; }), player.getLastStatusMessage());
                expectWithinAbsoluteError (player.getLengthInSeconds(), 2.0, 1.0e-8);
                for (int i = 0; i < 8; ++i) device->renderPhysicalOutputs (block);
                player.synchronizePlayback();
                const auto* successor = player.getLibrary().getTrack (next.track.id);
                expect (successor && successor->channelCount == 1 && juce::approximatelyEqual (successor->sampleRate, 48000.0));
                expectEquals (player.getViewState().selectedTrackChannelCount, 1);
                expect (block.getMagnitude (2, 0, 256) > 0.01f, "The mono successor must reach the centre channel.");
                expectWithinAbsoluteError (block.getMagnitude (0, 0, 256), 0.0f, 1.0e-8f);
            }
        }
        enum class Reopen { followDefault, changedWave, changedScene, selectNewSource, selectInactiveSource };
        for (const auto scenario : { Reopen::followDefault, Reopen::changedWave, Reopen::changedScene, Reopen::selectNewSource, Reopen::selectInactiveSource })
        {
            const bool change = scenario != Reopen::followDefault;
            beginTest (scenario == Reopen::selectInactiveSource ? "Changing the provider quality invalidates a dormant observed presentation"
                       : scenario == Reopen::selectNewSource ? "Selecting a new catalog source admits a newly verified ordinary presentation"
                       : scenario == Reopen::changedScene ? "A seek rejects a different JOC programme of the same length"
                       : change ? "A seek rejects replacement content for an unlabelled catalog occurrence"
                                : "Default output follows the same occurrence after an intervening seek");
            WavServer plain (scenario == Reopen::selectInactiveSource ? 96000 : 30720);
            if (scenario == Reopen::changedScene)
            {
                juce::MemoryOutputStream other;
                juce::Base64::convertFromBase64 (other, ObjectAudioFixture::nextFrameBase64);
                plain.wav.reset();
                for (int i = 0; i < 20; ++i) plain.wav.write (other.getData(), other.getDataSize());
            }
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            device->addOutput ("Offline 44k", 44100);
            ObjectAudioPlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile (juce::Uuid().toString()));
            std::atomic_int resolves {};
            player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            {
                const auto replaced = ++resolves > 1 && (scenario == Reopen::changedWave || scenario == Reopen::changedScene);
                resource = (replaced ? plain : server).resource();
                resource.version = replaced ? "replacement" : "object";
                return juce::Result::ok();
            });
            auto item = catalogTrack ("unlabelled");
            player.importPreparedTracks ({item}, "all");
            expect (player.playLibraryTracks ({item.track.id}));
            if (! expectReady (player)) continue;
            const auto* discovered = player.getLibrary().getTrack (item.track.id);
            expect (discovered && discovered->formatName == "E-AC-3 JOC");
            if (scenario == Reopen::selectNewSource || scenario == Reopen::selectInactiveSource)
            {
                auto unaffected = catalogTrack ("unaffected");
                unaffected.track.source.provider = "other-provider";
                if (scenario == Reopen::selectInactiveSource)
                {
                    player.importPreparedTracks ({unaffected}, "all");
                    expect (player.playLibraryTracks ({unaffected.track.id, item.track.id}));
                    if (! expectReady (player)) continue;
                }
                player.setRemotePlaybackResolver ([&] (const TrackSource& source, const std::atomic_bool&, ResolvedMusicResource& resource)
                {
                    const bool replaced = source.provider == "fixture";
                    resource = (replaced ? plain : server).resource();
                    resource.version = replaced ? "chosen-new-quality" : "object";
                    return juce::Result::ok();
                }, [] (const TrackSource& source) { return source.provider == "fixture"; });
                if (scenario == Reopen::selectInactiveSource)
                {
                    const auto* kept = player.getLibrary().getTrack (unaffected.track.id);
                    expect (kept && kept->inspectedPresentation && kept->formatName == "E-AC-3 JOC");
                    juce::AudioBuffer<float> block (2, 256);
                    expect (await ([&]
                    {
                        device->render (block);
                        player.synchronizePlayback();
                        return player.getLoadedTrackId() != unaffected.track.id && player.getLengthInSeconds() > 1.9;
                    }), player.getLastStatusMessage());
                }
                expect (expectReady (player) && player.isPlaying());
                const auto* newSource = player.getLibrary().getTrack (item.track.id);
                expect (newSource && newSource->formatName != "E-AC-3 JOC" && newSource->formatName.isNotEmpty());
                continue;
            }
            if (! change) { device->changeSystemDefault ("Offline 44k"); player.synchronizePlayback(); }
            expect (player.seekToSeconds (0.1));
            expect (await ([&] { return ! player.getViewState().loading; }));
            if (change)
            {
                expect (player.getViewState().remotePlaybackError.isNotEmpty() && ! player.isPlaying());
                juce::AudioBuffer<float> silent (2, 256);
                device->render (silent);
                expectWithinAbsoluteError (silent.getMagnitude (0, 256), 0.0f, 1.0e-8f);
            }
            else
            {
                expect (await ([&]
                {
                    player.synchronizePlayback();
                    return juce::approximatelyEqual (player.getViewState().audioSampleRate, 44100.0);
                }));
                expect (player.isPlaying() && player.getViewState().remotePlaybackError.isEmpty());
            }
        }
        beginTest ("An extension-type-A programme with missing scene payloads fails through the player");
        juce::MemoryOutputStream marked;
        expect (juce::Base64::convertFromBase64 (marked, "C3cBfzKHxBAQHADAAF7wBj58+fPnw9HAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAACJj"));
        const auto missing = root.getChildFile ("missing.ec3");
        juce::MemoryOutputStream markedProgramme;
        for (int i = 0; i < 4; ++i) markedProgramme.write (marked.getData(), marked.getDataSize());
        expect (missing.replaceWithData (markedProgramme.getData(), markedProgramme.getDataSize()));
        auto identified = TrackMetadataReader().read (missing, false);
        expect (identified.ok && identified.track.formatName == "E-AC-3 JOC", identified.error);
        {
            ObjectAudioPlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"), root.getChildFile ("error-cache"));
            player.importPreparedTracks ({ identified }, "all");
            expect (player.playLibraryTracks ({ identified.track.id }));
            expect (await ([&] { return ! player.getViewState().loading; }));
            expect (player.getViewState().remotePlaybackError.contains ("stage 3"), player.getLastStatusMessage());
            expect (! player.isPlaying());
        }

        beginTest ("A stored object presentation rejects a replacement plain WAV");
        {
            const auto replaced = root.getChildFile ("replaced.wav");
            expect (replaced.replaceWithData (ordinary.getData(), ordinary.getSize()));
            auto saved = local;
            saved.track.file = replaced;
            ObjectAudioPlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"), root.getChildFile ("replaced-cache"));
            player.importPreparedTracks ({ saved }, "all");
            expect (player.playLibraryTracks ({ saved.track.id }));
            expect (await ([&] { return ! player.getViewState().loading; }));
            expect (player.getViewState().remotePlaybackError.contains ("declared object-audio"), player.getLastStatusMessage());
            expect (! player.isPlaying());
        }

        beginTest ("Loudness scan records the stereo presentation and restores its provenance");
        LoudnessScanService scan;
        expect (scan.start ({ local.track }));
        std::vector<TrackItem> measured;
        expect (await ([&]
        {
            auto update = scan.drainUpdates();
            for (auto& track : update.tracks) measured.push_back (std::move (track));
            return ! update.running;
        }));
        expect (! measured.empty());
        if (! measured.empty())
        {
            const auto loudness = loudnessFromTree (loudnessToTree (measured.front().loudness));
            expect (loudness.trackGainDb.has_value() && loudness.trackPeak.value_or (0) > 0);
            // libooa 0.3.0 CLI, ooa-room-v1 stereo, codec-valid intervals only (30,720 frames).
            expectWithinAbsoluteError (loudness.trackGainDb.value_or (0), 13.183, 0.01);
            expectWithinAbsoluteError (juce::Decibels::gainToDecibels (loudness.trackPeak.value_or (0)), -26.369, 0.01);
            expectEquals (loudness.presentation, juce::String (ObjectAudio::loudnessReference));
        }
    }
private:
    static PluginScannerConfiguration fixtureScanner (const juce::File& directory)
    {
        PluginScannerConfiguration scanner;
        scanner.executable = juce::File (MOONWAKE_PLUGIN_SCANNER_PATH);
        scanner.resultDirectory = directory.getChildFile ("scan");
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&)
        { return juce::StringArray { MOONWAKE_TEST_VST3_PATH }; };
        return scanner;
    }

    bool insertGain (ObjectAudioPlayer& player)
    {
        expect (player.startPluginScan ({}, PluginScanScope::vst3));
        expect (await ([&] { return ! player.getPluginScanStatus().scanning; }));
        const auto plugins = player.getInsertEffectPlugins();
        if (plugins.size() != 1) { expect (false, player.getPluginScanStatus().message); return false; }
        auto inserted = std::make_shared<std::optional<bool>>();
        player.addPluginByIdentifierAsync (plugins[0].createIdentifierString(),
            [inserted] (bool ok, const juce::String&) { *inserted = ok; });
        const bool ok = await ([&] { return inserted->has_value(); }) && inserted->value_or (false);
        expect (ok, player.getLastStatusMessage());
        return ok;
    }

    void testRepeatedSoundtrack (const juce::File& root)
    {
        beginTest ("Repeat all reopens the selected stereo soundtrack and reports what is being decoded");
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        ObjectAudioPlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile ("repeat"));
        expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());
        player.addFiles ({ juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/ContainerTiming/multitrack.mkv") });
        player.setRepeatMode (RepeatMode::all);
        expect (player.setPlaying (true));
        const auto ready = [&] { return ! player.getViewState().loading && player.isPlaying(); };
        expect (await (ready) && player.hasObjectPresentation());
        expect (player.setAudioPresentation ({ 1, ObjectAudio::DecodeMode::automatic }).wasOk());
        expect (await (ready));
        juce::AudioBuffer<float> pcm (6, 256);
        expect (await ([&]
        {
            device->render (pcm);
            player.synchronizePlayback();
            return std::get<1> (player.getPlaybackQueueVersion()) > 0 && player.getCurrentPositionSeconds() > 0.1;
        }));
        expectEquals (player.getAudioPresentation().selectedStream, 1);
        expect (! player.hasObjectPresentation() && player.getViewState().selectedTrackChannelCount == 2);
        expect (pcm.getMagnitude (0, 0, 256) > 0.05f && pcm.getMagnitude (1, 0, 256) < 0.001f);
    }

    void testProgrammeReopen (const juce::File& root, WavServer& server)
    {
        beginTest ("An indexed programme refreshes its address while sharing an unchanged preload");
        RemotePlaybackService service (root.getChildFile ("programme-reopen"));
        const auto resolutions = std::make_shared<std::atomic_int> (0);
        service.setResolver ([resolutions, original = server.resource()]
            (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            resource = original;
            if (++*resolutions == 3) resource.url = resource.url.withParameter ("signature", "renewed");
            return juce::Result::ok();
        });
        const auto source = catalogTrack ("cached-scene").track.source;
        service.setPreloadTargets ({ source });
        if (! await ([&] { return service.preloadStatus().completed == 1; }))
        { expect (false, service.preloadStatus().error); return; }
        const auto bytes = server.bytes.load();
        PreparedAudioFormat declared;
        declared.targetSpecific = true;
        const auto open = service.reference (source, declared);
        juce::AudioBuffer<float> pcm (2, 256);
        const auto ready = [&] (const auto& reader)
        {
            return await ([&] { return reader->format().frames > 0 && reader->read (pcm, 4099, 256) == PreparedRead::ready; });
        };
        const auto first = open (juce::AudioChannelSet::stereo());
        if (! ready (first)) { expect (false, first->error()); return; }
        expectEquals (resolutions->load(), 1);
        expect (first->format().programme.isNotEmpty());
        const auto peak = pcm.getMagnitude (0, 256);
        expect (peak > 0.001f);
        const auto second = open (juce::AudioChannelSet::stereo());
        if (! ready (second)) { expect (false, second->error()); return; }
        expectEquals (resolutions->load(), 2);
        expectEquals (server.bytes.load(), bytes);
        expectWithinAbsoluteError (pcm.getMagnitude (0, 256), peak, 0.00001f);

        beginTest ("Rotating a signed address preserves playback of the same programme");
        const auto renewed = open (juce::AudioChannelSet::stereo());
        if (! ready (renewed)) { expect (false, renewed->error()); return; }
        expectEquals (resolutions->load(), 3);
        expectWithinAbsoluteError (pcm.getMagnitude (0, 256), peak, 0.00001f);
    }

    void testOutputPreparationOrder (const juce::File& root, const juce::MemoryOutputStream& frame)
    {
        const auto check = [this] (bool condition, const juce::String& message)
        { expect (condition, message); return condition; };
        WavServer server (4800);
        server.wav.reset();
        for (int n = 0; n < 64; ++n) server.wav.write (frame.getData(), frame.getDataSize());

        enum class Scenario { effect, progressChanged, listening, superseded };
        for (const auto scenario : { Scenario::effect, Scenario::progressChanged, Scenario::listening, Scenario::superseded })
        {
            using Kind = PlayerController::PresetKind;
            const bool listening = scenario == Scenario::listening || scenario == Scenario::superseded;
            const bool oldOutput = scenario != Scenario::listening;
            beginTest (scenario == Scenario::effect ? "A pending output change applies after the effect preset completes"
                : scenario == Scenario::progressChanged ? "An old output preparation cannot restart during an effect preset"
                : scenario == Scenario::listening ? "A Listening preset can finish its own asynchronous output preparation"
                : "A Listening preset cancels the superseded output preparation");

            const auto directory = root.getChildFile (juce::Uuid().toString());
            expect (directory.createDirectory().wasOk());
            auto scanner = fixtureScanner (directory);
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            device->addOutput ("Offline 44k", 44100);
            ObjectAudioPlayer player (std::move (backend), scanner, directory.getChildFile ("covers"),
                                      directory.getChildFile ("cache"), MusicSourceStore (directory.getChildFile ("sources.xml")));
            expect (player.loadState (directory.getChildFile ("state.xml"), directory.getChildFile ("plugins.xml")));
            // Only the serial PCM worker should resolve the next track used as the ordering witness.
            if (! listening) expect (player.musicSources().setAudioCachePolicy (true, 0).wasOk());
            if (! insertGain (player)) continue;

            const auto kind = listening ? Kind::listening : Kind::effectChain;
            if (listening) expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());
            expect (player.savePreset (kind, "Output order").wasOk());
            const auto preset = listening ? player.getActiveListeningPresetId() : player.getActiveEffectPresetId();
            if (listening) expect (player.setOutputLayout (OutputLayout::stereo).isEmpty());
            expect (player.setEffectBypassedAtIndex (0, true));

            struct Resolution
            {
                std::atomic_bool armed {}, oldCancelled {}, witnessDispatched {};
                std::atomic_int outputReaders {};
                juce::WaitableEvent releaseOld, releaseListening;
            };
            const auto resolution = std::make_shared<Resolution>();
            juce::ScopeGuard release { [&] { resolution->releaseOld.signal(); resolution->releaseListening.signal(); } };
            player.setRemotePlaybackResolver ([resolution, resource = server.resource(), oldOutput, listening]
                (const TrackSource& source, const std::atomic_bool& cancelled, ResolvedMusicResource& resolved)
            {
                if (source.itemId == "read-ahead")
                {
                    // The worker has posted the preceding output reader's finished update before resolving this item.
                    juce::MessageManager::callAsync ([resolution] { resolution->witnessDispatched = true; });
                }
                else if (resolution->armed)
                {
                    const int reader = ++resolution->outputReaders;
                    if (oldOutput && reader == 1)
                    {
                        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 8000;
                        while (! cancelled && juce::Time::getMillisecondCounterHiRes() < deadline
                               && ! resolution->releaseOld.wait (10)) {}
                        resolution->oldCancelled = cancelled.load();
                    }
                    else if (listening)
                        resolution->releaseListening.wait (8000);
                }
                resolved = resource;
                return juce::Result::ok();
            });

            auto current = catalogTrack ("order-current");
            auto witness = catalogTrack ("read-ahead");
            player.importPreparedTracks ({ current, witness }, "all");
            expect (player.playLibraryTracks (listening ? std::vector<juce::String> { current.track.id }
                                                       : std::vector<juce::String> { current.track.id, witness.track.id }));
            if (! expectReady (player)) continue;
            player.setVolume (1.0);
            juce::AudioBuffer<float> physical (16, 256);
            const auto renderTo = [&] (double seconds)
            {
                return await ([&]
                {
                    if (player.getCurrentPositionSeconds() >= seconds) return true;
                    device->renderPhysicalOutputs (physical);
                    return player.getCurrentPositionSeconds() >= seconds;
                });
            };
            if (! check (renderTo (listening ? 0.05 : 0.59), "Initial object playback did not advance.")) continue;
            const auto initialSetup = device->setupChanges;
            const auto initialAttachments = device->callbackAttachments;
            const auto initial = device->getAudioDeviceSetup();
            resolution->armed = true;
            if (oldOutput)
            {
                expect (player.selectOutputDevice ("Offline 44k").isEmpty());
                if (! check (await ([&] { return resolution->outputReaders == 1; }), "The old output reader did not start.")) continue;
            }
            if (! listening && ! check (renderTo (0.85), "Read-ahead did not reach the next programme.")) continue;
            expect (! resolution->witnessDispatched, "Read-ahead must wait behind the held output reader.");

            const auto position = player.getCurrentPositionSeconds();
            const auto trackId = player.getLoadedTrackId();
            int completions = 0, setupAtCompletion = -1, attachmentsAtCompletion = -1;
            double rateAtCompletion = 0.0;
            bool applied = false;
            expect (player.applyPreset (kind, preset, [&] (bool ok, const juce::String& message)
            {
                ++completions;
                setupAtCompletion = device->setupChanges;
                attachmentsAtCompletion = device->callbackAttachments;
                rateAtCompletion = device->getCurrentDeviceState().sampleRate;
                expect (! player.isPresetApplyRunning());
                applied = ok;
                expect (ok, message);
            }, [&]
            {
                if (listening) return;
                expect (player.isPresetApplyRunning());
                if (scenario == Scenario::progressChanged)
                {
                    const auto previousQueue = player.getPlaybackQueueVersion();
                    player.setShuffleEnabled (true);
                    expect (player.getPlaybackQueueVersion() != previousQueue, "Queue publication must change the expected progress.");
                }
                resolution->releaseOld.signal();
                expect (await ([&] { return resolution->witnessDispatched.load(); }), "The old output reader did not finish inside the preset.");
                // Run any prefill retry queued by the finished update while the preset still owns the output.
                juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
                expectEquals (resolution->outputReaders.load(), 1, "The old reader restarted inside the effect preset.");
                expectEquals (device->setupChanges, initialSetup, "The old device setup was applied inside the effect preset.");
                expect (device->getAudioDeviceSetup() == initial);
                expectEquals (completions, 0);
            }).wasOk());

            if (listening)
            {
                const int readers = oldOutput ? 2 : 1;
                expect (await ([&] { return resolution->outputReaders == readers; }), "The Listening preset reader did not start.");
                expect (player.isPresetApplyRunning());
                expectEquals (device->setupChanges, initialSetup);
                expect (resolution->oldCancelled == oldOutput);
                resolution->releaseListening.signal();
            }
            if (! check (await ([&] { return completions != 0; }), player.getLastStatusMessage())) continue;
            expect (applied);
            expectEquals (setupAtCompletion, initialSetup + (listening ? 1 : 0));
            expectEquals (attachmentsAtCompletion, initialAttachments + 1);
            expectWithinAbsoluteError (rateAtCompletion, 48000.0, 0.01);
            if (! listening)
                expect (await ([&] { return device->getAudioDeviceSetup().outputDeviceName == "Offline 44k"; }), player.getLastStatusMessage());
            expectEquals (completions, 1);
            expectEquals (device->setupChanges, initialSetup + 1);
            expectEquals (device->callbackAttachments, initialAttachments + (listening ? 1 : 2));
            expectEquals (resolution->outputReaders.load(), scenario == Scenario::effect || scenario == Scenario::listening ? 1 : 2);
            const auto expectedRate = listening ? 48000.0 : 44100.0;
            const auto expectedLayout = listening ? OutputLayout::fiveOne : OutputLayout::stereo;
            auto state = player.getViewState();
            expect (state.isPlaying && state.outputLayout == expectedLayout);
            expect (device->getAudioDeviceSetup().outputChannels.countNumberOfSetBits() == toAudioChannelSet (expectedLayout).size());
            expectWithinAbsoluteError (state.audioSampleRate, expectedRate, 0.01);
            expectWithinAbsoluteError (device->getCurrentDeviceState().sampleRate, expectedRate, 0.01);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 1.0 / expectedRate);
            const auto* effect = player.getEffectPluginForEditor (0);
            if (check (effect != nullptr, "The committed effect was not installed."))
                expectWithinAbsoluteError (effect->getSampleRate(), expectedRate, 0.01);
            expect (player.getEffectChain().size() == 1 && ! player.getEffectChain().getSlots().front().bypassed);
            expect (listening ? player.getActiveListeningPresetId() == preset && ! player.isListeningPresetModified()
                              : player.getActiveEffectPresetId() == preset && ! player.isEffectPresetModified());
            expect (await ([&]
            {
                device->renderPhysicalOutputs (physical);
                return physical.getMagnitude (0, 256) > 0.001f && player.getCurrentPositionSeconds() > position;
            }), "The committed device and effect must produce audible PCM and advance playback.");
            expectEquals (player.getLoadedTrackId(), trackId);
        }
    }

    void testLocalFileReplacement (const juce::File& root)
    {
        const auto assets = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/LocalFileVersions");
        const auto ordinary = assets.getChildFile ("ordinary.m4a"), scene = assets.getChildFile ("scene.m4a");
        juce::MemoryBlock replacement;
        if (! scene.loadFileAsData (replacement)) { expect (false, "Missing synthetic M4A fixture"); return; }
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        auto object = ObjectAudio::open (formats, scene, juce::AudioChannelSet::stereo());
        if (! object.reader || ! object.objectScene) { expect (false, object.error); return; }
        const auto frames = static_cast<int> (object.reader->lengthInSamples);
        juce::AudioBuffer<float> reference (2, frames), output (2, 256), ordinaryOutput (2, 256);
        if (! object.reader->read (&reference, 0, frames, 0, true, true)) { expect (false, "JOC read failed"); return; }
        const auto difference = [] (const auto& actual, const auto& other, int start)
        {
            float delta = 0;
            for (int ch = 0; ch < 2; ++ch)
                for (int n = 0; n < actual.getNumSamples(); ++n)
                    delta = std::max (delta, std::abs (actual.getSample (ch, n) - other.getSample (ch, start + n)));
            return delta;
        };
        TrackMetadataReader metadata;
        const auto lead = root.getChildFile ("queue-lead.wav");
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream = lead.createOutputStream();
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (48000)
                .withNumChannels (2).withBitsPerSample (16));
            if (! writer) { expect (false, "Could not write queue lead"); return; }
            juce::AudioBuffer<float> silence (2, 1024);
            silence.clear();
            for (int i = 0; i < 160; ++i)
                if (! writer->writeFromAudioSampleBuffer (silence, 0, 1024)) { expect (false, "Could not write queue lead"); return; }
        }
        const auto ahead = metadata.read (lead, false);
        enum class When { unchanged, beforeSelection, afterEnqueue, duringRestore };
        for (const auto when : { When::unchanged, When::beforeSelection, When::afterEnqueue, When::duringRestore })
        {
            beginTest (when == When::unchanged ? "Unchanged AAC uses immediate local playback"
                : when == When::beforeSelection ? "Selecting an imported AAC file replaced with JOC renders the objects"
                : when == When::afterEnqueue ? "A queued AAC file replaced after publication renders the objects on arrival"
                : "Restoring a prepared session rechecks its selected audio file before playback");
            const auto path = root.getChildFile ("version-" + juce::Uuid().toString() + ".m4a");
            expect (ordinary.copyFileTo (path));
            const auto saved = metadata.read (path, false);
            if (! saved.ok || ! ahead.ok) { expect (false, saved.error + ahead.error); return; }
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            ObjectAudioPlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile (juce::Uuid().toString()));
            player.setVolume (1);
            for (int block = 0; block < 8; ++block) device->render (output);
            player.importPreparedTracks ({ ahead, saved }, "all");
            if (when == When::beforeSelection) expect (path.replaceWithData (replacement.getData(), replacement.getSize()));
            if (when == When::afterEnqueue)
            {
                expect (player.playLibraryTracks ({ ahead.track.id, saved.track.id }));
                expect (player.isPlaying() && ! player.getViewState().loading);
                expect (path.replaceWithData (replacement.getData(), replacement.getSize()));
            }
            else if (when == When::duringRestore)
            {
                expect (player.playLibraryTracks ({ saved.track.id }));
                const auto state = root.getChildFile ("session.xml"), plugins = root.getChildFile ("session-plugins.xml");
                expect (player.saveState (state, plugins));
                auto restored = StateRestoreService::prepare (state, plugins, root.getChildFile ("covers"));
                expect (path.replaceWithData (replacement.getData(), replacement.getSize()));
                expect (player.applyPreparedState (std::move (restored)));
                if (! expectReady (player)) continue;
                expect (player.setPlaying (true));
            }
            else
            {
                expect (player.playLibraryTracks ({ saved.track.id }));
                if (when == When::unchanged) expect (player.isPlaying() && ! player.getViewState().loading);
                if (! expectReady (player)) continue;
            }
            if (when == When::unchanged)
            {
                device->render (ordinaryOutput);
                expect (ordinaryOutput.getMagnitude (0, 256) > 0.001f);
                expect (difference (ordinaryOutput, reference, 0) > 0.01f);
                continue;
            }
            // The loop feeds the headless device until four blocks of the replacement have played.
            float delta = 0;
            int checked = 0, lastFrame = 0;
            const bool played = await ([&]
            {
                if (checked == 4) return true;
                device->render (output);
                if (std::abs (player.getLengthInSeconds() * 48000 - frames) > 0.5) return false;
                const int end = juce::roundToInt (player.getCurrentPositionSeconds() * 48000);
                if (end < 256 || end > frames || end == lastFrame) return false;
                if (checked == 0) expectEquals (end, 256);
                lastFrame = end;
                delta = std::max (delta, difference (output, reference, end - 256));
                return ++checked == 4;
            });
            expect (played, player.getLastStatusMessage());
            expectWithinAbsoluteError (delta, 0.0f, 2.0e-5f, "Actual stereo PCM differs from object rendering");
        }
        beginTest ("Replacing the path inside the JUCE open rechecks content before publishing PCM");
        class ReplacingFormat final : public juce::CoreAudioFormat
        {
        public:
            bool canHandleFile (const juce::File& file) override
            {
                if (auto action = std::exchange (replace, {})) action();
                return juce::CoreAudioFormat::canHandleFile (file);
            }
            std::function<void()> replace;
        };
        const auto path = root.getChildFile ("opening.m4a");
        juce::AudioFormatManager atOpen;
        auto* native = new ReplacingFormat;
        atOpen.registerFormat (native, true);
        const auto swapInsideOpen = [&]
        {
            expect (ordinary.copyFileTo (path));
            native->replace = [&] { expect (path.replaceWithData (replacement.getData(), replacement.getSize())); };
        };
        swapInsideOpen();
        auto inspected = ObjectAudio::open (atOpen, path, juce::AudioChannelSet::stereo());
        if (! inspected.reader || ! inspected.objectScene) { expect (false, inspected.error); return; }
        expect (inspected.reader->read (&output, 0, 256, 0, true, true));
        expectWithinAbsoluteError (difference (output, reference, 0), 0.0f, 2.0e-5f);

        swapInsideOpen();
        juce::TimeSliceThread worker ("Versioned file read-ahead");
        expect (worker.startThread());
        RemotePlaybackService preparation (root.getChildFile ("opening-cache"));
        GaplessAudioSource gapless (atOpen, worker);
        gapless.prepareToPlay (256, 48000);
        AudioPlaybackItem item { path, 1 };
        TrackSource local;
        local.path = path.getFullPathName();
        item.ordinaryVersion = trackFileStamp (path);
        item.openRemote = preparation.reference (local);
        expect (gapless.loadPlan ({ { std::move (item) }, -1 }));
        expect (await ([&] { return ! gapless.progress().buffering; }));
        gapless.getNextAudioBlock ({ &output, 0, 256 });
        expectWithinAbsoluteError (difference (output, reference, 0), 0.0f, 2.0e-5f);
        expect (gapless.progress().targetSpecific);

        gapless.clear();
        swapInsideOpen();
        expect (! gapless.loadPlan ({ { { path, 2 } }, -1 }));
        const auto failures = gapless.drainPreparationFailures();
        expect (! failures.empty() && failures.front().error.contains ("changed"));

    }

#if MOONWAKE_OOA_HAS_916
    void testWideAndHeightOutput (const juce::File& root)
    {
        using Set = juce::AudioChannelSet;
        beginTest ("9.1.6 prepares dynamic JOC points for all sixteen output ports");
        juce::MemoryOutputStream frame;
        expect (juce::Base64::convertFromBase64 (frame, ObjectAudioFixture::wideAndTopSideBase64));
        WavServer server (4800);
        server.wav.reset();
        for (int n = 0; n < 20; ++n) server.wav.write (frame.getData(), frame.getDataSize());
        const auto file = root.getChildFile ("wide-top.ec3");
        expect (file.replaceWithData (server.wav.getData(), server.wav.getDataSize()));
        const auto target = toAudioChannelSet (OutputLayout::nineOneSix);

        for (bool remote : { false, true })
        {
            beginTest (remote ? "Remote JOC to 9.1.6" : "Local JOC to 9.1.6");
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            ObjectAudioPlayer player (std::move (backend), fixtureScanner (root), root.getChildFile ("covers"),
                                      root.getChildFile ("wide-cache"));
            player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            { resource = server.resource(); return juce::Result::ok(); });
            const auto track = remote ? catalogTrack ("wide-top") : TrackMetadataReader().read (file, false);
            expect (track.ok, track.error);
            player.importPreparedTracks ({ track }, "all");
            expect (player.playLibraryTracks ({ track.track.id }));
            if (! expectReady (player)) continue;
            expect (player.setOutputLayout (OutputLayout::nineOneSix).isEmpty());
            if (! await ([&] { return player.getViewState().outputLayout == OutputLayout::nineOneSix; }))
            { expect (false, player.getLastStatusMessage()); continue; }
            expect (player.seekToSeconds (4099.0 / 48000));
            if (! expectReady (player)) continue;
            player.setVolume (1);
            std::vector<int> ports;
            for (int i = 0; i < target.size(); ++i) ports.push_back (target.size() - 1 - i);
            expect (player.setOutputRouting (ports).isEmpty());
            expect (player.setPlaying (true));
            juce::AudioBuffer<float> output (target.size(), 256);
            std::array<float, 16> peaks {};
            for (int block = 0; block < 10; ++block)
            {
                {
                    juce::UnitTestAllocationChecker allocations (*this);
                    device->renderPhysicalOutputs (output);
                }
                for (int c = 0; c < target.size(); ++c)
                {
                    auto& peak = peaks[static_cast<size_t> (c)];
                    peak = std::max (peak, output.getMagnitude (ports[static_cast<size_t> (c)], 0, output.getNumSamples()));
                }
            }
            for (int c = 0; c < target.size(); ++c)
            {
                const auto role = target.getTypeOfChannel (c);
                const auto peak = peaks[static_cast<size_t> (c)];
                // The quantised positions also feed a small fraction to the adjacent front speaker.
                const bool primary = role == Set::wideLeft || role == Set::topSideRight;
                expect (primary ? peak > 0.05f : peak < 0.01f, Set::getChannelTypeName (role) + " " + juce::String (peak));
            }

            beginTest (remote ? "Remote JOC keeps its 16-channel insert through monitor swaps"
                              : "Local JOC keeps its 16-channel insert through monitor swaps");
            if (! insertGain (player)) continue;
            auto* gain = player.getEffectPluginForEditor (0);
            expect (gain && gain->getBusesLayout().getMainInputChannelSet() == target
                         && gain->getBusesLayout().getMainOutputChannelSet() == target);
            if (! gain) continue;
            const std::vector<int> headphones { 12, 3 };
            for (const auto mode : { MonitorMode::binaural, MonitorMode::apple, MonitorMode::speakers })
            {
                if (mode == MonitorMode::apple && ! AppleSpatialMixer::available()) continue;
                const auto position = player.getCurrentPositionSeconds();
                const auto error = player.setMonitorMode (mode);
                expect (error.isEmpty(), error);
                if (error.isNotEmpty()) break;
                if (mode == MonitorMode::binaural)
                    expect (player.setOutputRouting (headphones).isEmpty());
                const bool direct = mode == MonitorMode::speakers;
                expect (player.getAudioDeviceSettings().outputRouting == (direct ? ports : headphones));
                expect (player.getEffectPluginForEditor (0) == gain && player.isPlaying());
                expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 1.0 / 48000);
                expectEquals (player.getVisualiser().snapshot().channelLabels.size(), 16);
                expectEquals (player.getMonitorVisualiser().snapshot().channelLabels.size(), direct ? 16 : 2);
                std::array<float, 16> measured {};
                for (int block = 0; block < 8; ++block)
                {
                    device->renderPhysicalOutputs (output);
                    for (int ch = 0; ch < 16; ++ch)
                    {
                        auto& level = measured[static_cast<size_t> (ch)];
                        level = std::max (level, output.getMagnitude (ch, 0, 256));
                    }
                }
                if (! direct)
                {
                    for (int port = 0; port < 16; ++port)
                        expect (port == headphones[0] || port == headphones[1]
                                    ? measured[static_cast<size_t> (port)] > 0.0001f
                                    : measured[static_cast<size_t> (port)] == 0.f, "Port " + juce::String (port));
                }
                else
                    for (const auto role : { Set::wideLeft, Set::topSideRight })
                        expect (measured[static_cast<size_t> (15 - target.getChannelIndexForType (role))] > 0.01f);
            }

           #if MOONWAKE_OOA_HAS_716_914
            beginTest (remote ? "Remote JOC switches between distinct 14-channel mixes"
                              : "Local JOC switches between distinct 14-channel mixes");
            for (const auto layout : { OutputLayout::nineOneFour, OutputLayout::sevenOneSix })
            {
                const auto position = player.getCurrentPositionSeconds();
                const auto error = player.setOutputLayout (layout);
                expect (error.isEmpty(), error);
                if (! await ([&] { return player.getOutputLayout() == layout; }))
                {
                    expect (false, toString (layout) + " " + player.getLastStatusMessage());
                    continue;
                }
                expect (player.isPlaying());
                expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 1.0 / 48000);
                const auto bus = toAudioChannelSet (layout);
                const auto* insert = player.getEffectPluginForEditor (0);
                expect (insert && insert->getBusesLayout().getMainInputChannelSet() == bus
                               && insert->getBusesLayout().getMainOutputChannelSet() == bus);
                const auto routing = player.getAudioDeviceSettings().outputRouting;
                expectEquals (static_cast<int> (routing.size()), 14);
                if (routing.size() != 14) continue;
                peaks.fill (0.f);
                for (int block = 0; block < 8; ++block)
                {
                    juce::UnitTestAllocationChecker allocations (*this);
                    device->renderPhysicalOutputs (output);
                    for (int c = 0; c < bus.size(); ++c)
                    {
                        const auto port = routing[static_cast<size_t> (c)];
                        if (! juce::isPositiveAndBelow (port, output.getNumChannels())) continue;
                        auto& peak = peaks[static_cast<size_t> (c)];
                        peak = std::max (peak, output.getMagnitude (port, 0, output.getNumSamples()));
                    }
                }
                for (int c = 0; c < bus.size(); ++c)
                {
                    const auto role = bus.getTypeOfChannel (c);
                    const auto level = peaks[static_cast<size_t> (c)];
                    // A fully elevated point stays on the upper plane, including
                    // when it lies halfway between two height speakers.
                    const bool audible = layout == OutputLayout::nineOneFour
                        ? role == Set::wideLeft || role == Set::topFrontRight || role == Set::topRearRight
                        : role == Set::left || role == Set::leftSurroundSide || role == Set::topSideRight;
                    expect (audible ? level > 0.01f : level < 0.01f,
                            toString (layout) + " " + Set::getChannelTypeName (role) + " " + juce::String (level));
                }
            }
           #endif
        }
    }
#endif

    static TrackMetadataResult catalogTrack (const juce::String& id)
    {
        TrackMetadataResult result;
        result.ok = true;
        result.track.id = result.track.title = id;
        result.track.source.kind = TrackSource::Kind::catalog;
        result.track.source.provider = "fixture";
        result.track.source.itemId = id;
        return result;
    }
    bool expectReady (ObjectAudioPlayer& p)
    {
        const auto done = await ([&] { return ! p.getViewState().loading; });
        expect (done && p.getViewState().remotePlaybackError.isEmpty(), p.getLastStatusMessage());
        return done && p.getViewState().remotePlaybackError.isEmpty();
    }
};
class ObjectAudioRuntimeDiagnosticTests final : public juce::UnitTest
{
public:
    ObjectAudioRuntimeDiagnosticTests() : UnitTest ("Object audio runtime diagnostics", "object-audio") {}
    void runTest() override
    {
        for (const bool hasNext : { false, true })
        {
            beginTest (hasNext ? "A local object read error remains visible when playback advances"
                               : "A local object track preserves its read failure through playback shutdown");
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            expect (root.createDirectory().wasOk());
            juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
            juce::MemoryOutputStream frame, programme;
            expect (juce::Base64::convertFromBase64 (frame, ObjectAudioFixture::frameBase64));
            for (int i = 0; i < 1000; ++i) programme.write (frame.getData(), frame.getDataSize());
            const auto file = root.getChildFile ("interrupted.ec3");
            expect (file.replaceWithData (programme.getData(), programme.getDataSize()));
            const auto track = TrackMetadataReader().read (file, false);
            expect (track.ok, track.error);
            if (! track.ok) return;
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            ObjectAudioPlayer player (std::move (backend), {}, root.getChildFile ("covers"), root.getChildFile ("cache"));
            player.importPreparedTracks ({ track }, "all");
            std::vector<juce::String> queue { track.track.id };
            juce::String successorId;
            if (hasNext)
            {
                const auto successorFile = root.getChildFile ("successor.ec3");
                expect (successorFile.replaceWithData (programme.getData(), programme.getDataSize()));
                const auto successor = TrackMetadataReader().read (successorFile, false);
                expect (successor.ok, successor.error);
                if (! successor.ok) return;
                player.importPreparedTracks ({ successor }, "all");
                successorId = successor.track.id;
                queue.push_back (successorId);
            }
            expect (player.playLibraryTracks (queue));
            const auto ready = await ([&] { return ! player.getViewState().loading; });
            expect (ready);
            if (! ready) return;
            expect (player.isPlaying() && player.getViewState().remotePlaybackError.isEmpty());
            {
                auto shortened = file.createOutputStream();
                expect (shortened != nullptr);
                if (! shortened) return;
                expect (shortened->setPosition (static_cast<juce::int64> (frame.getDataSize() * 500)));
                expect (shortened->truncate().wasOk());
            }
            juce::AudioBuffer<float> output (2, 256);
            juce::String reported;
            bool handled = false;
            const auto observed = await ([&]
            {
                if (handled) return true;
                for (int i = 0; i < 16; ++i) device->render (output);
                player.synchronizePlayback (false);
                const auto message = player.getViewState().remotePlaybackError;
                if (message.isNotEmpty()) reported = message;
                handled = player.handlePlaybackReadError();
                return handled;
            });
            expect (observed && handled, "The interrupted source did not report a read failure.");
            expect (reported.isNotEmpty(), "The prepared reader did not publish its diagnostic.");
            expect (player.getLastStatusMessage().contains (reported), player.getLastStatusMessage());
            if (hasNext)
            {
                expect (await ([&] { return ! player.getViewState().loading; }));
                const auto* selected = player.getPlaylist().getSelectedTrack();
                expect (selected != nullptr);
                if (selected) expectEquals (selected->libraryId, successorId);
                expect (player.isPlaying());
                expect (player.getViewState().remotePlaybackError.isEmpty());
            }
            else
            {
                expect (! player.isPlaying());
                device->render (output);
                expectWithinAbsoluteError (output.getMagnitude (0, output.getNumSamples()), 0.0f, 1.0e-8f);
            }
        }
    }
};
static ObjectAudioRuntimeDiagnosticTests objectAudioRuntimeDiagnosticTests;

static ObjectAudioPlaybackTests objectAudioPlaybackTests;
}
#endif
