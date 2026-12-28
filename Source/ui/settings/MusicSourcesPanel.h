#pragma once

#include "app/PlayerMusicSources.h"
#include "ui/SourceItemTable.h"
#include "ui/settings/MusicDirectoriesPanel.h"
#include "ui/SkinScrollViewport.h"
#include "ui/UiContentTransition.h"
#include <map>

class MusicSourcesPanel final : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    using OpenLink = std::function<void (const juce::URL&)>;
    MusicSourcesPanel (PlayerMusicSources&, JuceSkinAdapter&, MusicDirectoriesPanel&, OpenLink = [] (const juce::URL& url) { url.launchInDefaultBrowser(); });
    ~MusicSourcesPanel() override;
    void refresh();
    void importExtension();
    std::function<void()> onOpenExtensionGuide;
    std::function<void (bool)> onArtworkCacheCleaned;
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;
private:
    friend class MusicSourcesPanelTestAccess;
    enum Area { webDav = 1, extensions, cache, folders };
    void refreshContent();
    void timerCallback() override;
    void switchArea();
    void selectConnection();
    void showConnection (juce::String id);
    void saveConnection();
    void resetWebDavListing();
    WebDavDraft draft() const;
    void browse (juce::String directory = {}, bool showEntries = true);
    void drill();
    void importSelection();
    bool canImportSelection() const;
    void beginScriptImport (juce::String replaceId);
    void chooseScript (juce::String replaceId);
    void showExtensionActions();
    juce::PopupMenu createExtensionActionsMenu();
    static juce::StringArray replacementWarnings (const ImportedMusicSource&);
    void confirmRollback (const ImportedMusicSource&);
    enum class RemovalTarget { extension, webDavConnection };
    struct RemovalPrompt
    {
        juce::MessageBoxOptions options;
        std::function<void (int)> onResult;
    };
    RemovalPrompt makeRemovalPrompt (RemovalTarget);
    void confirmRemoval (RemovalTarget);
    void inspectCovers (ArtworkStore::Action);
    void preferencesChanged();
    void updatePreferences();
    void updateDirectoryActions();
    void updateOfflineActions();
    const OfflineRecording* offlineEntry() const;
    void applyStyles();
    const ImportedMusicSource* extension() const;
    const WebDavEntry* entry() const;

    void openSourceLink (bool update);
    PlayerMusicSources& sources;
    JuceSkinAdapter& adapter;
    MusicDirectoriesPanel& localFolders;
    OpenLink openLink;
    SkinScrollViewport scroll { "Music source settings" };
    juce::Component form, feedback, folderContent;
    std::array<juce::TextButton, MusicSourceRuntime::available ? 4 : 3> navigation;
    juce::ComboBox area, connections, installed, provider, catalogue, playback, quality, lyrics, cacheBudget, cacheMode, preloadCount;
    juce::ComboBox coverBudget;
    juce::Label playbackHeading, storageHeading, offlineHeading, coverBudgetLabel, coverUsage, coverDetail;
    juce::TextButton cleanCovers { "Clean unused covers" }, clearCoverCache { "Clear cover cache" };
    bool readingCovers = false;
    juce::Label areaLabel, connectionLabel, extensionLabel, providerLabel, catalogueLabel, playbackLabel, qualityLabel, lyricsLabel,
        status, directory, usage, budgetLabel, assignments, candidate, cacheModeLabel, preloadLabel, preloadStatus;
    juce::Label extensionSummary;
    bool importingScript = false;
    double nextUpdatePoll = 0;
    juce::Label updateStatus;
    juce::TextButton checkUpdate { "Check for updates" };
    juce::Label importTitle, scriptLabel, trustHint;
    juce::TextEditor scriptUrl;
    juce::TextButton inspectLink { "Inspect link" }, chooseFile, closeImport { "Cancel" };
    juce::TextButton extensionDetails { "Details" };
    juce::TextEditor updateNotice;
    struct DetailLabel final : juce::Label { bool heading = false; };
    juce::OwnedArray<DetailLabel> metadata;
    std::array<juce::Label, 5> fieldLabels;
    std::array<juce::TextEditor, 5> fields;
    juce::TextButton test { "Test" }, save { "Save" }, list { "Browse" }, removeConnection { "Remove" },
        edit { "Edit connection" }, up { "Up" }, open { "Open folder" }, add { "Import selection" }, cancel { "Cancel" },
        guide { "Developer guide" }, inspect { "Import extension" }, accept { "Install" }, dismiss { "Cancel" }, extensionActions { "Actions" }, homepage { "Homepage" }, updateLink { "Update link" }, clear { "Clear unused audio" }, measure { "Refresh usage" };
    juce::ToggleButton enabled { "Enable" };
    SourceItemTable items;
    double progressValue = -1;
    juce::ProgressBar progress { progressValue };
    juce::String connectionId, extensionId, providerId, replacementId;
    std::map<juce::String, WebDavDraft> connectionDrafts;
    juce::StringArray connectionIds, extensionIds, providerIds, catalogIds, playbackIds, lyricsIds;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ScopedMessageBox removalDialog;
    bool browsing = false, tested = false, updating = false, cacheReadPending = false;
    PlayerMusicSources::BrowseRequest pendingWebDavListing;
    juce::String connectionFeedback, completedBeforeCache;
    Area displayedArea = folders;
    std::vector<WebDavEntry> displayedEntries;
    std::vector<OfflineRecording> displayedOffline;
    juce::String displayedContent;
    juce::Rectangle<int> contentBounds, navigationBounds, formBounds;
    UiContentTransition contentTransition { *this, adapter, SkinRenderTarget::musicSources };
};
