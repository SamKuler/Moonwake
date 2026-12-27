#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "ui/settings/PluginSettingsPanel.h"

namespace
{
class PluginIsolationPreferenceTests final : public juce::UnitTest
{
public:
    PluginIsolationPreferenceTests() : UnitTest ("PluginIsolationPreference", "plugins") {}

    void runTest() override
    {
        beginTest ("Plug-in isolation defaults to off in the controller and Settings");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-isolation-" + juce::Uuid().toString());
        const juce::ScopeGuard cleanup { [&] { expect (deleteTestDirectory (root)); } };
        PlayerController controller (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("artwork"),
            root.getChildFile ("remote"), MusicSourceStore (root.getChildFile ("sources.xml")));
        PluginSettingsPanel panel (controller);
        SkinComponentBindings bindings;
        SkinValidationReport report;
        panel.bind (bindings, report);
        auto* toggle = dynamic_cast<juce::ToggleButton*> (bindings.find ("settings.plugins.isolation"));
        expect (toggle != nullptr, report.toText());
        if (! toggle) return;
        expect (! controller.isPluginIsolationEnabled() && ! toggle->getToggleState());
        const auto revision = controller.getStateRevision();
       #if JUCE_MAC
        beginTest ("Changing the hosting preference schedules one save and leaves the effect chain intact");
        expect (toggle->isEnabled());
        const auto chain = controller.getEffectChainRevision();
        toggle->setToggleState (true, juce::sendNotificationSync);
        expect (controller.isPluginIsolationEnabled());
        controller.setPluginIsolationEnabled (true);
        expectEquals (controller.getStateRevision(), revision + 1);
        expectEquals (controller.getEffectChainRevision(), chain);

        beginTest ("Restoring a saved session updates both the host and the existing Settings panel");
        const auto stateFile = root.getChildFile ("state.xml");
        const auto cacheFile = root.getChildFile ("plugins.xml");
        expect (controller.saveState (stateFile, cacheFile), controller.getLastStatusMessage());
        toggle->setToggleState (false, juce::sendNotificationSync);
        expect (! controller.isPluginIsolationEnabled());
        expect (controller.loadState (stateFile, cacheFile), controller.getLastStatusMessage());
        panel.refreshInventory();
        expect (controller.isPluginIsolationEnabled() && toggle->getToggleState());

        beginTest ("An older session loads in process even after an isolated session");
        auto legacy = AppStateStore::toValueTree (PlayerAppState {});
        legacy.removeProperty ("pluginIsolationEnabled", nullptr);
        StateRestoreResult restore;
        restore.state = AppStateStore::fromValueTree (legacy);
        expect (controller.applyPreparedState (std::move (restore)));
        panel.refreshInventory();
        expect (! controller.isPluginIsolationEnabled() && ! toggle->getToggleState());
       #else
        expect (! toggle->isEnabled());
        controller.setPluginIsolationEnabled (true);
        expect (! controller.isPluginIsolationEnabled());
        expectEquals (controller.getStateRevision(), revision);
       #endif
    }
};

PluginIsolationPreferenceTests pluginIsolationPreferenceTests;
} // namespace
