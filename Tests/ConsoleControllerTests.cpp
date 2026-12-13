#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"

namespace
{
class StripTestPlugin final : public juce::AudioPluginInstance
{
public:
    explicit StripTestPlugin (bool stereoOnlyIn)
        : AudioPluginInstance (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                                .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          stereoOnly (stereoOnlyIn) {}
    const juce::String getName() const override { return "Console test insert"; }
    void fillInPluginDescription (juce::PluginDescription&) const override {}
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& b) const override
    {
        return b.getMainInputChannelSet() == b.getMainOutputChannelSet()
            && (stereoOnly ? b.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
                           : ! b.getMainInputChannelSet().isDisabled());
    }
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 3; }
    int getCurrentProgram() override { return program; }
    void setCurrentProgram (int value) override { program = value; updateHostDisplay (ChangeDetails().withProgramChanged (true)); }
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& bytes) override { bytes.replaceAll (&program, sizeof (program)); }
    void setStateInformation (const void* data, int size) override
    { if (size == sizeof (program)) std::memcpy (&program, data, sizeof (program)); }
private:
    const bool stereoOnly;
    int program = 0;
};

class StripTestFormat final : public juce::AudioPluginFormat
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
    void createPluginInstance (const juce::PluginDescription& d, double, int, PluginCreationCallback cb) override
    { cb (std::make_unique<StripTestPlugin> (d.name == "Stereo processor"), {}); }
};

bool dispatchUntil (const std::function<bool()>& predicate)
{
    const auto end = juce::Time::getMillisecondCounterHiRes() + 5000;
    while (! predicate() && juce::Time::getMillisecondCounterHiRes() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return predicate();
}
}

class ConsoleControllerTests final : public juce::UnitTest
{
public:
    ConsoleControllerTests() : UnitTest ("ConsoleController", "app") {}
    void runTest() override
    {
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        PlayerController player (std::move (backend));
        auto& formats = player.pluginManager.getFormatManager();
        std::destroy_at (&formats);
        std::construct_at (&formats);
        formats.addFormat (std::make_unique<StripTestFormat>());
        auto registerPlugin = [&] (const juce::String& name, int uid)
        {
            juce::PluginDescription d;
            d.name = d.fileOrIdentifier = name;
            d.uniqueId = uid;
            d.pluginFormatName = "VST3";
            d.numInputChannels = d.numOutputChannels = 2;
            player.pluginManager.getKnownPluginList().addType (d);
            return d.createIdentifierString();
        };
        const auto adaptable = registerPlugin ("Width-adaptive processor", 1);
        const auto stereoOnly = registerPlugin ("Stereo processor", 2);
        const auto await = [&] (auto action, bool expected = true)
        {
            int completions = 0;
            bool success = false;
            juce::String message;
            action ([&] (bool ok, juce::String detail) { ++completions; success = ok; message = detail; });
            expect (dispatchUntil ([&] { return completions > 0; }));
            expectEquals (completions, 1);
            expect (success == expected, message);
            return success;
        };
        beginTest ("Mute and Solo retain legacy speaker gains beyond the fader stops");
        for (auto linear : { 0.001f, 2.0f })
        {
            expect (player.setOutputChannelMix (juce::AudioChannelSet::left, linear, true, false));
            const auto original = player.getConsoleState().findChannel ("speaker.L")->faderDb;
            expect (player.setChannelMix ("speaker.L", original, false, true, false).wasOk());
            const auto* updated = player.getConsoleState().findChannel ("speaker.L");
            expect (!updated->muted && updated->solo && juce::exactlyEqual (original, updated->faderDb));
            expect (player.setChannelMix ("speaker.L", 7.0f, false, false, false).failed());
        }
        player.resetOutputChannelMix();
        beginTest ("Channel CRUD validates all edges before publishing and repairs routes on deletion");
        expect (! player.hasActiveConsoleInserts());
        const auto group = player.createVirtualChannel (ConsoleBusRole::group, ConsoleBusFormat::stereo);
        const auto aux = player.createVirtualChannel (ConsoleBusRole::aux, ConsoleBusFormat::outputLayout);
        expect (group.isNotEmpty() && aux.isNotEmpty());
        if (group.isEmpty() || aux.isEmpty()) return;
        expect (player.getConsoleState().findChannel (aux)->soloSafe);
        expect (player.setChannelOutputRoute (group, { aux }).wasOk());
        expect (player.setChannelOutputRoute (aux, { group }).failed());
        expectEquals (player.getConsoleState().findChannel (aux)->outputRoute.targetChannelId, juce::String ("master"));
        ConsoleSendState send;
        send.targetChannelId = aux;
        expect (player.addChannelSend ("speaker.L", send).wasOk());
        expect (player.removeVirtualChannel (aux).wasOk());
        expect (player.getConsoleState().findChannel ("speaker.L")->sends.empty());
        expectEquals (player.getConsoleState().findChannel (group)->outputRoute.targetChannelId, juce::String ("master"));

        beginTest ("Inserts target their initiating strip, enforce width, and survive a cross-strip move");
        await ([&] (auto cb) { player.addPluginToChannelAsync ("speaker.L", stereoOnly, cb); }, false);
        expect (player.getConsoleState().findChannel ("speaker.L")->inserts.isEmpty());
        await ([&] (auto cb) {
            player.addPluginToChannelAsync (group, adaptable, cb);
            player.selectConsoleChannel ("speaker.R");
        });
        expect (player.hasActiveConsoleInserts());
        if (auto* plugin = player.getChannelPluginForEditor (group, 0)) plugin->setCurrentProgram (2);
        else { expect (false, "The group should own the insert."); return; }
        await ([&] (auto cb) { player.movePluginBetweenChannels (group, 0, "speaker.L", 0, cb); });
        expect (player.getConsoleState().findChannel (group)->inserts.isEmpty());
        auto* moved = player.getChannelPluginForEditor ("speaker.L", 0);
        expect (moved != nullptr);
        if (moved) expectEquals (moved->getCurrentProgram(), 2);

        beginTest ("Output layout changes unload dormant speakers and reactivate the saved native state");
        expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());
        const auto center = consoleSpeakerId (juce::AudioChannelSet::centre);
        await ([&] (auto cb) { player.addPluginToChannelAsync (center, adaptable, cb); });
        auto* native = player.getChannelPluginForEditor (center, 0);
        if (! native) { expect (false); return; }
        native->setCurrentProgram (1);
        expect (player.setOutputLayout (OutputLayout::fiveOneTwo).isEmpty());
        expect (player.setOutputLayout (OutputLayout::sevenOneTwo).isEmpty());
        expect (player.setOutputLayout (OutputLayout::stereo).isEmpty());
        expect (player.getChannelPluginForEditor (center, 0) == nullptr);
        const auto* dormant = player.getConsoleState().findChannel (center)->inserts.getSlot (0);
        expect (dormant && dormant->serializedState.getSize() == sizeof (int));
        expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());
        expect (dispatchUntil ([&] { return ! player.isPresetApplyRunning(); }));
        native = player.getChannelPluginForEditor (center, 0);
        expect (native != nullptr);
        if (native) expectEquals (native->getCurrentProgram(), 1);
        const auto setups = device->setupChanges, attachments = device->callbackAttachments;
        player.setWorkspaceMode (WorkspaceMode::studio);
        player.setWorkspaceMode (WorkspaceMode::listening);
        expectEquals (device->setupChanges, setups);
        expectEquals (device->callbackAttachments, attachments);

        beginTest ("Selected-channel presets and whole-console listening presets restore distinct chains");
        juce::TemporaryFile presets (".xml");
        player.presetFile = presets.getFile();
        player.selectConsoleChannel ("speaker.L");
        expect (player.savePreset (PlayerController::PresetKind::effectChain, "Speaker inserts").wasOk());
        const auto effectId = player.getActiveEffectPresetId();
        player.selectConsoleChannel (group);
        await ([&] (auto cb) { expect (player.applyPreset (PlayerController::PresetKind::effectChain, effectId, cb).wasOk()); });
        expect (player.getChannelPluginForEditor (group, 0) != nullptr);
        expect (player.getChannelPluginForEditor ("speaker.L", 0) != nullptr);
        expect (player.getConsoleState().findChannel ("master")->inserts.isEmpty());
        expect (player.savePreset (PlayerController::PresetKind::listening, "Mix").wasOk());
        const auto listeningId = player.getActiveListeningPresetId();
        expect (player.removeVirtualChannel (group).wasOk());
        await ([&] (auto cb) { expect (player.applyPreset (PlayerController::PresetKind::listening, listeningId, cb).wasOk()); });
        expectEquals (player.getConsoleState().selectedChannelId, group);
        native = player.getChannelPluginForEditor (group, 0);
        expect (native != nullptr);
        if (native) expectEquals (native->getCurrentProgram(), 2);

        beginTest ("Replacing a session drops prior speaker inserts even when Master is empty");
        StateRestoreResult emptySession;
        emptySession.state.emplace();
        expect (player.applyPreparedState (std::move (emptySession)));
        expect (player.getChannelPluginForEditor ("speaker.L", 0) == nullptr);
        expect (player.getConsoleState().findChannel ("speaker.L")->inserts.isEmpty());
        await ([&] (auto cb) { player.addPluginToChannelAsync ("speaker.L", adaptable, cb); });
        expect (player.getChannelPluginForEditor ("speaker.L", 0) != nullptr);

        beginTest ("Replacing an insert preserves the slot and its siblings, or leaves the old processor on failure");
        const auto leftId = player.getConsoleState().findChannel ("speaker.L")->inserts.getSlot (0)->id;
        const auto oldLeft = player.retainChannelPluginForEditor ("speaker.L", leftId);
        await ([&] (auto cb) { player.replacePluginInChannelAsync ("speaker.L", leftId, stereoOnly, cb); }, false);
        expect (player.retainChannelPluginForEditor ("speaker.L", leftId) == oldLeft);
        expectEquals (player.getConsoleState().findChannel ("speaker.L")->inserts.getSlot (0)->pluginIdentifier, adaptable);

        const EffectScope stereoScope { juce::AudioChannelSet::left, juce::AudioChannelSet::right };
        await ([&] (auto cb) { player.addPluginToChannelAsync ("master", adaptable, cb, stereoScope); });
        await ([&] (auto cb) { player.addPluginToChannelAsync ("master", adaptable, cb); });
        const auto& master = player.getConsoleState().findChannel ("master")->inserts;
        const auto replacedId = master.getSlot (0)->id, siblingId = master.getSlot (1)->id;
        const auto original = player.retainChannelPluginForEditor ("master", replacedId);
        const auto sibling = player.retainChannelPluginForEditor ("master", siblingId);
        expect (player.setPluginBypassedInChannel ("master", 0, true));
        await ([&] (auto cb)
        {
            player.replacePluginInChannelAsync ("master", replacedId, stereoOnly, cb);
            expect (player.movePluginInChannel ("master", 0, 1));
        });
        const auto* replaced = master.getSlot (1);
        expect (replaced && replaced->id == replacedId && replaced->scope == stereoScope
                && replaced->bypassed && replaced->pluginIdentifier == stereoOnly);
        expect (player.retainChannelPluginForEditor ("master", replacedId) != original);
        expect (player.retainChannelPluginForEditor ("master", siblingId) == sibling);

        beginTest ("Removing an insert during asynchronous replacement leaves its sibling in place");
        await ([&] (auto cb)
        {
            player.replacePluginInChannelAsync ("master", replacedId, adaptable, cb);
            expect (player.removePluginFromChannel ("master", 1));
        }, false);
        expectEquals (master.size(), 1);
        expect (player.retainChannelPluginForEditor ("master", siblingId) == sibling);
    }
};

static ConsoleControllerTests consoleControllerTests;
