#include "fixtures/LibraryAudioBackend.h"
#include "skin/SkinManager.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "ui/LoudnessControls.h"
#include "ui/settings/AudioSettingsPanel.h"

namespace
{
class OfflineSystemPlayer final : public SystemPlaybackBackend
{
public:
    juce::Result open (const SystemPlaybackMedia&, const SystemPlaybackDevice&, double) override
    {
        return juce::Result::fail ("An empty queue never opens media.");
    }
    void close() override {}
    void setPlaying (bool) override {}
    bool seek (double) override { return false; }
    void setGain (double) override {}
    juce::Result setDevice (const SystemPlaybackDevice&) override { return juce::Result::ok(); }
    SystemPlaybackStatus poll() override { return {}; }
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
            PlayerController controller (std::make_unique<LibraryAudioBackend>(), {},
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
