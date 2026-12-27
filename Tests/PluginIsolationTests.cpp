#include "plugins/IsolatedPluginInstance.h"

#if JUCE_MAC
#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/PluginScan.h"
#include "fixtures/TestComponentPeer.h"
#include "ui/ConsoleInspectorComponent.h"
#include "ui/ConsoleInsertParameters.h"
#include "ui/ConsoleKnob.h"

#include <signal.h>
#include <unistd.h>

namespace
{
bool pumpUntil (const std::function<bool()>& done)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 15000.0;
    while (! done() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return done();
}

class PluginIsolationTests final : public juce::UnitTest
{
public:
    PluginIsolationTests() : UnitTest ("PluginIsolation", "plugins") {}

    void runTest() override
    {
        beginTest ("Isolated VST3 transfers each speaker and preserves delay across partial device callbacks");
        juce::String error;
        const auto descriptions = scanWithHelper ("VST3", MOONWAKE_TEST_VST3_PATH, error);
        expectEquals (descriptions.size(), 1, error);
        if (descriptions.isEmpty()) return;
        const auto& fixture = descriptions.getReference (0);
        PluginManager manager;
        manager.setPluginIsolationEnabled (true);
        auto plugin = manager.createPluginInstance (fixture, 48000.0, 64, error);
        auto* proxy = dynamic_cast<IsolatedPluginInstance*> (plugin.get());
        expect (proxy != nullptr, error);
        if (proxy == nullptr) return;
        using Set = juce::AudioChannelSet;
        for (const auto& channels : { Set::mono(), Set::stereo(), Set::create5point1(), Set::create5point1point2(),
                                      Set::create7point1point2(), Set::create9point1point6() })
        {
            auto layout = proxy->getBusesLayout();
            layout.inputBuses.set (0, channels);
            layout.outputBuses.set (0, channels);
            expect (proxy->setBusesLayout (layout), channels.getDescription());
            proxy->prepareToPlay (48000.0, 64);
            expectEquals (proxy->getLatencySamples(), 128);
            expect (renderMatches (*proxy, channels.size(), 0.5f), channels.getDescription());
            proxy->releaseResources();
        }
        auto mismatched = proxy->getBusesLayout();
        mismatched.inputBuses.set (0, Set::stereo());
        expect (! proxy->setBusesLayout (mismatched));

        beginTest ("Restoring isolated VST3 state restores both the selected program and console parameter");
        proxy->prepareToPlay (48000.0, 64);
        proxy->setCurrentProgram (1);
        auto* mix = proxy->getParameters().getFirst();
        expect (mix && mix != proxy->getBypassParameter());
        if (! mix || mix == proxy->getBypassParameter()) return;
        mix->setValueNotifyingHost (0.5f);
        juce::MemoryBlock saved;
        proxy->getStateInformation (saved);
        expect (saved.getSize() > 0);
        proxy->setCurrentProgram (2);
        mix->setValueNotifyingHost (0.0f);
        proxy->setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
        expectEquals (proxy->getCurrentProgram(), 1);
        expectWithinAbsoluteError (mix->getValue(), 0.5f, 0.00001f);
        proxy->reset();
        expect (renderMatches (*proxy, 16, 0.625f));
        proxy->releaseResources();

        beginTest ("The effect graph drops pre-bypass audio when an isolated insert resumes");
        {
            EffectGraph graph;
            graph.prepareToPlay (48000.0, 64, Set::stereo());
            expect (graph.addProcessor (1, std::move (plugin), error), error);
            expectEquals (graph.getLatencySamples(), 128);
            juce::AudioBuffer<float> block (2, 64);
            juce::MidiBuffer midi;
            for (int n = 0; n < 2; ++n)
            {
                for (int ch = 0; ch < 2; ++ch) std::fill_n (block.getWritePointer (ch), 64, 0.5f);
                expect (graph.processBlock (block, midi).processed);
            }
            expect (graph.setBypassed (1, true));
            expectEquals (graph.getLatencySamples(), 0);
            expect (graph.setBypassed (1, false));
            expectEquals (graph.getLatencySamples(), 128);
            block.clear();
            expect (graph.processBlock (block, midi).processed);
            expectWithinAbsoluteError (block.getMagnitude (0, 64), 0.0f, 0.000001f);
        }

        beginTest ("A failed left insert stays aligned with the compensated right channel until graph removal");
        verifyFailedInsertLatency (manager, fixture);

        beginTest ("Killing a helper continues the same playback and Retry reloads the saved insert");
        verifyCrashRecovery (fixture);

       #if JUCE_PLUGINHOST_AU
        beginTest ("The isolated Audio Unit host prepares and processes Apple's AUNBandEQ in 7.1.2");
        juce::AudioUnitPluginFormat format;
        const auto candidates = format.searchPathsForPlugins (format.getDefaultLocationsToSearch(), true, true);
        const auto selected = std::find_if (candidates.begin(), candidates.end(), [] (const auto& id)
            { return id.containsIgnoreCase ("nbeq") && id.containsIgnoreCase ("appl"); });
        expect (selected != candidates.end());
        if (selected == candidates.end()) return;
        const auto units = scanWithHelper ("AudioUnit", *selected, error);
        expectEquals (units.size(), 1, error);
        if (units.isEmpty()) return;
        plugin = manager.createPluginInstance (units.getReference (0), 48000.0, 64, error);
        expect (plugin != nullptr, error);
        if (! plugin) return;
        auto layout = plugin->getBusesLayout();
        layout.inputBuses.set (0, Set::create7point1point2());
        layout.outputBuses.set (0, Set::create7point1point2());
        expect (plugin->setBusesLayout (layout));
        plugin->prepareToPlay (48000.0, 64);
        auto* gain = plugin->getParameters().getFirst();
        auto* bypass = plugin->getBypassParameter();
        expect (gain && bypass && gain != bypass);
        if (! gain || ! bypass || gain == bypass) return;
        const auto options = bypass->getAllValueStrings();
        expectEquals (options.size(), 2);
        if (options.size() != 2) return;
        for (int step = 0; step < 2; ++step)
        {
            const auto value = static_cast<float> (step);
            expectEquals (bypass->getValueForText (options[step]), value);
            expectEquals (bypass->getValueForText (bypass->getText (value, 16)), value);
        }
        bypass->setValueNotifyingHost (bypass->getValueForText (options[1]));
        juce::MemoryBlock unitState;
        plugin->getStateInformation (unitState);
        expectEquals (bypass->getValue(), 1.0f);
        bypass->setValueNotifyingHost (bypass->getValueForText (options[0]));
        gain->setValueNotifyingHost (gain->getValue() - 0.1f);
        plugin->getStateInformation (unitState);
        expectEquals (bypass->getValue(), 0.0f);
        expect (renderMatches (*plugin, 10, juce::Decibels::decibelsToGain (-12.0f)));
        plugin->releaseResources();
       #endif
    }

private:
    static bool renderMatches (juce::AudioPluginInstance& plugin, int channels, float gain)
    {
        juce::MidiBuffer midi;
        int frame = 0;
        const auto signal = [] (int channel, int sample) { return static_cast<float> (channel * 256 + sample + 1) / 4096.0f; };
        for (int size : { 17, 47, 39, 25, 33, 31 })
        {
            juce::AudioBuffer<float> block (channels, size);
            for (int ch = 0; ch < channels; ++ch)
                for (int sample = 0; sample < size; ++sample)
                    block.setSample (ch, sample, signal (ch, frame + sample));
            plugin.processBlock (block, midi);
            for (int ch = 0; ch < channels; ++ch)
                for (int sample = 0; sample < size; ++sample)
                {
                    const auto expected = frame < 128 ? 0.0f : signal (ch, frame + sample - 128) * gain;
                    const auto actual = block.getSample (ch, sample);
                    if (! std::isfinite (actual) || std::abs (actual - expected) > 0.00001f) return false;
                }
            frame += size;
            if (frame == 64) juce::Thread::sleep (25);
        }
        return true;
    }

    void verifyFailedInsertLatency (PluginManager& manager, const juce::PluginDescription& fixture)
    {
        juce::String error;
        EffectGraph graph;
        graph.prepareToPlay (48000.0, 64, juce::AudioChannelSet::stereo());
        auto instance = manager.createPluginInstance (fixture, 48000.0, 64, error);
        expect (instance != nullptr, error);
        if (! instance) return;
        expect (graph.addProcessor (1, std::move (instance), error, { juce::AudioChannelSet::left }), error);
        auto* proxy = dynamic_cast<IsolatedPluginInstance*> (graph.getProcessor (1));
        expect (proxy != nullptr);
        if (! proxy) return;
        const auto pid = proxy->getProcessId();
        expect (pid > 0 && pid != getpid());
        if (pid <= 0 || pid == getpid()) return;

        juce::MidiBuffer midi;
        int frame = 0;
        // The first pulse is in flight at failure. The second arrives after it.
        const auto signal = [] (int sample) { return sample == 48 ? 0.25f : sample == 153 ? 0.75f : 0.0f; };
        const auto render = [&] (int size)
        {
            juce::AudioBuffer<float> block (2, size);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < size; ++i)
                    block.setSample (ch, i, signal (frame + i));
            expect (graph.processBlock (block, midi).processed);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < size; ++i)
                    expectEquals (block.getSample (ch, i), signal (frame + i - 128));
            frame += size;
        };
        render (64);
        render (64);
        juce::Thread::sleep (25);
        render (9);
        expectEquals (kill (pid, SIGSTOP), 0);
        auto* mix = proxy->getParameters().getFirst();
        expectEquals (mix->getValueForText ("invalid"), mix->getValue());
        expect (proxy->getFailure().isEmpty());
        expectEquals (kill (pid, SIGKILL), 0);
        expect (pumpUntil ([&] { return proxy->getFailure().isNotEmpty(); }));
        expectEquals (graph.getLatencySamples(), 128);
        render (55);
        render (64);
        render (64);
    }

    void verifyCrashRecovery (const juce::PluginDescription& fixture)
    {
        const juce::TemporaryFile file (".wav");
        const juce::TemporaryFile presets (".xml");
        {
            std::unique_ptr<juce::OutputStream> stream = file.getFile().createOutputStream();
            juce::WavAudioFormat format;
            auto writer = format.createWriterFor (stream, juce::AudioFormatWriterOptions()
                .withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (16));
            expect (writer != nullptr);
            if (! writer) return;
            juce::AudioBuffer<float> samples (2, 48000);
            for (int channel = 0; channel < 2; ++channel)
                std::fill_n (samples.getWritePointer (channel), samples.getNumSamples(), 0.25f);
            expect (writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples()));
        }
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        PlayerController controller (std::move (backend));
        juce::KnownPluginList known;
        known.addType (fixture);
        StateRestoreResult initial;
        initial.state.emplace();
        initial.presetFile = presets.getFile();
        initial.pluginCache = known.createXml();
        expect (controller.applyPreparedState (std::move (initial)));
        controller.setPluginIsolationEnabled (true);
        juce::String error;
        bool finished = false;
        controller.addPluginByIdentifierAsync (fixture.createIdentifierString(), [&] (bool ok, const juce::String& message)
        {
            finished = true;
            if (! ok) error = message;
        });
        expect (pumpUntil ([&] { return finished; }), error);
        auto* proxy = dynamic_cast<IsolatedPluginInstance*> (controller.getEffectPluginForEditor (0));
        expect (proxy != nullptr, error);
        if (! proxy) return;
        const auto pid = proxy->getProcessId();
        expect (pid > 0 && pid != getpid());
        if (pid <= 0 || pid == getpid()) return;
        proxy->setCurrentProgram (1);
        PlayerAppState snapshot;
        expect (controller.captureStateSnapshot (snapshot, error), error);
        const auto saved = *controller.getEffectChain().getSlot (0);
        expect (saved.serializedState.getSize() > 0);
        controller.addFiles ({ file.getFile() });
        expect (controller.setPlaying (true));
        juce::AudioBuffer<float> block (2, 256);
        for (int i = 0; i < 16; ++i)
        {
            device->render (block);
            juce::Thread::sleep (6);
        }
        const auto wet = block.getMagnitude (0, 256);
        expect (wet > 0.0f);
        const auto position = controller.getCurrentPositionSeconds();
        const int attachments = device->callbackAttachments;
        expectEquals (kill (pid, SIGKILL), 0);
        // The audio thread must recover even before the UI detects the exit.
        for (int i = 0; i < 8; ++i) device->render (block);
        expect (block.getMagnitude (0, 256) > wet * 2.0f);
        expect (pumpUntil ([&]
        {
            controller.synchronizePlayback();
            return ! controller.getEffectChain().getSlot (0)->available;
        }));
        expect (controller.takeAudioOutputError().isNotEmpty());
        expect (controller.getEffectPluginForEditor (0) == nullptr);
        expect (controller.getEffectChain().getSlot (0)->serializedState == saved.serializedState);
        for (int i = 0; i < 16; ++i) device->render (block);
        expect (block.getMagnitude (0, 256) > wet * 2.0f);
        expect (controller.isPlaying() && controller.getCurrentPositionSeconds() > position);
        expectEquals (device->callbackAttachments, attachments);
        expect (controller.retryPluginInChannel ("master", saved.id).wasOk());
        expect (pumpUntil ([&] { return controller.getEffectPluginForEditor (0) != nullptr; }));
        auto* restored = dynamic_cast<IsolatedPluginInstance*> (controller.getEffectPluginForEditor (0));
        expect (restored && restored->getProcessId() != pid && restored->getCurrentProgram() == 1);
        if (! restored) return;

        beginTest ("Restoring non-default isolated parameters keeps the listening preset clean across timer ticks");
        expect (controller.setPlaying (false));
        restored->getParameters().getFirst()->setValueNotifyingHost (0.5f);
        using Kind = PlayerController::PresetKind;
        const auto result = controller.savePreset (Kind::listening, "Isolated mix");
        expect (result.wasOk(), result.getErrorMessage());
        if (result.failed()) return;
        const auto presetId = controller.getActiveListeningPresetId();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (120);
        expect (! controller.isListeningPresetModified());
        expect (controller.removeEffectAtIndex (0));
        const auto apply = controller.applyPreset (Kind::listening, presetId, {});
        expect (apply.wasOk(), apply.getErrorMessage());
        expect (pumpUntil ([&] { return ! controller.isPresetApplyRunning(); }));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (120);
        auto* active = dynamic_cast<IsolatedPluginInstance*> (controller.getEffectPluginForEditor (0));
        expect (active && active->getCurrentProgram() == 1, controller.getLastStatusMessage());
        if (! active) return;
        expectWithinAbsoluteError (active->getParameters().getFirst()->getValue(), 0.5f, 0.00001f);
        expect (controller.getActiveListeningPresetId() == presetId && ! controller.isListeningPresetModified());

        beginTest ("An explicit session save captures a helper edit before the next host timer tick");
        const juce::TemporaryFile sessionFile (".xml"), pluginCache (".xml");
        active->setCurrentProgram (2);
        expect (controller.saveState (sessionFile.getFile(), pluginCache.getFile()), controller.getLastStatusMessage());
        PlayerController reopened (std::make_unique<LibraryAudioBackend>());
        expect (reopened.loadState (sessionFile.getFile(), pluginCache.getFile()));
        expect (pumpUntil ([&] { return ! reopened.isPresetApplyRunning(); }));
        auto* reopenedPlugin = reopened.getEffectPluginForEditor (0);
        expect (reopenedPlugin && reopenedPlugin->getCurrentProgram() == 2, reopened.getLastStatusMessage());
        active->setCurrentProgram (0);
        expect (pumpUntil ([&] { return controller.isListeningPresetModified(); }));

        beginTest ("Isolated inspector dials refresh confirmed native text at the same numeric value");
        ConsoleInspectorComponent inspector (controller);
        auto panel = makeConsoleInsertParameters (controller, inspector, "master", saved.id);
        TestUiRoot root;
        root.setSize (320, 100);
        root.addToDesktop (0);
        root.setVisible (true);
        root.addAndMakeVisible (*panel);
        panel->setBounds (root.getLocalBounds());
        auto* knob = dynamic_cast<ConsoleKnob*> (panel->getChildComponent (0));
        expect (knob != nullptr);
        if (! knob) return;
        juce::TextEditor* field = nullptr;
        for (auto* child : knob->getChildren())
            if (auto* editor = dynamic_cast<juce::TextEditor*> (child)) field = editor;
        expect (field && field->isReadOnly() && field->getTooltip().isNotEmpty());
        if (! field) return;
        const auto before = field->getText();
        knob->slider().setValue (0.375, juce::sendNotificationSync);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (180);
        expectWithinAbsoluteError (active->getParameters().getFirst()->getValue(), 0.375f, 0.00001f);
        expect (field->getText() != before);
        expectEquals (field->getText(), knob->slider().getTextFromValue (0.375));
    }
};

PluginIsolationTests pluginIsolationTests;
}
#endif
