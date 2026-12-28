#include "PluginSettingsPanel.h"
#include "i18n/TranslationManager.h"

#include "SettingsSkinContext.h"

#include <array>

namespace
{
juce::String scanMessage (const PluginScanStatus& state)
{
    if (state.outcome == PluginScanStatus::Outcome::none)
        return I18n::diagnostic (state.message);

    using Outcome = PluginScanStatus::Outcome;
    auto message = I18n::format (state.outcome == Outcome::cancelled ? "studio.pluginScanCancelled" : "studio.pluginScanComplete",
                                 {{ "count", juce::String (state.discovered) }});
    if (state.failed > 0)
    {
        message += " " + I18n::format ("studio.pluginScanFailures", {{ "count", juce::String (state.failed) }});
        if (state.lastFailure.isNotEmpty())
            message += " " + I18n::diagnostic (state.lastFailure);
    }
    if (! state.skippedDirectories.isEmpty())
        message += " " + I18n::format ("studio.pluginScanSkipped", {{ "folders", state.skippedDirectories.joinIntoString (", ") }});
    return message;
}
}

PluginSettingsPanel::PluginSettingsPanel (PlayerController& controllerToUse,
                                          JuceSkinAdapter* adapter)
    : controller (controllerToUse),
      knownList (std::make_unique<PluginCatalogList> (adapter))
{
   #if JUCE_MAC
    isolation.onClick = [this] { controller.setPluginIsolationEnabled (isolation.getToggleState()); };
   #else
    isolation.setEnabled (false);
   #endif
    reconfigurationTransition.onChange = [this]
    {
        controller.setPluginReconfigurationMode (reconfigurationTransition.getSelectedId() == 2
            ? PluginReconfigurationMode::temporaryDry : PluginReconfigurationMode::fadeToSilence);
    };
    for (auto* control : { &vst3Enabled, &auEnabled })
    {
        control->onClick = [this] { changeFormats(); };
    }
    filters.onChange = [this] { refreshFilteredPlugins(); };
    scanScope.onChange = [this] { refreshScanState(); };
    customDirectories.onChange = [this]
    {
        customDirectories.setTooltip (customDirectories.getText());
        refreshScanState();
    };
    removeDirectory.onClick = [this]
    {
        const auto index = customDirectories.getSelectedId() - 1;
        if (! juce::isPositiveAndBelow (index, customDirectoryPaths.size())) return;
        auto directories = customDirectoryPaths;
        directories.remove (index);
        if (! controller.setPluginCustomVst3Directories (std::move (directories)) && statusCallback)
            statusCallback (controller.getLastStatusMessage(), true);
        refreshDirectories();
        refreshScanState();
    };

    scanAllButton.onClick = [this]
    {
        if (! controller.startPluginScan ({}, selectedScanScope()) && statusCallback)
            statusCallback (controller.getLastStatusMessage(), true);
        refreshScanState();
    };
    scanFolderButton.onClick = [this]
    {
        if (scanFolderCallback)
            scanFolderCallback();
    };
    cancelButton.onClick = [this]
    {
        controller.cancelPluginScan();
        refreshScanState();
    };
    I18n::bind (formatsLabel, [this]
    {
        removeDirectory.setButtonText (I18n::tr ("studio.removeFolder"));
        const auto scope = scanScope.getSelectedId();
        const auto transition = reconfigurationTransition.getSelectedId();
        scanScope.clear (juce::dontSendNotification);
        reconfigurationTransition.clear (juce::dontSendNotification);
        for (auto* control : { &vst3Enabled, &auEnabled })
            control->setTooltip (I18n::tr ("studio.scanAndAddThisPlugInFormat"));
        formatsLabel.setName (I18n::tr ("studio.plugInFormats"));
        formatsLabel.setTitle (I18n::tr ("studio.plugInSettings"));
        formatsLabel.setJustificationType (juce::Justification::centredLeft);
        isolation.setButtonText (I18n::tr ("studio.isolation"));
        isolation.setTitle (isolation.getButtonText());
       #if JUCE_MAC
        isolation.setTooltip (I18n::tr ("studio.isolationHint"));
       #else
        isolation.setTooltip (I18n::tr ("studio.macIsolation"));
       #endif
        scanHeading.setText (I18n::tr ("studio.scanning"), juce::dontSendNotification);
        inventoryHeading.setText (I18n::tr ("studio.installedPlugIns"), juce::dontSendNotification);
        reconfigurationTransitionLabel.setText (I18n::tr ("studio.plugInReconfiguration"), juce::dontSendNotification);
        reconfigurationTransitionLabel.setJustificationType (juce::Justification::centredLeft);
        reconfigurationTransition.setTitle (I18n::tr ("studio.audioDuringPlugInReconfiguration"));
        reconfigurationTransition.setTooltip (
            I18n::tr ("studio.chooseWhatPlaysWhileMoonwakeCoordinatesA") +
            I18n::tr ("studio.effectsReturnWhenReadyChangesApplyTo"));
        reconfigurationTransition.addItem (I18n::tr ("studio.fadeToSilence"), 1);
        reconfigurationTransition.addItem (I18n::tr ("studio.playUnprocessedAudio"), 2);
        vst3Enabled.setTitle (I18n::tr ("studio.enableVst3ScanningAndNewEffects"));
        auEnabled.setTitle (I18n::tr ("studio.enableAudioUnitScanningAndNewEffects"));
        scanAllButton.setButtonText (I18n::tr ("studio.scanPlugInsLabel"));
        scanFolderButton.setButtonText (I18n::tr ("studio.addFolder"));
        cancelButton.setButtonText (I18n::tr ("studio.cancelScan"));
        scanFolderButton.setTitle (I18n::tr ("studio.addACustomVst3ScanFolder"));
        cancelButton.setTitle (I18n::tr ("studio.cancelTheActivePlugInScan"));
        const auto supportsAu = controller.getRegisteredPluginFormats().contains ("AudioUnit");
        scanFolderButton.setTooltip (supportsAu
            ? I18n::tr ("studio.saveACustomVst3LocationForFuture")
            : I18n::tr ("studio.saveACustomVst3LocationForFutureLabel"));
        if (! supportsAu)
            auEnabled.setTooltip (I18n::tr ("studio.audioUnitsAreAvailableOnMacosOnly"));
        cancelButton.setTooltip (I18n::tr ("studio.cancelTheActivePlugInScan"));
        scanScope.setTitle (I18n::tr ("studio.formatsForThisScan"));
        scanScope.setTooltip (I18n::tr ("studio.chooseWhichEnabledFormatsToScanThis"));
        scanScope.addItem (I18n::tr ("studio.enabledFormats"), 1);
        scanScope.addItem (I18n::tr ("studio.vst3Only"), 2);
        if (supportsAu) scanScope.addItem (I18n::tr ("studio.auOnly"), 3);
        defaultLocations.setTitle (I18n::tr ("studio.defaultPlugInScanLocations"));
        defaultLocations.setJustificationType (juce::Justification::centredLeft);
        customDirectories.setTitle (I18n::tr ("studio.customVst3ScanFolders"));
        customDirectories.setTextWhenNothingSelected (I18n::tr ("studio.noCustomVst3Folders"));
        removeDirectory.setTitle (I18n::tr ("studio.removeTheSelectedCustomVst3ScanFolder"));
        removeDirectory.setTooltip (I18n::tr ("studio.stopScanningThisCustomFolderKnownPlug"));
        scanScope.setSelectedId (scope > 0 ? scope : 1, juce::dontSendNotification);
        formatsLabel.setText (I18n::tr ("studio.plugIns"), juce::dontSendNotification);
        if (transition > 0)
            reconfigurationTransition.setSelectedId (transition, juce::dontSendNotification);
        else
            refreshReconfigurationMode();
        refreshDirectories();
        refreshScanState();
    });
    refreshInventory();
}

PluginSettingsPanel::~PluginSettingsPanel() = default;

void PluginSettingsPanel::setStatusCallback (StatusCallback callback)
{
    statusCallback = std::move (callback);
}

void PluginSettingsPanel::setScanFolderCallback (ActionCallback callback)
{
    scanFolderCallback = std::move (callback);
}

void PluginSettingsPanel::addTo (juce::Component& parent)
{
    for (auto* component : std::array<juce::Component*, 18> {
             &formatsLabel, &scanHeading, &inventoryHeading, &scanStatus, knownList.get(), &scanAllButton, &scanFolderButton,
             &cancelButton, &progressBar, &isolation, &vst3Enabled, &auEnabled,
             &scanScope, &defaultLocations, &customDirectories, &removeDirectory,
             &reconfigurationTransitionLabel, &reconfigurationTransition })
        parent.addAndMakeVisible (component);
    filters.addTo (parent);
}

void PluginSettingsPanel::bind (SkinComponentBindings& bindings,
                                SkinValidationReport& report)
{
    static_cast<void> (bindings.bind ("settings.plugins.formats", formatsLabel, report));
    static_cast<void> (bindings.bind ("settings.plugins.isolation", isolation, report));
    static_cast<void> (bindings.bind ("settings.plugins.scanHeading", scanHeading, report));
    static_cast<void> (bindings.bind ("settings.plugins.inventoryHeading", inventoryHeading, report));
    static_cast<void> (bindings.bind ("settings.plugins.reconfigurationTransitionLabel", reconfigurationTransitionLabel, report));
    static_cast<void> (bindings.bind ("settings.plugins.reconfigurationTransition", reconfigurationTransition, report));
    static_cast<void> (bindings.bind ("settings.plugins.knownList", *knownList, report));
    static_cast<void> (bindings.bind ("settings.plugins.scanAll", scanAllButton, report));
    static_cast<void> (bindings.bind ("settings.plugins.scanFolder", scanFolderButton, report));
    static_cast<void> (bindings.bind ("settings.plugins.cancel", cancelButton, report));
    static_cast<void> (bindings.bind ("settings.plugins.scanStatus", scanStatus, report));
    static_cast<void> (bindings.bind ("settings.plugins.progress", progressBar, report));
    static_cast<void> (bindings.bind ("settings.plugins.enableVst3", vst3Enabled, report));
    static_cast<void> (bindings.bind ("settings.plugins.enableAu", auEnabled, report));
    static_cast<void> (bindings.bind ("settings.plugins.scanScope", scanScope, report));
    static_cast<void> (bindings.bind ("settings.plugins.defaultLocations", defaultLocations, report));
    static_cast<void> (bindings.bind ("settings.plugins.customDirectories", customDirectories, report));
    static_cast<void> (bindings.bind ("settings.plugins.removeDirectory", removeDirectory, report));
    filters.bind (bindings, "settings.plugins", report);
}

void PluginSettingsPanel::setVisible (bool shouldBeVisible)
{
    formatsLabel.setVisible (shouldBeVisible);
    scanHeading.setVisible (shouldBeVisible);
    inventoryHeading.setVisible (shouldBeVisible);
    knownList->setVisible (shouldBeVisible);
    scanAllButton.setVisible (shouldBeVisible);
    scanFolderButton.setVisible (shouldBeVisible);
    cancelButton.setVisible (shouldBeVisible);
    progressBar.setVisible (shouldBeVisible);
    scanStatus.setVisible (shouldBeVisible);
    for (auto* control : std::array<juce::Component*, 13> {
             &isolation, &vst3Enabled, &auEnabled, &filters.search, &filters.type, &filters.manufacturer, &filters.format,
             &scanScope, &defaultLocations, &customDirectories, &removeDirectory,
             &reconfigurationTransitionLabel, &reconfigurationTransition })
        control->setVisible (shouldBeVisible);
}

void PluginSettingsPanel::refreshInventory()
{
    formatsLabel.setText (I18n::tr ("studio.plugIns"), juce::dontSendNotification);
    isolation.setToggleState (controller.isPluginIsolationEnabled(), juce::dontSendNotification);
    const auto preferences = controller.getPluginFormatPreferences();
    vst3Enabled.setToggleState (preferences.vst3, juce::dontSendNotification);
    auEnabled.setToggleState (preferences.audioUnit, juce::dontSendNotification);
    inventory = controller.getKnownPlugins();
    filters.setPlugins (inventory);
    refreshFilteredPlugins();
    refreshDirectories();
}

void PluginSettingsPanel::refreshReconfigurationMode()
{
    reconfigurationTransition.setSelectedId (
        controller.getPluginReconfigurationMode() == PluginReconfigurationMode::temporaryDry ? 2 : 1,
        juce::dontSendNotification);
}

void PluginSettingsPanel::refreshDirectories()
{
    const auto previousIndex = customDirectories.getSelectedId() - 1;
    const auto previous = juce::isPositiveAndBelow (previousIndex, customDirectoryPaths.size())
        ? customDirectoryPaths[previousIndex] : juce::String {};
    customDirectoryPaths = controller.getPluginCustomVst3Directories();
    customDirectories.clear (juce::dontSendNotification);
    for (int index = 0; index < customDirectoryPaths.size(); ++index)
    {
        const auto& path = customDirectoryPaths[index];
        customDirectories.addItem (path + (juce::File (path).isDirectory() ? "" : I18n::tr ("studio.unavailable")), index + 1);
    }
    const auto selected = customDirectoryPaths.indexOf (previous);
    customDirectories.setSelectedId (selected >= 0 ? selected + 1 : customDirectories.getItemId (0),
                                     juce::dontSendNotification);
    customDirectories.setTooltip (customDirectories.getText());
    const auto paths = controller.getDefaultVst3Directories();
    const auto supportsAu = controller.getRegisteredPluginFormats().contains ("AudioUnit");
    const auto text = I18n::tr ("studio.vst3Defaults") + paths.joinIntoString ("; ")
                   + (supportsAu ? I18n::tr ("studio.auSystemRegisteredAudioUnits") : "");
    defaultLocations.setText (supportsAu ? I18n::tr ("studio.defaultVst3LocationsSystemAudioUnits")
                                        : I18n::tr ("studio.defaultVst3Locations"), juce::dontSendNotification);
    defaultLocations.setTooltip (text);
}

PluginScanScope PluginSettingsPanel::selectedScanScope() const
{
    if (! scanScope.isVisible()) return PluginScanScope::enabledFormats;
    switch (scanScope.getSelectedId())
    {
        case 2: return PluginScanScope::vst3;
        case 3: return PluginScanScope::audioUnit;
        default: return PluginScanScope::enabledFormats;
    }
}

void PluginSettingsPanel::refreshFilteredPlugins()
{
    const auto filter = filters.filter();
    auto visible = inventory;
    visible.removeIf ([&] (const auto& plugin) { return ! filter.matches (plugin); });
    knownList->setPlugins (std::move (visible), controller.getPluginFormatPreferences(),
        ! inventory.isEmpty() && (filter.search.isNotEmpty() || filter.type.isNotEmpty()
            || filter.manufacturer.isNotEmpty() || filter.missingManufacturerOnly || filter.format.isNotEmpty()));
}

void PluginSettingsPanel::changeFormats()
{
    if (! controller.setPluginFormatPreferences ({ vst3Enabled.getToggleState(), auEnabled.getToggleState() }) && statusCallback)
        statusCallback (controller.getLastStatusMessage(), true);
    refreshInventory();
    refreshScanState();
    if (onCatalogChanged) onCatalogChanged();
}

void PluginSettingsPanel::refreshScanState()
{
    const auto state = controller.getPluginScanStatus();
    progress = state.progress;
    const auto message = scanMessage (state);
    scanStatus.setText (message, juce::dontSendNotification);
    scanStatus.setTooltip (message);
    progressBar.setTooltip (message);
    progressBar.repaint();
    const auto preferences = controller.getPluginFormatPreferences();
    const auto formats = controller.getRegisteredPluginFormats();
    const auto scope = selectedScanScope();
    const auto scanVst3 = preferences.vst3 && formats.contains ("VST3") && scope != PluginScanScope::audioUnit;
    const auto scanAu = preferences.audioUnit && formats.contains ("AudioUnit") && scope != PluginScanScope::vst3;
    taskButtons.update (state.scanning, scanAllButton, ! state.scanning && (scanVst3 || scanAu), cancelButton, state.scanning);
    vst3Enabled.setEnabled (! state.scanning && formats.contains ("VST3"));
    auEnabled.setEnabled (! state.scanning && formats.contains ("AudioUnit"));
    scanScope.setEnabled (! state.scanning);
    scanScope.setItemEnabled (2, formats.contains ("VST3"));
    scanScope.setItemEnabled (3, formats.contains ("AudioUnit"));
    scanAllButton.setButtonText (I18n::tr ("studio.scan"));
    scanAllButton.setTitle (scope == PluginScanScope::vst3 ? I18n::tr ("studio.scanVst3")
        : scope == PluginScanScope::audioUnit ? I18n::tr ("studio.scanAudioUnits") : I18n::tr ("studio.scanEnabledPlugInFormats"));
    scanAllButton.setTooltip (scanVst3 && scanAu ? I18n::tr ("studio.scanVst3DefaultsCustomFoldersAndSystem")
        : scanVst3 ? I18n::tr ("studio.scanVst3DefaultsAndCustomFolders")
        : scanAu ? I18n::tr ("studio.scanSystemRegisteredAudioUnits") : I18n::tr ("studio.enableTheSelectedPlugInFormatBefore"));
    scanFolderButton.setEnabled (! state.scanning);
    customDirectories.setEnabled (! state.scanning && ! customDirectoryPaths.isEmpty());
    removeDirectory.setEnabled (! state.scanning && customDirectories.getSelectedId() > 0);

    if (state.revision != lastRevision)
    {
        lastRevision = state.revision;
        if (! state.scanning)
        {
            refreshInventory();
            if (onCatalogChanged) onCatalogChanged();
            if (statusCallback && state.failed > 0 && message.isNotEmpty())
                statusCallback (message, true);
        }
    }
}

juce::Label& PluginSettingsPanel::formatsControl() noexcept { return formatsLabel; }
juce::Component& PluginSettingsPanel::knownListControl() noexcept { return *knownList; }
juce::TextButton& PluginSettingsPanel::scanAllControl() noexcept { return scanAllButton; }
juce::TextButton& PluginSettingsPanel::scanFolderControl() noexcept { return scanFolderButton; }
juce::TextButton& PluginSettingsPanel::cancelControl() noexcept { return cancelButton; }
juce::ProgressBar& PluginSettingsPanel::progressControl() noexcept { return progressBar; }
int PluginSettingsPanel::knownPluginCount() const noexcept { return knownList->count(); }
int PluginSettingsPanel::knownListScrollPosition() const noexcept { return knownList->scrollPosition(); }
