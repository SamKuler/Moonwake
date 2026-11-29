#pragma once

#include "app/PlayerMusicSources.h"
#include "ui/SourceItemTable.h"
#include "ui/UiContentTransition.h"

class OnlineMusicPanel final : public juce::Component, private juce::ListBoxModel, private juce::AsyncUpdater
{
public:
    OnlineMusicPanel (PlayerController&, JuceSkinAdapter&);
    void refresh();
    void focusSearch();
    void resized() override;
    void lookAndFeelChanged() override;
    std::function<void(bool import)> onManageSources;

private:
    struct Provider { juce::String sourceId, provider, name; };
    const Provider* choice() const;
    bool pageIsCurrent() const;
    const TrackItem* selectedTrack() const;
    void changePage (bool forward);
    void applyStyles();
    void updateActions();
    void submit (bool playlist);
    void chooseProvider();
    void playSelection (CatalogTrackAction);
    void playFromRow (int);
    void updatePlaylist (juce::Button& anchor);
    void showCompactActions();
    int getNumRows() override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void selectedRowsChanged (int) override;
    juce::String getTooltipForRow (int) override;
    void updateCollectionRows();
    void browseCollections (bool loadMore = false);
    void visibilityChanged() override { triggerAsyncUpdate(); }
    void parentHierarchyChanged() override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override;

    PlayerController& controller;
    PlayerMusicSources& sources;
    JuceSkinAdapter& adapter;
    juce::ComboBox provider;
    juce::TextEditor query;
    juce::TextButton search { "Search" }, preview { "Preview playlist" }, import { "Import extension" },
        manage { "Music sources" }, previous { "Previous" }, next { "Next" }, play { "Play" },
        enqueue { "Add to queue" }, link { "Open source link" }, save { "Save as new" }, update { "Update playlist" }, more { "Actions" }, reloadCollections { "Refresh" }, moreCollections { "Load more" };
    juce::Label status, emptyGuidance, resultsHeading, collectionStatus;
    juce::ComboBox collectionKind;
    juce::ListBox collectionList { "Charts and playlists", this };
    SourceItemTable results;
    std::vector<Provider> providers;
    juce::String sourceId, providerId, selectedResource;
    std::shared_ptr<const CatalogPage> displayedPage;
    std::shared_ptr<const CatalogCollectionPage> displayedCollections;
    std::vector<size_t> collectionRows;
    juce::String selectedCollection, requestedCollections;
    bool updatingCollectionSelection = false, catalogueCanBeEnabled = false;
    juce::StringArray matchingPlaylists;
    juce::Rectangle<int> contentBounds;
    UiContentTransition contentTransition { *this, adapter, SkinRenderTarget::onlineCatalog };
};
