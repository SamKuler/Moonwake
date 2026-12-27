#include "PluginSettingsPanel.h"

#include "SettingsSkinContext.h"

#include <array>


PluginSettingsPanel::PluginSettingsPanel (PlayerController& controllerToUse,
                                          JuceSkinAdapter* adapter)
    : controller (controllerToUse),
      knownList (std::make_unique<PluginCatalogList> (adapter))
{
    formatsLabel.setName ("Plug-in formats");
    formatsLabel.setTitle ("Plug-in settings");
    formatsLabel.setJustificationType (juce::Justification::centredLeft);
    isolation.setTitle ("Run plug-ins in separate processes");
   #if JUCE_MAC
    isolation.setTooltip (
        "Run each new or restored VST3 or Audio Unit insert in its own process. "
        "Each isolated insert adds two device buffers of latency. Reload existing inserts to apply changes.");
    isolation.onClick = [this] { controller.setPluginIsolationEnabled (isolation.getToggleState()); };
   #else
    isolation.setEnabled (false);
    isolation.setTooltip ("Plug-in isolation is available on macOS only.");
   #endif
    scanHeading.setText ("Scanning", juce::dontSendNotification);
    inventoryHeading.setText ("Installed Plug-ins", juce::dontSendNotification);
    reconfigurationTransitionLabel.setText ("Plug-in reconfiguration", juce::dontSendNotification);
    reconfigurationTransitionLabel.setJustificationType (juce::Justification::centredLeft);
    reconfigurationTransition.setTitle ("Audio during plug-in reconfiguration");
    reconfigurationTransition.setTooltip (
        "Choose what plays while Moonwake coordinates a VST3 plug-in's channel or processing-mode change. "
        "Effects return when ready. Changes apply to the next reconfiguration.");
    reconfigurationTransition.addItem ("Fade to silence", 1);
    reconfigurationTransition.addItem ("Play unprocessed audio", 2);
    reconfigurationTransition.onChange = [this]
    {
        controller.setPluginReconfigurationMode (reconfigurationTransition.getSelectedId() == 2
            ? PluginReconfigurationMode::temporaryDry : PluginReconfigurationMode::fadeToSilence);
    };
    vst3Enabled.setTitle ("Enable VST3 scanning and new effects");
    auEnabled.setTitle ("Enable Audio Unit scanning and new effects");
    for (auto* control : { &vst3Enabled, &auEnabled })
    {
        control->setTooltip ("Scan and add this plug-in format. Existing effects remain available.");
        control->onClick = [this] { changeFormats(); };
    }
    filters.onChange = [this] { refreshFilteredPlugins(); };
    scanAllButton.setButtonText ("Scan plug-ins");
    scanFolderButton.setButtonText ("Add folder");
    cancelButton.setButtonText ("Cancel scan");
    scanFolderButton.setTitle ("Add a custom VST3 scan folder");
    cancelButton.setTitle ("Cancel the active plug-in scan");
    const auto supportsAu = controller.getRegisteredPluginFormats().contains ("AudioUnit");
    scanFolderButton.setTooltip (supportsAu
        ? "Save a custom VST3 location for future scans. Audio Units use system registration."
        : "Save a custom VST3 location for future scans.");
    if (! supportsAu)
        auEnabled.setTooltip ("Audio Units are available on macOS only.");
    cancelButton.setTooltip ("Cancel the active plug-in scan");
    scanScope.setTitle ("Formats for this scan");
    scanScope.setTooltip ("Choose which enabled formats to scan. This does not change the display filter.");
    scanScope.addItem ("Enabled formats", 1);
    scanScope.addItem ("VST3 only", 2);
    if (supportsAu) scanScope.addItem ("AU only", 3);
    scanScope.setSelectedId (1, juce::dontSendNotification);
    scanScope.onChange = [this] { refreshScanState(); };
    defaultLocations.setTitle ("Default plug-in scan locations");
    defaultLocations.setJustificationType (juce::Justification::centredLeft);
    customDirectories.setTitle ("Custom VST3 scan folders");
    customDirectories.setTextWhenNothingSelected ("No custom VST3 folders");
    customDirectories.onChange = [this]
    {
        customDirectories.setTooltip (customDirectories.getText());
        refreshScanState();
    };
    removeDirectory.setTitle ("Remove the selected custom VST3 scan folder");
    removeDirectory.setTooltip ("Stop scanning this custom folder. Known plug-ins and loaded effects are kept.");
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
    refreshReconfigurationMode();
    refreshInventory();
    refreshScanState();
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
    formatsLabel.setText ("Plug-ins", juce::dontSendNotification);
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
        customDirectories.addItem (path + (juce::File (path).isDirectory() ? "" : " (unavailable)"), index + 1);
    }
    const auto selected = customDirectoryPaths.indexOf (previous);
    customDirectories.setSelectedId (selected >= 0 ? selected + 1 : customDirectories.getItemId (0),
                                     juce::dontSendNotification);
    customDirectories.setTooltip (customDirectories.getText());
    const auto paths = controller.getDefaultVst3Directories();
    const auto supportsAu = controller.getRegisteredPluginFormats().contains ("AudioUnit");
    const auto text = "VST3 defaults: " + paths.joinIntoString ("; ")
                   + (supportsAu ? "\nAU: system-registered Audio Units" : "");
    defaultLocations.setText (supportsAu ? "Default VST3 locations / System Audio Units"
                                        : "Default VST3 locations", juce::dontSendNotification);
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
            || filter.manufacturer.isNotEmpty() || filter.format.isNotEmpty()));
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
    scanStatus.setText (state.message, juce::dontSendNotification);
    scanStatus.setTooltip (state.message);
    progressBar.setTooltip (state.message);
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
    scanAllButton.setButtonText ("Scan");
    scanAllButton.setTitle (scope == PluginScanScope::vst3 ? "Scan VST3"
        : scope == PluginScanScope::audioUnit ? "Scan Audio Units" : "Scan enabled plug-in formats");
    scanAllButton.setTooltip (scanVst3 && scanAu ? "Scan VST3 defaults, custom folders and system-registered Audio Units."
        : scanVst3 ? "Scan VST3 defaults and custom folders."
        : scanAu ? "Scan system-registered Audio Units." : "Enable the selected plug-in format before scanning.");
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
            if (statusCallback && state.failed > 0 && state.message.isNotEmpty())
                statusCallback (state.message, true);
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
