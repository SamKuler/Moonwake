#pragma once

#include "app/PlayerController.h"
#include "library/LibraryFilter.h"
#include "library/CatalogueThumbnails.h"
#include "library/LibraryProjection.h"
#include "skin/SkinComponentBindings.h"
#include "ui/SkinTableListBox.h"
#include "PlaylistGridComponent.h"
#include "SearchHistoryEditor.h"
#include "AlbumArtworkComponent.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_set>

class LibraryMetadataEditor;

class MusicLibraryPanel final : private juce::TableListBoxModel, private juce::MouseListener
{
public:
    enum class Page { overview, collection, player, online, home, search };
    MusicLibraryPanel (PlayerController&, JuceSkinAdapter&);
    ~MusicLibraryPanel() override;
    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void refresh();
    [[nodiscard]] juce::Image cachedArtwork (const juce::File&, const juce::String& fallbackUrl = {}) const;
    void prepareArtwork (const juce::File& file) { static_cast<void> (rowCovers.getLocal (file)); }
    void clearThumbnails()
    {
        rowCovers.clear();
        grid.clearArtwork();
        ++artworkGeneration;
        detailArtworkKey.clear();
        detailCover.setImage ({}, {}, {});
    }
    void updateVisibility();
    void updatePlayback();
    void repaintPlaybackIndicators();
    [[nodiscard]] bool canStartPlayback() const;
    bool startPlayback();
    void finishEditing();
    void setEnabled (bool);
    void configureCollectionHistory (SearchHistoryEditor&);
    void setQuery (const juce::String&);
    void selectCollection (const juce::String&);
    void showSearch() { navigate (Page::search); }
    void showHome() { navigate (Page::home); }
    void showLibrary();
    void showOnline();
    void goBack() { moveInHistory (false); }
    void goForward() { moveInHistory (true); }
    void showPlayer();
    void showQueueActions (juce::Component& anchor);
    void showQueueTrackActions (const TrackItem&, juce::Component& anchor);
    bool showQueueTrackActions (const std::vector<TrackItem>&, const juce::PopupMenu::Options&);
    [[nodiscard]] Page page() const { return currentPage; }
    [[nodiscard]] bool canGoBack() const;
    [[nodiscard]] bool canGoForward() const;
    void updateNavigation (bool libraryPageSupported, bool showingPage = true);
    bool focusOverviewSearch();
    [[nodiscard]] bool isActive() const;
    [[nodiscard]] juce::Component& tableControl();
    [[nodiscard]] juce::ComboBox& collectionsControl() { return collections; }
    [[nodiscard]] std::vector<TrackItem> currentTracks() const { return tracks; }
    std::function<void()> onChanged, onImportPlaylist, onPageWillChange, onPageChanged, onShowQueue;
    std::function<void()> onOnlineHistoryChanged;
    std::function<void (const juce::File&)> onArtworkReadFailure;
    std::function<void(const juce::String&)> onChoosePlaylistArtwork, onEditSmartPlaylist;
    std::function<void(const std::vector<TrackItem>&)> onExportPlaylist;
   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
    std::function<void (const juce::File&)> onRelocationFolder;
   #endif
    std::function<void(const juce::String&)> onRelocateTrack;
    std::function<void(const juce::String&, bool)> onStatus;

private:
    class TrackTable;
    int getNumRows() override;
    void paintRowBackground (juce::Graphics&, int, int, int, bool) override;
    void paintCell (juce::Graphics&, int, int, int, int, bool) override {}
    void selectedRowsChanged (int) override;
    void mouseDown (const juce::MouseEvent&) override;
    void cellDoubleClicked (int, int, const juce::MouseEvent&) override;
    void cellClicked (int, int, const juce::MouseEvent&) override;
    juce::String getCellTooltip (int, int) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>&) override;
    void sortOrderChanged (int, bool) override;
    [[nodiscard]] const TrackItem* trackAtRow (int) const;
    [[nodiscard]] juce::String albumOrLocation (const TrackItem&) const;
    [[nodiscard]] bool isCurrentTrack (const TrackItem&) const;
    struct SelectedEntry
    {
        juce::String entryId, libraryId;
    };
    [[nodiscard]] std::vector<SelectedEntry> selectedEntries() const;
    [[nodiscard]] bool canReorder() const;
    [[nodiscard]] bool isSmartCollection() const;
    void playFromRow (int);
    void prunePlaybackOrigins();
    void recordPlaybackOrigins (const juce::String&, const std::vector<juce::String>&,
                                const std::vector<juce::String>* inserted = nullptr);
    void showActions();
    void addMaintenanceActions (juce::PopupMenu&);
    void chooseRelocationFolder();
    void editSongDetails (std::vector<juce::String>);
    bool showSelectedTrackActions (const juce::PopupMenu::Options&);
    bool showTrackActions (const std::vector<TrackItem>&, const juce::String& origin, const juce::PopupMenu::Options&);
    void showCollectionActions (const juce::String&, const juce::PopupMenu::Options&);
    void saveOffline (const std::vector<TrackItem>&);
    void removeOffline (const juce::String& key);
    void runEmptyAction();
    void performAction (int, const std::vector<juce::String>&, const std::vector<juce::String>&,
                        const juce::String&);
    void changed (bool success = true);
    void newPlaylist();
    void beginRename();
    void finishRename (bool commit);
    void removeSelection();
    void restoreSelection();
    std::vector<TrackItem> collectionTracks (const juce::String&) const;
    void applyViewSort();
    std::vector<LibraryCollection> availableCollections (const juce::String& candidate) const;
    void refreshRows();
    void refreshOverview();
    void refreshDescription();
    void setCategory (juce::String);
    void playCollection (bool shuffled);
    bool handleKey (const juce::KeyPress&);

    PlayerController& controller;
    JuceSkinAdapter& adapter;
    std::unique_ptr<TrackTable> table;
    PlaylistGridComponent grid;
    AlbumArtworkComponent detailCover;
    CatalogueThumbnails rowCovers;
    juce::ThreadPool artworkJobs { 1 };
    juce::Component::SafePointer<juce::Component> libraryHost;
    std::unique_ptr<LibraryMetadataEditor> metadataEditor;
    std::unique_ptr<juce::FileChooser> relocationChooser;
    std::unique_ptr<juce::ThreadPool> relocationJobs;
    std::shared_ptr<std::atomic_bool> cancelRelocation;
    juce::TextButton onlineOpen { "Online" };
    juce::TextButton libraryOpen { "Library" }, playerOpen { "Now Playing" }, back { "Back" }, forward { "Forward" };
    juce::TextButton browsePlaylists { "Playlists" }, browseAlbums { "Albums" }, browseArtists { "Artists" }, browseFolders { "Folders" };
    juce::TextButton browseSongs { "Songs" }, browseFavourites { "Favourites" }, browseQueue { "Play Queue" };
    juce::TextButton changeArtwork { "Change cover" };
    juce::TextButton play { "Play" }, shufflePlay { "Shuffle" };
    juce::TextButton emptyAction, overviewHistory;
    SearchHistoryEditor gridSearch;
    juce::Component::SafePointer<SearchHistoryEditor> collectionSearch;
    juce::Label description, breadcrumb;
    juce::ComboBox collections;
    juce::TextButton actions { "Actions" }, create { "New playlist" };
    juce::Label title, count, empty;
    LibraryFilter filter;
    std::vector<LibraryCollection> collectionItems;
    std::vector<TrackItem> tracks;
    std::map<juce::String, std::vector<juce::String>> selectionByCollection;
    std::map<juce::String, int> scrollByCollection;
    std::map<juce::String, std::pair<int, bool>> viewSorts;
    juce::String collectionId, renameId, playingQueueId, playingLibraryId, latestHistoryId;
    bool indicatorPlaybackActive = false;
    uint64_t renameGeneration = 0;
    struct PlaybackOrigin
    {
        juce::String collectionId, entryId;
    };
    std::map<juce::String, PlaybackOrigin> playbackOrigins;
    bool refreshing = false;
    struct NavigationLocation
    {
        Page page;
        juce::String collection, category, collectionQuery, overviewQuery;
        int scrollY = 0;
    };
    void navigate (Page, juce::String item = {}, const NavigationLocation* restore = nullptr);
    NavigationLocation currentLocation() const;
    void moveInHistory (bool forwards);
    std::vector<NavigationLocation> navigationHistory, forwardHistory;
    uint64_t onlineBranch = 0;
    Page currentPage = Page::overview;
    juce::String category { "playlists" }, detailArtworkKey, detailArtworkName;
    bool overviewNeedsRefresh = true;
    juce::int64 nextDailyRefresh = 0;
    std::optional<LibraryCollectionSummary> detailSummary;
    uint64_t artworkGeneration = 0;
    int dropBeforeRow = -1;
};
