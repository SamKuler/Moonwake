#include "state/AppStateStore.h"
#include "state/ConsoleSerialization.h"
#include "state/ListeningPresetStore.h"

namespace
{
using Speakers = juce::AudioChannelSet;

ConsoleChannelState bus (juce::String id, ConsoleBusFormat format)
{
    ConsoleChannelState channel;
    channel.id = channel.name = id;
    channel.busFormat = format;
    return channel;
}

class ConsoleStateTests final : public juce::UnitTest
{
public:
    ConsoleStateTests() : UnitTest ("ConsoleState", "state") {}

    void runTest() override
    {
        beginTest ("Canonical speaker identities survive overlapping and dormant layouts");
        auto state = makeDefaultConsoleState();
        expectEquals (state.channels.size(), size_t (17));
        for (const auto& layout : outputLayouts())
        {
            ensureConsoleSpeakersForLayout (state, layout.layout);
            expect (validateConsoleState (state, layout.layout).wasOk(), layout.name);
            for (const auto speaker : layout.channels.getChannelTypes())
                expect (state.findChannel (consoleSpeakerId (speaker)) != nullptr);
        }
        auto& surround = *state.findChannel (consoleSpeakerId (Speakers::leftSurround));
        auto& side = *state.findChannel (consoleSpeakerId (Speakers::leftSurroundSide));
        surround.faderDb = -5;
        side.faderDb = -8;
        side.outputRoute.targetSlot = 8;
        expect (validateConsoleState (state, OutputLayout::sevenOneTwo).wasOk());
        ensureConsoleSpeakersForLayout (state, OutputLayout::fiveOne);
        expect (validateConsoleState (state, OutputLayout::fiveOne).wasOk());
        side.outputRoute.targetSlot = -1;
        expectEquals (surround.faderDb, -5.0f);
        expectEquals (side.faderDb, -8.0f);

        beginTest ("Routes and disabled sends participate in cycle and width validation");
        state.channels.push_back (bus ("group", ConsoleBusFormat::stereo));
        state.channels.push_back (bus ("aux", ConsoleBusFormat::outputLayout));
        state.channels.push_back (bus ("mono", ConsoleBusFormat::mono));
        auto& group = *state.findChannel ("group");
        auto& aux = *state.findChannel ("aux");
        auto check = [&] { return validateConsoleState (state, OutputLayout::fiveOne); };
        group.outputRoute.targetChannelId = "group";
        expect (check().failed());
        group.outputRoute.targetChannelId = "aux";
        aux.outputRoute.targetChannelId = "group";
        expect (validateConsoleState (state, OutputLayout::stereo).failed());
        aux.outputRoute.targetChannelId = "master";
        aux.sends.push_back ({ "s", "group", -6, ConsoleSendTap::preFader, false });
        expect (validateConsoleState (state, OutputLayout::stereo).failed());
        group.outputRoute.targetChannelId = "master";
        expect (check().failed());
        aux.sends.clear();
        group.outputRoute.targetChannelId = "mono";
        expect (check().failed());
        group.outputRoute = { "aux", 5 };
        expect (check().failed());
        group.outputRoute.targetRightSlot = 4;
        expect (check().wasOk());
        group.outputRoute = { "master", 1 };
        expect (validateConsoleState (state, OutputLayout::stereo).failed());
        group.outputRoute = { "master" };
        auto& left = *state.findChannel ("speaker.L");
        left.outputRoute = { "group", 2 };
        expect (check().wasOk());
        left.outputRoute.targetRightSlot = 1;
        expect (check().failed());
        left.outputRoute = { "master" };

        beginTest ("Layout-width pair retains named speakers when Atmos ordinals change");
        {
            const auto oldLayout = OutputLayout::fiveOneTwo;
            const auto newLayout = OutputLayout::sevenOneTwo;
            group.outputRoute = { "master", 6 };
            anchorConsoleRoutes (state, oldLayout);
            int oldSlot = resolveConsoleSlot (group.outputRoute.targetSlot, oldLayout);
            int newSlot = resolveConsoleSlot (group.outputRoute.targetSlot, newLayout);
            expectEquals (oldSlot, 6);
            expectEquals (newSlot, 8);
            expectEquals (resolveConsoleSlot (group.outputRoute.targetRightSlot, newLayout), 9);
            expect (validateConsoleState (state, newLayout).wasOk());
            expect (validateConsoleState (state, OutputLayout::stereo).failed());
        }
        beginTest ("v1 app session distributes native states, preserves address order and room EQ");
        PlayerAppState legacy;
        legacy.outputLayout = OutputLayout::fiveOne;
        legacy.outputChannelMix = { { Speakers::left, 0.5f, false, true }, { Speakers::centreSurround, 2.0f, true, false } };
        auto& room = legacy.outputCalibration.front();
        room.trimDb = -3.0f;
        room.delayMs = 17.75;
        room.inverted = true;
        room.equalizer.bands[3] = { 3125.0, 3.25, 0.85 };
        auto& chain = legacy.effectChain;
        chain.addSlotWithId (44, "Full bus", "VST3", "bus");
        chain.addSlotWithId (17, "Left only", "AudioUnit", "left", { Speakers::left });
        chain.addSlotWithId (29, "Ordered pair", "VST3", "pair", { Speakers::right, Speakers::left });
        chain.addSlotWithId (61, "Second left", "AudioUnit", "left2", { Speakers::left });
        const unsigned char bytes[] { 0, 255, 88, 0, 1 };
        for (const int id : { 17, 29 })
        {
            chain.getSlotById (id)->serializedState.append (bytes, sizeof (bytes));
            chain.getSlotById (id)->bypassed = true;
        }
        chain.setAvailability (17, false, "Missing plug-in");
        auto legacyTree = AppStateStore::toValueTree (legacy);
        legacyTree.removeChild (legacyTree.getChildWithName ("Console"), nullptr);
        legacyTree.removeProperty ("consoleSchemaVersion", nullptr);
        juce::TemporaryFile appFile (".xml");
        expect (legacyTree.createXml()->writeTo (appFile.getFile()));
        PlayerAppState restored;
        juce::String error;
        if (! expectRead (AppStateStore::readFromFile (appFile.getFile(), restored, error), error)) return;
        auto verifyMigration = [&] (const ConsoleState& value)
        {
            const auto* master = value.findChannel ("master");
            const auto* speaker = value.findChannel ("speaker.L");
            expect (master != nullptr && speaker != nullptr);
            if (master == nullptr || speaker == nullptr) return;
            expectEquals (master->inserts.size(), 2);
            expectEquals (speaker->inserts.size(), 2);
            if (master->inserts.size() != 2 || speaker->inserts.size() != 2) return;
            expectEquals (master->inserts.getSlot (0)->id, 44);
            const auto& pair = *master->inserts.getSlot (1);
            expectEquals (pair.id, 29);
            expect (pair.scope == EffectScope { Speakers::right, Speakers::left });
            expect (pair.serializedState == chain.getSlotById (29)->serializedState && pair.bypassed);
            const auto& mono = *speaker->inserts.getSlot (0);
            expectEquals (mono.id, 17);
            expect (mono.scope.empty() && mono.bypassed && ! mono.available);
            expect (mono.serializedState == chain.getSlotById (17)->serializedState);
            expectEquals (speaker->inserts.getSlot (1)->id, 61);
            expectWithinAbsoluteError (speaker->faderDb, -6.0206f, 0.0001f);
            expect (speaker->solo && ! speaker->muted && speaker->equalizer == OutputEqualizer {});
            const auto* dormant = value.findChannel ("speaker.Cs");
            expect (dormant != nullptr && dormant->muted && dormant->faderDb > 6.0f);
        };
        verifyMigration (restored.console);
        expect (restored.outputCalibration == legacy.outputCalibration);
        auto& console = restored.console;
        console.channels.push_back (bus ("mix-bus", ConsoleBusFormat::stereo));
        auto& mixBus = *console.findChannel ("mix-bus");
        mixBus.colour = juce::Colour (0xff776655);
        mixBus.role = ConsoleBusRole::aux;
        mixBus.soloSafe = true;
        mixBus.equalizer.bands[0] = { 95.0, 0.0, 0.8, OutputEqType::highPass };
        mixBus.equalizer.bands[2] = { 833.0, -4.25, 1.77, OutputEqType::lowShelf, true };
        mixBus.equalizer.bands[4] = { 15400.0, 0.0, 0.65, OutputEqType::lowPass };
        mixBus.equalizer.bands[7] = { 12750.0, -3.0, 0.9, OutputEqType::lowPass, false, 36 };
        mixBus.outputRoute = { "master", 5, 0.0f, 2 };
        console.findChannel ("speaker.L")->sends.push_back ({ "send", mixBus.id, -2.75f, ConsoleSendTap::preFader, false });
        console.selectedChannelId = mixBus.id;
        console.inspectorExpanded = false;
        console.showRoutingRack = false;
        expect (AppStateStore::writeAtomically (restored, appFile.getFile(), error), error);
        PlayerAppState roundtrip;
        if (! expectRead (AppStateStore::readFromFile (appFile.getFile(), roundtrip, error), error)) return;
        verifyMigration (roundtrip.console);
        const auto& back = roundtrip.console;
        const auto* returned = back.findChannel (mixBus.id);
        expect (returned && returned->colour == mixBus.colour && returned->soloSafe
                && resolveConsoleSlot (returned->outputRoute.targetRightSlot, legacy.outputLayout) == 2 && returned->equalizer == mixBus.equalizer);
        expect (back.selectedChannelId == mixBus.id && ! back.inspectorExpanded && ! back.showRoutingRack);
        const auto& sends = back.findChannel ("speaker.L")->sends;
        expect (sends.size() == 1 && sends.front().tap == ConsoleSendTap::preFader && ! sends.front().enabled);
        expect (roundtrip.outputCalibration == legacy.outputCalibration);

        beginTest ("Legacy strip EQ bands keep the shelf and peak defaults and reject unknown filter settings");
        {
            auto old = AppStateStore::toValueTree (restored);
            auto eq = old.getChildWithName ("Console").getChildWithProperty ("id", mixBus.id).getChildWithName ("Equalizer");
            while (eq.getNumChildren() > 5) eq.removeChild (5, nullptr);
            for (auto band : eq)
            {
                band.removeProperty ("type", nullptr);
                band.removeProperty ("bypassed", nullptr);
            }
            ConsoleState decoded;
            if (! expectRead (ConsoleSerialization::read (old, legacy.outputLayout, decoded).wasOk(), "Legacy strip EQ")) return;
            const auto& bands = decoded.findChannel (mixBus.id)->equalizer.bands;
            expect (bands[0].type == OutputEqType::lowShelf && bands[4].type == OutputEqType::highShelf);
            expect (bands[2] == OutputEqBand { 833.0, -4.25, 1.77, OutputEqType::peak });
            expect (bands.size() == 8 && std::none_of (bands.begin() + 5, bands.end(), &OutputEqBand::isActive));
            eq.getChild (0).setProperty ("type", static_cast<int> (OutputEqType::highPass), nullptr);
            eq.getChild (0).setProperty ("slopeDbPerOctave", 48, nullptr);
            expect (ConsoleSerialization::read (old, legacy.outputLayout, decoded).wasOk());
            eq.getChild (0).setProperty ("slopeDbPerOctave", 30, nullptr);
            expect (ConsoleSerialization::read (old, legacy.outputLayout, decoded).failed());
            eq.getChild (0).removeProperty ("slopeDbPerOctave", nullptr);
            eq.getChild (2).setProperty ("type", 99, nullptr);
            expect (ConsoleSerialization::read (old, legacy.outputLayout, decoded).failed());
            eq.getChild (2).removeProperty ("type", nullptr);
            eq.getChild (2).setProperty ("bypassed", "unknown", nullptr);
            expect (ConsoleSerialization::read (old, legacy.outputLayout, decoded).failed());
        }

        beginTest ("Invalid console edits preserve the previous file and caller state");
        const auto saved = appFile.getFile().loadFileAsString();
        mixBus.outputRoute.targetChannelId = mixBus.id;
        expect (! AppStateStore::writeAtomically (restored, appFile.getFile(), error));
        expectEquals (appFile.getFile().loadFileAsString(), saved);
        mixBus.outputRoute.targetChannelId = "master";
        auto future = AppStateStore::toValueTree (restored);
        future.setProperty ("consoleSchemaVersion", 3, nullptr);
        expect (future.createXml()->writeTo (appFile.getFile()));
        expect (! AppStateStore::readFromFile (appFile.getFile(), roundtrip, error));
        expectEquals (roundtrip.console.selectedChannelId, mixBus.id);

        beginTest ("v1 listening preset import, library save and export preserve complete console and room");
        ListeningPreset preset;
        preset.name = "Legacy room";
        preset.chain = chain;
        preset.output.layout = legacy.outputLayout;
        preset.output.channelMix = legacy.outputChannelMix;
        preset.output.calibration = legacy.outputCalibration;
        juce::TemporaryFile interchange (".moonwake-preset"), libraryFile (".xml");
        expect (ListeningPresetStore::exportPreset (preset, interchange.getFile(), error), error);
        auto xml = juce::XmlDocument::parse (interchange.getFile());
        if (! expectRead (xml != nullptr, "Invalid preset fixture")) return;
        auto document = juce::ValueTree::fromXml (*xml);
        auto record = document.getChild (0);
        record.removeProperty ("consoleSchemaVersion", nullptr);
        record.removeChild (record.getChildWithName ("Console"), nullptr);
        expect (document.createXml()->writeTo (interchange.getFile()));
        ImportedListeningPreset imported;
        if (! expectRead (ListeningPresetStore::importPreset (interchange.getFile(), imported, error), error)) return;
        auto& migrated = std::get<ListeningPreset> (imported);
        verifyMigration (migrated.console);
        expect (migrated.output.calibration == legacy.outputCalibration);
        migrated.console = restored.console;
        ListeningPresetLibrary library;
        expect (library.put (migrated).wasOk());
        expect (ListeningPresetStore::writeAtomically (library, libraryFile.getFile(), error), error);
        ListeningPresetLibrary loaded;
        if (! expectRead (ListeningPresetStore::readFromFile (libraryFile.getFile(), loaded, error), error)) return;
        auto* savedPreset = loaded.findListening (migrated.id);
        if (! expectRead (savedPreset != nullptr, "Missing saved listening preset")) return;
        expect (ListeningPresetStore::exportPreset (*savedPreset, interchange.getFile(), error), error);
        if (! expectRead (ListeningPresetStore::importPreset (interchange.getFile(), imported, error), error)) return;
        const auto& exported = std::get<ListeningPreset> (imported);
        verifyMigration (exported.console);
        expectEquals (exported.console.selectedChannelId, mixBus.id);
        expect (exported.console.findChannel (mixBus.id)->equalizer == mixBus.equalizer);
        expect (exported.output.calibration == preset.output.calibration);

        beginTest ("Native session loading retains long legacy chains independently of preset interchange limits");
        {
            PlayerAppState longSession;
            for (int i = 0; i < 129; ++i)
                longSession.effectChain.addSlot ("Insert", "fixture:insert", "VST3");
            auto source = AppStateStore::toValueTree (longSession);
            source.removeChild (source.getChildWithName ("Console"), nullptr);
            source.removeProperty ("consoleSchemaVersion", nullptr);
            juce::TemporaryFile longFile (".xml");
            expect (source.createXml()->writeTo (longFile.getFile()));
            if (! expectRead (AppStateStore::readFromFile (longFile.getFile(), longSession, error), error)) return;
            expect (AppStateStore::writeAtomically (longSession, longFile.getFile(), error), error);
            if (! expectRead (AppStateStore::readFromFile (longFile.getFile(), longSession, error), error)) return;
            expectEquals (longSession.console.findChannel ("master")->inserts.size(), 129);
            ListeningPreset oversized;
            oversized.name = "Long session";
            oversized.console = longSession.console;
            expect (! ListeningPresetStore::exportPreset (oversized, interchange.getFile(), error));
        }

        beginTest ("Future nested console versions preserve the library and its recovery copy");
        juce::TemporaryFile futureLibrary (".xml");
        const auto backup = ListeningPresetStore::backupFileFor (futureLibrary.getFile());
        expect (libraryFile.getFile().copyFileTo (backup));
        auto futureDocument = juce::ValueTree::fromXml (*juce::XmlDocument::parse (libraryFile.getFile()));
        futureDocument.getChildWithName ("ListeningPreset").setProperty ("consoleSchemaVersion", 3, nullptr);
        expect (futureDocument.createXml()->writeTo (futureLibrary.getFile()));
        const auto previous = futureLibrary.getFile().loadFileAsString();
        expect (! ListeningPresetStore::readFromFile (futureLibrary.getFile(), loaded, error));
        expect (! ListeningPresetStore::writeAtomically (library, futureLibrary.getFile(), error));
        expectEquals (previous, futureLibrary.getFile().loadFileAsString());
        expect (backup.deleteFile());
    }

private:
    bool expectRead (bool success, const juce::String& message)
    {
        expect (success, message);
        return success;
    }
};
static ConsoleStateTests consoleStateTests;
}
