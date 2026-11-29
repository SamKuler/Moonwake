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
    const Provider* choice() const;
    bool pageIsCurrent() const;
    const CatalogTrack* selectedCatalogTrack() const;
    const TrackItem* selectedTrack() const;
    std::vector<int> selectedRows() const;
    bool showingArtistAlbums() const;
    void refreshForProvider (const juce::String& preferredProvider);
    void changePage (bool forward);
    void applyStyles();
    void updateActions();
    void submit (bool playlist);
    void searchCatalog (const juce::String& text);
    void openArtist (const juce::String& artistId);
    void openAlbum (const juce::String& albumId);
    void showArtistSection (bool albums);
    void loadArtistAlbums (bool loadMore = false);
    void navigateBack();
    void chooseProvider();
    void playSelection (CatalogTrackAction);
    void playFromRow (int);
    void addSelectionToPlaylist (const juce::String& playlistId);
    void addSelectionToNewPlaylist();
    void addPlaylistMenuItems (juce::PopupMenu&, MenuActions&) const;
    void addTrackMenuItems (juce::PopupMenu&, bool includeDirectButtons, MenuActions&) const;
    void showMenu (const juce::PopupMenu&, const juce::PopupMenu::Options&, MenuActions);
    void showAddToPlaylistMenu (juce::Button& anchor);
    void showRowContextMenu (int row, juce::Point<int> screenPosition);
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
        manage { "Music sources" }, navigateBackButton { "Back" }, artistSongs { "Songs" }, artistAlbumsTab { "Albums" },
        moreArtistAlbums { "Load more albums" }, previous { "Previous" }, next { "Next" }, play { "Play" },
        enqueue { "Add to queue" }, addToPlaylist { "Add to playlist" }, link { "Open source link" }, save { "Save as new" }, update { "Update playlist" }, more { "Actions" }, reloadCollections { "Refresh" }, moreCollections { "Load more" };
    juce::Label status, emptyGuidance, resultsHeading, collectionStatus, artistAlbumsStatus;
    juce::ComboBox collectionKind;
    juce::ListBox collectionList { "Charts and playlists", this };
    ArtistAlbumListModel artistAlbumModel { *this };
    juce::ListBox artistAlbumList { "Artist albums", &artistAlbumModel };
    SourceItemTable results;
    std::vector<Provider> providers;
    juce::String sourceId, providerId, selectedResource, actionFeedback;
    std::shared_ptr<const CatalogPage> displayedPage;
    std::shared_ptr<const CatalogCollectionPage> displayedCollections;
    std::shared_ptr<const CatalogArtistAlbumsPage> displayedArtistAlbums;
    std::vector<size_t> collectionRows;
    juce::String selectedCollection, requestedCollections;
    bool updatingCollectionSelection = false, catalogueCanBeEnabled = false;
    juce::StringArray matchingPlaylists;
    juce::Rectangle<int> contentBounds;
    UiContentTransition contentTransition { *this, adapter, SkinRenderTarget::onlineCatalog };
};
