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
        beginTest ("New Aux creates the post-fader send in one edit and tracks the actual mix width");
        const auto matching = player.createVirtualChannel (ConsoleBusRole::aux, ConsoleBusFormat::outputLayout, {}, "speaker.L");
        const auto fixed = player.createVirtualChannel (ConsoleBusRole::group, ConsoleBusFormat::stereo);
        if (matching.isEmpty() || fixed.isEmpty()) { expect (false, player.getLastStatusMessage()); return; }
        for (auto layout : {OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                            OutputLayout::sevenOneTwo, OutputLayout::stereo})
        {
            expect (player.setOutputLayout (layout).isEmpty());
            const auto& mix = player.getConsoleState();
            const auto& routes = mix.findChannel ("speaker.L")->sends;
            expect (routes.size() == 1 && routes.front().targetChannelId == matching && routes.front().tap == ConsoleSendTap::postFader);
            expectEquals (consoleChannelWidth (*mix.findChannel (matching), player.getOutputLayout()), getChannelCount (layout));
            expectEquals (consoleChannelWidth (*mix.findChannel (fixed), player.getOutputLayout()), 2);
        }
        expect (player.removeVirtualChannel (matching).wasOk() && player.removeVirtualChannel (fixed).wasOk());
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

        beginTest ("Copies retain the source processor and snapshot, with independent programs and bypass");
        if (! moved) return;
        constexpr auto copyInsert = PlayerController::InsertTransfer::copy;
        expect (player.setPluginBypassedInChannel ("speaker.L", 0, true));
        await ([&] (auto cb) { player.movePluginBetweenChannels ("speaker.L", 0, "speaker.L", 0, cb, copyInsert); });
        auto* local = player.getChannelPluginForEditor ("speaker.L", 0);
        expect (local && local != moved && player.getChannelPluginForEditor ("speaker.L", 1) == moved);
        if (! local || local == moved) return;
        expectEquals (local->getCurrentProgram(), 2);
        expect (player.getConsoleState().findChannel ("speaker.L")->inserts.getSlot (0)->bypassed);
        local->setCurrentProgram (1);
        expectEquals (moved->getCurrentProgram(), 2);
        await ([&] (auto cb) { player.movePluginBetweenChannels ("speaker.L", 0, group, 0, cb, copyInsert); });
        auto* copied = player.getChannelPluginForEditor (group, 0);
        expect (copied && copied != local && player.getChannelPluginForEditor ("speaker.L", 0) == local);
        if (! copied) return;
        expectEquals (copied->getCurrentProgram(), 1);
        expect (player.setPluginBypassedInChannel (group, 0, false));
        expect (player.getConsoleState().findChannel ("speaker.L")->inserts.getSlot (0)->bypassed);
        expect (player.removePluginFromChannel (group, 0));
        expect (player.removePluginFromChannel ("speaker.L", 0));
        expect (player.setPluginBypassedInChannel ("speaker.L", 0, false));

        beginTest ("A copy to an incompatible channel leaves both chains intact");
        await ([&] (auto cb) { player.addPluginToChannelAsync (group, stereoOnly, cb); });
        auto* stereo = player.getChannelPluginForEditor (group, 0);
        expect (stereo != nullptr);
        await ([&] (auto cb) { player.movePluginBetweenChannels (group, 0, "speaker.L", 0, cb, copyInsert); }, false);
        expect (player.getChannelPluginForEditor (group, 0) == stereo);
        expect (player.getChannelPluginForEditor ("speaker.L", 0) == moved);
        expectEquals (player.getConsoleState().findChannel ("speaker.L")->inserts.size(), 1);
        expect (player.removePluginFromChannel (group, 0));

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
        const auto groupSlot = player.getConsoleState().findChannel (group)->inserts.getSlot (0)->id;
        const auto retainedGroup = player.retainChannelPluginForEditor (group, groupSlot);
        if (! retainedGroup) { expect (false, "The group editor should retain its insert."); return; }
        expect (player.removeVirtualChannel (group).wasOk());
        const auto afterRemoval = player.getStateRevision();
        retainedGroup->getProcessor()->setCurrentProgram (0);
        expectEquals (player.getStateRevision(), afterRemoval);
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
        const auto replacement = player.retainChannelPluginForEditor ("master", replacedId);
        if (! original || ! replacement) { expect (false, "Expected both retained processors."); return; }
        expect (replacement != original);
        expect (player.retainChannelPluginForEditor ("master", siblingId) == sibling);
        const auto afterReplacement = player.getStateRevision();
        original->getProcessor()->setCurrentProgram (1);
        expectEquals (player.getStateRevision(), afterReplacement);
        replacement->getProcessor()->setCurrentProgram (1);
        expect (player.getStateRevision() > afterReplacement);

        beginTest ("Removing an insert during asynchronous replacement leaves its sibling in place");
        await ([&] (auto cb)
        {
            player.replacePluginInChannelAsync ("master", replacedId, adaptable, cb);
            expect (player.removePluginFromChannel ("master", 1));
        }, false);
        expectEquals (master.size(), 1);
        expect (player.retainChannelPluginForEditor ("master", siblingId) == sibling);

        beginTest ("Resetting one strip preserves inserts, sends, routing, the other strips and Master");
        using Part = PlayerController::ChannelReset;
        const auto bus = player.createVirtualChannel (ConsoleBusRole::aux, ConsoleBusFormat::stereo, "Room");
        const auto mixBus = player.createVirtualChannel (ConsoleBusRole::group, ConsoleBusFormat::stereo);
        expect (player.setChannelOutputRoute ("speaker.L", { mixBus }).wasOk());
        ConsoleSendState reverb;
        reverb.targetChannelId = bus;
        reverb.gainDb = -8;
        expect (player.addChannelSend ("speaker.L", reverb).wasOk());
        expect (player.setChannelMix ("speaker.R", -3, false, false, false).wasOk());
        expect (player.setChannelMix (bus, -5, true, false, false).wasOk());
        expect (player.resetChannel (bus, Part::strip).wasOk());
        expect (player.getConsoleState().findChannel (bus)->soloSafe);
        OutputEqualizer boost;
        boost.bands[2].gainDb = 4;
        const auto beforeReset = device->callbackAttachments;
        expect (player.setChannelPre ("speaker.L", -8, true).wasOk());
        expect (player.setChannelMix ("speaker.L", -11, true, false, true).wasOk());
        expect (player.setChannelEqualizer ("speaker.L", boost).wasOk());
        expect (player.resetChannel ("speaker.L", Part::equalizer).wasOk());
        expect (! player.canResetChannel ("speaker.L", Part::equalizer));
        expect (player.getConsoleState().findChannel ("speaker.L")->muted);
        expect (player.setChannelEqualizer ("speaker.L", boost).wasOk());
        expect (player.resetChannel ("speaker.L", Part::strip).wasOk());
        const auto& clean = *player.getConsoleState().findChannel ("speaker.L");
        expect (clean.equalizer == OutputEqualizer {} && ! clean.polarityInverted && ! clean.muted && ! clean.soloSafe);
        expectEquals (clean.faderDb, 0.f);
        expectEquals (clean.trimDb, 0.f);
        expectEquals (clean.outputRoute.targetChannelId, mixBus);
        expect (clean.sends.size() == 1 && clean.sends.front().targetChannelId == bus);
        expectEquals (player.getConsoleState().findChannel ("speaker.R")->faderDb, -3.f);
        expectEquals (device->callbackAttachments, beforeReset);
        const auto revision = player.getStateRevision();
        expect (player.resetChannel ("speaker.L", Part::strip).wasOk());
        expect (player.getStateRevision() == revision);
        expect (player.resetChannel ("speaker.L", Part::routing).wasOk());
        const auto& routed = *player.getConsoleState().findChannel ("speaker.L");
        expect (routed.sends.empty() && routed.outputRoute.targetChannelId == "master");
        expect (player.retainChannelPluginForEditor ("speaker.L", leftId) == oldLeft);
        expect (player.retainChannelPluginForEditor ("master", siblingId) == sibling);

        beginTest ("Clearing a chain removes its audio graph and cancels unfinished additions to that chain");
        await ([&] (auto cb)
        {
            player.addPluginToChannelAsync ("speaker.L", adaptable, cb);
            expect (player.resetChannel ("speaker.L", Part::inserts).wasOk());
        }, false);
        expect (player.getConsoleState().findChannel ("speaker.L")->inserts.isEmpty());
        expect (player.retainChannelPluginForEditor ("speaker.L", leftId) == nullptr);
        expect (player.retainChannelPluginForEditor ("master", siblingId) == sibling);
        expect (player.resetChannel ("master", Part::inserts).wasOk());
        expect (player.retainChannelPluginForEditor ("master", siblingId) == nullptr);
        expect (! player.canResetChannel ("master", Part::routing));

        beginTest ("Stage resets preserve unrelated source controls, speaker positions and volume");
        using Stage = PlayerController::StageReset;
        SourceEffects fx;
        fx.enabled = fx.vinyl.fast = true;
        fx.tape.speed = -4;
        player.setSourceEffects (fx);
        player.setVolume (.31);
        player.setLoudnessPreferences ({ LoudnessMode::album, -14., false });
        player.setSongTransitionSettings ({ SongTransitionMode::crossfade, 6, 4 });
        auto field = player.getSpatialSettings();
        field.mode = Spatial::Mode::pair;
        field.headphones = true;
        field.yaw = 28;
        field.map (OutputLayout::stereo, true).assign (0, 1);
        player.setSpatialSettings (field);
        expect (player.resetStage (Stage::speed).wasOk());
        expect (! player.getSourceEffects().enabled && ! player.getSourceEffects().vinyl.fast);
        expectEquals (player.getSourceEffects().tape.speed, -4.f);
        expect (player.getSpatialSettings().headphones);
        expect (player.resetStage (Stage::spatial).wasOk());
        const auto cleared = player.getSpatialSettings();
        expect (cleared.mode == Spatial::Mode::direct && ! cleared.headphones);
        expect (cleared.virtualRooms == field.virtualRooms);
        expect (player.getLoudnessPreferences().mode == LoudnessMode::album);
        expect (player.resetStage (Stage::normalization).wasOk());
        expect (player.getLoudnessPreferences().mode == LoudnessMode::off);
        expect (player.getSongTransitionSettings().mode == SongTransitionMode::crossfade);
        expect (player.resetStage (Stage::transitions).wasOk());
        expect (player.getSongTransitionSettings() == SongTransitionSettings {});
        expectWithinAbsoluteError (player.getViewState().volume, .31, .00001);

        beginTest ("Monitor checks, playback volume, room calibration and rate options reset independently");
        player.setMasterDim (true);
        player.setMasterMonoCheck (true);
        player.setLoudnessComparisonEnabled (true);
        expect (player.setOutputCalibration ({ juce::AudioChannelSet::left, -3, 10, true }).wasOk());
        expect (player.resetStage (Stage::monitor).wasOk());
        expect (! player.isMasterDim() && ! player.isMasterMonoCheck());
        expect (player.getLoudnessComparisonStatus().enabled);
        expect (player.resetStage (Stage::levelMatch).wasOk());
        expect (! player.getLoudnessComparisonStatus().enabled);
        expect (player.canResetStage (Stage::calibration));
        expect (player.resetStage (Stage::calibration).wasOk());
        expect (! player.canResetStage (Stage::calibration));
        expectWithinAbsoluteError (player.getViewState().volume, .31, .00001);
        expect (player.resetStage (Stage::volume).wasOk());
        expectWithinAbsoluteError (player.getViewState().volume, PlayerAppState {}.volume, .00001);
        expect (player.setOutputPolicy ({ SampleRateMode::fixed, true, false }).isEmpty());
        expect (player.resetStage (Stage::ratePolicy).wasOk());
        expect (player.getOutputPolicy().mode == SampleRateMode::system && player.getOutputPolicy().highQuality);
        expect (player.resetStage (Stage::resampling).wasOk());
        expect (player.getOutputPolicy() == OutputPolicy {});

        beginTest ("Port and strip resets respect the current layout and ignore dormant speakers");
        for (auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                             OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            expect (player.setOutputLayout (layout).isEmpty());
            const auto outputs = toAudioChannelSet (layout);
            const auto id = consoleSpeakerId (outputs.getTypeOfChannel (outputs.size() - 1));
            expect (player.setChannelPre (id, -5, true).wasOk());
            auto ports = player.getAudioDeviceSettings().outputRouting;
            if (ports.size() != static_cast<size_t> (outputs.size())) { expect (false); continue; }
            std::swap (ports.front(), ports.back());
            expect (player.setOutputRouting (ports).isEmpty());
            expect (player.resetChannel (id, Part::strip).wasOk());
            expect (player.getAudioDeviceSettings().outputRouting == ports);
            expect (player.resetStage (Stage::outputPorts).wasOk());
            const auto restored = player.getAudioDeviceSettings().outputRouting;
            for (int i = 0; i < outputs.size(); ++i) expectEquals (restored.at (static_cast<size_t> (i)), i);
            if (layout == OutputLayout::stereo) expect (player.resetChannel (center, Part::strip).failed());
        }
    }
};

static ConsoleControllerTests consoleControllerTests;
