#pragma once

#include "i18n/TranslationManager.h"
#include "app/PlayerMusicSources.h"
#include "ui/SourceItemTable.h"
#include "ui/settings/MusicDirectoriesPanel.h"
#include "ui/SkinScrollViewport.h"
#include "ui/UiContentTransition.h"
#include <map>
#include <optional>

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
    friend class BilingualMusicSourcesTests;
    enum Area { webDav = 1, extensions, cache, folders };
    void refreshContent (bool languageOnly = false);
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
    void refreshCoverLabels();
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
    SkinScrollViewport scroll { I18n::tr ("library.musicSourceSettings") };
    juce::Component form, feedback, folderContent;
    std::array<juce::TextButton, MusicSourceRuntime::available ? 4 : 3> navigation;
    juce::ComboBox area, connections, installed, provider, catalogue, playback, quality, lyrics, cacheBudget, cacheMode, preloadCount;
    juce::ComboBox coverBudget;
    juce::Label playbackHeading, storageHeading, offlineHeading, coverBudgetLabel, coverUsage, coverDetail;
    juce::TextButton cleanCovers, clearCoverCache;
    bool readingCovers = false;
    ArtworkStore::Action coverAction = ArtworkStore::Action::measure;
    std::optional<ArtworkStore::Usage> coverStats;
    juce::Label areaLabel, connectionLabel, extensionLabel, providerLabel, catalogueLabel, playbackLabel, qualityLabel, lyricsLabel,
        status, directory, usage, budgetLabel, assignments, candidate, cacheModeLabel, preloadLabel, preloadStatus;
    juce::Label extensionSummary;
    bool importingScript = false;
    double nextUpdatePoll = 0;
    juce::Label updateStatus;
    juce::TextButton checkUpdate { "Check for updates" };
    juce::Label importTitle, scriptLabel, trustHint;
    juce::TextEditor scriptUrl;
    juce::TextButton inspectLink { "Inspect link" }, chooseFile, closeImport { I18n::tr ("library.cancel") };
    juce::TextButton extensionDetails { I18n::tr ("library.details") };
    juce::TextEditor updateNotice;
    struct DetailLabel final : juce::Label { bool heading = false; };
    juce::OwnedArray<DetailLabel> metadata;
    std::array<juce::Label, 5> fieldLabels;
    std::array<juce::TextEditor, 5> fields;
    juce::TextButton test, save, list, removeConnection,
        edit, up, open, add, cancel,
        guide, inspect, accept, dismiss, extensionActions, homepage, updateLink, clear, measure;
    juce::ToggleButton enabled;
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
    PlayerMusicSources::OfflineMessage connectionFeedback, completedBeforeCache;
    Area displayedArea = folders;
    std::vector<WebDavEntry> displayedEntries;
    std::vector<OfflineRecording> displayedOffline;
    juce::String displayedContent;
    juce::Rectangle<int> contentBounds, navigationBounds, formBounds;
    UiContentTransition contentTransition { *this, adapter, SkinRenderTarget::musicSources };
};
