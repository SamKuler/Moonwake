#pragma once

#include "app/PlayerMusicSources.h"
#include "ui/SourceItemTable.h"
#include "ui/SearchHistoryEditor.h"
#include "ui/UiContentTransition.h"

#include <map>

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
    struct MenuActions
    {
        enum class Scope { panel, page, selection };
        using Callback = std::function<void (OnlineMusicPanel&)>;
        struct Action { Scope scope; Callback invoke; };
        void add (juce::PopupMenu&, juce::String, Callback, bool enabled = true, Scope = Scope::selection, bool ticked = false);
        std::vector<Action> actions;
    };
    class ArtistAlbumListModel final : public juce::ListBoxModel
    {
    public:
        explicit ArtistAlbumListModel (OnlineMusicPanel& ownerToUse) : owner (ownerToUse) {}
        int getNumRows() override;
        void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
        void listBoxItemClicked (int, const juce::MouseEvent&) override;
        void returnKeyPressed (int) override;
        juce::String getTooltipForRow (int) override;
    private:
        OnlineMusicPanel& owner;
    };
    class SearchEntityListModel final : public juce::ListBoxModel
    {
    public:
        explicit SearchEntityListModel (OnlineMusicPanel& panel) : owner (panel) {}
        void rebuild (const CatalogPage&, bool artists);
        int getNumRows() override { return static_cast<int> (rows.size()); }
        juce::String getNameForRow (int row) override;
        void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
        void listBoxItemClicked (int, const juce::MouseEvent&) override;
        void returnKeyPressed (int) override;
    private:
        struct Row { CatalogEntityRef entity; juce::String detail; };
        std::vector<Row> rows;
        OnlineMusicPanel& owner;
    };
    const Provider* choice() const;
    bool pageIsCurrent() const;
    const CatalogTrack* selectedCatalogTrack() const;
    const TrackItem* selectedTrack() const;
    std::vector<int> selectedRows() const;
    bool showingArtistAlbums() const;
    bool showingSearchEntities() const;
    void updateSearchGroup();
    void rememberPageView();
    void restorePageView();
    bool supports (const char* action) const;
    void refreshForProvider (const juce::String& preferredProvider);
    void changePage (bool forward);
    void applyStyles();
    void updateActions();
    void searchCatalog (const juce::String& text, int group = 1);
    void searchTrackCell (int row, int column, juce::Point<int>);
    void openArtist (const juce::String& artistId);
    void openAlbum (const juce::String& albumId);
    void showArtistSection (bool albums);
    void loadArtistAlbums (bool loadMore = false);
    void navigateBack();
    void navigateForward();
    void chooseProvider();
    void playSelection (CatalogTrackAction);
    void playFromRow (int);
    void addSelectionToPlaylist (const juce::String& playlistId);
    void addSelectionToNewPlaylist();
    void addPlaylistMenuItems (juce::PopupMenu&, MenuActions&) const;
    void addTrackMenuItems (juce::PopupMenu&, bool includeDirectButtons, MenuActions&) const;
    void showMenu (juce::PopupMenu&, const juce::PopupMenu::Options&, MenuActions);
    void showAddToPlaylistMenu (juce::Button& anchor);
    void showRowContextMenu (int row, juce::Point<int> screenPosition);
    void updatePlaylist (juce::Button& anchor);
    void showCompactActions();
    int getNumRows() override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void selectedRowsChanged (int) override;
    juce::String getNameForRow (int) override;
    void updateCollectionRows();
    void browseCollections (bool loadMore = false);
    void visibilityChanged() override { triggerAsyncUpdate(); }
    void parentHierarchyChanged() override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override;

    PlayerController& controller;
    PlayerMusicSources& sources;
    JuceSkinAdapter& adapter;
    juce::ComboBox provider;
    SearchHistoryEditor query;
    juce::TextButton search { "Search" }, history { "Recent searches" }, reviseSearch { "Change search" }, import { "Import extension" },
        manage { "Music Sources" }, navigateBackButton { "Back" }, navigateForwardButton { "Forward" }, artistSongs { "Songs" }, artistAlbumsTab { "Albums" },
        moreArtistAlbums { "Load more albums" }, previous { "Previous" }, next { "Next" }, play { "Play" },
        enqueue { "Add to queue" }, addToPlaylist { "Add to playlist" }, link { "Open source link" }, save { "Save as new" }, update { "Update playlist" }, more { "Actions" }, reloadCollections { "Refresh" }, moreCollections { "Load more" };
    juce::Label status, emptyGuidance, resultsHeading, collectionStatus, artistAlbumsStatus, pagePosition;
    juce::ComboBox collectionKind, searchGroup;
    juce::ListBox collectionList { "Charts and playlists", this };
    ArtistAlbumListModel artistAlbumModel { *this };
    SearchEntityListModel searchEntityModel { *this };
    juce::ListBox artistAlbumList { "Artist albums", &artistAlbumModel };
    SourceItemTable results;
    std::vector<Provider> providers;
    juce::String sourceId, providerId, selectedResource, actionFeedback;
    std::shared_ptr<const CatalogPage> displayedPage;
    std::shared_ptr<const CatalogCollectionPage> displayedCollections;
    std::shared_ptr<const CatalogArtistAlbumsPage> displayedArtistAlbums;
    struct PageView
    {
        juce::SparseSet<int> trackRows, entityRows;
        int trackScroll = 0, entityScroll = 0;
    };
    using PageOwner = std::weak_ptr<const CatalogPage>;
    std::map<PageOwner, PageView, std::owner_less<PageOwner>> pageViews;
    std::vector<size_t> collectionRows;
    juce::String selectedCollection, requestedCollections;
    bool updatingCollectionSelection = false, catalogueCanBeEnabled = false;
    juce::StringArray matchingPlaylists;
    juce::Rectangle<int> contentBounds;
    UiContentTransition contentTransition { *this, adapter, SkinRenderTarget::onlineCatalog };
};
