#pragma once

#include "i18n/TranslationManager.h"
#include "ui/settings/SettingsTaskButtons.h"

#include "app/PlayerController.h"
#include "skin/SkinComponentBindings.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/PluginFilterControls.h"
#include "ui/PluginCatalogList.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

class PluginSettingsPanel final
{
public:
    SettingsTaskButtons taskButtons;
    using StatusCallback = std::function<void (const juce::String&, bool isError)>;
    using ActionCallback = std::function<void()>;

    PluginSettingsPanel (PlayerController&, JuceSkinAdapter* = nullptr);
    ~PluginSettingsPanel();

    void refreshInventory();
    void refreshReconfigurationMode();
    void refreshScanState();
    void setStatusCallback (StatusCallback);
    void setScanFolderCallback (ActionCallback);
    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void setVisible (bool);

    [[nodiscard]] juce::Label& formatsControl() noexcept;
    [[nodiscard]] juce::Component& knownListControl() noexcept;
    [[nodiscard]] juce::TextButton& scanAllControl() noexcept;
    [[nodiscard]] juce::TextButton& scanFolderControl() noexcept;
    [[nodiscard]] juce::TextButton& cancelControl() noexcept;
    [[nodiscard]] juce::ProgressBar& progressControl() noexcept;
    [[nodiscard]] juce::ComboBox& scanScopeControl() noexcept { return scanScope; }
    [[nodiscard]] juce::ComboBox& reconfigurationTransitionControl() noexcept { return reconfigurationTransition; }
    [[nodiscard]] juce::Label& defaultLocationsControl() noexcept { return defaultLocations; }
    [[nodiscard]] juce::ComboBox& customDirectoriesControl() noexcept { return customDirectories; }
    [[nodiscard]] juce::TextButton& removeDirectoryControl() noexcept { return removeDirectory; }
    [[nodiscard]] int knownPluginCount() const noexcept;
    [[nodiscard]] int knownListScrollPosition() const noexcept;
    PluginFilterControls filters;
    juce::ToggleButton vst3Enabled { "VST3" }, auEnabled { "AU" };
    ActionCallback onCatalogChanged;

private:
    PlayerController& controller;
    StatusCallback statusCallback;
    ActionCallback scanFolderCallback;
    juce::Label formatsLabel, scanStatus, scanHeading, inventoryHeading;
    juce::ToggleButton isolation { "Isolate plug-ins" };
    juce::Label reconfigurationTransitionLabel;
    juce::ComboBox reconfigurationTransition;
    std::unique_ptr<PluginCatalogList> knownList;
    juce::TextButton scanAllButton { I18n::tr ("studio.scanPlugInsLabel") };
    juce::TextButton scanFolderButton { I18n::tr ("studio.addVst3Folder") };
    juce::TextButton cancelButton { I18n::tr ("studio.cancelScanInitial") };
    juce::ComboBox scanScope;
    juce::Label defaultLocations;
    juce::ComboBox customDirectories;
    juce::TextButton removeDirectory;
    juce::StringArray customDirectoryPaths;
    double progress = 0.0;
    juce::ProgressBar progressBar { progress };
    uint64_t lastRevision = 0;
    juce::Array<juce::PluginDescription> inventory;
    void refreshFilteredPlugins();
    void changeFormats();
    void refreshDirectories();
    [[nodiscard]] PluginScanScope selectedScanScope() const;
};
