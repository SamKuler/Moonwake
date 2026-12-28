#include "i18n/NumberFormat.h"
#include "MusicLibraryPanel.h"
#include "i18n/TranslationManager.h"
#include "i18n/LibraryCounts.h"
#include "MusicThumbnail.h"
#include "RecordingVersionDisplay.h"
#include "library/RecordingVersions.h"
#include "ui/SkinMenu.h"
#include "PlaylistUpdateMenu.h"
#include "LibraryMetadataEditor.h"
#include "NativeWindowAppearance.h"
#include "app/PlayerMusicSources.h"
#include "ListeningReportMenu.h"

#include <algorithm>
#include <array>
#include <unordered_set>
#include <utility>

namespace
{
juce::String categoryName (const juce::String& id, bool singular = false)
{
    if (id == "albums") return singular ? I18n::tr ("library.overviewAlbum") : I18n::tr ("library.overviewAlbums");
    if (id == "artists") return singular ? I18n::tr ("library.overviewArtist") : I18n::tr ("library.overviewArtists");
    if (id == "folders") return singular ? I18n::tr ("library.overviewFolder") : I18n::tr ("library.overviewFolders");
    if (id == "playlists") return singular ? I18n::tr ("library.overviewPlaylist") : I18n::tr ("library.overviewPlaylists");
    return singular ? I18n::tr ("library.overviewItem") : I18n::tr ("library.overviewItems");
}

constexpr int openCollectionAction = 50;
constexpr int playCollectionAction = 51;
constexpr int toggleRadioAction = 57;
constexpr int saveOfflineAction = 54;
constexpr int removeOfflineAction = 55;
constexpr int cancelOfflineAction = 56;
constexpr int editSongDetailsAction = 60;
constexpr int showDuplicatesAction = 61;
constexpr int locateSongsAction = 62;
constexpr int cancelLocateAction = 63;
constexpr int playlistDestinationAction = 1000;

std::vector<const TrackItem*> savedVersions (const MusicLibrary& library, const juce::String& id)
{
    auto versions = library.recordingVersions (id);
    std::erase_if (versions, [&] (const auto* item) { return ! item->inLibrary && item->id != id; });
    return versions;
}

juce::String versionCount (size_t count)
{
    return juce::String (static_cast<int> (count)) + I18n::tr ("library.versionsSuffix");
}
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
    table->setModel (this);
    table->accessibleRowName = [this] (int row) -> juce::String
    {
        if (const auto* track = trackAtRow (row))
        {
            juce::StringArray parts { track->title, track->artist };
            if (collectionId == "duplicates") parts.add (controller.musicSources().locationDescription (*track));
            if (const auto versionTotal = savedVersions (controller.getLibrary(), track->libraryId).size(); versionTotal > 1)
            {
                parts.add (controller.musicSources().sourceName (*track));
                parts.add (versionCount (versionTotal));
            }
            if (track->cueRange && controller.isSystemPlaybackEnabled()) parts.add (I18n::tr ("library.needsDecoder"));
            else if (! track->available) parts.add (I18n::tr ("library.missing"));
            parts.removeEmptyStrings();
            return parts.joinIntoString (", ");
        }
        return {};
    };
    table->setOutlineThickness (0);
    table->setMultipleSelectionEnabled (true);
    table->getHeader().addColumn (I18n::tr ("library.track"), 1, 240, 80, -1);
    table->getHeader().addColumn (I18n::tr ("library.artistAlbum"), 2, 320, 100, -1);
    table->getHeader().addColumn (I18n::tr ("library.time"), 3, 80, 40, 120);
    table->getHeader().addColumn (I18n::tr ("library.album"), 4, 240, 80, -1);
    table->getHeader().addColumn ("#", 5, 40, 32, 80, 0);
    rowCovers.onChange = [this] { table->repaint(); };
    adapter.configureListBox (*table);
    collections.onChange = [this]
    {
        if (refreshing || renameId.isNotEmpty() || ! collections.isShowing()) return;
        const auto index = collections.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (index, static_cast<int> (collectionItems.size())))
            selectCollection (collectionItems[static_cast<size_t> (index)].id);
    };
    back.getProperties().set (SkinComponentBindings::iconGlyphProperty, "back");
    forward.getProperties().set (SkinComponentBindings::iconGlyphProperty, "forward");
    WindowDrag::enableFor (breadcrumb);
    actions.onClick = [this] { showActions(); };
    create.onClick = [this]
    {
        finishRename (true);
        juce::PopupMenu menu;
        SkinMenu::add (menu, "playlistAdd", 20, I18n::tr ("library.playlist"));
        SkinMenu::add (menu, "smartPlaylist", 42, I18n::tr ("library.smartPlaylistAction"));
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&create),
            [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this] (int result)
            { if (safe != nullptr && result != 0) performAction (result, {}, {}, collectionId); });
    };
    libraryOpen.onClick = [this] { showLibrary(); };
    back.onClick = [this] { goBack(); };
    forward.onClick = [this] { goForward(); };
    onlineOpen.onClick = [this] { showOnline(); };
    playerOpen.onClick = [this] { showPlayer(); };
    for (auto* button : { &libraryOpen, &playerOpen, &browsePlaylists, &browseAlbums, &browseArtists, &browseFolders })
        button->setToggleable (true);
    browsePlaylists.onClick = [this] { setCategory ("playlists"); };
    browseAlbums.onClick = [this] { setCategory ("albums"); };
    browseFolders.onClick = [this] { setCategory ("folders"); };
    browseArtists.onClick = [this] { setCategory ("artists"); };
    browseSongs.onClick = [this] { selectCollection ("all"); };
    browseFavourites.onClick = [this] { selectCollection ("favourites"); };
    browseQueue.onClick = [this] { if (onShowQueue) onShowQueue(); };
    changeArtwork.onClick = [this]
    { if (onChoosePlaylistArtwork && collectionId.startsWith ("playlist:")) onChoosePlaylistArtwork (collectionId.substring (9)); };
    play.onClick = [this] { playCollection (controller.getPlaylist().isShuffleEnabled()); };
    shufflePlay.onClick = [this] { playCollection (true); };
    configureCollectionHistory (gridSearch);
    gridSearch.onTextChange = [this] { grid.setQuery (gridSearch.getText()); updateVisibility(); };
    overviewHistory.onClick = [this] { gridSearch.showHistory (&overviewHistory); };
    rowCovers.onLocalMiss = grid.onArtworkReadFailure = [this] (const juce::File& file)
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
    I18n::bind (collections, [this]
    {
        for (const auto& [control, caption] : std::initializer_list<std::pair<juce::Button*, juce::String>> {
            { &onlineOpen, I18n::tr ("library.online") },
            { &libraryOpen, I18n::tr ("library.library") },
            { &playerOpen, I18n::tr ("library.nowPlaying") },
            { &back, I18n::tr ("library.back") },
            { &forward, I18n::tr ("library.forward") },
            { &browsePlaylists, I18n::tr ("library.playlists") },
            { &browseAlbums, I18n::tr ("library.albums") },
            { &browseArtists, I18n::tr ("library.artists") },
            { &browseFolders, I18n::tr ("library.folders") },
            { &browseSongs, I18n::tr ("library.songs") },
            { &browseFavourites, I18n::tr ("library.favourites") },
            { &browseQueue, I18n::tr ("library.playQueue") },
            { &changeArtwork, I18n::tr ("library.changeCover") },
            { &play, I18n::tr ("library.play") },
            { &shufflePlay, I18n::tr ("library.shuffle") },
            { &actions, I18n::tr ("library.actions") },
            { &create, I18n::tr ("library.newPlaylist") } })
        {
            control->setName (caption);
            control->setButtonText (caption);
        }
        grid.setTitle (I18n::tr ("library.musicCollections"));
        table->setName (I18n::tr ("library.musicCollectionTracks"));
        table->setDescription (I18n::tr ("library.trackKeyboardHint"));
        collections.setName (I18n::tr ("library.browseLibraryAndPlaylists"));
        collections.setTooltip (I18n::tr ("library.browseOverviewHint"));
        actions.setName (I18n::tr ("library.collectionActions"));
        actions.setTitle (I18n::tr ("library.collectionActions"));
        actions.setTooltip (I18n::tr ("library.collectionActions"));
        create.setTitle (I18n::tr ("library.newPlaylist"));
        create.setTooltip (I18n::tr ("library.createAPlaylistOrSmartPlaylist"));
        playerOpen.setTooltip (I18n::tr ("library.showTheCurrentTrackAndPlaybackWorkspace"));
        browseQueue.setTooltip (I18n::tr ("library.viewReorderAndRemoveTracksInThePlay"));
        browseFavourites.setTooltip (I18n::tr ("library.showYourFavouriteSongs"));
        changeArtwork.setTitle (I18n::tr ("library.changePlaylistCover"));
        changeArtwork.setTooltip (changeArtwork.getTitle());
        play.setTitle (I18n::tr ("library.playThisCollection"));
        shufflePlay.setTitle (I18n::tr ("library.shuffleThisCollection"));
        play.setTooltip (play.getTitle());
        shufflePlay.setTooltip (shufflePlay.getTitle());
        gridSearch.setTitle (I18n::tr ("library.searchPlaylistsAlbumsAndArtists"));
        gridSearch.setTextToShowWhenEmpty (I18n::tr ("library.searchPlaylists"), adapter.findColour (juce::TextEditor::textColourId));
        overviewHistory.setTitle (gridSearch.recentSearchesTitle());
        overviewHistory.setTooltip (gridSearch.recentSearchesTitle());
        table->getHeader().setColumnName (1, I18n::tr ("library.track"));
        table->setMetadataHeading (I18n::tr ("library.artistAlbum"));
        table->getHeader().setColumnName (3, I18n::tr ("library.time"));
        refresh();
    });
}

MusicLibraryPanel::~MusicLibraryPanel()
{
    if (cancelRelocation) cancelRelocation->store (true);
    if (relocationJobs) relocationJobs->removeAllJobs (true, -1);
    detailCover.removeMouseListener (this);
    title.removeMouseListener (this);
    artworkJobs.removeAllJobs (true, -1);
    table->accessibleRowName = {};
    table->setModel (nullptr);
}

void MusicLibraryPanel::addTo (juce::Component& parent)
{
    libraryHost = &parent;
    for (auto* component : std::initializer_list<juce::Component*> {
             table.get(), &collections, &actions, &create, &title, &count, &empty, &emptyAction,
             &grid, &detailCover, &onlineOpen, &libraryOpen, &playerOpen, &back, &forward, &description, &breadcrumb,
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
             { "library.online", &onlineOpen }, { "library.back", &back }, { "library.forward", &forward }, { "library.description", &description }, { "library.breadcrumb", &breadcrumb },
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
             &back, &forward, &browsePlaylists, &browseAlbums, &browseArtists, &browseFolders, &browseSongs,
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
    items.push_back ({ "duplicates", I18n::tr ("library.possibleDuplicates"), I18n::tr ("library.libraryTools") });
    if (candidate.startsWith ("folder:") && juce::File::isAbsolutePath (candidate.substring (7)))
    {
        const juce::File folder (candidate.substring (7));
        if (isManagedMusicFolder (folder, controller.getMusicDirectories()))
            items.push_back ({ candidate, folder.getFileName(), I18n::tr ("library.folders") });
    }
    return items;
}

std::vector<TrackItem> MusicLibraryPanel::collectionTracks (const juce::String& id) const
{
    return libraryTracks (controller.getLibrary(), controller.getPlaylist(), id,
                          juce::Time::currentTimeMillis(), &controller.musicSources().view().configuration,
                          controller.isSystemPlaybackEnabled());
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
    title.setText (currentPage == Page::overview ? I18n::tr ("library.library") : selected->name, juce::dontSendNotification);
    tracks = collectionTracks (collectionId);
    table->getHeader().setColumnName (4, collectionId == "duplicates" ? I18n::tr ("library.location") : I18n::tr ("library.album"));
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
    count.setText (collectionId == "history" ? ListeningReportMenu::playCount (filter.visibleCount())
                   : I18n::libraryTrackCount (filter.visibleCount()),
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
        const auto subject = categoryName (category);
        const auto countKey = category == "albums" ? "library.overviewAlbumCount"
                            : category == "artists" ? "library.overviewArtistCount" : "library.overviewCount";
        count.setText (I18n::format (countKey, {{ "count", juce::String (size) },
                                                { "category", categoryName (category, size == 1) }}), juce::dontSendNotification);
        const auto searching = gridSearch.getText().trim().isNotEmpty();
        empty.setText (! searching ? I18n::format ("library.emptyCategory", {
            { "category", subject }, { "hint", category == "playlists" ? I18n::tr ("library.createOrImportAPlaylist") : I18n::tr ("library.addMusicToBuildYourLibrary") } })
            : I18n::format ("library.noMatchingCategory", {{ "category", subject }}), juce::dontSendNotification);
        showEmpty = size == 0;
        if (searching) actionLabel = I18n::tr ("library.clearSearch");
    }
    else if (showEmpty)
    {
        if (! tracks.empty())
        {
            empty.setText (I18n::tr ("library.noMatchingSongs"), juce::dontSendNotification);
            actionLabel = I18n::tr ("library.clearSearch");
        }
        else if (isSmartCollection())
        {
            empty.setText (I18n::tr ("library.noSongsMatchTheseRules"), juce::dontSendNotification);
            actionLabel = I18n::tr ("library.editRules");
        }
        else if (collectionId == "daily")
            empty.setText (I18n::tr ("library.addPlayableSongsToYourLibraryForA"), juce::dontSendNotification);
        else if (collectionId == "history")
        {
            empty.setText (I18n::tr ("library.playASongToStartYourHistory"), juce::dontSendNotification);
            actionLabel = I18n::tr ("library.browseSongs");
        }
        else
        {
            empty.setText (collectionId == "duplicates" ? I18n::tr ("library.noPossibleDuplicatesFound") : I18n::tr ("library.noSongsInThisCollection"),
                           juce::dontSendNotification);
            if (collectionId.startsWith ("playlist:"))
            {
                actionLabel = I18n::tr ("library.browseSongs");
                actionHint = I18n::tr ("library.chooseAddToPlaylistFromASongSMessage");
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
    I18n::bind (editor, [&editor]
    {
        editor.setTooltip (I18n::tr ("library.returnToSaveDownForHistoryMessage"));
    });
    editor.describe = [this] (const auto& entry)
    {
        if (entry.source == "overview")
        {
            if (entry.filter.startsWith ("folders:") && juce::File::isAbsolutePath (entry.filter.substring (8)))
                return juce::File (entry.filter.substring (8)).getFileName();
            return categoryName (entry.filter);
        }
        if (entry.source != "collection") return juce::String {};
        for (const auto& collection : collectionItems)
            if (collection.id == entry.filter) return collection.name;
        if (entry.filter.startsWith ("folder:") && juce::File::isAbsolutePath (entry.filter.substring (7)))
            return juce::File (entry.filter.substring (7)).getFileName();
        return I18n::tr ("library.unavailableCollection");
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
                    if (onStatus) onStatus (I18n::tr ("library.theSavedFolderIsNoLongerManagedMessage"), true);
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
                if (onStatus) onStatus (I18n::tr ("library.savedCollectionGone"), true);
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
    navigate (Page::collection, id);
}

void MusicLibraryPanel::updatePlayback()
{
    if (! refreshing && (collectionId == "daily" || (currentPage == Page::overview && category == "playlists"))
        && juce::Time::currentTimeMillis() >= nextDailyRefresh)
    {
        const auto now = juce::Time::getCurrentTime();
        const bool rollover = nextDailyRefresh != 0;
        nextDailyRefresh = juce::Time (now.getYear(), now.getMonth(), now.getDayOfMonth() + 1, 0, 0).toMilliseconds();
        if (rollover) refresh();
    }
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

juce::String MusicLibraryPanel::albumOrLocation (const TrackItem& track) const
{
    if (collectionId != "duplicates") return track.album;
    if (track.source.isRemote()) return controller.musicSources().locationDescription (track);
    return track.file.getParentDirectory().getFileName() + " / " + track.file.getFileName();
}

juce::Image MusicLibraryPanel::cachedArtwork (const juce::File& file, const juce::String& fallbackUrl) const
{
    if (file != juce::File())
        if (auto image = rowCovers.cached (file.getFullPathName()); image.isValid()) return image;
    return fallbackUrl.startsWithIgnoreCase ("https://") ? rowCovers.cached (fallbackUrl) : juce::Image {};
}

void MusicLibraryPanel::paintRowBackground (juce::Graphics& g, int row, int width, int height, bool selected)
{
    const auto* track = trackAtRow (row);
    if (track == nullptr) return;
    const auto playing = isCurrentTrack (*track);
    const auto duration = RecordingVersions::duration (track->durationSeconds);
    auto album = albumOrLocation (*track);
    if (collectionId != "duplicates")
    {
        const auto versionTotal = savedVersions (controller.getLibrary(), track->libraryId).size();
        if (versionTotal > 1)
        {
            juce::StringArray details { controller.musicSources().sourceName (*track), versionCount (versionTotal), album };
            details.removeEmptyStrings();
            album = details.joinIntoString (juce::String::fromUTF8 (" · "));
        }
    }
    const auto dropEdge = row == dropBeforeRow ? -1 : row == getNumRows() - 1 && dropBeforeRow == getNumRows() ? 1 : 0;
    auto cells = table->rowGeometry (height);
    juce::Rectangle<float> cover;
    if (! cells.index.isEmpty() && ! collectionId.startsWith ("album:"))
        cover = takeMusicThumbnail (cells.title, adapter, *table, SkinRenderTarget::table);
    adapter.drawListBoxRow (g, *table, row, width, height, selected,
        track->title, controller.musicSources().locationDescription (*track), duration,
        cells, false, false, track->available, track->artist, album,
        playing, controller.getLibrary().isFavourite (track->libraryId), dropEdge,
        controller.isPlaying(), controller.getCurrentPositionSeconds());
    if (! cover.isEmpty())
    {
        const bool online = MusicSourceRuntime::available && track->source.kind == TrackSource::Kind::catalog
            && (track->artworkCacheKey.isEmpty() || track->artworkCacheKey.startsWith ("source-"))
            && OnlineMusicCatalog::selected (controller.musicSources().view().configuration, track->source.provider, false);
        const auto image = rowCovers.getLocal (controller.resolveArtworkFile (track->artworkCacheKey),
                                                online ? track->artworkUrl : juce::String {});
        const auto style = adapter.slotTextStyleFor (*table, SkinRenderTarget::table, "cell.artist", {});
        drawMusicThumbnail (g, adapter, *table, SkinRenderTarget::table, cover, image, "song",
                            style ? style->colour : table->findColour (juce::Label::textColourId));
    }
}

juce::String MusicLibraryPanel::getCellTooltip (int row, int)
{
    if (const auto* track = trackAtRow (row))
    {
        const auto& sources = controller.musicSources();
        auto text = track->title + "\n" + track->artist + "\n" + sources.locationDescription (*track)
            + "\n" + RecordingVersions::description (*track, {}, &sources.view().configuration);
        if (auto options = RecordingVersions::qualityOptions (*track, sources.view().configuration); options.isNotEmpty())
            text += "\n" + options;
        if (collectionId == "duplicates" && track->fileSizeBytes > 0)
            text += juce::String::fromUTF8 (" · ") + I18n::fileSize (track->fileSizeBytes);
        if (const auto versionTotal = savedVersions (controller.getLibrary(), track->libraryId).size(); versionTotal > 1)
            text += "\n" + versionCount (versionTotal) + I18n::tr ("library.inPlayFrom");
        if (track->cueRange && controller.isSystemPlaybackEnabled())
            text += I18n::tr ("library.disableSystemForCue");
        else if (! RecordingVersions::canPlay (*track, &sources.view().configuration, controller.isSystemPlaybackEnabled()))
            text += track->source.isRemote() ? I18n::tr ("library.sourceUnavailableLine") : I18n::tr ("library.nmissing");
        if (sources.savedOfflineKey (*track).isNotEmpty()) text += I18n::tr ("library.navailableOffline");
        if (collectionId == "history")
            for (const auto& entry : controller.getLibrary().getPlayHistory())
                if (entry.id == track->id)
                {
                    const juce::Time played (entry.playedAtMs);
                    const auto language = I18n::currentLanguage();
                    const auto timestamp = language == I18n::Language::english ? played.toString (true, true)
                        : played.formatted (language == I18n::Language::spanish || language == I18n::Language::french
                            ? "%d/%m/%Y %H:%M:%S" : "%Y-%m-%d %H:%M:%S");
                    return text + I18n::tr ("library.nplayedPrefix") + timestamp;
                }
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
    const auto started = controller.playLibraryTracks (ids, row, collectionId);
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
    const std::vector<juce::String>* inserted)
{
    prunePlaybackOrigins();
    const auto& queue = controller.getPlaylist().getTracks();
    const auto matched = std::min (entries.size(), inserted ? inserted->size() : queue.size());
    for (size_t i = 0; i < matched; ++i)
        playbackOrigins[inserted ? (*inserted)[i] : queue[i].id] = { origin, entries[i] };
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
    static constexpr std::array keys { "title", "artist", "duration", "album" };
    if (column < 1 || column > static_cast<int> (keys.size())) return;
    if (! isSmartCollection() && (collectionId == "queue" || collectionId.startsWith ("playlist:")))
        changed (controller.sortCollectionEntries (collectionId, keys[static_cast<size_t> (column - 1)], ! ascending));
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
    std::stable_sort (tracks.begin(), tracks.end(), [this, column, ascending] (const auto& a, const auto& b)
    {
        const auto result = column == 3 ? (a.durationSeconds < b.durationSeconds ? -1 : a.durationSeconds > b.durationSeconds ? 1 : 0)
            : column == 4 ? albumOrLocation (a).compareNatural (albumOrLocation (b))
            : (column == 2 ? a.artist : a.title).compareNatural (column == 2 ? b.artist : b.title);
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
    const auto id = controller.createSavedPlaylist (I18n::tr ("library.newPlaylist"));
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
        initialRenameText = playlist->displayName();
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
    const auto original = std::exchange (initialRenameText, {});
    auto name = collections.getText().trim();
    for (auto* child : collections.getChildren())
        if (auto* label = dynamic_cast<juce::Label*> (child))
            if (const auto* editor = label->getCurrentTextEditor()) name = editor->getText().trim();
    if (const auto* saved = controller.getLibrary().getPlaylist (id);
        commit && saved != nullptr && name != original && saved->displayName() != name)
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

void MusicLibraryPanel::addMaintenanceActions (juce::PopupMenu& menu)
{
    menu.addSeparator();
    SkinMenu::add (menu, "copy", showDuplicatesAction, I18n::tr ("library.reviewPossibleDuplicates"));
    if (cancelRelocation)
        SkinMenu::add (menu, "close", cancelLocateAction, I18n::tr ("library.cancelLocate"), ! cancelRelocation->load());
    else
        SkinMenu::add (menu, "folderSearch", locateSongsAction, I18n::tr ("library.locateMissingSongsInFolderAction"));
}

void MusicLibraryPanel::chooseRelocationFolder()
{
    if (cancelRelocation) return;
    relocationChooser = std::make_unique<juce::FileChooser> (I18n::tr ("library.findMissingSongsInThisFolder"),
        juce::File::getSpecialLocation (juce::File::userMusicDirectory));
    const auto safe = juce::Component::SafePointer<juce::ComboBox> (&collections);
    relocationChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this, safe] (const juce::FileChooser& chooser)
        {
            if (! safe || chooser.getResult() == juce::File()) return;
            if (onStatus) onStatus (I18n::tr ("library.searchingForMissingSongs"), false);
           #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
            if (onRelocationFolder) onRelocationFolder (chooser.getResult());
           #endif
            if (! relocationJobs) relocationJobs = std::make_unique<juce::ThreadPool> (1);
            cancelRelocation = std::make_shared<std::atomic_bool> (false);
            relocationJobs->addJob ([this, safe, cancel = cancelRelocation, folder = chooser.getResult(),
                                     snapshot = controller.getLibrary().getTracks()]
            {
                auto result = findMissingLibraryFiles (snapshot, folder, *cancel, [this, safe, cancel] (size_t done, size_t total)
                {
                    juce::MessageManager::callAsync ([this, safe, cancel, done, total]
                    {
                        if (safe && onStatus && cancelRelocation == cancel && ! cancel->load())
                            onStatus (I18n::tr ("library.verifyingSongsPrefix") + juce::String (done) + " / " + juce::String (total), false);
                    });
                });
                juce::MessageManager::callAsync ([this, safe, cancel, scan = std::move (result)]
                {
                    if (! safe) return;
                    cancelRelocation.reset();
                    if (cancel->load())
                    {
                        if (onStatus) onStatus (I18n::tr ("library.searchCancelledMessage"), false);
                        return;
                    }
                    const auto complete = controller.applyLibraryRelocations (scan);
                    const auto message = controller.getLastStatusMessage();
                    if (! scan.matches.empty()) changed();
                    if (onStatus) onStatus (message, ! complete);
                });
            });
        });
}

void MusicLibraryPanel::editSongDetails (std::vector<juce::String> ids)
{
    if (! libraryHost) return;
    std::sort (ids.begin(), ids.end());
    ids.erase (std::unique (ids.begin(), ids.end()), ids.end());
    if (! metadataEditor) metadataEditor = std::make_unique<LibraryMetadataEditor> (adapter);
    metadataEditor->show (*libraryHost, controller.getLibrary(), ids, [this, ids] (LibraryMetadataEdit changes)
    {
        if (! controller.editLibraryMetadata (ids, std::move (changes)))
            return juce::Result::fail (controller.getLastStatusMessage());
        changed();
        return juce::Result::ok();
    });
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
    if (! create.isShowing() || ! create.isEnabled() || create.getBounds().isEmpty())
    {
        SkinMenu::add (menu, "playlistAdd", 20, I18n::tr ("library.newPlaylist"));
        SkinMenu::add (menu, "smartPlaylist", 42, I18n::tr ("library.newSmartPlaylistAction"));
    }
    SkinMenu::add (menu, "import", 40, I18n::tr ("library.importPlaylistAction"));
    addMaintenanceActions (menu);
    SkinMenu::show (std::move (menu), options,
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
    SkinMenu::add (menu, "play", 1, queue && selected.size() > 1 ? I18n::tr ("library.playFromFirstSelected")
                                                  : I18n::tr ("library.playSelected"));
    if (! queue)
    {
        SkinMenu::add (menu, "playNext", 2, I18n::tr ("library.playNext"));
        SkinMenu::add (menu, "queue", 3, I18n::tr ("library.addToEndOfQueue"));
    }

    menu.addSeparator();
    if (origin == "favourites")
        SkinMenu::add (menu, "unfavourite", 6, I18n::tr ("library.removeFromFavourites"));
    else
    {
        const auto allFavourite = std::all_of (libraryIds.begin(), libraryIds.end(),
            [this] (const auto& id) { return controller.getLibrary().isFavourite (id); });
        SkinMenu::add (menu, allFavourite ? "unfavourite" : "favourite", allFavourite ? 5 : 4, allFavourite ? I18n::tr ("library.removeFromFavourites") : I18n::tr ("library.addToFavourites"));
    }

    juce::PopupMenu playlists;
    std::vector<juce::String> playlistIds;
    for (const auto& playlist : controller.getLibrary().getPlaylists())
    {
        if (playlist.smartRules) continue;
        playlists.addItem (playlistDestinationAction + static_cast<int> (playlistIds.size()), playlist.displayName());
        playlistIds.push_back (playlist.id);
    }
    auto& sources = controller.musicSources();
    std::vector<juce::String> versionIds;
    if (selected.size() == 1)
    {
        const auto versions = savedVersions (controller.getLibrary(), libraryIds.front());
        if (versions.size() > 1)
        {
            juce::PopupMenu choices;
            const auto& config = sources.view().configuration;
            for (const auto* item : versions)
            {
                const auto label = RecordingVersions::description (*item, sources.sourceName (*item), &config);
                const auto playable = RecordingVersions::canPlay (*item, &config, controller.isSystemPlaybackEnabled());
                choices.addItem (playlistDestinationAction + static_cast<int> (playlistIds.size() + versionIds.size()),
                                 label, playable, item->id == libraryIds.front());
                versionIds.push_back (item->id);
            }
            SkinMenu::subMenu (menu, "play", I18n::tr ("library.playFromPrefix") + versionCount (versionIds.size()) + ")", choices);
        }
    }
    if (! playlistIds.empty()) playlists.addSeparator();
    SkinMenu::add (playlists, "playlistAdd", 9, I18n::tr ("library.newPlaylistAction"));
    SkinMenu::subMenu (menu, "playlistAdd", I18n::tr ("library.addToPlaylist"), playlists);
    if (saved != nullptr && ! saved->smartRules) SkinMenu::add (menu, "remove", 6, I18n::tr ("library.removeFromPlaylist"));

    if (queue)
    {
        const auto removable = std::any_of (entryIds.begin(), entryIds.end(),
            [this] (const auto& id) { return id != controller.getLoadedTrackId(); });
        menu.addSeparator();
        SkinMenu::add (menu, "moveUp", 52, I18n::tr ("library.moveUp"), entryIds.size() == 1 && controller.canMoveUpcomingQueueEntry (entryIds.front(), -1));
        SkinMenu::add (menu, "moveDown", 53, I18n::tr ("library.moveDown"), entryIds.size() == 1 && controller.canMoveUpcomingQueueEntry (entryIds.front(), 1));
        SkinMenu::add (menu, "remove", 6, I18n::tr ("library.removeFromPlayQueue"), removable);
    }

    if (std::all_of (selected.begin(), selected.end(), [] (const auto& track) { return track.inLibrary; }))
        SkinMenu::add (menu, "edit", editSongDetailsAction, I18n::tr ("library.editSongDetailsAction"));
    if (selected.size() == 1 && ! selected.front().source.isRemote())
        if (const auto* track = controller.getLibrary().getTrack (libraryIds.front()); track != nullptr && ! track->available)
            SkinMenu::add (menu, "folderSearch", 8, I18n::tr ("library.locateMissingFileAction"));

    const auto canSave = std::any_of (selected.begin(), selected.end(), [&] (const auto& item)
        { return sources.canSaveOffline (item) && sources.savedOfflineKey (item).isEmpty(); });
    const auto singleSaved = selected.size() == 1 ? sources.savedOfflineKey (selected.front()) : juce::String {};
    if (canSave || singleSaved.isNotEmpty())
    {
        menu.addSeparator();
        if (canSave) SkinMenu::add (menu, "import", saveOfflineAction, selected.size() == 1 ? I18n::tr ("library.saveOffline") : I18n::tr ("library.saveSelectedWebDAVTracksOffline"));
        if (singleSaved.isNotEmpty())
            SkinMenu::add (menu, "remove", removeOfflineAction, I18n::tr ("library.removeOfflineCopy"), ! sources.view().offlineBusy);
    }
    if (sources.view().offlineProgress >= 0) SkinMenu::add (menu, "stop", cancelOfflineAction, I18n::tr ("library.cancelOfflineDownload"));

    SkinMenu::show (std::move (menu), options,
        [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this, origin, singleSaved,
         ids = std::move (libraryIds), entries = std::move (entryIds), destinations = std::move (playlistIds),
         versions = std::move (versionIds)] (int result)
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
            else if (const auto version = index - static_cast<int> (destinations.size());
                     juce::isPositiveAndBelow (version, static_cast<int> (versions.size())))
            {
                const auto& id = versions[static_cast<size_t> (version)];
                if (origin == "queue")
                {
                    changed (controller.playQueueVersion (entries.front(), id));
                    return;
                }
                const auto* item = controller.getLibrary().getTrack (id);
                if (item && RecordingVersions::canPlay (*item, &controller.musicSources().view().configuration,
                                                        controller.isSystemPlaybackEnabled()))
                {
                    const auto started = controller.playLibraryTracks ({ id }, 0, origin);
                    if (started) recordPlaybackOrigins (origin, entries);
                    changed (started);
                }
                else if (onStatus) onStatus (I18n::tr ("library.versionGone"), true);
            }
            else performAction (result, ids, entries, origin);
        });
    return true;
}

void MusicLibraryPanel::saveOffline (const std::vector<TrackItem>& tracksToSave)
{
    auto& sources = controller.musicSources();
    const auto notify = [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this]
        (PlayerMusicSources::OfflineMessage message, bool failed)
    {
        if (! safe) return;
        if (onOfflineStatus) onOfflineStatus (std::move (message), failed);
        else if (onStatus) onStatus (message(), failed);
    };
    if (auto progress = sources.saveOffline (tracksToSave, notify))
        notify (std::move (progress), false);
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
    if (action == editSongDetailsAction) { editSongDetails (ids); return; }
    if (action == showDuplicatesAction) { selectCollection ("duplicates"); return; }
    if (action == locateSongsAction) { chooseRelocationFolder(); return; }
    if (action == cancelLocateAction) { if (cancelRelocation) cancelRelocation->store (true); return; }
    if (action == 1)
    {
        if (origin == "queue")
            changed (! entries.empty() && controller.selectTrack (controller.getPlaylist().indexOfId (entries.front()))
                     && controller.setPlaying (true));
        else
        {
            const auto started = controller.playLibraryTracks (ids, 0, origin);
            if (started) recordPlaybackOrigins (origin, entries);
            else prunePlaybackOrigins();
            changed (started);
        }
        return;
    }
    if (action == 2 || action == 3)
    {
        std::vector<juce::String> inserted;
        const auto queued = controller.enqueueLibraryTracks (ids, action == 2, origin, &inserted);
        recordPlaybackOrigins (origin, entries, &inserted);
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
    if (action == 8) { if (! ids.empty() && onRelocateTrack) onRelocateTrack (ids.front()); return; }
    if (action == 9)
    {
        const auto id = controller.createSavedPlaylist (I18n::tr ("library.newPlaylist"));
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
        controller.clearPlaylist();
        prunePlaybackOrigins();
        changed();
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
        const auto id = controller.saveQueueAsPlaylist (I18n::tr ("library.savedQueue"));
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

void MusicLibraryPanel::showLibrary() { navigate (Page::overview, category); }
void MusicLibraryPanel::setCategory (juce::String next) { navigate (Page::overview, std::move (next)); }
void MusicLibraryPanel::showPlayer() { navigate (Page::player); }

void MusicLibraryPanel::showOnline()
{
    if (MusicSourceRuntime::available) navigate (Page::online);
}

MusicLibraryPanel::NavigationLocation MusicLibraryPanel::currentLocation() const
{
    const int scrollY = currentPage == Page::overview ? grid.scrollPosition() : table->getViewport()->getViewPositionY();
    const auto collectionQuery = currentPage == Page::collection && collectionSearch != nullptr && collectionSearch->historyScope == "local"
        ? collectionSearch->getText() : controller.getLibrarySearchQuery();
    return { currentPage, collectionId, category, collectionQuery, gridSearch.getText(), scrollY };
}

void MusicLibraryPanel::navigate (Page next, juce::String item, const NavigationLocation* restore)
{
    const bool samePage = currentPage == next
        && (next != Page::collection || collectionId == item)
        && (next != Page::overview || category == item);
    if (samePage && ! restore)
    {
        // The selected destination can still be behind Settings or Effects.
        if (onPageChanged) onPageChanged();
        return;
    }

    if (! restore)
    {
        navigationHistory.push_back (currentLocation());
        forwardHistory.clear();
        // A new destination replaces the forward path across both levels of navigation.
        if (currentPage == Page::online || next == Page::online)
            controller.musicSources().resetCatalogueHistory (currentPage == Page::online);
    }
    if (! samePage && onPageWillChange) onPageWillChange();
    if (currentPage == Page::collection && table->isVisible())
        scrollByCollection[collectionId] = table->getViewport()->getViewPositionY();
    finishRename (next != Page::collection);

    if (restore)
    {
        if (category != restore->category) overviewNeedsRefresh = true;
        category = restore->category;
        gridSearch.setText (restore->overviewQuery, false);
    }
    else if (next == Page::overview && category != item)
    {
        category = std::move (item);
        overviewNeedsRefresh = true;
        gridSearch.setText ({}, false);
    }
    currentPage = next;
    if (next == Page::overview) refreshOverview();
    if (next == Page::collection)
    {
        const auto currentQuery = collectionSearch != nullptr && collectionSearch->historyScope == "local"
            ? collectionSearch->getText() : controller.getLibrarySearchQuery();
        const auto query = restore ? restore->collectionQuery
            : item == controller.getLibraryCollectionId() ? currentQuery : juce::String {};
        controller.setLibraryBrowseState (item, query);
        if (collectionSearch != nullptr && collectionSearch->historyScope == "local"
            && collectionSearch->getText() != query)
            collectionSearch->setText (query, false);
        refresh();
    }
    if (onPageChanged) onPageChanged();
    if (next == Page::overview && restore) grid.setScrollPosition (restore->scrollY);
    if (next == Page::collection)
    {
        table->getViewport()->setViewPosition (0, restore ? restore->scrollY : scrollByCollection[collectionId]);
        if (onChanged) onChanged();
    }
}

bool MusicLibraryPanel::canGoBack() const
{
    return ! navigationHistory.empty() || (currentPage == Page::online && controller.musicSources().view().canNavigateBack);
}

bool MusicLibraryPanel::canGoForward() const
{
    return ! forwardHistory.empty() || (currentPage == Page::online && controller.musicSources().view().canNavigateForward);
}

void MusicLibraryPanel::moveInHistory (bool forwards)
{
    auto& sources = controller.musicSources();
    if (currentPage == Page::online && (forwards ? sources.view().canNavigateForward : sources.view().canNavigateBack))
    {
        if (forwards) sources.navigateForward();
        else sources.navigateBack();
        if (onOnlineHistoryChanged) onOnlineHistoryChanged();
        return;
    }
    auto& from = forwards ? forwardHistory : navigationHistory;
    auto& to = forwards ? navigationHistory : forwardHistory;
    if (from.empty()) return;
    to.push_back (currentLocation());
    const auto destination = std::move (from.back());
    from.pop_back();
    navigate (destination.page, destination.page == Page::overview ? destination.category : destination.collection, &destination);
}

void MusicLibraryPanel::updateNavigation (bool supported, bool showingPage)
{
    onlineOpen.setToggleState (showingPage && currentPage == Page::online, juce::dontSendNotification);
    const auto& sources = controller.musicSources();
    if (onlineBranch != sources.view().navigationBranch)
    {
        if (currentPage == Page::online) forwardHistory.clear();
        onlineBranch = sources.view().navigationBranch;
    }
    const auto update = [&] (juce::Button& button, bool forwards, const auto& history)
    {
        juce::String destination;
        const bool catalogue = currentPage == Page::online
            && (forwards ? sources.view().canNavigateForward : sources.view().canNavigateBack);
        if (catalogue) destination = sources.navigationTitle (forwards);
        else if (! history.empty())
        {
            const auto& next = history.back();
            destination = next.page == Page::home ? I18n::tr ("player.home")
                : next.page == Page::search ? I18n::tr ("library.search")
                : next.page == Page::overview ? I18n::tr ("library.library")
                : next.page == Page::online ? I18n::tr ("library.online")
                : next.page == Page::player ? I18n::tr ("library.nowPlaying")
                : libraryCollectionSummary (controller.getLibrary(), controller.getPlaylist(), next.collection).name;
        }
        juce::String label = forwards ? I18n::tr ("library.forward") : I18n::tr ("library.back");
        if (destination.isNotEmpty()) label += I18n::tr ("library.directionToDestination") + destination;
        button.setTitle (label);
        button.setTooltip (label);
        button.setEnabled (forwards ? canGoForward() : canGoBack());
    };
    update (back, false, navigationHistory);
    update (forward, true, forwardHistory);
    breadcrumb.setText (currentPage == Page::home ? I18n::tr ("player.home")
        : currentPage == Page::search ? I18n::tr ("library.search")
        : currentPage == Page::collection ? (collectionId == "favourites" ? "" : I18n::tr ("library.library") + " / ") + title.getText()
        : currentPage == Page::online ? I18n::tr ("library.online") : I18n::tr ("library.library"), juce::dontSendNotification);
    const auto favouritesOpen = supported && currentPage == Page::collection && collectionId == "favourites";
    libraryOpen.setToggleState (supported && showingPage && (currentPage == Page::overview || currentPage == Page::collection) && ! favouritesOpen, juce::dontSendNotification);
    browseQueue.setToggleState (false, juce::dontSendNotification);
    browseFavourites.setToggleState (showingPage && favouritesOpen, juce::dontSendNotification);
    playerOpen.setToggleState (showingPage && ((! supported && currentPage != Page::online && currentPage != Page::search) || currentPage == Page::player), juce::dontSendNotification);
    browsePlaylists.setToggleState (category == "playlists", juce::dontSendNotification);
    browseAlbums.setToggleState (category == "albums", juce::dontSendNotification);
    browseFolders.setToggleState (category == "folders" || category.startsWith ("folders:"), juce::dontSendNotification);
    browseArtists.setToggleState (category == "artists", juce::dontSendNotification);
    if (supported && currentPage == Page::overview)
    {
        title.setText (category.startsWith ("folders:") ? juce::File (category.substring (8)).getFileName() : I18n::tr ("library.library"), juce::dontSendNotification);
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
                                     : libraryCollectionSummaries (controller.getLibrary(), category,
                                           juce::Time::currentTimeMillis(), &controller.musicSources().view().configuration,
                                           controller.isSystemPlaybackEnabled()),
            [this] (const auto& key) { return controller.resolveArtworkFile (key); });
        overviewNeedsRefresh = false;
    }
    gridSearch.setTextToShowWhenEmpty (I18n::format ("library.searchCategory", {{ "category", category.startsWith ("folders:") ? I18n::tr ("library.thisFolder") : categoryName (category) }}),
        adapter.findColour (juce::TextEditor::textColourId).withAlpha (0.58f));
    grid.setQuery (gridSearch.getText());
    updateVisibility();
}

void MusicLibraryPanel::refreshDescription()
{
    changeArtwork.setEnabled (collectionId.startsWith ("playlist:") && controller.getLibrary().getPlaylist (collectionId.substring (9)) != nullptr);
    if (! detailSummary.has_value())
        detailSummary = libraryCollectionSummary (controller.getLibrary(), controller.getPlaylist(), collectionId,
                                                  juce::Time::currentTimeMillis(), &controller.musicSources().view().configuration,
                                                  controller.isSystemPlaybackEnabled());
    const auto& summary = *detailSummary;
    if (currentPage == Page::collection)
    {
        title.setText (summary.name, juce::dontSendNotification);
        title.setTooltip (summary.name);
    }
    const auto minutes = static_cast<int> (summary.durationSeconds / 60.0);
    auto text = juce::String (summary.trackCount) + (summary.trackCount == 1 ? I18n::tr ("library.songSuffix") : I18n::tr ("library.songsSuffix"));
    if (summary.subtitle.isNotEmpty()) text = summary.subtitle + juce::String::fromUTF8 (" · ") + text;
    if (summary.id == "history")
        text = ListeningReportMenu::playCount (summary.trackCount) + I18n::tr ("library.listeningReportsInActionsSuffix");
    else if (summary.durationSeconds > 0)
        text += juce::String::fromUTF8 (" · ") + (minutes >= 60
            ? juce::String (minutes / 60) + I18n::tr ("library.hourUnit") + juce::String (minutes % 60) + I18n::tr ("library.minSuffix")
            : minutes > 0 ? juce::String (minutes) + I18n::tr ("library.minSuffix") : I18n::tr ("library.underAMinute"));
    if (summary.createdAtMs > 0)
        text += I18n::tr ("library.createdAfterSeparator") + juce::Time (summary.createdAtMs).formatted (I18n::tr ("library.dateFormat"));
    description.setText (text, juce::dontSendNotification);
    description.setTooltip (text);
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
        : collectionTracks (id);
    const auto firstAvailable = std::find_if (rows.begin(), rows.end(), [] (const auto& track) { return track.available; });
    const auto startIndex = firstAvailable == rows.end() ? -1 : static_cast<int> (firstAvailable - rows.begin());

    juce::PopupMenu menu;
    if (! queue)
    {
        if (currentPage != Page::collection || collectionId != id) SkinMenu::add (menu, "folderOpen", openCollectionAction, I18n::tr ("library.open"));
        SkinMenu::add (menu, "play", playCollectionAction, I18n::tr ("library.playCollection"), startIndex >= 0);
    }
    if (id == "history")
        ListeningReportMenu::append (menu, controller.getLibrary(), juce::Time::getCurrentTime(),
                                     juce::SystemClipboard::copyTextToClipboard);
    if (id == "all" || id == "duplicates") addMaintenanceActions (menu);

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
            ? hasUnsaved (collectionTracks (id))
            : hasUnsaved (rows);
        if (canSave) SkinMenu::add (menu, "import", saveOfflineAction, I18n::tr ("library.saveWebDAVTracksInCollectionOffline"));
        if (sources.view().offlineProgress >= 0) SkinMenu::add (menu, "stop", cancelOfflineAction, I18n::tr ("library.cancelOfflineDownload"));
    }
    if (hasSavedPlaylist)
    {
        menu.addSeparator();
        SkinMenu::add (menu, "edit", 21, I18n::tr ("library.rename"));
        SkinMenu::add (menu, "copy", 22, I18n::tr ("library.duplicate"));
        SkinMenu::add (menu, "image", 27, I18n::tr ("library.changeCoverAction"));
        SkinMenu::add (menu, "reset", 28, I18n::tr ("library.useAutomaticCover"), saved->artworkCacheKey.isNotEmpty());
        if (saved->smartRules)
        {
            SkinMenu::add (menu, "edit", 43, I18n::tr ("library.editRulesAction"));
            SkinMenu::add (menu, "save", 44, I18n::tr ("library.saveAsRegularPlaylist"));
        }
        if (saved->catalogPlaylistId.isNotEmpty()) SkinMenu::add (menu, "reload", 45, I18n::tr ("library.refreshFromCatalogue"));
        SkinMenu::add (menu, "moveUp", 25, I18n::tr ("library.movePlaylistUp"), saved != playlists.begin());
        SkinMenu::add (menu, "moveDown", 26, I18n::tr ("library.movePlaylistDown"), std::next (saved) != playlists.end());
    }

    menu.addSeparator();
    if (queue || (hasSavedPlaylist && ! saved->smartRules) || id == "favourites")
        SkinMenu::add (menu, "undo", 7, I18n::tr ("library.undoListEdit"), controller.canUndoCollectionEdit (id));
    if (queue || (hasSavedPlaylist && ! saved->smartRules))
    {
        juce::PopupMenu sorting;
        sorting.addItem (30, I18n::tr ("library.title"));
        sorting.addItem (31, I18n::tr ("library.artist"));
        sorting.addItem (32, I18n::tr ("library.album"));
        sorting.addItem (33, I18n::tr ("library.duration"));
        SkinMenu::subMenu (menu, "sort", I18n::tr ("library.sortBy"), sorting, rows.size() > 1);
    }
    if (queue)
    {
        auto radioTitle = I18n::tr ("player.playSimilar");
        if (controller.getPlaylist().getRepeatMode() != RepeatMode::off)
            radioTitle += I18n::tr ("library.pausedOnRepeat");
        menu.addItem (toggleRadioAction, radioTitle, true, controller.isRadioEnabled());
        menu.addSeparator();
    }
    if (queue) SkinMenu::add (menu, "save", 24, I18n::tr ("library.saveQueueAsPlaylist"), ! rows.empty());
    SkinMenu::add (menu, "export", 41, (queue ? I18n::tr ("library.exportQueueAction") : I18n::tr ("library.exportPlaylistAction")), ! rows.empty());

    if (queue || hasSavedPlaylist) menu.addSeparator();
    if (queue) SkinMenu::add (menu, "remove", 10, I18n::tr ("library.clearQueue"), ! rows.empty());
    else if (hasSavedPlaylist) SkinMenu::add (menu, "remove", 23, I18n::tr ("library.deletePlaylist"));

    SkinMenu::show (std::move (menu), options,
        [safe = juce::Component::SafePointer<juce::ComboBox> (&collections), this, id,
         anchor = juce::Component::SafePointer<juce::Component> (options.getTargetComponent()),
         capturedRows = std::move (rows), startIndex] (int result)
        {
            if (safe == nullptr || result <= 0) return;
            if (result == openCollectionAction) selectCollection (id);
            else if (result == toggleRadioAction)
            {
                controller.setRadioEnabled (! controller.isRadioEnabled());
                changed();
            }
            else if (result == playCollectionAction && startIndex >= 0)
            {
                std::vector<juce::String> ids, entries;
                for (const auto& track : capturedRows)
                {
                    ids.push_back (track.libraryId);
                    entries.push_back (track.id);
                }
                const auto started = controller.playLibraryTracks (ids, startIndex, id);
                if (started) recordPlaybackOrigins (id, entries);
                else prunePlaybackOrigins();
                changed (started);
            }
            else if (result == 41)
            {
                if (onExportPlaylist) onExportPlaylist (capturedRows);
            }
            else if (result == 45 && anchor)
            {
                const auto targetId = id.substring (9);
                if (const auto* playlist = controller.getLibrary().getPlaylist (targetId))
                    PlaylistUpdateMenu::show (*anchor, playlist->displayName(),
                        [safe, this, targetId, entries = playlist->entries] (bool keepCopy)
                        {
                            if (! safe) return;
                            const auto* target = controller.getLibrary().getPlaylist (targetId);
                            if (! target || target->entries != entries) return;
                            controller.musicSources().refreshPlaylist (targetId,
                                [safe, this] (const juce::String& message, bool error)
                                { if (safe && error && onStatus) onStatus (I18n::mediaError (message), true); }, keepCopy);
                        });
            }
            else if (result == saveOfflineAction)
                saveOffline (collectionTracks (id));
            else if (result == cancelOfflineAction) controller.musicSources().cancelOffline();
            else performAction (result, {}, {}, id);
        });
}
