#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

#include "state/AppStateStore.h"
#include "fixtures/TemporaryDirectoryCleanup.h"

namespace
{
class AppStateStoreTests final : public juce::UnitTest
{
public:
    AppStateStoreTests()
        : UnitTest ("AppStateStore", "state")
    {
    }

    void runTest() override
    {
        beginTest ("Create the isolated state store");
        const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("MoonwakeStore-" + juce::Uuid().toString());
        const juce::ScopeGuard cleanupScratch { [&] { expect (deleteTestDirectory (scratch)); } };
        expect (scratch.createDirectory());
        const auto temporaryState = scratch.getChildFile ("state.xml");

        beginTest ("Desktop lyrics and transition preferences survive the shared session XML");
        {
            PlayerAppState state;
            state.desktopLyrics.open = true;
            state.desktopLyrics.clickThrough = true;
            state.desktopLyrics.locked = false;
            state.desktopLyrics.translation = false;
            state.desktopLyrics.romanization = true;
            state.desktopLyrics.lines = 3;
            state.desktopLyrics.bounds = { -1200, 240, 880, 220 };
            state.desktopLyrics.appearance.fontFamily = "Helvetica";
            state.desktopLyrics.appearance.textScale = 1.25f;
            state.songTransition = { SongTransitionMode::intelligent, 8.0, 3.0 };
            const auto tree = AppStateStore::toValueTree (state);
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            expect (restored.desktopLyrics == state.desktopLyrics);
            expect (restored.songTransition == state.songTransition);

            auto older = tree.createCopy();
            older.removeChild (older.getChildWithName ("DesktopLyrics"), nullptr);
            older.removeChild (older.getChildWithName ("SongTransition"), nullptr);
            const auto defaults = AppStateStore::fromValueTree (older);
            expect (! defaults.desktopLyrics.open && ! defaults.desktopLyrics.clickThrough);
            expect (defaults.songTransition.mode == SongTransitionMode::gapless);
        }

        beginTest ("Stereo monitoring preserves height effects and the independent speaker patch");
        {
            juce::TemporaryFile file (temporaryState);
            PlayerAppState state, restored;
            state.outputLayout = OutputLayout::sevenOneTwo;
            state.audioDevice.outputRoutes = { { "room", state.outputLayout, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 } },
                                               { "room", OutputLayout::stereo, { 11, 10 } } };
            const auto id = state.effectChain.addSlot ("Height EQ", "vst3:height", "VST3",
                { juce::AudioChannelSet::topSideLeft, juce::AudioChannelSet::topSideRight });
            juce::String error;
            for (const auto mode : { MonitorMode::apple, MonitorMode::binaural })
            {
                state.monitorMode = mode;
                expect (AppStateStore::writeAtomically (state, file.getFile(), error), error);
                expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
                expect (restored.monitorMode == mode && restored.outputLayout == state.outputLayout);
                const auto* slot = restored.effectChain.getSlotById (id);
                expect (slot && slot->available && slot->scope == state.effectChain.getSlotById (id)->scope);
                const auto& routes = restored.audioDevice.outputRoutes;
                expect (routes.size() == 2 && routes[0].layout == state.outputLayout
                        && routes[0].channels == state.audioDevice.outputRoutes[0].channels
                        && routes[1].layout == OutputLayout::stereo && routes[1].channels == std::vector<int> { 11, 10 });
            }
            auto tree = AppStateStore::toValueTree (state);
            tree.setProperty ("monitorMode", "unknown", nullptr);
            expect (tree.createXml()->writeTo (file.getFile()));
            expect (! AppStateStore::readFromFile (file.getFile(), restored, error));
            expect (restored.monitorMode == MonitorMode::binaural);
            tree.setProperty ("schemaVersion", 18, nullptr);
            tree.removeProperty ("monitorMode", nullptr);
            expect (tree.createXml()->writeTo (file.getFile()));
            expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
            expect (restored.monitorMode == MonitorMode::speakers && restored.outputLayout == state.outputLayout);
        }

        beginTest ("Before Mix remembers the After Mix destination and independent bypasses");
        {
            juce::TemporaryFile file (temporaryState);
            juce::String error;
            PlayerAppState state, restored;
            state.monitorMode = MonitorMode::before;
            state.beforeMixReturnLayout = OutputLayout::sevenOneTwo;
            state.beforeMixReturnMonitor = MonitorMode::apple;
            state.headphoneEqualizers["headphones-A"].bands[2].gainDb = -4.5;
            state.headphoneEqualizers["headphones-B"].bands[3].gainDb = 1.5;
            for (const bool bypass : { false, true })
            {
                state.spatial.bypassed = bypass;
                state.spatial.monitorBypassed = ! bypass;
                expect (AppStateStore::writeAtomically (state, file.getFile(), error), error);
                expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
                expect (restored.monitorMode == MonitorMode::before && restored.outputLayout == OutputLayout::stereo);
                expect (restored.headphoneEqualizers == state.headphoneEqualizers);
                expect (restored.beforeMixReturnLayout == state.beforeMixReturnLayout
                        && restored.beforeMixReturnMonitor == state.beforeMixReturnMonitor);
                expect (restored.spatial == state.spatial);
            }

            const auto reject = [&] (PlayerAppState invalid)
            {
                expect (! AppStateStore::writeAtomically (invalid, file.getFile(), error));
                expect (AppStateStore::toValueTree (invalid).createXml()->writeTo (file.getFile()));
                expect (! AppStateStore::readFromFile (file.getFile(), restored, error));
                expect (restored.beforeMixReturnMonitor == MonitorMode::apple && restored.outputLayout == OutputLayout::stereo);
                expect (AppStateStore::toValueTree (state).createXml()->writeTo (file.getFile()));
            };
            auto invalid = state;
            invalid.outputLayout = OutputLayout::fiveOne;
            reject (invalid);
            invalid = state;
            invalid.beforeMixReturnMonitor = MonitorMode::speakers;
            reject (invalid);
            invalid.beforeMixReturnMonitor = MonitorMode::before;
            reject (invalid);
        }

        beginTest ("Legacy source monitoring migrates once and preserves the previous global bypass");
        {
            PlayerAppState state;
            state.spatial.mode = Spatial::Mode::virtualStereo;
            state.spatial.bypassed = true;
            const auto legacy = [&]
            {
                auto tree = AppStateStore::toValueTree (state);
                tree.setProperty ("schemaVersion", 19, nullptr);
                tree.removeProperty ("beforeMixReturnLayout", nullptr);
                tree.removeProperty ("beforeMixReturnMonitor", nullptr);
                tree.getChildWithName ("Spatial").removeProperty ("monitorBypassed", nullptr);
                return AppStateStore::fromValueTree (tree);
            };
            auto upgraded = legacy();
            expect (upgraded.monitorMode == MonitorMode::before && upgraded.spatial.bypassed && upgraded.spatial.monitorBypassed);
            expect (upgraded.beforeMixReturnLayout == OutputLayout::stereo
                    && upgraded.beforeMixReturnMonitor == MonitorMode::binaural);
            upgraded.monitorMode = MonitorMode::speakers;
            upgraded.spatial.monitorBypassed = false;
            const auto reopened = AppStateStore::fromValueTree (AppStateStore::toValueTree (upgraded));
            expect (reopened.monitorMode == MonitorMode::speakers && reopened.spatial == upgraded.spatial);

            state.spatial.mode = Spatial::Mode::direct;
            state.spatial.headphones = true;
            expect (legacy().monitorMode == MonitorMode::before);
            state.outputLayout = OutputLayout::fiveOneTwo;
            expect (legacy().monitorMode == MonitorMode::speakers);
            state.outputLayout = OutputLayout::stereo;
            state.monitorMode = MonitorMode::apple;
            const auto post = legacy();
            expect (post.monitorMode == MonitorMode::apple && post.spatial.monitorBypassed);
        }

        beginTest ("Spatial settings keep the complete custom path and older sessions open in Direct");
        {
            juce::TemporaryFile file (temporaryState);
            PlayerAppState state, restored;
            auto& spatial = state.spatial;
            spatial.mode = Spatial::Mode::pair;
            spatial.headphones = true;
            spatial.bypassed = true;
            spatial.pannerHeadphones = true;
            spatial.renderer = Spatial::Renderer::speakers;
            spatial.layout = Spatial::Layout::nineOneSix;
            spatial.yaw = -153.5f;
            spatial.pitch = 37.25f;
            spatial.centre = { -32.5f, 15.25f, 1.75f };
            spatial.width = 95.5f;
            spatial.rotation = -12.5f;
            spatial.room = 0.35f;
            spatial.period = 7.25f;
            spatial.motion = Spatial::Motion::custom;
            spatial.phaseOffset = .78125;
            spatial.pathEntry = 197.16;
            spatial.pathSize = static_cast<int> (spatial.path.size());
            auto& virtualRoom = spatial.map (OutputLayout::nineOneSix, true);
            virtualRoom.assign (0, 1);
            virtualRoom.slots[0].setPosition ({ -43.5f, 19.2f });
            virtualRoom.assign (2, -1);
            spatial.map (OutputLayout::nineOneSix, false).slots[0].setPosition ({ -21, 3 });
            spatial.map (OutputLayout::fiveOneTwo, true).slots[1].setPosition ({ 36, 1 });
            for (size_t i = 0; i < spatial.path.size(); ++i)
            {
                const auto step = static_cast<float> (i);
                spatial.path[i] = { -170 + 10 * step, step - 10, 0.5f + step / 10 };
            }
            juce::String error;
            expect (AppStateStore::writeAtomically (state, file.getFile(), error), error);
            expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
            expect (restored.spatial == spatial);

            spatial.mode = Spatial::Mode::soundfield;
            spatial.offsetX = .6f;
            spatial.offsetY = -.3f;
            spatial.offsetZ = .75f;
            Spatial::Trajectory channel;
            channel.centre = { -42, 18, 1.75f };
            channel.period = 5;
            channel.motion = Spatial::Motion::custom;
            channel.phaseOffset = .25;
            channel.pathEntry = 12;
            channel.pathSize = 2;
            channel.path[0] = { -40, 10, 1 };
            channel.path[1] = { 25, 45, 2 };
            spatial.field (OutputLayout::fiveOne).set (2, channel);
            channel.motion = Spatial::Motion::pendulum;
            channel.pathEntry = -1;
            channel.period = 21;
            spatial.field (OutputLayout::fiveOne).set (4, channel);
            expect (AppStateStore::writeAtomically (state, file.getFile(), error), error);
            expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
            expect (restored.spatial == spatial);

            auto legacy = AppStateStore::toValueTree (state);
            legacy.removeChild (legacy.getChildWithName ("Spatial"), nullptr);
            expect (legacy.createXml()->writeTo (file.getFile()));
            expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
            expect (restored.spatial == Spatial::Settings {});
        }

        beginTest ("Legacy headphone preferences preserve the active signal path on upgrade");
        {
            juce::TemporaryFile file (temporaryState);
            juce::String error;
            for (const auto mode : { Spatial::Mode::direct, Spatial::Mode::point, Spatial::Mode::pair })
            {
                PlayerAppState state, restored;
                state.spatial.mode = mode;
                state.spatial.headphones = true;
                state.spatial.centre = { 45, -10, 2 };
                auto legacy = AppStateStore::toValueTree (state);
                auto spatial = legacy.getChildWithName ("Spatial");
                for (const auto* key : { "renderer", "layout", "yaw", "pitch", "bypassed", "monitorBypassed", "pannerHeadphones" })
                    spatial.removeProperty (key, nullptr);
                expect (legacy.createXml()->writeTo (file.getFile()));
                expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
                state.spatial.headphones = mode != Spatial::Mode::direct;
                state.spatial.pannerHeadphones = Spatial::movable (mode);
                expect (restored.spatial == state.spatial);
                expect (restored.monitorMode == (Spatial::movable (mode) ? MonitorMode::before : MonitorMode::speakers));
            }

            PlayerAppState direct, restored;
            direct.spatial.headphones = true;
            expect (AppStateStore::writeAtomically (direct, file.getFile(), error), error);
            expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
            expect (restored.spatial == direct.spatial);
            auto fixed = AppStateStore::toValueTree (direct);
            fixed.getChildWithName ("Spatial").removeProperty ("speakerAngle", nullptr);
            fixed.getChildWithName ("Spatial").removeProperty ("monitorBypassed", nullptr);
            fixed.getChildWithName ("Spatial").removeProperty ("pannerHeadphones", nullptr);
            expect (fixed.createXml()->writeTo (file.getFile()));
            expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
            expect (restored.spatial.mode == Spatial::Mode::virtualStereo && restored.spatial.headphones);
            expect (restored.monitorMode == MonitorMode::before);
            expect (! restored.spatial.pannerHeadphones);
            expectEquals (restored.spatial.speakerAngle, 30.f);
            restored.spatial.speakerAngle = 47.5f;
            restored.spatial.width = 108;
            expect (AppStateStore::writeAtomically (restored, file.getFile(), error), error);
            expect (AppStateStore::readFromFile (file.getFile(), direct, error), error);
            expect (direct.spatial == restored.spatial);
        }

        beginTest ("Named paths restore independently of the active scene and reject malformed replacements atomically");
        {
            juce::TemporaryFile file (temporaryState);
            juce::String error;
            PlayerAppState state, restored;
            state.spatialPathPresets = {
                { juce::Uuid().toString(), "Sweep", 3.75f, { { -70.f, 0.f, 1.f }, { 85.f, 15.f, 1.5f } } },
                { juce::Uuid().toString(), "Arch", 6.f, { { -30.f, 10.f, 2.f }, { 0.f, 50.f, 1.f }, { 30.f, 10.f, 2.f } } }
            };
            expect (AppStateStore::writeAtomically (state, file.getFile(), error), error);
            expect (AppStateStore::readFromFile (file.getFile(), restored, error), error);
            expect (restored.spatialPathPresets == state.spatialPathPresets && restored.spatial == Spatial::Settings {});
            auto previous = file.getFile().loadFileAsString();
            const auto reject = [&] (auto change)
            {
                auto malformed = state;
                change (malformed.spatialPathPresets.back());
                expect (! AppStateStore::writeAtomically (malformed, file.getFile(), error));
                expectEquals (file.getFile().loadFileAsString(), previous);
            };
            reject ([&] (auto& path) { path.id = state.spatialPathPresets.front().id; });
            reject ([] (auto& path) { path.name = "SWEEP"; });
            reject ([] (auto& path) { path.period = 1.f; });
            reject ([] (auto& path) { path.points.resize (33); });
            reject ([] (auto& path) { path.points.front().distance = -1.f; });
            auto tree = AppStateStore::toValueTree (state);
            tree.getChildWithName ("SpatialPaths").getChild (0).removeChild (1, nullptr);
            expect (tree.createXml()->writeTo (file.getFile()));
            expect (! AppStateStore::readFromFile (file.getFile(), restored, error));
            expect (restored.spatialPathPresets == state.spatialPathPresets);
        }

        beginTest ("Invalid spatial settings preserve the open session and the previous save");
        {
            juce::TemporaryFile file (temporaryState);
            PlayerAppState state;
            state.spatial.mode = Spatial::Mode::point;
            state.spatial.motion = Spatial::Motion::custom;
            state.spatial.pathSize = 1;
            state.spatial.path[0] = { -25, 10, 2 };
            juce::String error;
            expect (AppStateStore::writeAtomically (state, file.getFile(), error), error);
            const auto saved = file.getFile().loadFileAsString();
            const auto valid = AppStateStore::toValueTree (state);
            state.spatial.path[0].distance = -1;
            expect (! AppStateStore::writeAtomically (state, file.getFile(), error));
            expectEquals (file.getFile().loadFileAsString(), saved);

            const auto reject = [&] (auto corrupt)
            {
                auto tree = valid.createCopy();
                corrupt (tree.getChildWithName ("Spatial"));
                expect (tree.createXml()->writeTo (file.getFile()));
                PlayerAppState current;
                current.spatial.mode = Spatial::Mode::pair;
                expect (! AppStateStore::readFromFile (file.getFile(), current, error));
                expect (error.isNotEmpty());
                expect (current.spatial.mode == Spatial::Mode::pair);
                expect (! AppStateStore::writeAtomically (current, file.getFile(), error));
            };
            reject ([] (auto tree) { tree.setProperty ("mode", 99, nullptr); });
            reject ([] (auto tree) { tree.setProperty ("bypassed", "sometimes", nullptr); });
            reject ([] (auto tree) { tree.setProperty ("monitorBypassed", 2, nullptr); });
            reject ([] (auto tree) { tree.setProperty ("pannerHeadphones", 3, nullptr); });
            reject ([] (auto tree) { tree.setProperty ("speakerAngle", 91, nullptr); });
            reject ([] (auto tree)
            {
                // Mapping L to R without exchanging the R feed duplicates the latter.
                tree.appendChild ({ "Speaker", { { "layout", "stereo" }, { "virtual", true },
                    { "channel", static_cast<int> (juce::AudioChannelSet::left) }, { "feed", 2 } } }, nullptr);
            });
            reject ([] (auto tree) { tree.setProperty ("renderer", -1, nullptr); });
            reject ([] (auto tree) { tree.setProperty ("layout", 99, nullptr); });
            reject ([] (auto tree) { tree.setProperty ("yaw", 181, nullptr); });
            reject ([] (auto tree) { tree.setProperty ("pitch", -91, nullptr); });
            reject ([] (auto tree) { tree.setProperty ("yaw", "nan", nullptr); });
            reject ([] (auto tree) { tree.removeProperty ("renderer", nullptr); });
            reject ([] (auto tree) { tree.setProperty ("period", "5sec", nullptr); });
            reject ([] (auto tree) { tree.getChild (0).setProperty ("elevation", 95, nullptr); });
            reject ([] (auto tree) { tree.getChild (0).setProperty ("distance", "nan", nullptr); });
            reject ([&] (auto tree)
            {
                for (size_t i = 0; i < state.spatial.path.size(); ++i)
                    tree.appendChild (tree.getChild (0).createCopy(), nullptr);
            });
        }

        beginTest ("plug-in reconfiguration preference survives storage and defaults safely");
        {
            PlayerAppState state;
            expect (state.pluginReconfigurationMode == PluginReconfigurationMode::fadeToSilence);
            for (const auto mode : { PluginReconfigurationMode::fadeToSilence,
                                     PluginReconfigurationMode::temporaryDry })
            {
                state.pluginReconfigurationMode = mode;
                const auto tree = AppStateStore::toValueTree (state);
                expect (AppStateStore::fromValueTree (
                    juce::ValueTree::fromXml (*tree.createXml())).pluginReconfigurationMode == mode);
            }
            auto tree = AppStateStore::toValueTree (state);
            tree.removeProperty ("pluginReconfigurationMode", nullptr);
            expect (AppStateStore::fromValueTree (tree).pluginReconfigurationMode
                    == PluginReconfigurationMode::fadeToSilence);
            for (const juce::var& invalid : { juce::var ("unknown"), juce::var (1),
                                             juce::var (true), juce::var (1.0),
                                             juce::var (juce::Array<juce::var> { "temporaryDry" }) })
            {
                tree.setProperty ("pluginReconfigurationMode", invalid, nullptr);
                expect (AppStateStore::fromValueTree (tree).pluginReconfigurationMode
                        == PluginReconfigurationMode::fadeToSilence);
            }
        }

        beginTest ("Playback view preference survives XML and older state opens the deck");
        {
            PlayerAppState state;
            for (const auto view : { ListeningView::deck, ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer })
            {
                state.preferredListeningView = view;
                const auto tree = AppStateStore::toValueTree (state);
                expect (AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml())).preferredListeningView == view);
            }
            auto tree = AppStateStore::toValueTree (state);
            tree.removeProperty ("preferredListeningView", nullptr);
            expect (AppStateStore::fromValueTree (tree).preferredListeningView == ListeningView::deck);
            tree.setProperty ("preferredListeningView", "unknown", nullptr);
            expect (AppStateStore::fromValueTree (tree).preferredListeningView == ListeningView::deck);
        }

        beginTest ("Artwork presentations survive XML and older sessions retain cover artwork");
        {
            PlayerAppState state;
            for (const auto style : { ArtworkStyle::cover, ArtworkStyle::vinyl, ArtworkStyle::tapeMachine })
            {
                state.artworkStyle = style;
                const auto tree = AppStateStore::toValueTree (state);
                expect (AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml())).artworkStyle == style);
            }
            auto tree = AppStateStore::toValueTree (state);
            tree.removeProperty ("artworkStyle", nullptr);
            expect (AppStateStore::fromValueTree (tree).artworkStyle == ArtworkStyle::cover);
            tree.setProperty ("artworkStyle", "unknown", nullptr);
            expect (AppStateStore::fromValueTree (tree).artworkStyle == ArtworkStyle::cover);
        }

        beginTest ("Artwork dimensions and sleeves persist independently of the active device");
        {
            auto old = AppStateStore::toValueTree (PlayerAppState {});
            for (const auto key : { "artworkCover3D", "artworkVinyl3D", "artworkVinylShowCover",
                                    "artworkTape3D", "artworkTapeShowCover" })
                old.removeProperty (key, nullptr);
            const auto legacy = AppStateStore::fromValueTree (old);
            expect (legacy.artworkPreferences.forStyle (ArtworkStyle::cover) == ArtworkPresentation {});
            expect (legacy.artworkPreferences.forStyle (ArtworkStyle::vinyl) == ArtworkPresentation {});
            expect (legacy.artworkPreferences.forStyle (ArtworkStyle::tapeMachine) == ArtworkPresentation { true, false });
            PlayerAppState state;
            auto& options = state.artworkPreferences;
            options.set (ArtworkStyle::cover, { true, true });
            options.set (ArtworkStyle::vinyl, { true, true });
            options.set (ArtworkStyle::tapeMachine, { false, true });
            expect (! options.forStyle (ArtworkStyle::cover).showCover);
            for (auto selected : { ArtworkStyle::cover, ArtworkStyle::vinyl, ArtworkStyle::tapeMachine })
            {
                state.artworkStyle = selected;
                const auto tree = AppStateStore::toValueTree (state);
                const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
                expect (restored.artworkPreferences == options && restored.artworkStyle == selected);
                options.set (ArtworkStyle::vinyl, { false, false });
                expect (options.forStyle (ArtworkStyle::tapeMachine) == ArtworkPresentation { false, true });
            }
        }

        beginTest ("VU display reference persists independently of output gain and older sessions retain -18 dBFS");
        {
            PlayerAppState state;
            state.volume = 0.73;
            for (const auto reference : vuReferenceLevelsDb)
            {
                state.vuReferenceDb = reference;
                const auto tree = AppStateStore::toValueTree (state);
                const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
                expectEquals (restored.vuReferenceDb, reference);
                expectWithinAbsoluteError (restored.volume, 0.73, 1.0e-12);
            }
            auto tree = AppStateStore::toValueTree (state);
            for (auto tap : { ConsoleVuTap::preFx, ConsoleVuTap::preFader, ConsoleVuTap::postFader })
            {
                state.consoleVuTap = tap;
                const auto saved = AppStateStore::toValueTree (state);
                expect (AppStateStore::fromValueTree (juce::ValueTree::fromXml (*saved.createXml())).consoleVuTap == tap);
            }
            tree.removeProperty ("consoleVuTap", nullptr);
            expect (AppStateStore::fromValueTree (tree).consoleVuTap == ConsoleVuTap::postFader);
            tree.removeProperty ("vuReferenceDb", nullptr);
            expectEquals (AppStateStore::fromValueTree (tree).vuReferenceDb, defaultVuReferenceDb);
            tree.setProperty ("vuReferenceDb", -100, nullptr);
            expectEquals (AppStateStore::fromValueTree (tree).vuReferenceDb, defaultVuReferenceDb);
        }

        beginTest ("theme accent persists as opaque RGB and legacy sessions use neutral grey");
        {
            PlayerAppState state;
            state.themeAccent = juce::Colour (0x444488cc);
            auto tree = AppStateStore::toValueTree (state);
            expectEquals (tree.getProperty ("themeAccent").toString(), juce::String ("4488CC"));
            expect (AppStateStore::fromValueTree (tree).themeAccent == juce::Colour (0xff4488cc));
            tree.setProperty ("themeAccent", "a0b1c2", nullptr);
            expect (AppStateStore::fromValueTree (tree).themeAccent == juce::Colour (0xffa0b1c2));
            tree.removeProperty ("themeAccent", nullptr);
            expect (AppStateStore::fromValueTree (tree).themeAccent == juce::Colour (0xff60646a));
            for (const auto* invalid : { "", "#4488CC", "ff4488cc", "12345", "1234567", "12zz56" })
            {
                tree.setProperty ("themeAccent", invalid, nullptr);
                expect (AppStateStore::fromValueTree (tree).themeAccent == juce::Colour (0xff60646a));
            }
        }

        beginTest ("System default preference is explicit and legacy device names remain fixed");
        {
            PlayerAppState state;
            state.audioDevice.outputDeviceName = "Room speakers";
            state.audioDevice.followsSystemDefault = true;
            auto tree = AppStateStore::toValueTree (state);
            expect (AppStateStore::fromValueTree (tree).audioDevice.followsSystemDefault);
            auto device = tree.getChildWithName ("AudioDevice");
            device.removeProperty ("followsSystemDefault", nullptr);
            expect (! AppStateStore::fromValueTree (tree).audioDevice.followsSystemDefault);
            device.removeProperty ("name", nullptr);
            expect (AppStateStore::fromValueTree (tree).audioDevice.followsSystemDefault);
        }

        beginTest ("current state includes persistent output calibration without test signals");
        {
            const auto tree = AppStateStore::toValueTree (PlayerAppState {});
            expect (tree.getChildWithName ("OutputCalibration").isValid());
            expect (! tree.getChildWithName ("CalibrationTestSignal").isValid());
        }

        beginTest ("saving upgrades v17 calibration and keeps legacy speaker settings");
        {
            const auto file = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("moonwake-calibration-version", ".xml");
            PlayerAppState state;
            state.outputCalibration[0].trimDb = -4.5f;
            state.outputCalibration[0].delayMs = 22.25;
            state.outputCalibration[0].inverted = true;
            auto legacy = AppStateStore::toValueTree (state);
            legacy.setProperty ("schemaVersion", 17, nullptr);
            expect (legacy.createXml()->writeTo (file));

            PlayerAppState restored;
            juce::String error;
            expect (AppStateStore::readFromFile (file, restored, error), error);
            expect (restored.outputCalibration == state.outputCalibration);

            state.outputCalibration[0].equalizer.bands[1] = { 315.0, -4.25, 1.2 };
            state.outputCalibration[0].equalizer.bypassed = true;
            expect (AppStateStore::writeAtomically (state, file, error), error);
            const auto written = juce::ValueTree::fromXml (*juce::parseXML (file));
            expectEquals (static_cast<int> (written["schemaVersion"]), 20);
            expect (AppStateStore::readFromFile (file, restored, error), error);
            expect (restored.outputCalibration == state.outputCalibration);

            // Accept calibration already written with EQ before the version change.
            auto transitional = written.createCopy();
            transitional.setProperty ("schemaVersion", 17, nullptr);
            expect (transitional.createXml()->writeTo (file));
            expect (AppStateStore::readFromFile (file, restored, error), error);
            expect (restored.outputCalibration == state.outputCalibration);
            expect (file.deleteFile());
            expect (AppStateStore::backupFileFor (file).deleteFile());

            legacy.removeChild (legacy.getChildWithName ("OutputCalibration"), nullptr);
            legacy.setProperty ("schemaVersion", 13, nullptr);
            expect (AppStateStore::fromValueTree (legacy).outputCalibration == defaultOutputCalibration());
        }

        beginTest ("invalid calibration reads preserve state and invalid writes preserve disk");
        {
            const auto file = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("moonwake-invalid-calibration", ".xml");
            for (const auto& invalid : { "nan", "inf", "201", "-1", "25junk" })
            {
                auto tree = AppStateStore::toValueTree (PlayerAppState {});
                tree.getChildWithName ("OutputCalibration").getChild (0).setProperty ("delayMs", invalid, nullptr);
                expect (tree.createXml()->writeTo (file));
                PlayerAppState state;
                state.volume = 0.37;
                juce::String error;
                expect (! AppStateStore::readFromFile (file, state, error));
                expect (error.isNotEmpty());
                expectWithinAbsoluteError (state.volume, 0.37, 0.00001);
            }
            expect (file.deleteFile());
            PlayerAppState state;
            juce::String error;
            expect (AppStateStore::writeAtomically (state, file, error), error);
            const auto saved = file.loadFileAsString();
            state.outputCalibration[0].delayMs = 201.0;
            expect (! AppStateStore::writeAtomically (state, file, error));
            expectEquals (file.loadFileAsString(), saved);
            state.outputCalibration[0].delayMs = 0.0;
            state.outputCalibration[0].equalizer.bands[2].q = 0.0;
            expect (! AppStateStore::writeAtomically (state, file, error));
            expectEquals (file.loadFileAsString(), saved);
            expect (file.deleteFile());
        }

        beginTest ("system appearance survives persistence and old dark preferences remain explicit");
        {
            PlayerAppState state;
            state.appearanceMode = AppearanceMode::system;
            state.compactCollection = true;
            state.darkAppearance = true;
            auto tree = AppStateStore::toValueTree (state);
            expect (AppStateStore::fromValueTree (tree).appearanceMode == AppearanceMode::system);
            expect (AppStateStore::fromValueTree (tree).compactCollection);
            tree.removeProperty ("compactCollection", nullptr);
            expect (! AppStateStore::fromValueTree (tree).compactCollection);
            tree.removeProperty ("appearanceMode", nullptr);
            expect (AppStateStore::fromValueTree (tree).appearanceMode == AppearanceMode::dark);
        }

        beginTest ("Restored films preserve video detection and older entries request a new probe");
        {
            PlayerAppState state;
            TrackItem movie { juce::File ("/media/feature.mkv"), "Feature", 100.0 };
            movie.inspectedPresentation = movie.hasVideo = true;
            const auto id = state.library.upsertTrack (movie);
            movie.libraryId = id;
            state.playlist.addTrack (movie);
            auto tree = AppStateStore::toValueTree (state);
            auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            expect (restored.library.getTrack (id)->hasVideo && restored.playlist.getTrack (0)->hasVideo);
            tree.getChildWithName ("MusicLibrary").getChildWithName ("Tracks").getChild (0)
                .removeProperty ("hasVideo", nullptr);
            restored = AppStateStore::fromValueTree (tree);
            expect (! restored.library.getTrack (id)->inspectedPresentation);
        }

        beginTest ("absent artwork survives restoration and legacy records request a lookup");
        {
            PlayerAppState state;
            TrackItem track { juce::File ("/music/no-cover.wav"), "No cover", 20.0 };
            track.artworkAbsent = true;
            const auto id = state.library.upsertTrack (track);
            auto occurrence = *state.library.getTrack (id);
            occurrence.libraryId = id;
            state.playlist.addTrack (occurrence);
            auto tree = AppStateStore::toValueTree (state);
            auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            expect (restored.library.getTrack (id)->artworkAbsent);
            expect (restored.playlist.getTrack (0)->artworkAbsent);
            tree.getChildWithName ("MusicLibrary").getChildWithName ("Tracks").getChild (0)
                .removeProperty ("artworkAbsent", nullptr);
            restored = AppStateStore::fromValueTree (tree);
            expect (! restored.library.getTrack (id)->artworkAbsent);
        }

        beginTest ("artist members survive XML round trips while legacy display names remain unsplit");
        {
            PlayerAppState state;
            TrackItem track { juce::File ("/music/collaboration.flac"), "Shared", 20.0 };
            track.artist = "Shared credit";
            track.artists = { "AC/DC", "Earth, Wind & Fire", juce::String::fromUTF8 ("NÉONHÈART") };
            const auto id = state.library.upsertTrack (track);
            auto occurrence = *state.library.getTrack (id);
            occurrence.libraryId = id;
            occurrence.id = "queue-occurrence";
            state.playlist.addTrack (occurrence);
            auto tree = AppStateStore::toValueTree (state);
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            expect (restored.library.getTrack (id)->artists == track.artists);
            expectEquals (restored.library.getTrack (id)->artist, track.artist);
            expect (restored.playlist.getTrack (0)->artists == track.artists);
            auto stored = tree.getChildWithName ("MusicLibrary").getChildWithName ("Tracks").getChild (0);
            stored.removeChild (stored.getChildWithName ("Artists"), nullptr);
            stored.setProperty ("artist", "AC/DC, Earth & Friends", nullptr);
            const auto legacy = AppStateStore::fromValueTree (tree);
            expect (legacy.library.getTrack (id)->artists.isEmpty());
            expect (legacy.library.getTrack (id)->artistNames() == juce::StringArray { "AC/DC, Earth & Friends" });
        }

        beginTest ("managed directories and smart playlists round trip with scan metadata");
        {
            PlayerAppState state;
            state.musicDirectories = { { "root-a", juce::File ("/music/managed"), true, { "*.draft.wav", "Archive/Takes" } },
                                       { "root-b", juce::File ("/offline/managed"), false } };
            TrackItem track { juce::File ("/music/managed/track.wav"), "Saved", 10.0 };
            track.addedAtMs = 1700000000123LL;
            track.fileModifiedAtMs = 1700000000456LL;
            track.fileSizeBytes = 123456;
            track.fileIdentity = "posix:123:abc";
            expect (state.library.restore ({ track }, {}, {}));
            SmartPlaylistRules rules { SmartPlaylistMatch::any, {
                { SmartPlaylistField::title, SmartPlaylistOperator::contains, "Saved" },
                { SmartPlaylistField::year, SmartPlaylistOperator::greaterOrEqual, {}, 2020.0 },
                { SmartPlaylistField::favourite, SmartPlaylistOperator::equals, {}, 0.0, false } } };
            const auto id = state.library.createSmartPlaylist ("Smart", rules);
            auto tree = AppStateStore::toValueTree (state);
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            expect (restored.musicDirectories == state.musicDirectories);
            const auto* saved = restored.library.getTrack (track.id);
            expect (saved != nullptr);
            if (saved != nullptr)
            {
                expectEquals (saved->addedAtMs, track.addedAtMs);
                expectEquals (saved->fileModifiedAtMs, track.fileModifiedAtMs);
                expectEquals (saved->fileSizeBytes, track.fileSizeBytes);
                expectEquals (saved->fileIdentity, track.fileIdentity);
            }
            const auto* smart = restored.library.getPlaylist (id);
            expect (smart != nullptr);
            if (smart != nullptr) expect (smart->smartRules == rules && smart->entries.empty());
            tree.removeChild (tree.getChildWithName ("MusicDirectories"), nullptr);
            auto storedTrack = tree.getChildWithName ("MusicLibrary").getChildWithName ("Tracks").getChild (0);
            storedTrack.removeProperty ("addedAtMs", nullptr);
            storedTrack.removeProperty ("fileSizeBytes", nullptr);
            storedTrack.removeProperty ("fileModifiedAtMs", nullptr);
            storedTrack.removeProperty ("fileIdentity", nullptr);
            const auto legacy = AppStateStore::fromValueTree (tree);
            expect (legacy.musicDirectories.empty());
            if (const auto* old = legacy.library.getTrack (track.id))
            {
                expectEquals (old->addedAtMs, juce::int64 { 0 });
                expectEquals (old->fileModifiedAtMs, juce::int64 { 0 });
            }
        }

        beginTest ("renaming a file while closed reuses the persisted recording identity on next import");
        {
            const auto root = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("moonwake-identity-state", {});
            expect (root.createDirectory());
            const auto original = root.getChildFile ("old.wav");
            const auto renamed = root.getChildFile ("new.wav");
            expect (original.replaceWithText ("recording fixture"));
            PlayerAppState state;
            const auto id = state.library.upsertTrack ({ original, "Original", 10.0 });
            const auto list = state.library.createPlaylist ("Keep references");
            const auto entries = state.library.addToPlaylist (list, { id, id });
            state.library.setFavourite (id, true);
            const auto serialized = AppStateStore::toValueTree (state).createXml();
            expect (original.moveFileTo (renamed));
            auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*serialized));
            expectEquals (restored.library.upsertTrack ({ renamed, "Renamed", 20.0 }), id);
            expectEquals (static_cast<int> (restored.library.getTracks().size()), 1);
            expect (restored.library.getPlaylist (list)->entries == entries);
            expect (restored.library.isFavourite (id));
            expect (restored.library.getTrack (id)->file == renamed);
            expect (deleteTestDirectory (root), root.getFullPathName());
        }

        beginTest ("invalid managed roots and smart rules fail state reads without replacing caller state");
        {
            const auto root = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("moonwake-invalid-roots", {});
            expect (root.createDirectory());
            const auto file = root.getChildFile ("state.xml");
            PlayerAppState source;
            source.musicDirectories = { { "root", juce::File ("/music/root"), true } };
            for (int corruption = 0; corruption < 3; ++corruption)
            {
                auto tree = AppStateStore::toValueTree (source);
                auto directories = tree.getChildWithName ("MusicDirectories");
                expect (directories.isValid());
                if (! directories.isValid()) continue;
                if (corruption == 0)
                    directories.getChild (0).setProperty ("path", "relative/path", nullptr);
                else
                {
                    auto copy = directories.getChild (0).createCopy();
                    copy.setProperty (corruption == 1 ? "path" : "id",
                                      corruption == 1 ? "/different" : "different", nullptr);
                    directories.appendChild (copy, nullptr);
                }
                expect (tree.createXml()->writeTo (file));
                PlayerAppState destination;
                destination.volume = 0.31;
                juce::String error;
                expect (! AppStateStore::readFromFile (file, destination, error));
                expect (error.isNotEmpty());
                expectWithinAbsoluteError (destination.volume, 0.31, 0.0001);
            }
            SavedPlaylist smart;
            smart.name = "Bad rules";
            smart.smartRules = SmartPlaylistRules { SmartPlaylistMatch::all,
                { { SmartPlaylistField::title, SmartPlaylistOperator::contains, "valid" } } };
            expect (source.library.restore ({}, { smart }, {}));
            auto tree = AppStateStore::toValueTree (source);
            auto rule = tree.getChildWithName ("MusicLibrary").getChildWithName ("SavedPlaylists")
                .getChild (0).getChildWithName ("SmartRules").getChild (0);
            expect (rule.isValid());
            if (rule.isValid()) rule.setProperty ("comparison", "not-an-operator", nullptr);
            expect (tree.createXml()->writeTo (file));
            PlayerAppState destination;
            juce::String error;
            expect (! AppStateStore::readFromFile (file, destination, error));
            expect (deleteTestDirectory (root), root.getFullPathName());
        }

        beginTest ("schema 11 migration keeps queue occurrences and creates one referenced library");
        {
            juce::ValueTree root ("MoonwakeState");
            root.setProperty ("schemaVersion", 11, nullptr);
            root.setProperty ("playbackPositionSeconds", 14.5, nullptr);
            juce::ValueTree queue ("Playlist");
            queue.setProperty ("selectedTrackId", "second-occurrence", nullptr);
            queue.setProperty ("selectedIndex", 0, nullptr);
            queue.setProperty ("shuffle", true, nullptr);
            queue.setProperty ("repeat", "all", nullptr);
            for (const auto& id : { "first-occurrence", "second-occurrence", "missing-occurrence" })
            {
                juce::ValueTree track ("Track");
                track.setProperty ("id", id, nullptr);
                track.setProperty ("path", juce::String::fromUTF8 (juce::String (id) == "missing-occurrence"
                    ? "/missing/消失.wav" : "/music/重复.wav"), nullptr);
                track.setProperty ("title", juce::String::fromUTF8 ("月光"), nullptr);
                track.setProperty ("artist", juce::String::fromUTF8 ("演奏者"), nullptr);
                track.setProperty ("available", juce::String (id) != "missing-occurrence", nullptr);
                queue.appendChild (track, nullptr);
            }
            root.appendChild (queue, nullptr);
            const auto restored = AppStateStore::fromValueTree (root);
            expectEquals (restored.playlist.size(), 3);
            if (! restored.library.getTracks().empty()) expectEquals (restored.library.getTracks()[0].addedAtMs, juce::int64 { 0 });
            expectEquals (static_cast<int> (restored.library.getTracks().size()), 2);
            expectEquals (restored.playlist.getTrack (0)->id, juce::String ("first-occurrence"));
            expectEquals (restored.playlist.getSelectedTrack()->id, juce::String ("second-occurrence"));
            expectEquals (restored.playlist.getTrack (0)->libraryId, restored.playlist.getTrack (1)->libraryId);
            expect (! restored.playlist.getTrack (2)->available);
            expect (restored.playlist.isShuffleEnabled());
            expect (restored.playlist.getRepeatMode() == RepeatMode::all);
            expectWithinAbsoluteError (restored.playbackPositionSeconds, 14.5, 0.001);
            expectEquals (static_cast<int> (restored.library.getPlaylists().size()), 1);
            const auto& imported = restored.library.getPlaylists()[0];
            expectEquals (imported.name, juce::String ("Imported queue"));
            expect (imported.usesImportedQueueName);
            expectEquals (imported.createdAtMs, juce::int64 { 0 });
            expectEquals (imported.updatedAtMs, juce::int64 { 0 });
            expectEquals (static_cast<int> (imported.entries.size()), 3);
            expect (imported.entries[0].id != imported.entries[1].id);
            expectEquals (imported.entries[0].trackId, restored.playlist.getTrack (0)->libraryId);
            expectEquals (imported.entries[2].trackId, restored.playlist.getTrack (2)->libraryId);
            const auto roundTrip = AppStateStore::fromValueTree (AppStateStore::toValueTree (restored));
            expectEquals (static_cast<int> (roundTrip.library.getPlaylists().size()), 1);
            expectEquals (roundTrip.library.getPlaylists()[0].id, imported.id);
            expect (roundTrip.library.getPlaylists()[0].usesImportedQueueName);
            auto renamed = roundTrip.library;
            expect (renamed.renamePlaylist (imported.id, "Imported queue"));
            expect (! renamed.getPlaylists().front().usesImportedQueueName);
            expectEquals (renamed.getPlaylists().front().displayName(), juce::String ("Imported queue"));
            expectEquals (roundTrip.library.getPlaylists()[0].createdAtMs, juce::int64 { 0 });
            expectEquals (roundTrip.library.getPlaylists()[0].updatedAtMs, juce::int64 { 0 });
        }

        beginTest ("schema 12 stores metadata once and restores Unicode playlists favourites and browsing");
        {
            PlayerAppState state;
            TrackItem track { juce::File (juce::String::fromUTF8 ("/missing/夜曲 🎵.flac")),
                              juce::String::fromUTF8 ("夜曲"), 42.0 };
            track.id = "library-track";
            track.artist = juce::String::fromUTF8 ("演奏者");
            track.album = juce::String::fromUTF8 ("月光");
            track.artworkCacheKey = "cover-reference";
            track.reservedEffectChainState = "reserved-state";
            track.available = false;
            const auto id = state.library.upsertTrack (track);
            const auto playlist = state.library.createPlaylist (juce::String::fromUTF8 ("晚间 🎶"));
            const auto entries = state.library.addToPlaylist (playlist, { id, id });
            expect (state.library.setFavourite (id, true));
            state.libraryCollectionId = "playlist:" + playlist;
            state.librarySearchQuery = juce::String::fromUTF8 ("月光 演奏者");
            for (const auto& occurrence : { "queue-a", "queue-b" })
            {
                auto queued = track;
                queued.id = occurrence;
                queued.libraryId = id;
                queued.title = "stale queue metadata";
                state.playlist.addTrack (queued);
            }
            state.playlist.selectTrack (1);
            const auto tree = AppStateStore::toValueTree (state);
            expectEquals (tree.getChildWithName ("MusicLibrary").getChildWithName ("Tracks").getNumChildren(), 1);
            expect (! tree.getChildWithName ("Playlist").getChild (0).hasProperty ("title"));
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            expectEquals (static_cast<int> (restored.library.getTracks().size()), 1);
            expect (restored.library.getPlaylist (playlist)->entries == entries);
            expect (restored.library.isFavourite (id));
            expectEquals (restored.libraryCollectionId, state.libraryCollectionId);
            expectEquals (restored.librarySearchQuery, state.librarySearchQuery);
            expectEquals (restored.playlist.getSelectedTrack()->id, juce::String ("queue-b"));
            expectEquals (restored.playlist.getTrack (0)->libraryId, id);
            expectEquals (restored.playlist.getTrack (0)->title, track.title);
            expectEquals (restored.playlist.getTrack (1)->reservedEffectChainState, track.reservedEffectChainState);
            expect (! restored.playlist.getTrack (0)->available);
            expect (restored.library.getTrack (id)->file == track.file);
        }

        beginTest ("playlist timestamps round-trip exact Unix milliseconds and unknown zeros through XML");
        {
            PlayerAppState state;
            TrackItem track { juce::File ("/music/timestamp.wav"), "Timestamp fixture", 12.0 };
            track.id = "timestamp-track";
            SavedPlaylist known;
            known.id = "known-playlist-time";
            known.name = "Known creation time";
            known.entries = { { "known-entry-one", track.id }, { "known-entry-two", track.id } };
            known.createdAtMs = 1704164645123LL;
            known.updatedAtMs = 1750000000789LL;
            SavedPlaylist unknown;
            unknown.id = "unknown-playlist-time";
            unknown.name = "Unknown creation time";
            expect (state.library.restore ({ track }, { known, unknown }, {}));
            const auto tree = AppStateStore::toValueTree (state);
            const auto saved = tree.getChildWithName ("MusicLibrary").getChildWithName ("SavedPlaylists");
            expectEquals (saved.getNumChildren(), 2);
            expectEquals (static_cast<juce::int64> (saved.getChild (0).getProperty ("createdAtMs")), known.createdAtMs);
            expectEquals (static_cast<juce::int64> (saved.getChild (0).getProperty ("updatedAtMs")), known.updatedAtMs);
            expectEquals (static_cast<juce::int64> (saved.getChild (1).getProperty ("createdAtMs")), juce::int64 { 0 });
            expectEquals (static_cast<juce::int64> (saved.getChild (1).getProperty ("updatedAtMs")), juce::int64 { 0 });
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            const auto* knownRestored = restored.library.getPlaylist (known.id);
            const auto* unknownRestored = restored.library.getPlaylist (unknown.id);
            expect (knownRestored != nullptr && unknownRestored != nullptr);
            if (knownRestored != nullptr && unknownRestored != nullptr)
            {
                expectEquals (knownRestored->createdAtMs, known.createdAtMs);
                expectEquals (knownRestored->updatedAtMs, known.updatedAtMs);
                expect (knownRestored->entries == known.entries);
                expectEquals (unknownRestored->createdAtMs, juce::int64 { 0 });
                expectEquals (unknownRestored->updatedAtMs, juce::int64 { 0 });
                const auto rewritten = AppStateStore::fromValueTree (AppStateStore::toValueTree (restored));
                expectEquals (rewritten.library.getPlaylist (known.id)->createdAtMs, known.createdAtMs);
                expectEquals (rewritten.library.getPlaylist (known.id)->updatedAtMs, known.updatedAtMs);
                expectEquals (rewritten.library.getPlaylist (unknown.id)->createdAtMs, juce::int64 { 0 });
            }
        }

        beginTest ("schema 12 playlists without timestamp properties stay unknown after restore and rewrite");
        {
            PlayerAppState state;
            const auto id = state.library.createPlaylist ("Existing playlist without dates");
            auto tree = AppStateStore::toValueTree (state);
            auto saved = tree.getChildWithName ("MusicLibrary").getChildWithName ("SavedPlaylists").getChild (0);
            saved.removeProperty ("createdAtMs", nullptr);
            saved.removeProperty ("updatedAtMs", nullptr);
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            const auto* playlist = restored.library.getPlaylist (id);
            expect (playlist != nullptr);
            if (playlist != nullptr)
            {
                expectEquals (playlist->createdAtMs, juce::int64 { 0 });
                expectEquals (playlist->updatedAtMs, juce::int64 { 0 });
                const auto rewritten = AppStateStore::toValueTree (restored).getChildWithName ("MusicLibrary")
                    .getChildWithName ("SavedPlaylists").getChild (0);
                expectEquals (static_cast<juce::int64> (rewritten.getProperty ("createdAtMs")), juce::int64 { 0 });
                expectEquals (static_cast<juce::int64> (rewritten.getProperty ("updatedAtMs")), juce::int64 { 0 });
            }
        }

        beginTest ("invalid library references preserve the saved file and the caller state");
        {
            const auto directory = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                .getNonexistentChildFile ("state-library-protection", {});
            expect (directory.createDirectory());
            const auto file = directory.getChildFile ("state.xml");
            PlayerAppState saved;
            const auto id = saved.library.upsertTrack ({ juce::File ("/music/one.wav"), "One", 1.0 });
            const auto list = saved.library.createPlaylist ("Saved");
            saved.library.addToPlaylist (list, { id });
            auto invalid = AppStateStore::toValueTree (saved);
            invalid.getChildWithName ("MusicLibrary").getChildWithName ("SavedPlaylists")
                .getChild (0).getChild (0).setProperty ("trackId", "dangling", nullptr);
            for (const auto& version : { "12", "11", "invalid" })
            {
                invalid.setProperty ("schemaVersion", version, nullptr);
                expect (invalid.createXml()->writeTo (file));
                const auto original = file.loadFileAsString();
                PlayerAppState destination;
                destination.libraryCollectionId = "favourites";
                juce::String error;
                expect (! AppStateStore::readFromFile (file, destination, error));
                expect (error.isNotEmpty());
                expectEquals (destination.libraryCollectionId, juce::String ("favourites"));
                expect (! AppStateStore::writeAtomically (saved, file, error));
                expectEquals (file.loadFileAsString(), original);
            }
            expect (directory.deleteRecursively());
        }

        beginTest ("plug-in format preferences persist and older sessions enable both formats");
        {
            PlayerAppState state;
            for (const auto preferences : { PluginFormatPreferences { true, false },
                                           PluginFormatPreferences { false, true },
                                           PluginFormatPreferences { false, false } })
            {
                state.pluginFormats = preferences;
                expect (AppStateStore::fromValueTree (AppStateStore::toValueTree (state)).pluginFormats == preferences);
            }
            juce::ValueTree legacy ("MoonwakeState");
            legacy.setProperty ("schemaVersion", 9, nullptr);
            expect (AppStateStore::fromValueTree (legacy).pluginFormats == PluginFormatPreferences {});
        }
        beginTest ("round-trips playback, playlist, layout, and effect-chain state");
        {
            PlayerAppState state;
            TrackItem first { juce::File ("/music/first.wav"), "First", 12.5 };
            first.id = "first-id";
            first.artist = "Artist";
            first.album = "Album";
            first.albumArtist = "Album Artist";
            first.genre = "Ambient";
            first.year = 2026;
            first.trackNumber = 3;
            first.discNumber = 2;
            first.sampleRate = 48000.0;
            first.channelCount = 2;
            first.bitDepth = 24;
            first.bitrateKbps = 924;
            first.formatName = "WAV";
            first.artworkCacheKey = "first-id";
            state.playlist.addTrack (std::move (first));

            TrackItem second { juce::File ("/music/second.wav"), "Second", 18.0 };
            second.id = "second-id";
            second.sampleRate = 96000.0;
            second.channelCount = 6;
            second.available = false;
            state.playlist.addTrack (std::move (second));
            state.playlist.selectTrack (1);
            state.playlist.setShuffleEnabled (true);
            state.playlist.setRepeatMode (RepeatMode::all);
            state.volume = 0.65;
            state.playbackPositionSeconds = 37.25;
            state.outputLayout = OutputLayout::fiveOneTwo;
            state.audioDevice = { "Aggregate Output", 96000.0, 128 };
            state.customVst3Directories = { juce::File ("/plugins/Custom VST3").getFullPathName(),
                                           juce::File ("/offline/Plug-ins").getFullPathName() };
            state.audioDevice.outputRoutes.push_back ({ "device-uid", OutputLayout::stereo, { 7, -1 } });
            state.workspaceMode = WorkspaceMode::studio;
            state.darkAppearance = true;
            state.activeSkinId = "com.example.skin";
            state.activeSkinVersion = "2.3.4";
            state.developerSkinDirectory = "/skins/development";

            const auto eqId = state.effectChain.addSlot ("EQ", "vst3:eq", "VST3");
            state.effectChain.addSlotWithId (91, "Delay", "AudioUnit", "au:delay");
            state.effectChain.setBypassed (eqId, true);
            state.effectChain.setAvailability (91, false, "Not installed");
            const uint8_t pluginBytes[] { 0, 1, 2, 127, 255 };
            state.effectChain.getSlotById (eqId)->serializedState.append (pluginBytes, sizeof (pluginBytes));

            const auto tree = AppStateStore::toValueTree (state);
            const auto restored = AppStateStore::fromValueTree (tree);

            expectEquals (static_cast<int> (tree.getProperty ("schemaVersion")), 20);
            expect (restored.customVst3Directories == state.customVst3Directories);
            expectEquals (static_cast<int> (restored.audioDevice.outputRoutes.size()), 1);
            if (! restored.audioDevice.outputRoutes.empty())
            {
                expectEquals (restored.audioDevice.outputRoutes[0].deviceIdentifier, juce::String ("device-uid"));
                expect (restored.audioDevice.outputRoutes[0].channels == std::vector<int> { 7, -1 });
            }
            expectEquals (restored.playlist.size(), 2);
            expectEquals (restored.playlist.getSelectedIndex(), 1);
            expectEquals (restored.playlist.getTrack (0)->file.getFullPathName(),
                          state.playlist.getTrack (0)->file.getFullPathName());
            expectEquals (restored.playlist.getTrack (1)->title, juce::String ("Second"));
            expectEquals (restored.playlist.getTrack (0)->id, juce::String ("first-id"));
            expectEquals (restored.playlist.getTrack (0)->artist, juce::String ("Artist"));
            expectEquals (restored.playlist.getTrack (0)->album, juce::String ("Album"));
            expectEquals (restored.playlist.getTrack (0)->albumArtist,
                          juce::String ("Album Artist"));
            expectEquals (restored.playlist.getTrack (0)->genre, juce::String ("Ambient"));
            expectEquals (restored.playlist.getTrack (0)->year, 2026);
            expectEquals (restored.playlist.getTrack (0)->trackNumber, 3);
            expectEquals (restored.playlist.getTrack (0)->discNumber, 2);
            expectWithinAbsoluteError (restored.playlist.getTrack (0)->sampleRate, 48000.0, 0.001);
            expectEquals (restored.playlist.getTrack (0)->channelCount, 2);
            expectEquals (restored.playlist.getTrack (0)->bitDepth, 24);
            expectEquals (restored.playlist.getTrack (0)->bitrateKbps, 924);
            expectEquals (restored.playlist.getTrack (0)->formatName, juce::String ("WAV"));
            expectEquals (restored.playlist.getTrack (0)->artworkCacheKey,
                          juce::String ("first-id"));
            expectEquals (restored.playlist.getTrack (1)->id, juce::String ("second-id"));
            expect (! restored.playlist.getTrack (1)->available);
            expect (restored.playlist.isShuffleEnabled());
            expect (restored.playlist.getRepeatMode() == RepeatMode::all);
            expectWithinAbsoluteError (restored.volume, 0.65, 0.0001);
            expectWithinAbsoluteError (restored.playbackPositionSeconds,
                                       37.25, 0.0001);
            expect (restored.outputLayout == OutputLayout::fiveOneTwo);
            expectEquals (restored.audioDevice.outputDeviceName,
                          juce::String ("Aggregate Output"));
            expectWithinAbsoluteError (restored.audioDevice.sampleRate, 96000.0, 0.01);
            expectEquals (restored.audioDevice.bufferSize, 128);
            expect (restored.workspaceMode == WorkspaceMode::studio);
            expect (restored.darkAppearance);
            expect (restored.appearanceMode == AppearanceMode::dark);
            expectEquals (restored.activeSkinId, juce::String ("com.example.skin"));
            expectEquals (restored.activeSkinVersion, juce::String ("2.3.4"));
            expectEquals (restored.developerSkinDirectory,
                          juce::String ("/skins/development"));

            expectEquals (restored.effectChain.size(), 2);
            expectEquals (restored.effectChain.getSlot (0)->id, eqId);
            expectEquals (restored.effectChain.getSlot (0)->pluginIdentifier, juce::String ("vst3:eq"));
            expectEquals (restored.effectChain.getSlot (0)->pluginFormat, juce::String ("VST3"));
            expect (restored.effectChain.getSlot (0)->bypassed);
            expect (restored.effectChain.getSlot (0)->serializedState == state.effectChain.getSlot (0)->serializedState);
            expectEquals (restored.effectChain.getSlot (1)->id, 91);
            expectEquals (restored.effectChain.getSlot (1)->pluginName, juce::String ("Delay"));
            expect (! restored.effectChain.getSlot (1)->available);
            expectEquals (restored.effectChain.getSlot (1)->errorMessage, juce::String ("Not installed"));
        }

        beginTest ("channel mixes persist absent speakers and old states restore neutral gains");
        {
            PlayerAppState state;
            for (auto& mix : state.outputChannelMix)
            {
                if (mix.channel == juce::AudioChannelSet::left)
                    mix = { mix.channel, 0.5f, true, false };
                if (mix.channel == juce::AudioChannelSet::topSideLeft)
                    mix = { mix.channel, 2.0f, false, true };
            }
            auto tree = AppStateStore::toValueTree (state);
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*tree.createXml()));
            expect (restored.outputChannelMix == state.outputChannelMix);
            expect (restored.outputLayout == OutputLayout::stereo);
            auto mixTree = tree.getChildWithName ("OutputChannelMix");
            for (auto channel : mixTree)
                if (static_cast<int> (channel.getProperty ("type")) == static_cast<int> (juce::AudioChannelSet::left))
                    channel.setProperty ("gain", -1.0f, nullptr);
            auto unknown = juce::ValueTree ("Channel");
            unknown.setProperty ("type", 999, nullptr);
            unknown.setProperty ("solo", true, nullptr);
            mixTree.appendChild (unknown, nullptr);
            const auto sanitized = AppStateStore::fromValueTree (tree);
            expectEquals (sanitized.outputChannelMix.size(), defaultOutputChannelMix().size());
            for (const auto& mix : sanitized.outputChannelMix)
            {
                expect (isValidOutputChannelMix (mix));
                if (mix.channel == juce::AudioChannelSet::left)
                    expect (mix == OutputChannelMix { mix.channel });
            }
            tree.removeChild (mixTree, nullptr);
            tree.setProperty ("schemaVersion", 8, nullptr);
            expect (AppStateStore::fromValueTree (tree).outputChannelMix == defaultOutputChannelMix());
        }

        beginTest ("effect scopes round-trip stable channel identities and preserve invalid slots for diagnosis");
        {
            PlayerAppState state;
            state.outputLayout = OutputLayout::sevenOneTwo;
            const EffectScope pair { juce::AudioChannelSet::rightSurroundSide, juce::AudioChannelSet::leftSurroundSide };
            const auto pairId = state.effectChain.addSlot ("Stereo EQ", "stereo-eq", "VST3", pair);
            state.effectChain.addSlot ("Mono EQ", "mono-eq", "AudioUnit", { juce::AudioChannelSet::LFE });
            state.effectChain.addSlot ("Bus", "full-bus", "VST3");
            state.effectChain.setBypassed (pairId, true);
            state.effectChain.getSlotById (pairId)->serializedState.append ("state", 5);
            auto tree = AppStateStore::toValueTree (state);
            const auto xml = tree.createXml();
            const auto restored = AppStateStore::fromValueTree (juce::ValueTree::fromXml (*xml));
            expect (restored.effectChain.getSlot (0)->scope == pair);
            expect (restored.effectChain.getSlot (1)->scope == EffectScope { juce::AudioChannelSet::LFE });
            expect (restored.effectChain.getSlot (2)->scope.empty());
            expect (restored.effectChain.getSlot (0)->bypassed);
            expect (restored.effectChain.getSlot (0)->serializedState == state.effectChain.getSlot (0)->serializedState);
            auto slots = tree.getChildWithName ("EffectChain");
            auto scopeTree = slots.getChild (0).getChildWithName ("Scope");
            scopeTree.getChild (0).setProperty ("type", 999, nullptr);
            const auto invalid = AppStateStore::fromValueTree (tree);
            expectEquals (invalid.effectChain.size(), 3);
            expect (! invalid.effectChain.getSlot (0)->available);
            expect (invalid.effectChain.getSlot (0)->errorMessage.isNotEmpty());
            expectEquals (static_cast<int> (invalid.effectChain.getSlot (0)->scope[0]), 999);
            expect (invalid.effectChain.getSlot (0)->bypassed);
            tree.setProperty ("schemaVersion", 8, nullptr);
            for (auto slot : slots)
                slot.removeAllChildren (nullptr);
            const auto legacy = AppStateStore::fromValueTree (tree);
            for (const auto& slot : legacy.effectChain.getSlots())
                expect (slot.scope.empty(), "legacy effects retain full-bus processing");
        }

        beginTest ("restored shuffle cycles retain the selected track and visit every available alternative");
        {
            PlayerAppState state;
            for (int index = 0; index < 64; ++index)
            {
                TrackItem track { juce::File ("/music/restored-" + juce::String (index) + ".wav"),
                                  "Track " + juce::String (index), 30.0 };
                track.id = "restored-" + juce::String (index);
                track.available = index % 7 != 0;
                state.playlist.addTrack (std::move (track));
            }
            expect (state.playlist.selectTrack (17));
            state.playlist.setShuffleEnabled (true);
            state.playlist.setRepeatMode (RepeatMode::off);

            auto restored = AppStateStore::fromValueTree (AppStateStore::toValueTree (state));
            expectEquals (restored.playlist.getSelectedIndex(), 17);
            expectEquals (restored.playlist.getSelectedTrack()->id, juce::String ("restored-17"));
            expect (restored.playlist.isShuffleEnabled());
            expect (restored.playlist.getRepeatMode() == RepeatMode::off);

            juce::StringArray visited;
            while (restored.playlist.advanceToNextTrack())
            {
                const auto* track = restored.playlist.getSelectedTrack();
                expect (track != nullptr && track->available);
                if (track == nullptr) break;
                expect (track->id != "restored-17");
                expect (! visited.contains (track->id));
                visited.add (track->id);
                if (visited.size() > state.playlist.size()) break;
            }
            expectEquals (visited.size(), 53);
            expect (! restored.playlist.advanceToNextTrack());
        }

        beginTest ("loads schema 5 trees without IDs or stream metadata");
        {
            juce::ValueTree root ("MoonwakeState");
            root.setProperty ("schemaVersion", 5, nullptr);
            juce::ValueTree playlist ("Playlist");
            playlist.setProperty ("selectedIndex", 0, nullptr);
            juce::ValueTree track ("Track");
            track.setProperty ("path", "/music/legacy.wav", nullptr);
            track.setProperty ("title", "Legacy", nullptr);
            track.setProperty ("duration", 3.5, nullptr);
            playlist.appendChild (track, nullptr);
            root.appendChild (playlist, nullptr);

            const auto restored = AppStateStore::fromValueTree (root);
            expectEquals (restored.playlist.size(), 1);
            expectEquals (restored.playlist.getSelectedIndex(), 0);
            expect (restored.playlist.getTrack (0)->id.isNotEmpty());
            expectWithinAbsoluteError (restored.playlist.getTrack (0)->sampleRate, 0.0, 0.001);
            expectEquals (restored.playlist.getTrack (0)->channelCount, 0);
            expect (restored.playlist.getTrack (0)->artist.isEmpty());
            expectEquals (restored.playlist.getTrack (0)->year, 0);
            expectEquals (restored.playlist.getTrack (0)->bitDepth, 0);
            expect (restored.playlist.getTrack (0)->artworkCacheKey.isEmpty());
            expect (restored.workspaceMode == WorkspaceMode::listening);
            expect (! restored.darkAppearance);
            expectEquals (restored.activeSkinId, juce::String ("builtin.default"));
            expect (restored.activeSkinVersion.isEmpty());
            expect (restored.developerSkinDirectory.isEmpty());
            expectWithinAbsoluteError (restored.playbackPositionSeconds,
                                       0.0, 0.0001);
        }

        beginTest ("loads schema 6 trees without a playback checkpoint");
        {
            juce::ValueTree root ("MoonwakeState");
            root.setProperty ("schemaVersion", 6, nullptr);
            root.appendChild (juce::ValueTree ("Playlist"), nullptr);

            const auto restored = AppStateStore::fromValueTree (root);
            expectWithinAbsoluteError (restored.playbackPositionSeconds,
                                       0.0, 0.0001);
        }

        beginTest ("sanitizes invalid playback checkpoints");
        {
            juce::ValueTree root ("MoonwakeState");
            root.setProperty ("schemaVersion", 7, nullptr);
            root.setProperty ("playbackPositionSeconds", -12.0, nullptr);
            root.appendChild (juce::ValueTree ("Playlist"), nullptr);

            const auto restored = AppStateStore::fromValueTree (root);
            expectWithinAbsoluteError (restored.playbackPositionSeconds,
                                       0.0, 0.0001);
        }

        beginTest ("rejects state written by a newer schema");
        {
            const auto directory = juce::File::getCurrentWorkingDirectory()
                                       .getChildFile ("build")
                                       .getChildFile ("state-tests");
            expect (directory.createDirectory());
            const auto stateFile = directory.getChildFile (
                "future-schema.xml");
            expect (stateFile.replaceWithText (
                "<MoonwakeState schemaVersion=\"999\"><Playlist/>"
                "<EffectChain/></MoonwakeState>"));

            PlayerAppState restored;
            juce::String error;
            expect (! AppStateStore::readFromFile (
                stateFile, restored, error));
            expect (error.containsIgnoreCase ("newer"), error);
            expect (stateFile.deleteFile());
        }

        beginTest ("failed restores cannot be overwritten by a subsequent save");
        {
            const auto directory = juce::File::getCurrentWorkingDirectory()
                .getChildFile ("build").getNonexistentChildFile (
                    "moonwake-state-preservation", {});
            expect (directory.createDirectory());
            const auto stateFile = directory.getChildFile ("state.xml");
            const juce::StringArray unreadableStates {
                "<MoonwakeState schemaVersion=\"999\"><Playlist/>"
                "<EffectChain/></MoonwakeState>",
                "<MoonwakeState><broken>",
                "<OtherApplication/>"
            };
            for (const auto& contents : unreadableStates)
            {
                expect (stateFile.replaceWithText (contents));
                const auto original = stateFile.loadFileAsString();
                PlayerAppState restored;
                juce::String error;
                expect (! AppStateStore::readFromFile (stateFile, restored, error));
                expect (! AppStateStore::writeAtomically (restored, stateFile, error));
                expect (error.isNotEmpty());
                expectEquals (stateFile.loadFileAsString(), original);
            }
            expect (directory.deleteRecursively());
        }

        beginTest ("A failed legacy migration never publishes an empty session or replaces its source");
        {
            juce::TemporaryFile file (temporaryState);
            juce::ValueTree legacy ("MoonwakeState", { { "schemaVersion", 11 } });
            juce::ValueTree queue ("Playlist");
            juce::ValueTree track ("Track", { { "id", "queue-item" } });
            track.appendChild ({ "Source", { { "kind", "webdav" }, { "path", "album/song.flac" } } }, nullptr);
            queue.appendChild (track, nullptr);
            legacy.appendChild (queue, nullptr);
            expect (legacy.createXml()->writeTo (file.getFile()));
            const auto original = file.getFile().loadFileAsString();
            PlayerAppState current;
            current.workspaceMode = WorkspaceMode::studio;
            juce::String error;
            expect (! AppStateStore::readFromFile (file.getFile(), current, error));
            expect (current.workspaceMode == WorkspaceMode::studio);
            expect (! AppStateStore::writeAtomically (current, file.getFile(), error));
            expect (file.getFile().loadFileAsString() == original);
            track.getChildWithName ("Source").setProperty ("connectionId", "server", nullptr);
            expect (legacy.createXml()->writeTo (file.getFile()));
            expect (AppStateStore::readFromFile (file.getFile(), current, error), error);
            expect (current.playlist.size() == 1 && current.library.getTracks().size() == 1
                    && current.library.getPlaylists().size() == 1);
        }

        beginTest ("Recovery keeps the last readable session and preserves newer session or console schemas");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile ("MoonwakeStateRecovery-" + juce::Uuid().toString());
            const juce::ScopeGuard cleanup { [&] { expect (deleteTestDirectory (root)); } };
            const auto primary = root.getChildFile ("state.xml");
            const auto backup = AppStateStore::backupFileFor (primary);
            PlayerAppState state;
            state.playlist.addTrack ({ root.getChildFile ("first.flac"), "First", 90.0 });
            juce::String error;
            expect (AppStateStore::writeAtomically (state, primary, error), error);
            const auto previous = primary.loadFileAsString();
            state.playlist.addTrack ({ root.getChildFile ("second.flac"), "Second", 90.0 });
            expect (AppStateStore::writeAtomically (state, primary, error), error);
            expect (backup.loadFileAsString() == previous);
            auto damaged = AppStateStore::toValueTree (state);
            damaged.setProperty ("schemaVersion", "20invalid", nullptr);
            expect (damaged.createXml()->writeTo (primary));
            const auto broken = primary.loadFileAsString();
            expect (! AppStateStore::readFromFile (primary, state, error));
            expectEquals (state.playlist.size(), 2);
            expect (AppStateStore::readWithRecovery (primary, state, error), error);
            expect (error.isNotEmpty() && state.playlist.size() == 1);
            state.workspaceMode = WorkspaceMode::studio;
            expect (AppStateStore::writeAtomically (state, primary, error), error);
            expect (backup.loadFileAsString() == previous);
            const auto archived = root.findChildFiles (juce::File::findFiles, false, "*.corrupt");
            expect (archived.size() == 1 && archived[0].loadFileAsString() == broken);
            const auto repaired = primary.loadFileAsString();
            for (const auto* key : { "schemaVersion", "consoleSchemaVersion" })
            {
                auto future = AppStateStore::toValueTree (state);
                future.setProperty (key, 999, nullptr);
                expect (future.createXml()->writeTo (primary));
                const auto incompatible = primary.loadFileAsString();
                expect (! AppStateStore::readWithRecovery (primary, state, error));
                expect (state.workspaceMode == WorkspaceMode::studio);
                expect (! AppStateStore::writeAtomically (state, primary, error));
                expect (primary.loadFileAsString() == incompatible && backup.loadFileAsString() == previous);
                expect (primary.replaceWithText (repaired));
                expect (backup.replaceWithText (incompatible));
                expect (! AppStateStore::writeAtomically (state, primary, error));
                expect (primary.loadFileAsString() == repaired && backup.loadFileAsString() == incompatible);
                expect (backup.replaceWithText (previous));
            }
        }

        beginTest ("writes and reads state atomically");
        {
            const auto directory = juce::File::getCurrentWorkingDirectory()
                                       .getChildFile ("build")
                                       .getChildFile ("state-tests");
            expect (directory.createDirectory());
            const auto stateFile = directory.getChildFile ("state.xml");
            static_cast<void> (stateFile.deleteFile());

            PlayerAppState state;
            TrackItem track { juce::File ("/music/atomic.wav"), "Atomic", 5.0 };
            track.id = "atomic-id";
            state.playlist.addTrack (std::move (track));

            juce::String error;
            expect (AppStateStore::writeAtomically (state, stateFile, error), error);
            expect (stateFile.existsAsFile());

            PlayerAppState restored;
            error.clear();
            expect (AppStateStore::readFromFile (stateFile, restored, error), error);
            expectEquals (restored.playlist.getTrack (0)->id, juce::String ("atomic-id"));
            state.volume = 0.25;
            expect (AppStateStore::writeAtomically (state, stateFile, error), error);
            expect (AppStateStore::readFromFile (stateFile, restored, error), error);
            expectWithinAbsoluteError (restored.volume, 0.25, 0.0001);
            expect (AppStateStore::backupFileFor (stateFile).deleteFile());
            expect (stateFile.deleteFile());
        }

        beginTest ("malformed XML returns an actionable error");
        {
            const auto directory = juce::File::getCurrentWorkingDirectory()
                                       .getChildFile ("build")
                                       .getChildFile ("state-tests");
            expect (directory.createDirectory());
            const auto stateFile = directory.getChildFile ("malformed.xml");
            expect (stateFile.replaceWithText ("<MoonwakeState><broken>"));

            PlayerAppState restored;
            juce::String error;
            expect (! AppStateStore::readFromFile (stateFile, restored, error));
            expect (error.isNotEmpty());
            expect (stateFile.deleteFile());
        }
    }
};

AppStateStoreTests appStateStoreTests;
} // namespace
