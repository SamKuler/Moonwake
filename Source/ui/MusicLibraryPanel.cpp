#include "MusicLibraryPanel.h"
#include "NativeWindowAppearance.h"
#include "app/PlayerMusicSources.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <unordered_set>
#include <utility>

namespace
{
constexpr int openCollectionAction = 50;
constexpr int playCollectionAction = 51;
constexpr int saveOfflineAction = 54;
constexpr int removeOfflineAction = 55;
constexpr int cancelOfflineAction = 56;
constexpr int playlistDestinationAction = 1000;
}

class MusicLibraryPanel::TrackTable final : public SkinTableListBox,
                                            public juce::DragAndDropTarget
{
public:
    explicit TrackTable (MusicLibraryPanel& panel) : owner (panel) {}
    bool keyPressed (const juce::KeyPress& key) override
    {
        return owner.handleKey (key) || SkinTableListBox::keyPressed (key);
    }
    bool isInterestedInDragSource (const SourceDetails& details) override
    {
        return owner.canReorder()
            && details.description.getProperty ("collection", {}).toString() == owner.collectionId
            && details.description.getProperty ("moonwakeTracks", false);
    }
    void itemDragMove (const SourceDetails& details) override
    {
        const auto point = getViewport()->getLocalPoint (this, details.localPosition);
        getViewport()->autoScroll (point.x, point.y, 20, 8);
        auto row = getRowContainingPosition (details.localPosition.x, details.localPosition.y);
        if (row < 0) row = getNumRows();
        else if (details.localPosition.y > getRowPosition (row, true).getCentreY()) ++row;
        owner.dropBeforeRow = juce::jlimit (0, getNumRows(), row);
        repaint();
    }
    void itemDragExit (const SourceDetails&) override { owner.dropBeforeRow = -1; repaint(); }
    void itemDropped (const SourceDetails& details) override
    {
        if (! isInterestedInDragSource (details)) return;
        itemDragMove (details);
        std::vector<juce::String> ids;
        const auto entries = details.description.getProperty ("entries", {});
        if (const auto* values = entries.getArray())
            for (const auto& value : *values) ids.push_back (value.toString());
        const auto before = owner.dropBeforeRow;
        owner.dropBeforeRow = -1;
        owner.changed (owner.controller.moveCollectionEntries (owner.collectionId, ids, before));
    }
private:
    MusicLibraryPanel& owner;
};

MusicLibraryPanel::MusicLibraryPanel (PlayerController& owner, JuceSkinAdapter& skin)
    : controller (owner), adapter (skin), table (std::make_unique<TrackTable> (*this))
{
    table->setName ("Music collection tracks");
    table->setDescription ("Press Shift+F10 for selected song actions.");
    table->setModel (this);
    table->accessibleRowName = [this] (int row) -> juce::String
    {
        if (const auto* track = trackAtRow (row))
        {
            juce::StringArray parts { track->title, track->artist };
            if (! track->available) parts.add ("Missing");
            parts.removeEmptyStrings();
            return parts.joinIntoString (", ");
        }
        return {};
    };
    table->setOutlineThickness (0);
    table->setMultipleSelectionEnabled (true);
    table->getHeader().addColumn ("Track", 1, 240, 80, -1);
    table->getHeader().addColumn ("Artist / album", 2, 320, 100, -1);
    table->getHeader().addColumn ("Time", 3, 80, 40, 120);
    table->getHeader().addColumn ("Album", 4, 240, 80, -1);
    adapter.configureListBox (*table);
    collections.setName ("Browse library and playlists");
    collections.setTooltip ("All songs, favourites, playlists, albums, artists and the play queue");
    collections.onChange = [this]
    {
        if (refreshing || renameId.isNotEmpty() || ! collections.isShowing()) return;
        const auto index = collections.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (index, static_cast<int> (collectionItems.size())))
            selectCollection (collectionItems[static_cast<size_t> (index)].id);
    };
    actions.setName ("Collection actions");
    actions.setTitle ("Collection actions");
    actions.setTooltip ("Collection actions");
    back.setTooltip ("Back to library");
    WindowDrag::enableFor (breadcrumb);
    create.setTitle ("New playlist");
    create.setTooltip ("Create a playlist or smart playlist");
    actions.onClick = [this] { showActions(); };
    create.onClick = [this]
    {
        finishRename (true);
        juce::PopupMenu menu;
        menu.setLookAndFeel (&adapter);
        menu.addItem (20, "Playlist");
        menu.addItem (42, "Smart playlist...");
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&create),
            [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this] (int result)
            { if (safe != nullptr && result != 0) performAction (result, {}, {}, collectionId); });
    };
    libraryOpen.onClick = [this] { showLibrary(); };
    back.onClick = [this] { goBack(); };
    onlineOpen.onClick = [this] { showOnline(); };
    playerOpen.onClick = [this] { showPlayer(); };
    playerOpen.setTooltip ("Show the current track and playback workspace");
    browseQueue.setTooltip ("View, reorder and remove tracks in the play queue");
    browseFavourites.setTooltip ("Show your favourite songs");
    for (auto* button : { &libraryOpen, &playerOpen, &browsePlaylists, &browseAlbums, &browseArtists, &browseFolders })
        button->setClickingTogglesState (true);
    browsePlaylists.onClick = [this] { setCategory ("playlists"); };
    browseAlbums.onClick = [this] { setCategory ("albums"); };
    browseFolders.onClick = [this] { setCategory ("folders"); };
    browseArtists.onClick = [this] { setCategory ("artists"); };
    browseSongs.onClick = [this] { selectCollection ("all"); };
    browseFavourites.onClick = [this] { selectCollection ("favourites"); };
    browseQueue.onClick = [this] { if (onShowQueue) onShowQueue(); };
    changeArtwork.onClick = [this]
    { if (onChoosePlaylistArtwork && collectionId.startsWith ("playlist:")) onChoosePlaylistArtwork (collectionId.substring (9)); };
    play.setTooltip ("Play this collection");
    shufflePlay.setTooltip ("Shuffle this collection");
    play.onClick = [this] { playCollection (false); };
    shufflePlay.onClick = [this] { playCollection (true); };
    gridSearch.setTitle ("Search playlists, albums and artists");
    gridSearch.setTextToShowWhenEmpty ("Search playlists", adapter.findColour (juce::TextEditor::textColourId));
    configureCollectionHistory (gridSearch);
    gridSearch.onTextChange = [this] { grid.setQuery (gridSearch.getText()); updateVisibility(); };
    overviewHistory.setTitle (gridSearch.recentSearchesTitle());
    overviewHistory.setTooltip (gridSearch.recentSearchesTitle());
    overviewHistory.onClick = [this] { gridSearch.showHistory (&overviewHistory); };
    grid.onArtworkReadFailure = [this] (const juce::File& file)
        { if (onArtworkReadFailure) onArtworkReadFailure (file); };
    grid.onOpenCollection = [this] (const auto& id) { if (id.startsWith ("folders:")) setCategory (id); else selectCollection (id); };
    grid.onContextMenu = [this] (const auto& id)
    {
        if (! id.startsWith ("folders:"))
            showCollectionActions (id, juce::PopupMenu::Options().withTargetComponent (&grid).withMousePosition());
    };
    detailCover.addMouseListener (this, false);
    title.addMouseListener (this, false);
    empty.setJustificationType (juce::Justification::centred);
    empty.setInterceptsMouseClicks (false, false);
    emptyAction.onClick = [this] { runEmptyAction(); };
    refresh();
}

MusicLibraryPanel::~MusicLibraryPanel()
{
    detailCover.removeMouseListener (this);
    title.removeMouseListener (this);
    artworkJobs.removeAllJobs (true, -1);
    table->accessibleRowName = {};
    table->setModel (nullptr);
}

void MusicLibraryPanel::addTo (juce::Component& parent)
{
    for (auto* component : std::initializer_list<juce::Component*> {
             table.get(), &collections, &actions, &create, &title, &count, &empty, &emptyAction,
             &grid, &detailCover, &onlineOpen, &libraryOpen, &playerOpen, &back, &description, &breadcrumb,
             &browsePlaylists, &browseAlbums, &browseArtists, &browseFolders, &browseSongs,
             &browseFavourites, &browseQueue, &play, &shufflePlay, &gridSearch, &overviewHistory, &changeArtwork })
        parent.addAndMakeVisible (component);
}

void MusicLibraryPanel::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    bindings.bind ("library.collections", collections, report);
    bindings.bind ("library.actions", actions, report);
    bindings.bind ("library.newPlaylist", create, report);
    bindings.bind ("library.title", title, report);
    bindings.bind ("library.count", count, report);
    bindings.bind ("library.empty", empty, report);
    bindings.bind ("library.emptyAction", emptyAction, report);
    bindings.bind ("library.tracks", *table, report);
    for (const auto& [id, component] : std::initializer_list<std::pair<const char*, juce::Component*>> {
             { "library.grid", &grid }, { "library.detailCover", &detailCover },
             { "library.open", &libraryOpen }, { "player.open", &playerOpen },
             { "library.online", &onlineOpen }, { "library.back", &back }, { "library.description", &description }, { "library.breadcrumb", &breadcrumb },
             { "library.browsePlaylists", &browsePlaylists }, { "library.browseAlbums", &browseAlbums },
             { "library.browseArtists", &browseArtists }, { "library.browseFolders", &browseFolders }, { "library.browseSongs", &browseSongs },
             { "library.browseFavourites", &browseFavourites }, { "library.browseQueue", &browseQueue },
             { "library.play", &play }, { "library.shufflePlay", &shufflePlay },
             { "library.gridSearch", &gridSearch }, { "library.overview.history", &overviewHistory },
             { "library.changeArtwork", &changeArtwork } })
        bindings.bind (id, *component, report);
}

void MusicLibraryPanel::setEnabled (bool enabled)
{
    for (auto* component : std::initializer_list<juce::Component*> {
             table.get(), &collections, &actions, &create, &grid, &onlineOpen, &libraryOpen, &playerOpen, &emptyAction,
             &back, &browsePlaylists, &browseAlbums, &browseArtists, &browseFolders, &browseSongs,
             &browseFavourites, &browseQueue, &play, &shufflePlay, &gridSearch, &overviewHistory, &changeArtwork })
        component->setEnabled (enabled);
}

bool MusicLibraryPanel::isActive() const
{
    return currentPage != Page::online && ((table->isVisible() && ! table->getBounds().isEmpty())
        || (grid.isVisible() && ! grid.getBounds().isEmpty()));
}
juce::Component& MusicLibraryPanel::tableControl() { return *table; }

std::vector<LibraryCollection> MusicLibraryPanel::availableCollections (const juce::String& candidate) const
{
    auto items = libraryCollections (controller.getLibrary());
    if (candidate.startsWith ("folder:") && juce::File::isAbsolutePath (candidate.substring (7)))
    {
        const juce::File folder (candidate.substring (7));
        if (isManagedMusicFolder (folder, controller.getMusicDirectories()))
            items.push_back ({ candidate, folder.getFileName(), "Folders" });
    }
    return items;
}

void MusicLibraryPanel::refresh()
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    overviewNeedsRefresh = true;
    detailSummary.reset();
    collectionId = controller.getLibraryCollectionId();
    const auto availableCollections = this->availableCollections (collectionId);
    auto selected = std::find_if (availableCollections.begin(), availableCollections.end(), [this] (const auto& item)
    {
        return item.id == collectionId;
    });
    if (selected == availableCollections.end())
    {
        collectionId = "all";
        controller.setLibraryBrowseState (collectionId, controller.getLibrarySearchQuery());
        selected = availableCollections.begin();
    }
    if (renameId.isEmpty())
    {
        if (availableCollections != collectionItems)
        {
            collections.hidePopup();
            collectionItems = availableCollections;
            collections.clear (juce::dontSendNotification);
            juce::String section;
            for (size_t i = 0; i < collectionItems.size(); ++i)
            {
                const auto& item = collectionItems[i];
                if (item.section != section && item.section.isNotEmpty()) collections.addSectionHeading (item.section);
                section = item.section;
                collections.addItem (item.name, static_cast<int> (i + 1));
            }
        }
        collections.setSelectedId (static_cast<int> (std::distance (availableCollections.begin(), selected)) + 1,
                                   juce::dontSendNotification);
    }
    title.setText (currentPage == Page::overview ? "Library" : selected->name, juce::dontSendNotification);
    tracks = libraryTracks (controller.getLibrary(), controller.getPlaylist(), collectionId);
    applyViewSort();
    refreshRows();
    if (currentPage == Page::overview && grid.isVisible() && ! grid.getBounds().isEmpty()) refreshOverview();
    refreshDescription();
}

void MusicLibraryPanel::refreshRows()
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    filter.setQuery (controller.getLibrarySearchQuery());
    filter.rebuild (tracks);
    table->updateContent();
    restoreSelection();
    bool playable = false;
    for (int row = 0; row < filter.visibleCount() && ! playable; ++row)
        if (const auto* track = trackAtRow (row)) playable = track->available;
    play.setEnabled (table->isEnabled() && playable);
    shufflePlay.setEnabled (play.isEnabled());
    count.setText (juce::String (filter.visibleCount()) + (filter.visibleCount() == 1 ? " track" : " tracks"),
                   juce::dontSendNotification);
    updateVisibility();
    updatePlayback();
    table->repaint();
}

void MusicLibraryPanel::updateVisibility()
{
    const auto placed = [] (const juce::Component& component)
    {
        return ! component.getBounds().isEmpty() && component.getParentComponent() != nullptr;
    };
    const auto overview = currentPage == Page::overview && grid.isVisible() && placed (grid);
    const auto collection = currentPage == Page::collection && table->isVisible() && placed (*table);
    overviewHistory.setVisible (overview && gridSearch.isVisible() && placed (gridSearch) && placed (overviewHistory));
    const auto detailHeading = detailCover.isVisible() && placed (detailCover)
        && placed (title) && placed (collections);
    if (detailHeading)
    {
        title.setVisible (renameId.isEmpty());
        collections.setVisible (renameId.isNotEmpty());
    }
    auto showEmpty = collection && filter.visibleCount() == 0;
    juce::String actionLabel, actionHint;
    if (overview)
    {
        const auto size = grid.visibleCollectionCount();
        const auto subject = category.startsWith ("folders:") ? juce::String ("items") : category;
        count.setText (juce::String (size) + " " + (size == 1 ? subject.dropLastCharacters (1) : subject),
                       juce::dontSendNotification);
        const auto searching = gridSearch.getText().trim().isNotEmpty();
        empty.setText (! searching ? "No " + subject + " yet\n"
            + (category == "playlists" ? "Create or import a playlist" : "Add music to build your library")
            : "No matching " + subject, juce::dontSendNotification);
        showEmpty = size == 0;
        if (searching) actionLabel = "Clear search";
    }
    else if (showEmpty)
    {
        if (! tracks.empty())
        {
            empty.setText ("No matching songs", juce::dontSendNotification);
            actionLabel = "Clear search";
        }
        else if (isSmartCollection())
        {
            empty.setText ("No songs match these rules", juce::dontSendNotification);
            actionLabel = "Edit rules";
        }
        else
        {
            empty.setText ("No songs in this collection", juce::dontSendNotification);
            if (collectionId.startsWith ("playlist:"))
            {
                actionLabel = "Browse songs";
                actionHint = "Choose Add to playlist from a song's menu. Use Back to return to this playlist.";
            }
        }
    }
    empty.setVisible (showEmpty && placed (empty));
    emptyAction.setButtonText (actionLabel);
    emptyAction.setTitle (actionLabel);
    emptyAction.setTooltip (actionHint);
    emptyAction.setVisible (showEmpty && placed (emptyAction) && actionLabel.isNotEmpty());
}

void MusicLibraryPanel::runEmptyAction()
{
    if (currentPage == Page::overview)
    {
        gridSearch.setText ({}, false);
        grid.setQuery ({});
        updateVisibility();
    }
    else if (! tracks.empty())
    {
        if (collectionSearch != nullptr) collectionSearch->setText ({}, false);
        setQuery ({});
        if (onChanged) onChanged();
    }
    else if (isSmartCollection())
    {
        if (onEditSmartPlaylist) onEditSmartPlaylist (collectionId.substring (9));
    }
    else selectCollection ("all");
}

void MusicLibraryPanel::configureCollectionHistory (SearchHistoryEditor& editor)
{
    if (&editor != &gridSearch) collectionSearch = &editor;
    editor.history = &controller.musicSources().searchHistory();
    editor.historyScope = "local";
    editor.setTooltip ("Return to save. Down for history.");
    editor.describe = [this] (const auto& entry)
    {
        if (entry.source == "overview")
        {
            if (entry.filter.startsWith ("folders:") && juce::File::isAbsolutePath (entry.filter.substring (8)))
                return juce::File (entry.filter.substring (8)).getFileName();
            return entry.filter.substring (0, 1).toUpperCase() + entry.filter.substring (1);
        }
        if (entry.source != "collection") return juce::String {};
        for (const auto& collection : collectionItems)
            if (collection.id == entry.filter) return collection.name;
        if (entry.filter.startsWith ("folder:") && juce::File::isAbsolutePath (entry.filter.substring (7)))
            return juce::File (entry.filter.substring (7)).getFileName();
        return juce::String ("Unavailable collection");
    };
    editor.onReturnKey = [this, &editor]
    {
        if (&editor == &gridSearch)
            editor.record ({ "local", "overview", {}, editor.getText(), category });
        else if (isActive())
            editor.record ({ "local", "collection", {}, editor.getText(), collectionId });
    };
    editor.restore = [this, &editor] (const auto& entry)
    {
        if (entry.source == "overview")
        {
            if (entry.filter.startsWith ("folders:"))
            {
                const auto path = entry.filter.substring (8);
                if (! juce::File::isAbsolutePath (path)
                    || ! isManagedMusicFolder (juce::File (path), controller.getMusicDirectories()))
                {
                    if (onStatus) onStatus ("The saved folder is no longer managed.", true);
                    return;
                }
            }
            setCategory (entry.filter);
            gridSearch.setText (entry.query);
            gridSearch.grabKeyboardFocus();
        }
        else
        {
            const auto available = availableCollections (entry.filter);
            if (std::none_of (available.begin(), available.end(), [&] (const auto& item) { return item.id == entry.filter; }))
            {
                if (onStatus) onStatus ("The saved collection is no longer available.", true);
                return;
            }
            selectCollection (entry.filter);
            setQuery (entry.query);
            if (&editor != &gridSearch) editor.setText (entry.query, false);
            if (onChanged) onChanged();
        }
    };
}

void MusicLibraryPanel::setQuery (const juce::String& query)
{
    controller.setLibraryBrowseState (controller.getLibraryCollectionId(), query);
    refreshRows();
}

void MusicLibraryPanel::selectCollection (const juce::String& id)
{
    if (id == "queue") { if (onShowQueue) onShowQueue(); return; }
    rememberNavigation (Page::collection, id);
    if (onPageWillChange) onPageWillChange();
    if (currentPage == Page::collection && table->isVisible())
        scrollByCollection[collectionId] = table->getViewport()->getViewPositionY();
    finishRename (false);
    controller.setLibraryBrowseState (id, id == controller.getLibraryCollectionId()
        ? controller.getLibrarySearchQuery() : juce::String {});
    currentPage = Page::collection;
    refresh();
    if (onPageChanged) onPageChanged();
    table->getViewport()->setViewPosition (0, scrollByCollection[id]);
    if (onChanged) onChanged();
}

void MusicLibraryPanel::updatePlayback()
{
    const auto& history = controller.getLibrary().getPlayHistory();
    const auto newest = history.empty() ? juce::String {} : history.front().id;
    if (newest != latestHistoryId)
    {
        latestHistoryId = newest;
        overviewNeedsRefresh = true;
        if (! refreshing && (collectionId == "history" || (currentPage == Page::overview && category == "playlists")))
            refresh();
    }
    const auto* current = controller.getPlaylist().getSelectedTrack();
    if (controller.isLiveInputSelected()
        || (current != nullptr && current->id != controller.getLoadedTrackId())) current = nullptr;
    const auto id = current != nullptr ? current->id : juce::String{};
    const auto libraryId = current != nullptr ? current->libraryId : juce::String{};
    const auto active = controller.isPlaying();
    if (id != playingQueueId || libraryId != playingLibraryId || active != indicatorPlaybackActive)
    {
        prunePlaybackOrigins();
        playingQueueId = id;
        playingLibraryId = libraryId;
        indicatorPlaybackActive = active;
        table->repaint();
    }
}

void MusicLibraryPanel::repaintPlaybackIndicators()
{
    if (! table->isShowing() || adapter.reduceMotionFor (*table, SkinRenderTarget::table)) return;
    const auto* viewport = table->getViewport();
    const auto first = viewport->getViewPositionY() / table->getRowHeight();
    const auto end = juce::jmin (getNumRows(), first + viewport->getHeight() / table->getRowHeight() + 2);
    for (int row = first; row < end; ++row)
        if (const auto* track = trackAtRow (row); track != nullptr && isCurrentTrack (*track))
            table->repaintRow (row);
}

bool MusicLibraryPanel::canStartPlayback() const
{
    if (const auto* selected = trackAtRow (table->getSelectedRow())) return selected->available;
    for (int row = 0; row < filter.visibleCount(); ++row)
        if (const auto* track = trackAtRow (row); track != nullptr && track->available) return true;
    return false;
}

bool MusicLibraryPanel::startPlayback()
{
    auto row = table->getSelectedRow();
    if (row < 0)
        for (int i = 0; i < filter.visibleCount(); ++i)
            if (const auto* track = trackAtRow (i); track != nullptr && track->available) { row = i; break; }
    if (row < 0) return false;
    playFromRow (row);
    return controller.isPlaying();
}

void MusicLibraryPanel::finishEditing() { finishRename (true); }

int MusicLibraryPanel::getNumRows() { return filter.visibleCount(); }
const TrackItem* MusicLibraryPanel::trackAtRow (int row) const
{
    const auto index = filter.playlistIndexForRow (row);
    return juce::isPositiveAndBelow (index, static_cast<int> (tracks.size())) ? &tracks[static_cast<size_t> (index)] : nullptr;
}

bool MusicLibraryPanel::isCurrentTrack (const TrackItem& track) const
{
    if (collectionId == "queue") return track.id == playingQueueId;
    if (collectionId == "history")
    {
        const auto& history = controller.getLibrary().getPlayHistory();
        return ! history.empty() && history.front().id == track.id && track.libraryId == playingLibraryId;
    }
    if (const auto origin = playbackOrigins.find (playingQueueId);
        origin != playbackOrigins.end() && origin->second.collectionId == collectionId)
        return origin->second.entryId == track.id;
    return ! collectionId.startsWith ("playlist:") && track.libraryId == playingLibraryId;
}

void MusicLibraryPanel::paintRowBackground (juce::Graphics& g, int row, int width, int height, bool selected)
{
    const auto* track = trackAtRow (row);
    if (track == nullptr) return;
    const auto playing = isCurrentTrack (*track);
    const auto seconds = static_cast<int> (std::round (track->durationSeconds));
    const auto duration = seconds > 0 ? juce::String (seconds / 60) + ":" + juce::String (seconds % 60).paddedLeft ('0', 2) : "--";
    const auto dropEdge = row == dropBeforeRow ? -1 : row == getNumRows() - 1 && dropBeforeRow == getNumRows() ? 1 : 0;
    adapter.drawListBoxRow (g, *table, row, width, height, selected,
        track->title, controller.musicSources().locationDescription (*track), duration,
        table->rowGeometry (height), false, false, track->available, track->artist, track->album,
        playing, controller.getLibrary().isFavourite (track->libraryId), dropEdge,
        controller.isPlaying(), controller.getCurrentPositionSeconds());
}

juce::String MusicLibraryPanel::getCellTooltip (int row, int)
{
    if (const auto* track = trackAtRow (row))
    {
        auto text = track->title + "\n" + track->artist + "\n" + controller.musicSources().locationDescription (*track);
        if (! track->available) text += "\nMissing";
        if (controller.musicSources().savedOfflineKey (*track).isNotEmpty()) text += "\nAvailable offline";
        if (collectionId == "history")
            for (const auto& entry : controller.getLibrary().getPlayHistory())
                if (entry.id == track->id) return text + "\nPlayed " + juce::Time (entry.playedAtMs).toString (true, true);
        return text;
    }
    return {};
}

void MusicLibraryPanel::selectedRowsChanged (int)
{
    if (refreshing) return;
    auto& ids = selectionByCollection[collectionId];
    ids.clear();
    for (const auto& entry : selectedEntries()) ids.push_back (entry.entryId);
}

std::vector<MusicLibraryPanel::SelectedEntry> MusicLibraryPanel::selectedEntries() const
{
    std::vector<SelectedEntry> entries;
    const auto selectedRows = table->getSelectedRows();
    for (int i = 0; i < selectedRows.size(); ++i)
        if (const auto* track = trackAtRow (selectedRows[i])) entries.push_back ({ track->id, track->libraryId });
    return entries;
}

void MusicLibraryPanel::playFromRow (int row)
{
    const auto* requested = trackAtRow (row);
    if (requested == nullptr) return;
    if (collectionId == "queue")
    {
        changed (controller.selectTrack (controller.getPlaylist().indexOfId (requested->id)) && controller.setPlaying (true));
        return;
    }
    std::vector<juce::String> ids, origins;
    for (int i = 0; i < getNumRows(); ++i)
        if (const auto* track = trackAtRow (i)) { ids.push_back (track->libraryId); origins.push_back (track->id); }
    const auto started = controller.playLibraryTracks (ids, row);
    if (started) recordPlaybackOrigins (collectionId, origins);
    else prunePlaybackOrigins();
    changed (started);
}

void MusicLibraryPanel::prunePlaybackOrigins()
{
    if (playbackOrigins.empty()) return;
    std::unordered_set<std::string> present;
    for (const auto& track : controller.getPlaylist().getTracks()) present.insert (track.id.toStdString());
    std::erase_if (playbackOrigins, [&] (const auto& entry) { return ! present.contains (entry.first.toStdString()); });
}

void MusicLibraryPanel::recordPlaybackOrigins (
    const juce::String& origin, const std::vector<juce::String>& entries,
    const std::unordered_set<std::string>& previousQueueIds)
{
    prunePlaybackOrigins();
    size_t index = 0;
    for (const auto& track : controller.getPlaylist().getTracks())
        if (! previousQueueIds.contains (track.id.toStdString()) && index < entries.size())
            playbackOrigins[track.id] = { origin, entries[index++] };
}

void MusicLibraryPanel::cellDoubleClicked (int row, int, const juce::MouseEvent& event)
{
    if (! event.mods.isPopupMenu()) playFromRow (row);
}
void MusicLibraryPanel::cellClicked (int row, int, const juce::MouseEvent& event)
{
    if (! event.mods.isPopupMenu()) return;
    if (! table->isRowSelected (row)) table->selectRow (row);
    showSelectedTrackActions (juce::PopupMenu::Options().withTargetComponent (table.get()).withMousePosition());
}

bool MusicLibraryPanel::showSelectedTrackActions (const juce::PopupMenu::Options& options)
{
    std::vector<TrackItem> selected;
    const auto rows = table->getSelectedRows();
    for (int i = 0; i < rows.size(); ++i)
        if (const auto* track = trackAtRow (rows[i])) selected.push_back (*track);
    return showTrackActions (selected, collectionId, options);
}

void MusicLibraryPanel::showQueueActions (juce::Component& anchor)
{
    showCollectionActions ("queue", juce::PopupMenu::Options().withTargetComponent (&anchor));
}

void MusicLibraryPanel::showQueueTrackActions (const TrackItem& track, juce::Component& anchor)
{
    showQueueTrackActions ({ track }, juce::PopupMenu::Options().withTargetComponent (&anchor).withMousePosition());
}

bool MusicLibraryPanel::showQueueTrackActions (const std::vector<TrackItem>& selected, const juce::PopupMenu::Options& options)
{
    return showTrackActions (selected, "queue", options);
}

bool MusicLibraryPanel::isSmartCollection() const
{
    const auto* saved = collectionId.startsWith ("playlist:")
        ? controller.getLibrary().getPlaylist (collectionId.substring (9)) : nullptr;
    return saved != nullptr && saved->smartRules.has_value();
}

bool MusicLibraryPanel::canReorder() const
{
    return filter.query().isEmpty() && ! isSmartCollection()
        && (collectionId == "queue" || collectionId.startsWith ("playlist:"));
}

juce::var MusicLibraryPanel::getDragSourceDescription (const juce::SparseSet<int>&)
{
    if (! canReorder()) return {};
    auto* value = new juce::DynamicObject;
    value->setProperty ("moonwakeTracks", true);
    value->setProperty ("collection", collectionId);
    juce::Array<juce::var> ids;
    for (const auto& entry : selectedEntries()) ids.add (entry.entryId);
    value->setProperty ("entries", ids);
    return juce::var (value);
}

void MusicLibraryPanel::sortOrderChanged (int column, bool ascending)
{
    const auto key = column == 2 ? "artist" : column == 3 ? "duration" : column == 4 ? "album" : "title";
    if (! isSmartCollection() && (collectionId == "queue" || collectionId.startsWith ("playlist:")))
        changed (controller.sortCollectionEntries (collectionId, key, ! ascending));
    else
    {
        viewSorts[collectionId] = { column, ascending };
        refresh();
    }
}

void MusicLibraryPanel::applyViewSort()
{
    const auto sort = viewSorts.find (collectionId);
    if (sort == viewSorts.end()) return;
    const auto [column, ascending] = sort->second;
    std::stable_sort (tracks.begin(), tracks.end(), [column, ascending] (const auto& a, const auto& b)
    {
        const auto result = column == 3 ? (a.durationSeconds < b.durationSeconds ? -1 : a.durationSeconds > b.durationSeconds ? 1 : 0)
            : (column == 2 ? a.artist : column == 4 ? a.album : a.title).compareNatural (column == 2 ? b.artist : column == 4 ? b.album : b.title);
        return ascending ? result < 0 : result > 0;
    });
}

void MusicLibraryPanel::restoreSelection()
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    auto& ids = selectionByCollection[collectionId];
    if (! ids.empty())
    {
        std::unordered_set<std::string> present;
        for (const auto& track : tracks) present.insert (track.id.toStdString());
        std::erase_if (ids, [&present] (const auto& id) { return ! present.contains (id.toStdString()); });
    }
    juce::SparseSet<int> rows;
    std::unordered_set<std::string> selected;
    for (const auto& id : ids) selected.insert (id.toStdString());
    for (int row = 0; row < getNumRows(); ++row)
        if (const auto* track = trackAtRow (row))
            if (selected.contains (track->id.toStdString())) rows.addRange ({ row, row + 1 });
    table->setSelectedRows (rows, juce::dontSendNotification);
}

void MusicLibraryPanel::changed (bool success)
{
    if (onStatus && ! success) onStatus (controller.getLastStatusMessage(), true);
    if (onChanged) onChanged();
    else refresh();
}

void MusicLibraryPanel::newPlaylist()
{
    finishRename (true);
    const auto id = controller.createSavedPlaylist ("New playlist");
    if (id.isEmpty()) { changed (false); return; }
    selectCollection ("playlist:" + id);
    beginRename();
}

void MusicLibraryPanel::beginRename()
{
    if (! collectionId.startsWith ("playlist:")) return;
    if (const auto* playlist = controller.getLibrary().getPlaylist (collectionId.substring (9)))
    {
        renameId = playlist->id;
        const auto generation = ++renameGeneration;
        updateVisibility();
        collections.setEditableText (true);
        for (auto* child : collections.getChildren())
            if (auto* label = dynamic_cast<juce::Label*> (child))
            {
                label->onEditorShow = [this, label]
                {
                    if (auto* editor = label->getCurrentTextEditor()) adapter.configureTextEditor (*editor);
                };
                label->onEditorHide = [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this, generation]
                {
                    juce::MessageManager::callAsync ([safe, this, generation]
                    {
                        if (safe != nullptr && renameGeneration == generation) finishRename (true);
                    });
                };
            }
        collections.showEditor();
    }
}

void MusicLibraryPanel::finishRename (bool commit)
{
    if (renameId.isEmpty()) return;
    ++renameGeneration;
    const auto id = std::exchange (renameId, {});
    auto name = collections.getText().trim();
    for (auto* child : collections.getChildren())
        if (auto* label = dynamic_cast<juce::Label*> (child))
            if (const auto* editor = label->getCurrentTextEditor()) name = editor->getText().trim();
    if (const auto* saved = controller.getLibrary().getPlaylist (id);
        commit && saved != nullptr && saved->name != name)
        if (! controller.renameSavedPlaylist (id, name))
            if (onStatus) onStatus (controller.getLastStatusMessage(), true);
    collections.setEditableText (false);
    collectionItems.clear();
    refresh();
}

void MusicLibraryPanel::removeSelection()
{
    if (isSmartCollection()) return;
    std::vector<juce::String> ids;
    for (const auto& entry : selectedEntries()) ids.push_back (entry.entryId);
    if (! ids.empty()) changed (controller.removeCollectionEntries (collectionId, ids));
}

bool MusicLibraryPanel::handleKey (const juce::KeyPress& key)
{
    if (key == juce::KeyPress (juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier, 0))
        return showSelectedTrackActions (juce::PopupMenu::Options().withTargetComponent (table.get()));
    if (key == juce::KeyPress::returnKey) { playFromRow (table->getLastRowSelected()); return true; }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        if (collectionId == "queue" || collectionId == "favourites" || collectionId.startsWith ("playlist:")) removeSelection();
        return true;
    }
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'z' || key.getKeyCode() == 'Z'))
    {
        changed (controller.undoCollectionEdit (collectionId));
        return true;
    }
    return false;
}

void MusicLibraryPanel::showActions()
{
    const auto options = juce::PopupMenu::Options().withTargetComponent (&actions);
    if (currentPage != Page::overview)
    {
        showCollectionActions (collectionId, options);
        return;
    }

    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    if (! create.isShowing() || ! create.isEnabled() || create.getBounds().isEmpty())
    {
        menu.addItem (20, "New playlist");
        menu.addItem (42, "New smart playlist...");
    }
    menu.addItem (40, juce::String::fromUTF8 ("Import playlist…"));
    menu.showMenuAsync (options,
        [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this] (int result)
        { if (safe != nullptr && result != 0) performAction (result, {}, {}, {}); });
}

bool MusicLibraryPanel::showTrackActions (const std::vector<TrackItem>& selected, const juce::String& origin,
                                         const juce::PopupMenu::Options& options)
{
    if (selected.empty()) return false;

    std::vector<juce::String> libraryIds, entryIds;
    for (const auto& entry : selected)
    {
        libraryIds.push_back (entry.libraryId);
        entryIds.push_back (entry.id);
    }
    const auto queue = origin == "queue";
    const auto* saved = origin.startsWith ("playlist:") ? controller.getLibrary().getPlaylist (origin.substring (9)) : nullptr;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    menu.addItem (1, "Play selected");
    if (! queue)
    {
        menu.addItem (2, "Play next");
        menu.addItem (3, "Add to end of queue");
    }

    menu.addSeparator();
    if (origin == "favourites")
        menu.addItem (6, "Remove from favourites");
    else
    {
        const auto allFavourite = std::all_of (libraryIds.begin(), libraryIds.end(),
            [this] (const auto& id) { return controller.getLibrary().isFavourite (id); });
        menu.addItem (allFavourite ? 5 : 4, allFavourite ? "Remove from favourites" : "Add to favourites");
    }

    juce::PopupMenu playlists;
    std::vector<juce::String> playlistIds;
    for (const auto& playlist : controller.getLibrary().getPlaylists())
    {
        if (playlist.smartRules) continue;
        playlists.addItem (playlistDestinationAction + static_cast<int> (playlistIds.size()), playlist.name);
        playlistIds.push_back (playlist.id);
    }
    if (! playlistIds.empty()) playlists.addSeparator();
    playlists.addItem (9, juce::String::fromUTF8 ("New playlist…"));
    menu.addSubMenu ("Add to playlist", playlists);
    if (saved != nullptr && ! saved->smartRules) menu.addItem (6, "Remove from playlist");

    if (queue)
    {
        const auto removable = std::any_of (entryIds.begin(), entryIds.end(),
            [this] (const auto& id) { return id != controller.getLoadedTrackId(); });
        menu.addSeparator();
        menu.addItem (52, "Move up", entryIds.size() == 1 && controller.canMoveUpcomingQueueEntry (entryIds.front(), -1));
        menu.addItem (53, "Move down", entryIds.size() == 1 && controller.canMoveUpcomingQueueEntry (entryIds.front(), 1));
        menu.addItem (6, "Remove from play queue", removable);
    }

    if (selected.size() == 1 && ! selected.front().source.isRemote())
        if (const auto* track = controller.getLibrary().getTrack (libraryIds.front()); track != nullptr && ! track->available)
            menu.addItem (8, juce::String::fromUTF8 ("Locate missing file…"));

    auto& sources = controller.musicSources();
    const auto canSave = std::any_of (selected.begin(), selected.end(), [&] (const auto& item)
        { return sources.canSaveOffline (item) && sources.savedOfflineKey (item).isEmpty(); });
    const auto singleSaved = selected.size() == 1 ? sources.savedOfflineKey (selected.front()) : juce::String {};
    if (canSave || singleSaved.isNotEmpty())
    {
        menu.addSeparator();
        if (canSave) menu.addItem (saveOfflineAction, selected.size() == 1 ? "Save offline" : "Save selected WebDAV tracks offline",
                                    ! sources.view().offlineBusy);
        if (singleSaved.isNotEmpty())
            menu.addItem (removeOfflineAction, "Remove offline copy", ! sources.view().offlineBusy);
    }
    if (sources.view().offlineProgress >= 0) menu.addItem (cancelOfflineAction, "Cancel offline download");

    menu.showMenuAsync (options,
        [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this, origin, singleSaved,
         ids = std::move (libraryIds), entries = std::move (entryIds), destinations = std::move (playlistIds)] (int result)
        {
            if (safe == nullptr || result == 0) return;
            if (result == saveOfflineAction)
            {
                std::vector<TrackItem> recordings;
                for (const auto& id : ids)
                    if (const auto* track = controller.getLibrary().getTrack (id))
                    {
                        recordings.push_back (*track);
                        recordings.back().libraryId = id;
                    }
                saveOffline (recordings);
                return;
            }
            if (result == removeOfflineAction) { removeOffline (singleSaved); return; }
            if (result == cancelOfflineAction) { controller.musicSources().cancelOffline(); return; }
            if (const auto index = result - playlistDestinationAction;
                juce::isPositiveAndBelow (index, static_cast<int> (destinations.size())))
                changed (controller.addTracksToSavedPlaylist (destinations[static_cast<size_t> (index)], ids));
            else performAction (result, ids, entries, origin);
        });
    return true;
}

void MusicLibraryPanel::saveOffline (const std::vector<TrackItem>& tracksToSave)
{
    auto& sources = controller.musicSources();
    sources.saveOffline (tracksToSave, [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this]
        (const auto& message, bool failed)
        {
            if (safe && onStatus) onStatus (message, failed);
        });
    if (onStatus && sources.view().offlineProgress >= 0)
        onStatus (sources.view().offlineStatus, false);
}

void MusicLibraryPanel::removeOffline (const juce::String& key)
{
    controller.musicSources().removeOffline (key,
        [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this] (const auto& message, bool failed)
        {
            if (safe && onStatus) onStatus (message, failed);
        });
}

void MusicLibraryPanel::performAction (int action, const std::vector<juce::String>& ids,
                                       const std::vector<juce::String>& entries, const juce::String& origin)
{
    if (action == 1)
    {
        if (origin == "queue")
            changed (! entries.empty() && controller.selectTrack (controller.getPlaylist().indexOfId (entries.front()))
                     && controller.setPlaying (true));
        else
        {
            const auto started = controller.playLibraryTracks (ids);
            if (started) recordPlaybackOrigins (origin, entries);
            else prunePlaybackOrigins();
            changed (started);
        }
        return;
    }
    if (action == 2 || action == 3)
    {
        std::unordered_set<std::string> previousQueueIds;
        for (const auto& track : controller.getPlaylist().getTracks()) previousQueueIds.insert (track.id.toStdString());
        const auto queued = controller.enqueueLibraryTracks (ids, action == 2);
        recordPlaybackOrigins (origin, entries, previousQueueIds);
        changed (queued);
        return;
    }
    if (action == 4 || action == 5) { changed (controller.setTrackFavourites (ids, action == 4)); return; }
    if (action == 6 || action == 7)
    {
        const auto edited = action == 6 ? (origin == "queue" ? controller.removeUpcomingQueueEntries (entries)
                                                                          : controller.removeCollectionEntries (origin, entries))
                                        : controller.undoCollectionEdit (origin);
        if (origin == "queue") prunePlaybackOrigins();
        changed (edited);
        return;
    }
    if (action == 45)
    {
        controller.musicSources().refreshPlaylist (origin.substring (9),
            [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this] (const juce::String& message, bool error)
            { if (safe && error && onStatus) onStatus (message, true); });
        return;
    }
    if (action == 8) { if (! ids.empty() && onRelocateTrack) onRelocateTrack (ids.front()); return; }
    if (action == 9)
    {
        const auto id = controller.createSavedPlaylist ("New playlist");
        if (id.isNotEmpty() && controller.addTracksToSavedPlaylist (id, ids))
        {
            selectCollection ("playlist:" + id);
            beginRename();
        }
        else changed (false);
        return;
    }
    if (action == 10)
    {
        std::vector<juce::String> queueIds;
        for (const auto& track : controller.getPlaylist().getTracks()) queueIds.push_back (track.id);
        changed (controller.removeCollectionEntries ("queue", queueIds));
        return;
    }
    if (action == 52 || action == 53)
    {
        if (entries.size() == 1) changed (controller.moveUpcomingQueueEntry (entries.front(), action == 52 ? -1 : 1));
        return;
    }
    if (action == 20) { newPlaylist(); return; }
    if (action == 42 || action == 43)
    {
        if (onEditSmartPlaylist) onEditSmartPlaylist (action == 42 ? juce::String {} : origin.substring (9));
        return;
    }
    if (action == 44)
    {
        const auto id = controller.materializeSmartPlaylist (origin.substring (9));
        if (id.isNotEmpty()) selectCollection ("playlist:" + id); else changed (false);
        return;
    }
    if (action == 27) { if (onChoosePlaylistArtwork) onChoosePlaylistArtwork (origin.substring (9)); return; }
    if (action == 28) { changed (controller.resetPlaylistArtwork (origin.substring (9))); return; }
    if (action == 21) { selectCollection (origin); beginRename(); return; }
    if (action == 22)
    {
        const auto id = controller.duplicateSavedPlaylist (origin.substring (9));
        if (id.isNotEmpty()) selectCollection ("playlist:" + id); else changed (false);
        return;
    }
    if (action == 23) { changed (controller.deleteSavedPlaylist (origin.substring (9))); return; }
    if (action == 24)
    {
        const auto id = controller.saveQueueAsPlaylist ("Saved queue");
        if (id.isNotEmpty()) { selectCollection ("playlist:" + id); beginRename(); } else changed (false);
        return;
    }
    if (action == 25 || action == 26)
    {
        const auto& playlists = controller.getLibrary().getPlaylists();
        for (size_t i = 0; i < playlists.size(); ++i)
            if (playlists[i].id == origin.substring (9))
            {
                changed (controller.moveSavedPlaylist (playlists[i].id, static_cast<int> (i) + (action == 25 ? -1 : 1)));
                return;
            }
    }
    if (action >= 30 && action <= 33)
    {
        changed (controller.sortCollectionEntries (origin, juce::StringArray { "title", "artist", "album", "duration" }[action - 30]));
        return;
    }
    if (action == 40 && onImportPlaylist) onImportPlaylist();
}

void MusicLibraryPanel::showLibrary()
{
    rememberNavigation (Page::overview, {}, category);
    if (onPageWillChange) onPageWillChange();
    if (currentPage == Page::collection) scrollByCollection[collectionId] = table->getViewport()->getViewPositionY();
    finishRename (true);
    currentPage = Page::overview;
    refreshOverview();
    if (onPageChanged) onPageChanged();
}

void MusicLibraryPanel::showOnline()
{
    if (currentPage == Page::online) { if (onPageChanged) onPageChanged(); return; }
    rememberNavigation (Page::online);
    if (onPageWillChange) onPageWillChange();
    if (currentPage == Page::collection) scrollByCollection[collectionId] = table->getViewport()->getViewPositionY();
    finishRename (true);
    currentPage = Page::online;
    if (onPageChanged) onPageChanged();
}
void MusicLibraryPanel::rememberNavigation (Page next, const juce::String& nextCollection, const juce::String& nextCategory)
{
    if (restoringNavigation || (currentPage == next
        && (next != Page::collection || collectionId == nextCollection)
        && (next != Page::overview || category == nextCategory))) return;
    navigationHistory.push_back ({ currentPage, collectionId, category,
        controller.getLibrarySearchQuery(), gridSearch.getText(),
        currentPage == Page::overview ? grid.scrollPosition() : table->getViewport()->getViewPositionY() });
}

void MusicLibraryPanel::goBack()
{
    if (navigationHistory.empty()) return;
    const auto destination = navigationHistory.back();
    navigationHistory.pop_back();
    const juce::ScopedValueSetter<bool> restoring (restoringNavigation, true);
    if (category != destination.category) overviewNeedsRefresh = true;
    category = destination.category;
    gridSearch.setText (destination.overviewQuery, false);
    switch (destination.page)
    {
        case Page::overview:
            showLibrary();
            grid.setScrollPosition (destination.scrollY);
            break;
        case Page::collection:
            controller.setLibraryBrowseState (destination.collection, destination.collectionQuery);
            selectCollection (destination.collection);
            table->getViewport()->setViewPosition (0, destination.scrollY);
            break;
        case Page::online: showOnline(); break;
        case Page::player: showPlayer(); break;
    }
}

void MusicLibraryPanel::showPlayer()
{
    rememberNavigation (Page::player);
    if (onPageWillChange) onPageWillChange();
    if (currentPage == Page::collection) scrollByCollection[collectionId] = table->getViewport()->getViewPositionY();
    finishRename (true);
    currentPage = Page::player;
    if (onPageChanged) onPageChanged();
}

void MusicLibraryPanel::setCategory (juce::String next)
{
    rememberNavigation (Page::overview, {}, next);
    const juce::ScopedValueSetter<bool> navigating (restoringNavigation, true);
    if (onPageWillChange) onPageWillChange();
    if (category != next) overviewNeedsRefresh = true;
    category = std::move (next);
    gridSearch.clear();
    showLibrary();
}

void MusicLibraryPanel::updateNavigation (bool supported, bool showingPage)
{
    onlineOpen.setToggleState (showingPage && currentPage == Page::online, juce::dontSendNotification);
    juce::String destination = "Back";
    if (canGoBack())
    {
        const auto& previous = navigationHistory.back();
        const auto name = previous.page == Page::overview ? juce::String ("Library")
            : previous.page == Page::online ? juce::String ("Online")
            : previous.page == Page::player ? juce::String ("Now Playing")
            : libraryCollectionSummary (controller.getLibrary(), controller.getPlaylist(), previous.collection).name;
        destination = "Back to " + name;
    }
    back.setTitle (destination);
    back.setTooltip (destination);
    back.setButtonText ("Back");
    back.setEnabled (canGoBack());
    breadcrumb.setText (currentPage == Page::collection ? (collectionId == "favourites" ? "" : "Library / ") + title.getText()
        : currentPage == Page::online ? juce::String ("Online") : juce::String ("Library"), juce::dontSendNotification);
    const auto favouritesOpen = supported && currentPage == Page::collection && collectionId == "favourites";
    libraryOpen.setToggleState (supported && showingPage && currentPage != Page::player && currentPage != Page::online && ! favouritesOpen, juce::dontSendNotification);
    browseQueue.setToggleState (false, juce::dontSendNotification);
    browseFavourites.setToggleState (showingPage && favouritesOpen, juce::dontSendNotification);
    playerOpen.setToggleState (showingPage && ((! supported && currentPage != Page::online) || currentPage == Page::player), juce::dontSendNotification);
    browsePlaylists.setToggleState (category == "playlists", juce::dontSendNotification);
    browseAlbums.setToggleState (category == "albums", juce::dontSendNotification);
    browseFolders.setToggleState (category == "folders" || category.startsWith ("folders:"), juce::dontSendNotification);
    browseArtists.setToggleState (category == "artists", juce::dontSendNotification);
    if (supported && currentPage == Page::overview)
    {
        title.setText (category.startsWith ("folders:") ? juce::File (category.substring (8)).getFileName() : juce::String ("Library"), juce::dontSendNotification);
        title.setTooltip ({});
        if (grid.isVisible()) refreshOverview();
    }
    updateVisibility();
    refreshDescription();
}

void MusicLibraryPanel::refreshOverview()
{
    if (overviewNeedsRefresh)
    {
        juce::File parent;
        if (category.startsWith ("folders:"))
        {
            const auto path = category.substring (8);
            if (juce::File::isAbsolutePath (path) && isManagedMusicFolder (juce::File (path), controller.getMusicDirectories()))
                parent = juce::File (path);
            else category = "folders";
        }
        const bool folders = category == "folders" || parent != juce::File();
        grid.setCollections (folders ? libraryFolderSummaries (controller.getLibrary(), controller.getMusicDirectories(), parent)
                                     : libraryCollectionSummaries (controller.getLibrary(), category),
            [this] (const auto& key) { return controller.resolveArtworkFile (key); });
        overviewNeedsRefresh = false;
    }
    gridSearch.setTextToShowWhenEmpty ("Search " + (category.startsWith ("folders:") ? juce::String ("this folder") : category),
        adapter.findColour (juce::TextEditor::textColourId).withAlpha (0.58f));
    grid.setQuery (gridSearch.getText());
    updateVisibility();
}

void MusicLibraryPanel::refreshDescription()
{
    changeArtwork.setEnabled (collectionId.startsWith ("playlist:") && controller.getLibrary().getPlaylist (collectionId.substring (9)) != nullptr);
    if (! detailSummary.has_value())
        detailSummary = libraryCollectionSummary (controller.getLibrary(), controller.getPlaylist(), collectionId);
    const auto& summary = *detailSummary;
    if (currentPage == Page::collection)
    {
        title.setText (summary.name, juce::dontSendNotification);
        title.setTooltip (summary.name);
    }
    const auto minutes = static_cast<int> (summary.durationSeconds / 60.0);
    auto text = juce::String (summary.trackCount) + (summary.trackCount == 1 ? " song" : " songs");
    if (summary.subtitle.isNotEmpty()) text = summary.subtitle + juce::String::fromUTF8 (" · ") + text;
    if (summary.durationSeconds > 0)
        text += juce::String::fromUTF8 (" · ") + (minutes >= 60
            ? juce::String (minutes / 60) + " hr " + juce::String (minutes % 60) + " min"
            : minutes > 0 ? juce::String (minutes) + " min" : "Under a minute");
    if (summary.createdAtMs > 0)
        text += juce::String::fromUTF8 (" · Created ") + juce::Time (summary.createdAtMs).formatted ("%b %d, %Y");
    description.setText (text, juce::dontSendNotification);
    if (! detailCover.isVisible() || detailCover.getBounds().isEmpty()) return;
    const auto key = collectionId + "|" + summary.artworkKeys.joinIntoString ("|");
    if (key == detailArtworkKey && summary.name == detailArtworkName) return;
    detailArtworkKey = key;
    detailArtworkName = summary.name;
    const auto generation = ++artworkGeneration;
    detailCover.setImage (summary.id, summary.name, {});
    std::vector<juce::File> files;
    for (const auto& artworkKey : summary.artworkKeys) files.push_back (controller.resolveArtworkFile (artworkKey));
    if (files.empty()) return;
    artworkJobs.removeAllJobs (true, 0);
    artworkJobs.addJob ([this, safe = juce::Component::SafePointer<juce::ComboBox> (&collections),
                        coverFiles = std::move (files), generation, id = summary.id, name = summary.name]
    {
        std::vector<juce::File> invalid;
        auto image = PlaylistGridComponent::buildCollectionCover (coverFiles, 512, &invalid);
        juce::MessageManager::callAsync ([this, safe, generation, id, name, cover = std::move (image), invalidFiles = std::move (invalid)]
        {
            if (safe == nullptr) return;
            if (onArtworkReadFailure)
                for (const auto& file : invalidFiles) onArtworkReadFailure (file);
            if (artworkGeneration == generation) detailCover.setImage (id, name, cover);
        });
    });
}

void MusicLibraryPanel::playCollection (bool shuffled)
{
    auto row = -1;
    std::vector<int> available;
    for (int i = 0; i < getNumRows(); ++i)
        if (const auto* track = trackAtRow (i); track != nullptr && track->available) available.push_back (i);
    if (! available.empty())
        row = available[shuffled ? static_cast<size_t> (juce::Random::getSystemRandom().nextInt (static_cast<int> (available.size()))) : 0];
    if (row >= 0)
    {
        controller.setShuffleEnabled (shuffled);
        playFromRow (row);
    }
}

bool MusicLibraryPanel::focusOverviewSearch()
{
    if (! gridSearch.isShowing()) return false;
    gridSearch.grabKeyboardFocus();
    gridSearch.selectAll();
    return true;
}

void MusicLibraryPanel::mouseDown (const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu() && currentPage == Page::collection)
        showCollectionActions (collectionId,
            juce::PopupMenu::Options().withTargetComponent (event.eventComponent).withMousePosition());
}

void MusicLibraryPanel::showCollectionActions (const juce::String& id, const juce::PopupMenu::Options& options)
{
    const auto queue = id == "queue";
    auto rows = ! queue && id == collectionId ? tracks
        : libraryTracks (controller.getLibrary(), controller.getPlaylist(), id);
    const auto firstAvailable = std::find_if (rows.begin(), rows.end(), [] (const auto& track) { return track.available; });
    const auto startIndex = firstAvailable == rows.end() ? -1 : static_cast<int> (firstAvailable - rows.begin());
    const auto canExport = ! rows.empty() && std::all_of (rows.begin(), rows.end(),
        [] (const auto& track) { return ! track.source.isRemote() && track.file != juce::File {}; });

    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    if (! queue)
    {
        if (currentPage != Page::collection || collectionId != id) menu.addItem (openCollectionAction, "Open");
        menu.addItem (playCollectionAction, "Play collection", startIndex >= 0);
    }

    const auto& playlists = controller.getLibrary().getPlaylists();
    const auto savedId = id.substring (9);
    const auto saved = id.startsWith ("playlist:")
        ? std::find_if (playlists.begin(), playlists.end(), [&savedId] (const auto& playlist) { return savedId == playlist.id; })
        : playlists.end();
    const auto hasSavedPlaylist = saved != playlists.end();
    if (hasSavedPlaylist || id.startsWith ("album:"))
    {
        auto& sources = controller.musicSources();
        const auto hasUnsaved = [&] (const auto& members)
        {
            return std::any_of (members.begin(), members.end(), [&] (const auto& track)
                { return sources.canSaveOffline (track) && sources.savedOfflineKey (track).isEmpty(); });
        };
        const auto canSave = id == collectionId && ! filter.query().isEmpty()
            ? hasUnsaved (libraryTracks (controller.getLibrary(), controller.getPlaylist(), id))
            : hasUnsaved (rows);
        if (canSave) menu.addItem (saveOfflineAction, "Save WebDAV tracks in collection offline", ! sources.view().offlineBusy);
        if (sources.view().offlineProgress >= 0) menu.addItem (cancelOfflineAction, "Cancel offline download");
    }
    if (hasSavedPlaylist)
    {
        menu.addSeparator();
        menu.addItem (21, "Rename");
        menu.addItem (22, "Duplicate");
        menu.addItem (27, "Change cover...");
        menu.addItem (28, "Use automatic cover", saved->artworkCacheKey.isNotEmpty());
        if (saved->smartRules)
        {
            menu.addItem (43, "Edit rules...");
            menu.addItem (44, "Save as regular playlist");
        }
        if (saved->catalogPlaylistId.isNotEmpty()) menu.addItem (45, "Refresh from catalogue");
        menu.addItem (25, "Move playlist up", saved != playlists.begin());
        menu.addItem (26, "Move playlist down", std::next (saved) != playlists.end());
    }

    menu.addSeparator();
    if (queue || (hasSavedPlaylist && ! saved->smartRules) || id == "favourites")
        menu.addItem (7, "Undo list edit", controller.canUndoCollectionEdit (id));
    if (queue || (hasSavedPlaylist && ! saved->smartRules))
    {
        juce::PopupMenu sorting;
        sorting.addItem (30, "Title");
        sorting.addItem (31, "Artist");
        sorting.addItem (32, "Album");
        sorting.addItem (33, "Duration");
        menu.addSubMenu ("Sort by", sorting, rows.size() > 1);
    }
    if (queue) menu.addItem (24, "Save queue as playlist", ! rows.empty());
    menu.addItem (41, juce::String::fromUTF8 (queue ? "Export queue…" : "Export M3U8…"), canExport);

    if (queue || hasSavedPlaylist) menu.addSeparator();
    if (queue)
    {
        juce::PopupMenu clear;
        clear.addItem (10, "Clear play queue", ! rows.empty());
        menu.addSubMenu ("Clear queue", clear, ! rows.empty());
    }
    else if (hasSavedPlaylist) menu.addItem (23, "Delete playlist");

    menu.showMenuAsync (options,
        [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this, id,
         collectionTracks = std::move (rows), startIndex] (int result)
        {
            if (safe == nullptr || result == 0) return;
            if (result == openCollectionAction) selectCollection (id);
            else if (result == playCollectionAction && startIndex >= 0)
            {
                std::vector<juce::String> ids, entries;
                for (const auto& track : collectionTracks)
                {
                    ids.push_back (track.libraryId);
                    entries.push_back (track.id);
                }
                const auto started = controller.playLibraryTracks (ids, startIndex);
                if (started) recordPlaybackOrigins (id, entries);
                else prunePlaybackOrigins();
                changed (started);
            }
            else if (result == 41)
            {
                if (onExportPlaylist) onExportPlaylist (collectionTracks);
            }
            else if (result == saveOfflineAction)
                saveOffline (libraryTracks (controller.getLibrary(), controller.getPlaylist(), id));
            else if (result == cancelOfflineAction) controller.musicSources().cancelOffline();
            else performAction (result, {}, {}, id);
        });
}
