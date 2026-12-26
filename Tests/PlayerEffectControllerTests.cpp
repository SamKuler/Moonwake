#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestProfile.h"
#include "i18n/TranslationManager.h"

#include <stdexcept>
#include <thread>

namespace
{
class ControllerTestPlugin final : public juce::AudioPluginInstance
{
public:
    explicit ControllerTestPlugin (bool failsPreparationToUse = false)
        : AudioPluginInstance (BusesProperties()
              .withInput ("Input", juce::AudioChannelSet::stereo(), true)
              .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          failsPreparation (failsPreparationToUse)
    {
        juce::AudioProcessor::addParameter (bypass = new juce::AudioParameterBool ("bypass", "Bypass", false));
    }
    const juce::String getName() const override { return "Controller test effect"; }
    void fillInPluginDescription (juce::PluginDescription& description) const override
    {
        description.name = getName();
        description.pluginFormatName = "VST3";
    }
    void prepareToPlay (double, int) override
    {
        if (failsPreparation)
        {
            updateHostDisplay();
            throw std::runtime_error ("fixture preparation failure");
        }
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layout) const override
    {
        return layout.getMainInputChannelSet() == layout.getMainOutputChannelSet()
            && ! layout.getMainInputChannelSet().isDisabled();
    }
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        if (! bypass->get()) buffer.applyGain (0.5f);
    }
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypass; }
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    std::function<void()> onStateRead;
    void getStateInformation (juce::MemoryBlock& state) override
    {
        if (onStateRead) onStateRead();
        const int value = bypass->get() ? 1 : 0;
        state.replaceAll (&value, sizeof (value));
    }
    void setStateInformation (const void* data, int size) override
    {
        if (size != static_cast<int> (sizeof (int))) return;
        int value = 0;
        std::memcpy (&value, data, sizeof (value));
        if (value < 0) throw std::runtime_error ("fixture state restore failure");
        bypass->setValueNotifyingHost (value != 0 ? 1.0f : 0.0f);
    }
private:
    juce::AudioParameterBool* bypass = nullptr;
    bool failsPreparation = false;
};

class ControllerTestFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "VST3"; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool fileMightContainThisPluginType (const juce::String&) override { return true; }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
protected:
    void createPluginInstance (const juce::PluginDescription& description, double, int,
                               PluginCreationCallback callback) override
    {
        callback (std::make_unique<ControllerTestPlugin> (description.name == "prepare failure"), {});
    }
};

bool dispatchEffectsUntil (const std::function<bool()>& done)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
    while (! done() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return done();
}
}

class PlayerEffectControllerTests final : public juce::UnitTest
{
public:
    PlayerEffectControllerTests() : UnitTest ("PlayerEffectController", "app") {}
    void runTest() override
    {
        beginTest ("theme accent is persistent and independent of appearance, workspace and audio");
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                  OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            PlayerController controller (std::move (backend));
            expect (controller.setOutputLayout (layout).isEmpty());
            expect (controller.getThemeAccentColour() == juce::Colour (0xff60646a));
            const auto revision = controller.getStateRevision();
            const auto audioRevision = controller.getAudioDeviceConfigurationRevision();
            const auto effectRevision = controller.getEffectChainRevision();
            const auto setupChanges = device->setupChanges;
            const auto callbacks = device->callbackAttachments;
            const auto before = controller.getViewState();
            controller.setThemeAccentColour (juce::Colour (0x774488cc));
            expect (controller.getThemeAccentColour() == juce::Colour (0xff4488cc));
            expectEquals (controller.getStateRevision(), revision + 1);
            controller.setThemeAccentColour (juce::Colour (0x224488cc));
            expectEquals (controller.getStateRevision(), revision + 1);
            expect (controller.getViewState().workspaceMode == before.workspaceMode);
            expect (controller.getAppearanceMode() == before.appearanceMode);
            expect (controller.getViewState().transportIntent == before.transportIntent);
            expect (controller.getViewState().outputLayout == layout);
            controller.setAppearanceMode (AppearanceMode::dark);
            controller.setWorkspaceMode (WorkspaceMode::studio);
            expect (controller.getThemeAccentColour() == juce::Colour (0xff4488cc));
            expectEquals (controller.getAudioDeviceConfigurationRevision(), audioRevision);
            expectEquals (controller.getEffectChainRevision(), effectRevision);
            expectEquals (device->setupChanges, setupChanges);
            expectEquals (device->callbackAttachments, callbacks);

            PlayerAppState snapshot;
            juce::String error;
            expect (controller.captureStateSnapshot (snapshot, error), error);
            expect (snapshot.themeAccent == juce::Colour (0xff4488cc));
            PlayerController restored (std::make_unique<LibraryAudioBackend>());
            StateRestoreResult restore;
            restore.state = AppStateStore::fromValueTree (AppStateStore::toValueTree (snapshot));
            expect (restored.applyPreparedState (std::move (restore)));
            expect (restored.getThemeAccentColour() == juce::Colour (0xff4488cc));
            expect (restored.getAppearanceMode() == AppearanceMode::dark);
            expect (restored.getViewState().workspaceMode == WorkspaceMode::studio);
            expectEquals (juce::String (workspaceDisplayName (restored.getViewState().workspaceMode)), juce::String ("Studio B"));
        }

        beginTest ("appearance and workspace preferences remain independent");
        {
            PlayerController controller (std::make_unique<LibraryAudioBackend>());
            expect (controller.getViewState().workspaceMode == WorkspaceMode::listening);
            expectEquals (juce::String (workspaceDisplayName (controller.getViewState().workspaceMode)), juce::String ("Listening A"));
            controller.setDarkAppearance (true);
            controller.setWorkspaceMode (WorkspaceMode::studio);
            expect (controller.getViewState().darkAppearance);
            controller.setWorkspaceMode (WorkspaceMode::listening);
            expect (controller.getViewState().darkAppearance);
            controller.setDarkAppearance (false);
            expect (controller.getViewState().workspaceMode == WorkspaceMode::listening);
            expect (! controller.getViewState().darkAppearance);
            controller.setSystemDarkAppearance (true);
            expect (! controller.isDarkAppearance(), "An explicit appearance is independent of the system setting");
            controller.setAppearanceMode (AppearanceMode::system);
            expect (controller.isDarkAppearance());
            controller.setWorkspaceMode (WorkspaceMode::studio);
            expect (controller.getAppearanceMode() == AppearanceMode::system);
            controller.setSystemDarkAppearance (false);
            expect (! controller.isDarkAppearance());
            expect (controller.getViewState().workspaceMode == WorkspaceMode::studio);
        }

        beginTest ("async insertion failure completes once and preserves the existing graph and model");
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                  OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            PlayerController controller (std::make_unique<LibraryAudioBackend>());
            const auto plugins = installTestFormat (controller);
            expect (controller.setOutputLayout (layout).isEmpty());
            expect (insert (controller, plugins[0]));
            const auto revision = controller.getEffectChainRevision();
            const auto stateRevision = controller.getStateRevision();
            const auto slotId = controller.getEffectChain().getSlot (0)->id;
            int completions = 0;
            bool accepted = true;
            juce::String error;
            controller.addPluginByIdentifierAsync (plugins[1].createIdentifierString(),
                [&] (bool ok, const juce::String& message)
                {
                    ++completions;
                    accepted = ok;
                    error = message;
                });
            expect (dispatchEffectsUntil ([&] { return completions != 0; }));
            expectEquals (completions, 1);
            expect (! accepted);
            expect (error.isNotEmpty());
            expectEquals (controller.getLastStatusMessage(), error);
            expectEquals (controller.getEffectChain().size(), 1);
            expectEquals (controller.audioEngine.getEffectPluginCount(), 1);
            expectEquals (controller.getEffectChain().getSlot (0)->id, slotId);
            expectEquals (controller.getEffectChainRevision(), revision);
            expectEquals (controller.getStateRevision(), stateRevision);
            expect (insert (controller, plugins[0]));
            expect (controller.moveEffect (0, 1));
            expect (controller.removeEffectAtIndex (1));
            expectEquals (controller.audioEngine.getEffectPluginCount(), 1);
        }

        beginTest ("session restore records preparation and state errors and continues to later effects");
        {
            PlayerController controller (std::make_unique<LibraryAudioBackend>());
            const auto plugins = installTestFormat (controller);
            StateRestoreResult restore;
            restore.state.emplace();
            auto& chain = restore.state->effectChain;
            chain.addSlot (plugins[1].name, plugins[1].createIdentifierString(), "VST3");
            const auto brokenStateId = chain.addSlot (plugins[0].name, plugins[0].createIdentifierString(), "VST3");
            const int rejectedState = -1;
            chain.getSlotById (brokenStateId)->serializedState.replaceAll (&rejectedState, sizeof (rejectedState));
            chain.addSlot (plugins[0].name, plugins[0].createIdentifierString(), "VST3");
            expect (controller.applyPreparedState (std::move (restore)));
            expect (dispatchEffectsUntil ([&] { return ! controller.isPresetApplyRunning(); }));
            expectEquals (controller.getEffectChain().size(), 3);
            expectEquals (controller.audioEngine.getEffectPluginCount(), 1);
            expect (! controller.getEffectChain().getSlot (0)->available);
            expect (! controller.getEffectChain().getSlot (1)->available);
            expect (controller.getEffectChain().getSlot (2)->available);
            expect (controller.getEffectChain().getSlot (0)->errorMessage.contains ("preparing"));
            expect (controller.getEffectChain().getSlot (1)->errorMessage.contains ("fixture state restore failure"));
            expectEquals (controller.getRestoreDiagnostics().size(), 2);
            expect (controller.getLastStatusMessage().contains ("fixture state restore failure"));
            expect (insert (controller, plugins[0]));
        }

        beginTest ("notifications from an editor-retained effect stop when its slot is removed");
        {
            PlayerController controller (std::make_unique<LibraryAudioBackend>());
            const auto plugins = installTestFormat (controller);
            if (! insert (controller, plugins[0])) return;
            const auto slot = controller.getEffectChain().getSlot (0)->id;
            const auto retained = controller.retainChannelPluginForEditor ("master", slot);
            expect (retained != nullptr);
            if (! retained) return;
            auto* processor = retained->getProcessor();
            const auto before = controller.getStateRevision();
            processor->updateHostDisplay();
            expect (controller.getStateRevision() > before);
            expect (controller.removeEffectAtIndex (0));
            const auto removed = controller.getStateRevision();
            processor->updateHostDisplay();
            processor->getBypassParameter()->setValueNotifyingHost (1.0f);
            expectEquals (controller.getStateRevision(), removed);
        }

        beginTest ("a snapshot suppresses synchronous plug-in notifications while preserving concurrent edits");
        {
            PlayerController controller (std::make_unique<LibraryAudioBackend>());
            const auto plugins = installTestFormat (controller);
            if (! insert (controller, plugins[0])) return;
            auto* plugin = dynamic_cast<ControllerTestPlugin*> (controller.getEffectPluginForEditor (0));
            expect (plugin != nullptr);
            if (! plugin) return;
            plugin->onStateRead = [plugin]
            {
                plugin->updateHostDisplay();
                std::thread edit ([plugin] { plugin->updateHostDisplay(); });
                edit.join();
            };
            const auto before = controller.getStateRevision();
            ConsoleState snapshot;
            juce::String error;
            expect (controller.captureConsoleSnapshot (snapshot, error, true), error);
            expectEquals (controller.getStateRevision(), before + 1);
            plugin->updateHostDisplay();
            expectEquals (controller.getStateRevision(), before + 2);
        }

        beginTest ("native bypass notifications synchronize on the control thread and survive snapshots and presets");
        {
            PlayerController controller (std::make_unique<LibraryAudioBackend>());
            const auto plugins = installTestFormat (controller);
            expect (insert (controller, plugins[0]));
            auto* plugin = controller.getEffectPluginForEditor (0);
            if (plugin == nullptr) return;
            const auto revision = controller.getEffectChainRevision();
            std::thread notification ([&] { plugin->getBypassParameter()->setValueNotifyingHost (1.0f); });
            notification.join();
            expect (! controller.getEffectChain().getSlot (0)->bypassed,
                    "The audio-thread notification must leave model writes to the control thread.");
            controller.synchronizePlayback();
            expect (controller.getEffectChain().getSlot (0)->bypassed);
            expect (controller.getEffectChainRevision() > revision);
            PlayerAppState snapshot;
            juce::String error;
            expect (controller.captureStateSnapshot (snapshot, error), error);
            expect (snapshot.effectChain.getSlot (0)->bypassed);
            int savedBypass = 0;
            const auto& state = snapshot.effectChain.getSlot (0)->serializedState;
            if (state.getSize() == sizeof (savedBypass))
                std::memcpy (&savedBypass, state.getData(), sizeof (savedBypass));
            expectEquals (savedBypass, 1);

            PlayerController restored (std::make_unique<LibraryAudioBackend>());
            installTestFormat (restored);
            StateRestoreResult restore;
            restore.state = snapshot;
            expect (restored.applyPreparedState (std::move (restore)));
            expect (dispatchEffectsUntil ([&] { return ! restored.isPresetApplyRunning(); }));
            auto* live = restored.getEffectPluginForEditor (0);
            expect (live != nullptr);
            if (live != nullptr)
                expectWithinAbsoluteError (live->getBypassParameter()->getValue(), 1.0f, 0.0001f);
            expect (restored.getEffectChain().getSlot (0)->bypassed);

            const auto presetFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getNonexistentChildFile ("moonwake-native-bypass", ".xml");
            controller.presetFile = presetFile;
            plugin->getBypassParameter()->setValueNotifyingHost (0.0f);
            expect (controller.savePreset (PlayerController::PresetKind::effectChain, "Native bypass").wasOk());
            const auto* preset = controller.getPresetLibrary().findEffectChain (controller.getActiveEffectPresetId());
            expect (preset != nullptr && ! preset->chain.getSlot (0)->bypassed);
            expect (! controller.getEffectChain().getSlot (0)->bypassed);
            expect (! controller.isEffectPresetModified(), "A captured native bypass edit belongs to the saved baseline.");
            plugin->getBypassParameter()->setValueNotifyingHost (1.0f);
            bool applied = false, complete = false;
            expect (controller.applyPreset (PlayerController::PresetKind::effectChain,
                controller.getActiveEffectPresetId(), [&] (bool ok, const juce::String& message)
                { applied = ok; complete = true; error = message; }).wasOk());
            expect (dispatchEffectsUntil ([&] { return complete; }));
            expect (applied, error);
            expect (! controller.getEffectChain().getSlot (0)->bypassed);
            if (auto* appliedPlugin = controller.getEffectPluginForEditor (0))
                expectWithinAbsoluteError (appliedPlugin->getBypassParameter()->getValue(), 0.0f, 0.0001f);
            else expect (false, "The preset must retain its live effect.");
            presetFile.deleteFile();
        }
    }
private:
    juce::Array<juce::PluginDescription> installTestFormat (PlayerController& controller)
    {
        auto& formats = controller.pluginManager.getFormatManager();
        // Each controller owns this idle manager; replace real binary formats so
        // exceptions stay inside C++ and exercise the asynchronous host boundary.
        std::destroy_at (&formats);
        std::construct_at (&formats);
        formats.addFormat (std::make_unique<ControllerTestFormat>());
        juce::Array<juce::PluginDescription> plugins;
        for (const auto* name : { "working", "prepare failure" })
        {
            juce::PluginDescription description;
            description.name = name;
            description.pluginFormatName = "VST3";
            description.fileOrIdentifier = name;
            description.uniqueId = plugins.size() + 1;
            description.numInputChannels = description.numOutputChannels = 2;
            controller.pluginManager.getKnownPluginList().addType (description);
            plugins.add (description);
        }
        return plugins;
    }
    bool insert (PlayerController& controller, const juce::PluginDescription& plugin)
    {
        bool completed = false, accepted = false;
        juce::String error;
        controller.addPluginByIdentifierAsync (plugin.createIdentifierString(),
            [&] (bool ok, const juce::String& message)
            { completed = true; accepted = ok; error = message; });
        expect (dispatchEffectsUntil ([&] { return completed; }));
        expect (accepted, error);
        return accepted;
    }
};

static PlayerEffectControllerTests playerEffectControllerTests;

class BilingualEffectRestoreTests final : public juce::UnitTest
{
public:
    BilingualEffectRestoreTests() : UnitTest ("Bilingual effect restore diagnostics", "app") {}

    void runTest() override
    {
        using Language = I18n::Language;
        beginTest ("An unavailable insert keeps its identity and saved error in both languages");
        const auto initial = I18n::isChinese() ? Language::simplifiedChinese : Language::english;
        juce::ScopeGuard restoreLanguage { [initial] { I18n::setLanguage (initial); } };
        auto isolated = ProductPaths::isolatedProfile();
        PlayerController controller (std::make_unique<LibraryAudioBackend>());
        StateRestoreResult restore;
        restore.state.emplace();
        const juce::String name = "Master {error}";
        const juce::String identifier = "fixture-missing-plugin";
        const juce::String canonical = "Plug-in is not installed or the cache needs to be rescanned.";
        restore.state->effectChain.addSlot (name, identifier, "VST3");

        for (const auto language : { Language::simplifiedChinese, Language::english })
        {
            I18n::setLanguage (language);
            expect (controller.applyPreparedState (std::move (restore)));
            expect (dispatchEffectsUntil ([&] { return ! controller.isPresetApplyRunning(); }));
            const auto diagnostic = name + (language == Language::simplifiedChinese
                ? juce::String::fromUTF8 ("：插件未安装或需要重新扫描缓存。") : ": " + canonical);
            expect (controller.getRestoreDiagnostics().contains (diagnostic));
            expect (controller.getLastStatusMessage().contains (diagnostic));

            restore = {};
            juce::String error;
            expect (controller.captureStateSnapshot (restore.state.emplace(), error), error);
            const auto* slot = restore.state->effectChain.getSlot (0);
            expect (slot && ! slot->available);
            if (! slot) return;
            expectEquals (slot->pluginName, name);
            expectEquals (slot->pluginIdentifier, identifier);
            expectEquals (slot->errorMessage, canonical);
        }
    }
};

static BilingualEffectRestoreTests bilingualEffectRestoreTests;
