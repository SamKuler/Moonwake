#pragma once

#include "i18n/TranslationManager.h"
#include "app/PlayerMusicSources.h"
#include "library/CatalogueThumbnails.h"
#include "ui/SourceItemTable.h"
#include "ui/PlaylistGridComponent.h"
#include "ui/SearchHistoryEditor.h"
#include "ui/UiContentTransition.h"

#include <map>

class OnlineMusicPanel final : public juce::Component, private juce::ScrollBar::Listener, private juce::AsyncUpdater
{
public:
    OnlineMusicPanel (PlayerController&, JuceSkinAdapter&);
    OnlineMusicPanel (PlayerController&, JuceSkinAdapter&, PlayerMusicSources&, CatalogueThumbnails::Transport = {});
    ~OnlineMusicPanel() override;
    void refresh();
    [[nodiscard]] juce::Image cachedArtwork (const juce::String& url) const { return thumbnails.cached (url); }
    void clearThumbnails() { thumbnails.clear(); albumGrid.clearArtwork(); }
    void focusSearch();
    juce::Component& toolbarComponent() { return toolbar; }
    void syncToolbar (bool sharedForward = false);
    void resized() override;
    void paint (juce::Graphics&) override;
    void lookAndFeelChanged() override;
    std::function<void(bool import)> onManageSources;
    std::function<void(const juce::String&)> onNotice;

private:
    friend class BilingualMusicSourcesTests;
    struct Provider { juce::String sourceId, provider, name, extension; };
    struct MenuActions
    {
        enum class Scope { panel, page, selection };
        using Callback = std::function<void (OnlineMusicPanel&)>;
        struct Action { Scope scope; Callback invoke; };
        void add (juce::PopupMenu&, juce::StringRef glyph, juce::String, Callback, bool enabled = true, Scope = Scope::selection, bool ticked = false);
        std::vector<Action> actions;
    };
    class ArtistAlbumListModel final : public juce::ListBoxModel
    {
    public:
        explicit ArtistAlbumListModel (OnlineMusicPanel& ownerToUse) : owner (ownerToUse) {}
        juce::String getNameForRow (int row) override;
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
        SearchEntityListModel (OnlineMusicPanel& panel, bool artists) : owner (panel), artist (artists) {}
        void rebuild (const CatalogPage&);
        void open (int, juce::Rectangle<int>);
        int getNumRows() override { return static_cast<int> (rows.size()); }
        juce::String getNameForRow (int row) override;
        void paintItem (int, juce::Graphics&, int, int, bool selected, bool hover, bool down);
        void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
        void listBoxItemClicked (int, const juce::MouseEvent&) override;
        void returnKeyPressed (int) override;
    private:
        struct Row { CatalogEntityRef entity; juce::String detail, artwork, trackId; };
        std::vector<Row> rows;
        OnlineMusicPanel& owner;
        const bool artist;
    };
    struct EntityPreview final : juce::Button
    {
        EntityPreview (SearchEntityListModel&, int);
        void paintButton (juce::Graphics&, bool, bool) override;
        SearchEntityListModel& model;
        int row;
    };
    const Provider* choice() const;
    bool pageIsCurrent() const;
    const CatalogTrack* selectedCatalogTrack() const;
    const TrackItem* selectedTrack() const;
    std::vector<int> selectedRows() const;
    bool showingArtistAlbums() const;
    bool showingSearchEntities() const;
    bool mixedSearch() const;
    SearchEntityListModel& focusedEntities();
    void layoutSearchSections (juce::Rectangle<int>&, int gap, int minimum, int& order);
    void updateSearchGroup (bool retainSelection = false);
    void requestMoreIfNeeded();
    void layoutToolbar (int gap);
    int length (juce::StringRef token, int fallback, int minimum, int maximum) const;
    void toggleSidebar();
    void rememberPageView();
    void restorePageView();
    bool supports (const char* action) const;
    void refreshForProvider (const juce::String& preferredProvider);
    void changePage (bool forward);
    void applyStyles();
    enum class LayoutScope { page, selection };
    void updateActions (LayoutScope = LayoutScope::page);
    void layoutControls (LayoutScope);
    void searchCatalog (const juce::String& text, int group = 0);
    void browseTargets (bool artist, std::vector<CatalogEntityRef>, juce::Rectangle<int> anchor,
                        const juce::String& trackId = {});
    void addEntityActions (juce::PopupMenu&, MenuActions&, bool artist, const std::vector<CatalogEntityRef>&,
                           bool contextMenu, const juce::String& trackId = {}) const;
    void openArtist (const CatalogEntityRef&, const juce::String& trackId = {});
    void openAlbum (const juce::String& albumId);
    void showArtistSection (bool albums);
    void loadArtistAlbums (bool loadMore = false);
    void navigateBack();
    void navigateForward();
    void chooseProvider();
    void playSelection (CatalogTrackAction);
    bool isCollection() const;
    void playCollection (bool shuffled, int startRow = -1);
    void drawCover (juce::Graphics&, juce::Rectangle<float>, const juce::String&, const char* glyph,
                    const juce::File& preview = {});
    void drawAlbumRow (juce::Graphics&, juce::Component&, int row, int width, int height, bool selected,
                       const juce::String& title, const juce::String& detail, const juce::String& artwork,
                       bool artist = false, bool hover = false, bool down = false, const juce::File& preview = {});
    void playFromRow (int);
    void addSelectionToPlaylist (const juce::String& playlistId);
    void addSelectionToNewPlaylist();
    void addPlaylistMenuItems (juce::PopupMenu&, MenuActions&) const;
    void addTrackMenuItems (juce::PopupMenu&, bool includeDirectButtons, MenuActions&) const;
    void showMenu (juce::PopupMenu&, const juce::PopupMenu::Options&, MenuActions);
    void showAddToPlaylistMenu (juce::Button& anchor);
    void showRowContextMenu (int row, juce::Point<int> screenPosition);
    void savePlaylist (const juce::String& id = {});
    void updatePlaylist (juce::Button& anchor);
    void showCompactActions();
    struct CollectionItem;
    void openCollection (const juce::String& id);
    void scrollBarMoved (juce::ScrollBar*, double) override;
    void updateCollectionRows (bool appended = false);
    void updateCollectionChoices (bool hasAccount, int selectedId);
    juce::String collectionTitle (const juce::String& id, const juce::String& fallback, bool personal) const;
    juce::String collectionCategoryKey (const CatalogCollection&) const;
    juce::String collectionCategoryLabel (const juce::String& key) const;
    void updateAlbumGrid();
    void selectCollectionRow (juce::String);
    bool needsMoreCollections() const;
    void browseCollections (bool loadMore = false);
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    const MusicAccountPrompt* accountPrompt() const;
    void switchCollectionScope (bool personal);
    void updateAccountSetup();
    void layoutAccountSetup (juce::Rectangle<int>, int gap);
    void addAccountMenuItems (juce::PopupMenu&, MenuActions&);
    void openPlaylistWebsite (bool switchAccount = false, bool manual = false);
    bool websiteMode = false, websiteConnected = false;
    juce::String serviceHost;
    juce::Rectangle<int> qrBounds;
    bool showingAccountSetup = false;
   #endif
    bool personalCollections = false;
    void visibilityChanged() override { scheduleRefresh(); }
    void parentHierarchyChanged() override { scheduleRefresh(); }
    void scheduleRefresh() { refreshPending = true; triggerAsyncUpdate(); }
    void handleAsyncUpdate() override;
    struct SidebarDivider final : juce::Component
    {
        explicit SidebarDivider (OnlineMusicPanel&);
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override { repaint(); }
        void mouseDoubleClick (const juce::MouseEvent&) override;
        void paint (juce::Graphics&) override;
        void mouseEnter (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }
        OnlineMusicPanel& panel;
        int initialWidth = 0;
    };
    struct Toolbar final : juce::Component
    {
        explicit Toolbar (JuceSkinAdapter& skin) : adapter (skin) {}
        void paint (juce::Graphics& g) override
        {
            adapter.drawCustomComponent (g, *this, SkinRenderTarget::onlineCatalog, {});
        }
        JuceSkinAdapter& adapter;
    };
    struct Regions
    {
        juce::Rectangle<int> toolbar, navigation, entity, results, pagination;
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        juce::Rectangle<int> account, qrFrame;
       #endif
        bool operator== (const Regions&) const = default;
    };

    PlayerController& controller;
    PlayerMusicSources& sources;
    JuceSkinAdapter& adapter;
    Toolbar toolbar { adapter };
    Regions regions;
    juce::Label onlineTitle, selectionCount;
    juce::TextButton sidebarToggle, dismissSelection;
    SidebarDivider divider { *this };
    bool titleBar = false, externalForward = false, sidebarHidden = false;
    int sidebarPreference = 0;
    uint64_t displayedGeneration = 0;
    bool refreshPending = false;
    juce::ComboBox provider;
    SearchHistoryEditor query;
    juce::TextButton search, history, reviseSearch, import,
        manage, navigateBackButton, navigateForwardButton, artistSongs, artistAlbumsTab,
        moreArtistAlbums, previous, next, play,
        playAll, shuffleAll,
        enqueue, addToPlaylist, link,
        save, update, more, reloadCollections, retryCollections;
    juce::Label status, emptyGuidance, resultsHeading, collectionStatus, artistAlbumsStatus, pagePosition;
    juce::Label entityKind;
    juce::TextButton albumArtist;
    juce::ComboBox collectionKind;
    juce::StringArray collectionCategoryKeys;
    struct DirectoryRoot final : juce::TreeViewItem
    {
        bool mightContainSubItems() override { return true; }
        int getItemHeight() const override { return 0; }
    };
    struct DirectoryView final : juce::TreeView
    {
        using juce::TreeView::TreeView;
        bool keyPressed (const juce::KeyPress&) override;
    };
    std::unique_ptr<DirectoryRoot> collectionRoot;
    DirectoryView collectionList { I18n::tr ("library.chartsAndPlaylists") };
    int collectionHeight = 52, categoryHeight = 26;
    ArtistAlbumListModel artistAlbumModel { *this };
    SearchEntityListModel searchArtists { *this, true }, searchAlbums { *this, false };
    EntityPreview topArtist { searchArtists, 0 }, otherArtist { searchArtists, 1 };
    EntityPreview topAlbum { searchAlbums, 0 }, otherAlbum { searchAlbums, 1 };
    juce::TextButton artistsLink, albumsLink, songsLink;
    juce::ListBox artistAlbumList { I18n::tr ("library.artistAlbums"), &artistAlbumModel };
    PlaylistGridComponent albumGrid;
    SourceItemTable results;
    std::vector<Provider> providers;
    juce::String sourceId, providerId, selectedResource;
    juce::String actionFeedback; // Translation key for local search validation.
    std::shared_ptr<const CatalogPage> displayedPage;
    std::shared_ptr<const CatalogCollectionPage> displayedCollections;
    std::shared_ptr<const CatalogArtistAlbumsPage> displayedArtistAlbums;
    struct PageView
    {
        juce::SparseSet<int> trackRows, entityRows;
        int trackScroll = 0, entityScroll = 0, gridScroll = 0;
    };
    using PageOwner = std::weak_ptr<const CatalogPage::Visit>;
    std::map<PageOwner, PageView, std::owner_less<PageOwner>> pageViews;
    juce::String selectedCollection, requestedCollections;
    bool catalogueCanBeEnabled = false;
    juce::StringArray matchingPlaylists;
    juce::Rectangle<int> contentBounds;
    juce::Rectangle<int> coverBounds;
    CatalogueThumbnails thumbnails;
    UiContentTransition contentTransition { *this, adapter, SkinRenderTarget::onlineCatalog };
};
