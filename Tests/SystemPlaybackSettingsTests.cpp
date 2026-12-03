#include "fixtures/LibraryAudioBackend.h"
#include "skin/SkinManager.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinLayoutEngine.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "ui/LoudnessControls.h"
#include "ui/settings/AudioSettingsPanel.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace
{
class OfflineSystemPlayer final : public SystemPlaybackBackend
{
public:
    juce::Result open (const SystemPlaybackMedia&, const SystemPlaybackDevice&, double position) override
    {
        status = { true, false, false, position, 5.0, {} };
        return juce::Result::ok();
    }
    void close() override { status = {}; }
    void setPlaying (bool) override {}
    bool seek (double position) override { status.positionSeconds = position; return true; }
    void setGain (double) override {}
    juce::Result setDevice (const SystemPlaybackDevice&) override { return juce::Result::ok(); }
    SystemPlaybackStatus poll() override { return status; }

private:
    SystemPlaybackStatus status;
};

class OfflineInputPlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override
    { return { { "fixture-input", "Offline input", 2, false } }; }
};

class SystemPlaybackSettingsTests final : public juce::UnitTest
{
public:
    SystemPlaybackSettingsTests() : UnitTest ("SystemPlaybackSettings", "system-playback-settings") {}

    void runTest() override
    {
        beginTest ("Toggle reflects platform availability and defaults to PCM playback");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getNonexistentChildFile ("moonwake-system-playback-settings", {});
        expect (root.createDirectory().wasOk());
        {
            auto backend = std::make_unique<LibraryAudioBackend>();
            backend->addOutput ("Offline second output", 48000.0);
            OfflineInputPlayer controller (std::move (backend), {},
                root.getChildFile ("artwork"), root.getChildFile ("remote"),
                MusicSourceStore (root.getChildFile ("sources.xml")), {}, {},
                [] { return std::make_unique<OfflineSystemPlayer>(); });
            juce::Component parent;
            AudioSettingsPanel audio (controller);
            LoudnessControls loudness (controller);
            audio.addTo (parent);
            loudness.addTo (parent);
            SkinComponentBindings bindings;
            SkinValidationReport report;
            audio.bind (bindings, report);
            loudness.bind (bindings, report);
            expect (! report.hasErrors(), report.toText());
            auto& toggle = audio.systemPlaybackControl();
            auto* description = dynamic_cast<juce::Label*> (bindings.find ("settings.audio.systemPlaybackDescription"));
            auto* normalization = bindings.find ("settings.loudness.mode");
            expect (description != nullptr && normalization != nullptr);
            expect (bindings.find ("settings.audio.systemPlayback") == &toggle);
            expect (! toggle.getToggleState());
            expect (toggle.isEnabled() == PlayerController::supportsSystemPlayback());
            expect (toggle.getPeer() == nullptr);
            expect (audio.sampleRateControl().isEnabled());
            expect (audio.routingControl().isEnabled());

            if (description != nullptr && normalization != nullptr && toggle.isEnabled())
            {
                const auto file = root.getChildFile ("paused-music.wav");
                {
                    juce::WavAudioFormat wav;
                    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
                    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                        .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
                    expect (writer != nullptr);
                    if (! writer) return;
                    juce::AudioBuffer<float> signal (2, 240000);
                    signal.clear();
                    for (int sample = 0; sample < signal.getNumSamples(); ++sample)
                        signal.setSample (0, sample, 0.1f);
                    expect (writer->writeFromAudioSampleBuffer (signal, 0, signal.getNumSamples()));
                }
                controller.addFiles ({ file });
                expect (controller.selectTrack (0));
                expect (controller.seekToSeconds (2.5));
                const auto trackId = controller.getViewState().selectedTrackId;
                bool reported = false;
                bool reportedError = false;
                audio.setStatusCallback ([&] (const juce::String&, bool isError)
                {
                    reported = true;
                    reportedError = isError;
                    loudness.refresh();
                });
                const auto click = [&]
                {
                    reported = false;
                    toggle.triggerClick();
                    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 500.0;
                    while (! reported && juce::Time::getMillisecondCounterHiRes() < deadline)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
                    expect (reported && ! reportedError, controller.getLastStatusMessage());
                };

                beginTest ("System playback disables PCM configuration and keeps output selection available");
                const auto initialDescription = description->getText();
                const auto rate = audio.sampleRateControl().getSelectedId();
                controller.setAllEffectsBypassed (true);
                click();
                expect (controller.isSystemPlaybackActive());
                expect (toggle.getToggleState());
                expect (description->getText() != initialDescription);
                expect (audio.deviceControl().isEnabled());
                expect (! audio.sampleRateControl().isEnabled());
                expect (! audio.bufferSizeControl().isEnabled());
                expect (! audio.channelLayoutControl().isEnabled());
                expect (! audio.routingControl().isEnabled());
                expect (! normalization->isEnabled());
                expect (controller.areAllEffectsBypassed());

                beginTest ("A queued mode click cannot change music preference after selecting live input");
                toggle.triggerClick();
                expect (controller.selectAudioInput ("fixture-input").isEmpty());
                bool dispatched = false;
                juce::MessageManager::callAsync ([&] { dispatched = true; });
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 500.0;
                while (! dispatched && juce::Time::getMillisecondCounterHiRes() < deadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
                expect (dispatched);
                audio.refreshLiveInputStatus();
                loudness.refresh();
                expect (controller.isSystemPlaybackEnabled());
                expect (! controller.isSystemPlaybackActive());
                expect (toggle.getToggleState());
                expect (! toggle.isEnabled());
                expect (audio.inputToggleControl().isEnabled());
                expect (audio.sampleRateControl().isEnabled());
                expect (audio.bufferSizeControl().isEnabled());
                expect (audio.channelLayoutControl().isEnabled());
                expect (audio.routingControl().isEnabled());
                expect (normalization->isEnabled());
                expect (audio.deviceControl().isEnabled());
                audio.deviceControl().setSelectedId (3, juce::sendNotificationSync);
                expectEquals (controller.getAudioDeviceSettings().currentDevice, juce::String ("Offline second output"));

                beginTest ("Returning to music restores preference, paused position and selected output");
                audio.inputControl().setSelectedId (1, juce::sendNotificationSync);
                controller.synchronizePlayback();
                expect (controller.isSystemPlaybackActive());
                expect (toggle.isEnabled() && toggle.getToggleState());
                expect (! audio.inputToggleControl().isEnabled());
                expectEquals (controller.getViewState().selectedTrackId, trackId);
                expectWithinAbsoluteError (controller.getCurrentPositionSeconds(), 2.5, 0.0001);
                expect (! controller.isPlaying());
                expectEquals (audio.deviceControl().getSelectedId(), 3);
                expect (audio.deviceControl().isEnabled());
                expect (! audio.sampleRateControl().isEnabled());
                expect (! audio.routingControl().isEnabled());

                beginTest ("Returning to PCM restores output controls and preserves effects bypass");
                click();
                expect (! controller.isSystemPlaybackActive());
                expect (! toggle.getToggleState());
                expectEquals (description->getText(), initialDescription);
                expect (audio.sampleRateControl().isEnabled());
                expectEquals (audio.sampleRateControl().getSelectedId(), rate);
                expect (audio.bufferSizeControl().isEnabled());
                expect (audio.channelLayoutControl().isEnabled());
                expect (audio.routingControl().isEnabled());
                expect (normalization->isEnabled());
                expect (controller.areAllEffectsBypassed());
            }
        }
        beginTest ("Built-in Audio layouts expose only controls for the selected source and playback path");
        {
            SkinValidationReport report;
            const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
            const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
            const auto defaultPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
            const auto defaultSkin = defaultPackage && foundation ? SkinCompiler::compile (*defaultPackage, foundation, report) : nullptr;
            expect (foundation != nullptr && defaultSkin != nullptr, report.toText());
            for (const auto& skin : { foundation, defaultSkin })
            {
                if (! skin) continue;
                for (const auto bounds : { juce::Rectangle<float> (1040, 700), juce::Rectangle<float> (1240, 800) })
                    for (const auto workspace : { WorkspaceMode::listening, WorkspaceMode::studio })
                        for (const bool dark : { false, true })
                        {
                            SkinLayoutState state;
                            state.darkAppearance = dark;
                            const auto resolve = [&]
                            {
                                return SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::settings),
                                    bounds, 1.0f, report, workspace, skin.get(), state);
                            };
                            const auto visible = [] (const auto& page, const char* id)
                            {
                                const auto* node = page->component (id);
                                return node != nullptr && node->visible;
                            };
                            const auto music = resolve();
                            expect (music.has_value(), report.toText());
                            if (! music) continue;
                            expect (visible (music, "settings.audio.systemPlayback"));
                            expect (visible (music, "settings.audio.systemPlaybackDescription"));
                            expect (! visible (music, "settings.audio.inputToggle"));
                            expect (! visible (music, "settings.audio.inputStatus"));
                            const auto* musicDevice = music->component ("settings.audio.device");
                            expect (musicDevice != nullptr && musicDevice->visible);
                            if (musicDevice == nullptr) continue;
                            const auto* input = music->component ("settings.audio.input");
                            const auto* playback = music->component ("settings.audio.systemPlayback");
                            expect (input != nullptr && playback != nullptr);
                            if (input == nullptr || playback == nullptr) continue;
                            expect (playback->bounds.getY() - input->bounds.getBottom() <= 20.0f);
                            expect (input->focusOrder < playback->focusOrder && playback->focusOrder < musicDevice->focusOrder);

                            state.systemPlaybackActive = true;
                            const auto native = resolve();
                            expect (native.has_value(), report.toText());
                            if (! native) continue;
                            expect (visible (native, "settings.audio.device"));
                            const auto* nativeDevice = native->component ("settings.audio.device");
                            expect (nativeDevice->bounds.getWidth() > musicDevice->bounds.getWidth());
                            for (const auto* id : { "settings.audio.deviceConfiguration", "settings.audio.sampleRate",
                                                   "settings.audio.bufferSize", "settings.audio.channelLayout", "settings.audio.routing" })
                            {
                                expect (visible (music, id), id);
                                expect (! visible (native, id), id);
                            }

                            state.systemPlaybackActive = false;
                            state.liveInput = true;
                            const auto live = resolve();
                            expect (live.has_value(), report.toText());
                            if (! live) continue;
                            expect (! visible (live, "settings.audio.systemPlayback"));
                            expect (! visible (live, "settings.audio.systemPlaybackDescription"));
                            expect (visible (live, "settings.audio.inputToggle"));
                            expect (visible (live, "settings.audio.inputStatus"));
                            for (const auto* id : { "settings.audio.device", "settings.audio.deviceConfiguration",
                                                   "settings.audio.sampleRate", "settings.audio.bufferSize",
                                                   "settings.audio.channelLayout", "settings.audio.routing" })
                                expect (visible (live, id), id);
                            const auto* liveStatus = live->component ("settings.audio.inputStatus");
                            const auto* liveDevice = live->component ("settings.audio.device");
                            const auto* outputHeading = live->component ("settings.audio.outputHeading");
                            expect (outputHeading != nullptr, "Output has its own group heading");
                            if (outputHeading != nullptr)
                            {
                                expect (outputHeading->bounds.getY() >= liveStatus->bounds.getBottom()
                                        && outputHeading->bounds.getY() - liveStatus->bounds.getBottom() <= 24.0f);
                                expect (liveDevice->bounds.getY() >= outputHeading->bounds.getBottom()
                                        && liveDevice->bounds.getY() - outputHeading->bounds.getBottom() <= 42.0f);
                            }
                            for (const auto* id : { "settings.audio.input", "settings.audio.inputToggle", "settings.audio.device",
                                                   "settings.audio.deviceConfiguration", "settings.audio.sampleRate",
                                                   "settings.audio.bufferSize", "settings.audio.channelLayout" })
                                expectWithinAbsoluteError (live->component (id)->bounds.getHeight(), 32.0f, 0.01f);
                        }
            }
        }
        beginTest ("A legacy page retains access to the mode switch and explains bypassed processing");
        {
            SkinManager manager;
            SkinValidationReport report;
            const auto initialized = manager.initialise (root.getChildFile ("skins"), report);
            expect (initialized, report.toText());
            if (! initialized) return;
            const auto fixture = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/skins/third-party-complete");
            const auto applied = manager.setDeveloperDirectory (fixture, report);
            expect (applied, report.toText());
            if (! applied) return;
            const auto previewing = manager.reloadDeveloperSkin (report);
            expect (previewing, report.toText());
            if (! previewing) return;
            const auto selected = manager.activeSession();
            const auto selection = manager.activeSelection();
            SkinLayoutState state;
            for (const auto bounds : { juce::Rectangle<float> (1040, 700), juce::Rectangle<float> (1240, 800) })
            {
                const auto audio = manager.sessionForSystemPlayback (SkinLayoutEntry::settings, bounds, WorkspaceMode::listening, state, selected);
                expect (audio != selected);
                const auto& definition = audio->compiledSkin()->layouts.at (SkinLayoutEntry::settings);
                const auto& page = definition.select (bounds, 1.0f, WorkspaceMode::listening, state).root;
                expect (page.visibleComponent ("settings.audio.systemPlayback", state) != nullptr);
                expect (page.visibleComponent ("settings.audio.systemPlaybackDescription", state) != nullptr);
                state.systemPlaybackActive = false;
                state.liveInput = true;
                expect (manager.sessionForSystemPlayback (SkinLayoutEntry::settings, bounds, WorkspaceMode::listening, state, selected) == selected);
                state.liveInput = false;
                expect (manager.sessionForSystemPlayback (SkinLayoutEntry::effects, bounds, WorkspaceMode::listening, state, selected) == selected);
                state.systemPlaybackActive = true;
                const auto effects = manager.sessionForSystemPlayback (SkinLayoutEntry::effects, bounds, WorkspaceMode::listening, state, selected);
                expect (effects != selected);
                const auto& effectsPage = effects->compiledSkin()->layouts.at (SkinLayoutEntry::effects).select (bounds, 1.0f, WorkspaceMode::listening, state).root;
                expect (effectsPage.visibleComponent ("effects.systemPlaybackNotice", state) != nullptr);
                expect (manager.activeSession() == selected);
                expect (manager.activeSelection().id == selection.id);
            }
        }
        expect (deleteTestDirectory (root));
    }
};

SystemPlaybackSettingsTests systemPlaybackSettingsTests;
} // namespace
