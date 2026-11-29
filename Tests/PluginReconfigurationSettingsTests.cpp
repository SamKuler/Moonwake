#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "skin/SkinComponentBindings.h"
#include "ui/settings/PluginSettingsPanel.h"

#include <cmath>

namespace
{
class PluginReconfigurationSettingsTests final : public juce::UnitTest
{
public:
    PluginReconfigurationSettingsTests()
        : UnitTest ("PluginReconfigurationSettings", "plugin-reconfiguration-settings") {}

    void runTest() override
    {
        beginTest ("create a synthetic playback source");
        const auto root = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
            .getChildFile ("moonwake-reconfiguration-settings-" + juce::Uuid().toString());
        const auto created = root.createDirectory();
        expect (created.wasOk(), created.getErrorMessage());
        const auto audio = root.getChildFile ("signal.wav");
        {
            std::unique_ptr<juce::OutputStream> stream = audio.createOutputStream();
            juce::WavAudioFormat format;
            auto writer = format.createWriterFor (stream, juce::AudioFormatWriterOptions()
                .withSampleRate (48000).withNumChannels (2).withBitsPerSample (32)
                .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            expect (writer != nullptr);
            if (! writer) return;
            juce::AudioBuffer<float> signal (2, 48000 * 4);
            for (int channel = 0; channel < 2; ++channel)
                for (int frame = 0; frame < signal.getNumSamples(); ++frame)
                    signal.setSample (channel, frame, 0.1f + 0.05f * static_cast<float> (
                        std::sin (frame * 0.037 + channel * 0.2)));
            expect (writer->writeFromAudioSampleBuffer (signal, 0, signal.getNumSamples()));
        }

        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                  OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            beginTest ("preference changes preserve playback and device setup with "
                       + juce::String (getChannelCount (layout)) + " outputs");
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            PlayerController controller (std::move (backend), {}, root.getChildFile ("artwork"),
                root.getChildFile ("remote"), MusicSourceStore (root.getChildFile ("sources.xml")));
            expect (controller.setOutputLayout (layout).isEmpty());
            static_cast<void> (controller.addFiles ({ audio }));
            expectEquals (controller.getViewState().playlistSize, 1);
            expect (controller.setPlaying (true));
            juce::AudioBuffer<float> output (getChannelCount (layout), 256);
            const auto readyBy = juce::Time::getMillisecondCounterHiRes() + 5000.0;
            while ((controller.getViewState().loading || controller.getCurrentPositionSeconds() == 0.0)
                   && juce::Time::getMillisecondCounterHiRes() < readyBy)
            {
                juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
                device->render (output);
                controller.synchronizePlayback();
            }
            expect (! controller.getViewState().loading);
            expect (controller.getCurrentPositionSeconds() > 0.0);

            const auto setupChanges = device->setupChanges;
            const auto attachments = device->callbackAttachments;
            const auto deviceRevision = controller.getAudioDeviceConfigurationRevision();
            const auto effectRevision = controller.getEffectChainRevision();
            const auto track = controller.getLoadedTrackId();
            const auto queueVersion = controller.getPlaybackQueueVersion();
            const auto intent = controller.getViewState().transportIntent;
            const auto position = controller.getCurrentPositionSeconds();
            const auto revision = controller.getStateRevision();
            expect (controller.getPluginReconfigurationMode() == PluginReconfigurationMode::fadeToSilence);
            controller.setPluginReconfigurationMode (PluginReconfigurationMode::temporaryDry);
            expectEquals (controller.getStateRevision(), revision + 1);
            controller.setPluginReconfigurationMode (PluginReconfigurationMode::temporaryDry);
            expectEquals (controller.getStateRevision(), revision + 1);
            expectEquals (controller.getCurrentPositionSeconds(), position);
            expectEquals (controller.getLoadedTrackId(), track);
            expect (controller.getPlaybackQueueVersion() == queueVersion);
            expect (controller.getViewState().transportIntent == intent);
            expectEquals (device->setupChanges, setupChanges);
            expectEquals (device->callbackAttachments, attachments);
            expectEquals (controller.getAudioDeviceConfigurationRevision(), deviceRevision);
            expectEquals (controller.getEffectChainRevision(), effectRevision);
            device->render (output);
            controller.synchronizePlayback();
            expectWithinAbsoluteError (controller.getCurrentPositionSeconds(), position + 256.0 / 48000.0,
                                       1.0 / 48000.0);
            expect (output.getMagnitude (0, 0, output.getNumSamples()) > 0.0f);

            beginTest ("control initialization and refresh preserve the current preference");
            PluginSettingsPanel panel (controller);
            auto& choice = panel.reconfigurationTransitionControl();
            expectEquals (choice.getSelectedId(), 2);
            SkinComponentBindings bindings;
            SkinValidationReport report;
            panel.bind (bindings, report);
            expect (! report.hasErrors(), report.toText());
            expect (bindings.find ("settings.plugins.reconfigurationTransition") == &choice);
            expect (dynamic_cast<juce::Label*> (
                bindings.find ("settings.plugins.reconfigurationTransitionLabel")) != nullptr);
            const auto beforeRefresh = controller.getStateRevision();
            panel.refreshInventory();
            panel.refreshScanState();
            expectEquals (controller.getStateRevision(), beforeRefresh);
            expectEquals (choice.getSelectedId(), 2);
            expect (choice.isEnabled());
            for (const bool refreshBeforeDispatch : { false, true })
            {
                beginTest (refreshBeforeDispatch
                    ? "inventory refresh preserves an asynchronous user selection"
                    : "an asynchronous user selection updates the preference");
                const auto previousMode = controller.getPluginReconfigurationMode();
                const auto selectedMode = refreshBeforeDispatch ? PluginReconfigurationMode::temporaryDry
                                                               : PluginReconfigurationMode::fadeToSilence;
                const auto selectedId = refreshBeforeDispatch ? 2 : 1;
                const auto beforeSelection = controller.getStateRevision();
                choice.setSelectedId (selectedId);
                expect (controller.getPluginReconfigurationMode() == previousMode);
                expectEquals (controller.getStateRevision(), beforeSelection);
                if (refreshBeforeDispatch)
                {
                    panel.refreshInventory();
                    panel.refreshScanState();
                }
                expectEquals (choice.getSelectedId(), selectedId);
                const auto dispatchBy = juce::Time::getMillisecondCounterHiRes() + 500.0;
                while (controller.getPluginReconfigurationMode() != selectedMode
                       && juce::Time::getMillisecondCounterHiRes() < dispatchBy)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
                expect (controller.getPluginReconfigurationMode() == selectedMode);
                expectEquals (controller.getStateRevision(), beforeSelection + 1);
                expectEquals (choice.getSelectedId(), selectedId);
            }
            panel.setVisible (false);
            expect (! choice.isVisible());
            panel.setVisible (true);
            expect (choice.isVisible());
            expect (choice.getPeer() == nullptr);

            expect (controller.setPlaying (false));
            const auto pausedPosition = controller.getCurrentPositionSeconds();
            const auto pausedSequence = controller.getPlaybackQueueVersion();
            controller.setPluginReconfigurationMode (PluginReconfigurationMode::fadeToSilence);
            controller.setPluginReconfigurationMode (PluginReconfigurationMode::temporaryDry);
            expect (controller.getViewState().transportIntent == TransportIntent::paused);
            expectEquals (controller.getCurrentPositionSeconds(), pausedPosition);
            expect (controller.getPlaybackQueueVersion() == pausedSequence);
            expectEquals (device->setupChanges, setupChanges);
            expectEquals (device->callbackAttachments, attachments);

            beginTest ("session storage restores the global preference into a new control");
            PlayerAppState snapshot;
            juce::String error;
            expect (controller.captureStateSnapshot (snapshot, error), error);
            expect (snapshot.pluginReconfigurationMode == PluginReconfigurationMode::temporaryDry);
            const auto stateFile = root.getChildFile ("state.xml");
            expect (AppStateStore::writeAtomically (snapshot, stateFile, error), error);
            PlayerAppState read;
            expect (AppStateStore::readFromFile (stateFile, read, error), error);
            PlayerController restored (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("restore-artwork"),
                root.getChildFile ("restore-remote"), MusicSourceStore (root.getChildFile ("restore-sources.xml")));
            PluginSettingsPanel restoredPanel (restored);
            expectEquals (restoredPanel.reconfigurationTransitionControl().getSelectedId(), 1);
            StateRestoreResult restore;
            restore.state = std::move (read);
            expect (restored.applyPreparedState (std::move (restore)));
            restoredPanel.refreshInventory();
            expectEquals (restoredPanel.reconfigurationTransitionControl().getSelectedId(), 1);
            const auto restoredRevision = restored.getStateRevision();
            restoredPanel.refreshReconfigurationMode();
            expectEquals (restoredPanel.reconfigurationTransitionControl().getSelectedId(), 2);
            expect (restored.getPluginReconfigurationMode() == PluginReconfigurationMode::temporaryDry);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
            expectEquals (restored.getStateRevision(), restoredRevision);
        }
        expect (deleteTestDirectory (root));
    }
};

PluginReconfigurationSettingsTests pluginReconfigurationSettingsTests;
} // namespace
