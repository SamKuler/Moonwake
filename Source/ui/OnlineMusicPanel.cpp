#include "OnlineMusicPanel.h"
#include "SourcePanelActions.h"
#include "app/PlayerController.h"

namespace
{
juce::String collectionCategory (const CatalogCollection& collection)
{
    if (collection.category.isNotEmpty()) return collection.category;
    if (collection.kind == "chart") return "Charts";
    if (collection.kind == "newRelease") return "New releases";
    return "Playlists";
}
}

OnlineMusicPanel::OnlineMusicPanel (PlayerController& owner, JuceSkinAdapter& skin)
    : controller (owner), sources (owner.musicSources()), adapter (skin), results (skin, "Title", "Artist", "Time")
{
    int order = 0;
    for (auto* c : std::initializer_list<juce::Component*> { &query, &search, &history, &reviseSearch, &provider, &searchGroup, &navigateBackButton, &navigateForwardButton,
        &artistSongs, &artistAlbumsTab, &results, &artistAlbumList, &moreArtistAlbums,
        &previous, &next, &play, &enqueue, &addToPlaylist, &link, &save, &update, &more, &import, &manage, &status, &collectionKind, &collectionList,
        &resultsHeading, &collectionStatus, &artistAlbumsStatus, &reloadCollections, &moreCollections, &emptyGuidance, &pagePosition })
    {
        addAndMakeVisible (c);
        if (c != &status && c != &emptyGuidance && c != &collectionStatus && c != &artistAlbumsStatus) c->setExplicitFocusOrder (++order);
    }
    status.setTitle ("Online catalogue status");
    emptyGuidance.setTitle ("Online catalogue guidance");
    provider.setTitle ("Catalogue provider and extension");
    query.setTitle ("Search terms");
    results.setTitle ("Catalogue results");
    results.setMultipleSelectionEnabled (true);
    results.getHeader().addColumn ("Album", 4, 160, 70, -1);
    results.showPageRowNumbers();
    searchGroup.setTitle ("Search result group");
    searchGroup.addItemList ({ "Songs", "Artists", "Albums" }, 1);
    searchGroup.setSelectedId (1, juce::dontSendNotification);
    searchGroup.onChange = [this]
    {
        sources.setSearchGroup (searchGroup.getSelectedId());
        if (displayedPage && displayedPage->action == "search")
            query.record ({ "online", displayedPage->sourceId, displayedPage->provider,
                            displayedPage->input, juce::String (searchGroup.getSelectedId()) });
        updateSearchGroup();
        updateActions();
    };
    resultsHeading.setTitle ("Catalogue page title");
    collectionKind.setTitle ("Collection type");
    collectionKind.addItem ("All collections", 1);
    collectionKind.setSelectedId (1, juce::dontSendNotification);
    collectionKind.onChange = [this]
    {
        contentTransition.replace (collectionList.getBounds(), [this] { updateCollectionRows(); updateActions(); });
    };
    collectionList.setTitle ("Charts and playlists");
    collectionList.setMultipleSelectionEnabled (false);
    collectionList.setRowHeight (52);
    artistAlbumList.setTitle ("Artist albums");
    artistAlbumList.setMultipleSelectionEnabled (false);
    artistAlbumList.setRowHeight (52);
    artistAlbumsStatus.setTitle ("Artist albums status");
    reloadCollections.setTitle ("Refresh collections");
    reloadCollections.setTooltip ("Refresh charts and playlists from this extension");
    moreCollections.setTitle ("Load more collections");
    moreCollections.setTooltip ("Load more charts and playlists");
    moreCollections.onClick = [this] { browseCollections (true); };
    reloadCollections.onClick = [this] { browseCollections(); };
    navigateBackButton.setTitle ("Previous view");
    navigateBackButton.setTooltip ("Return to previous online catalogue view");
    navigateBackButton.onClick = [this] { navigateBack(); };
    navigateForwardButton.setTitle ("Next view");
    navigateForwardButton.setTooltip ("Go forward to the next online view");
    navigateForwardButton.onClick = [this] { navigateForward(); };
    pagePosition.setTitle ("Results page");
    pagePosition.setJustificationType (juce::Justification::centred);
    query.setTextToShowWhenEmpty ("Search songs, artists or albums", adapter.findColour (juce::TextEditor::textColourId));
    artistSongs.setTitle ("Artist songs");
    artistSongs.setTooltip ("Show songs by this artist");
    artistSongs.onClick = [this] { showArtistSection (false); };
    artistAlbumsTab.setTitle ("Artist albums tab");
    artistAlbumsTab.setTooltip ("Show albums by this artist");
    artistAlbumsTab.onClick = [this] { showArtistSection (true); };
    moreArtistAlbums.setTitle ("Load more albums");
    moreArtistAlbums.setTooltip ("Load more albums by this artist");
    moreArtistAlbums.onClick = [this] { loadArtistAlbums (true); };
    provider.onChange = [this] { chooseProvider(); };
    query.history = &sources.searchHistory();
    query.historyScope = "online";
    history.setComponentID ("online.history");
    history.setTitle (query.recentSearchesTitle());
    history.setTooltip (query.recentSearchesTitle());
    history.onClick = [this] { query.showHistory (&history); };
    reviseSearch.setComponentID ("online.changeSearch");
    reviseSearch.setTitle ("Change search");
    reviseSearch.setTooltip ("Edit this search to find different results");
    reviseSearch.onClick = [this]
    {
        query.grabKeyboardFocus();
        query.selectAll();
    };
    query.setTooltip ("Down for history.");
    query.onHistoryEdited = [this] (const juce::Result&)
    {
        actionFeedback.clear();
        triggerAsyncUpdate();
    };
    query.describe = [this] (const auto& entry)
    {
        const auto name = std::find_if (providers.begin(), providers.end(), [&] (const auto& p)
            { return p.sourceId == entry.source && p.provider == entry.provider; });
        return (name != providers.end() ? name->name : entry.provider) + " / " + searchGroup.getItemText (entry.filter.getIntValue() - 1);
    };
    query.restore = [this] (const auto& entry)
    {
        const auto& installed = sources.view().configuration.importedSources;
        const auto source = std::find_if (installed.begin(), installed.end(), [&] (const auto& item) { return item.id == entry.source; });
        if (source == installed.end() || ! OnlineMusicCatalog::supports (*source, entry.provider, "search"))
        {
            actionFeedback = "The saved search source is unavailable.";
            status.setText (actionFeedback, juce::dontSendNotification);
            status.setTooltip (actionFeedback);
            resized();
            return;
        }
        if (sources.selectCatalogue (entry.provider, entry.source).failed()) { refresh(); return; }
        refreshForProvider (entry.provider);
        searchCatalog (entry.query, juce::jlimit (1, 3, entry.filter.getIntValue()));
    };
    query.onTextChange = [this]
    {
        const auto& pending = sources.view().searchingQuery;
        if (pending.isNotEmpty() && pending != query.getText().trim()) sources.cancel();
        updateActions();
    };
    search.onClick = [this] { searchCatalog (query.getText()); };
    query.onReturnKey = [this] { if (search.isEnabled()) search.onClick(); };
    previous.onClick = [this] { changePage (false); };
    next.onClick = [this] { changePage (true); };
    play.onClick = [this] { playSelection (CatalogTrackAction::play); };
    enqueue.onClick = [this] { playSelection (CatalogTrackAction::enqueue); };
    addToPlaylist.onClick = [this] { showAddToPlaylistMenu (addToPlaylist); };
    results.rowCount = [this] { const auto& p = displayedPage; return p ? static_cast<int> (p->items.size()) : 0; };
    results.row = [this] (int index)
    {
        const auto& t = displayedPage->items[static_cast<size_t> (index)].track;
        const int seconds = juce::roundToInt (t.durationSeconds);
        return SourceItemTable::Row { t.title, t.artistNames().joinIntoString (", "), juce::String (seconds / 60)
            + ":" + juce::String (seconds % 60).paddedLeft ('0', 2), t.album, {} };
    };
    results.selectionChanged = [this]
    {
        const auto row = results.getSelectedRow();
        selectedResource = displayedPage && juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))
            ? displayedPage->items[static_cast<size_t> (row)].track.source.identity() : juce::String {};
        actionFeedback.clear();
        updateActions();
    };
    results.activate = [this] (int row) { if (play.isEnabled()) playFromRow (row); };
    results.isLink = [this] (int row, int column)
    {
        if ((column != 2 && column != 4) || ! pageIsCurrent() || ! query.isEnabled()
            || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return false;
        const auto& track = displayedPage->items[static_cast<size_t> (row)].track;
        return column == 2 ? ! track.artists.isEmpty() : track.album.containsNonWhitespaceChars();
    };
    results.followLink = [this] (int row, int column, juce::Point<int> at) { searchTrackCell (row, column, at); };
    results.contextMenu = [this] (int row, juce::Point<int> screenPosition) { showRowContextMenu (row, screenPosition); };
    link.onClick = [this]
    {
        if (const auto* track = selectedTrack(); track && track->externalUrl.isNotEmpty())
            juce::URL (track->externalUrl).launchInDefaultBrowser();
    };
    save.onClick = [this] { if (pageIsCurrent()) sources.importPlaylist(); };
    update.onClick = [this] { updatePlaylist (update); };
    for (const auto& [button, name] : { std::pair { &search, "Search catalogue" }, { &play, "Play selected track" },
         { &addToPlaylist, "Add selected tracks to playlist" },
         { &previous, "Previous results page" }, { &next, "Next results page" }, { &more, "Catalogue actions" } })
    {
        button->setTitle (name);
        button->setTooltip (name);
    }
    more.onClick = [this] { showCompactActions(); };
    for (auto* button : { &import, &manage, &enqueue, &save, &update })
    {
        button->setTitle (button->getButtonText());
        button->setTooltip (button->getButtonText());
    }
    import.onClick = [this] { if (onManageSources) onManageSources (true); };
    manage.onClick = [this] { if (onManageSources) onManageSources (false); };
    refresh();
}

const OnlineMusicPanel::Provider* OnlineMusicPanel::choice() const
{
    const auto index = provider.getSelectedItemIndex();
    return juce::isPositiveAndBelow (index, static_cast<int> (providers.size())) ? &providers[static_cast<size_t> (index)] : nullptr;
}

bool OnlineMusicPanel::pageIsCurrent() const
{
    return displayedPage && ! sources.view().busy && displayedPage == sources.view().page;
}

const CatalogTrack* OnlineMusicPanel::selectedCatalogTrack() const
{
    const auto row = results.getSelectedRow();
    if (results.getNumSelectedRows() != 1 || ! pageIsCurrent()
        || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return nullptr;
    const auto& item = displayedPage->items[static_cast<size_t> (row)];
    return item.track.source.identity() == selectedResource ? &item : nullptr;
}

const TrackItem* OnlineMusicPanel::selectedTrack() const
{
    const auto* item = selectedCatalogTrack();
    return item ? &item->track : nullptr;
}

bool OnlineMusicPanel::showingArtistAlbums() const
{
    return displayedPage && displayedPage == sources.view().page && sources.view().showingArtistAlbums;
}

bool OnlineMusicPanel::showingSearchEntities() const
{
    return displayedPage && displayedPage->action == "search" && searchGroup.getSelectedId() != 1;
}

bool OnlineMusicPanel::supports (const char* action) const
{
    const auto* source = OnlineMusicCatalog::selected (sources.view().configuration, providerId, false);
    return source && source->id == sourceId && OnlineMusicCatalog::supports (*source, providerId, action);
}

void OnlineMusicPanel::updateSearchGroup()
{
    const bool grouped = showingSearchEntities();
    if (grouped)
    {
        const bool artists = searchGroup.getSelectedId() == 2;
        searchEntityModel.rebuild (*displayedPage, artists);
        artistAlbumList.setTitle (artists ? "Search artists" : "Search albums");
        results.deselectAllRows();
    }
    else artistAlbumList.setTitle ("Artist albums");
    artistAlbumList.setModel (grouped ? static_cast<juce::ListBoxModel*> (&searchEntityModel) : &artistAlbumModel);
    artistAlbumList.deselectAllRows();
    artistAlbumList.updateContent();
    artistAlbumList.repaint();
}

void OnlineMusicPanel::rememberPageView()
{
    if (! displayedPage) return;
    pageViews[displayedPage] = { results.getSelectedRows(), artistAlbumList.getSelectedRows(),
        results.getViewport()->getViewPositionY(), artistAlbumList.getViewport()->getViewPositionY() };
}

void OnlineMusicPanel::restorePageView()
{
    std::erase_if (pageViews, [] (const auto& entry) { return entry.first.expired(); });
    const auto found = pageViews.find (PageOwner (displayedPage));
    if (found == pageViews.end()) return;
    results.setSelectedRows (found->second.trackRows);
    artistAlbumList.setSelectedRows (found->second.entityRows);
    results.getViewport()->setViewPosition (0, found->second.trackScroll);
    artistAlbumList.getViewport()->setViewPosition (0, found->second.entityScroll);
}

std::vector<int> OnlineMusicPanel::selectedRows() const
{
    if (! pageIsCurrent()) return {};
    std::vector<int> rows;
    const auto selected = results.getSelectedRows();
    rows.reserve (static_cast<size_t> (selected.size()));
    for (int i = 0; i < selected.size(); ++i)
        if (juce::isPositiveAndBelow (selected[i], static_cast<int> (displayedPage->items.size())))
            rows.push_back (selected[i]);
    return rows;
}

void OnlineMusicPanel::changePage (bool forward)
{
    if (! pageIsCurrent()) return;
    actionFeedback.clear();
    if (forward) sources.nextPage(); else sources.previousPage();
    refresh();
}

void OnlineMusicPanel::refresh()
{
    refreshForProvider (providerId);
}

void OnlineMusicPanel::refreshForProvider (const juce::String& preferredProvider)
{
    const auto& config = sources.view().configuration;
    std::vector<Provider> available;
    for (const auto& source : config.importedSources)
        for (const auto& [id, info] : source.providers)
            if (source.enabled && (info.actions.contains ("search") || info.actions.contains ("collections")))
                available.push_back ({ source.id, id, info.name + " / " + source.name });
    int selectedIndex = -1, first = -1;
    for (size_t i = 0; i < available.size(); ++i)
    {
        const auto& item = available[i];
        const auto* catalog = OnlineMusicCatalog::selected (config, item.provider, false);
        if (catalog && catalog->id == item.sourceId)
        {
            if (first < 0) first = static_cast<int> (i);
            if (item.provider == preferredProvider) selectedIndex = static_cast<int> (i);
        }
    }
    if (selectedIndex < 0) selectedIndex = first;
    const auto nextSource = selectedIndex >= 0 ? available[static_cast<size_t> (selectedIndex)].sourceId : juce::String {};
    const auto nextProvider = selectedIndex >= 0 ? available[static_cast<size_t> (selectedIndex)].provider : juce::String {};
    const bool originChanged = nextSource != sourceId || nextProvider != providerId;
    if (originChanged) sources.retainCatalogueView (nextSource, nextProvider);
    const auto& current = sources.view().page;
    const auto p = current && current->sourceId == nextSource && current->provider == nextProvider ? current : nullptr;
    const auto& listing = sources.view().collections;
    const auto collections = listing && listing->sourceId == nextSource && listing->provider == nextProvider ? listing : nullptr;
    const auto& albumsListing = sources.view().artistAlbums;
    const auto artistAlbums = albumsListing && p && p->action == "artist"
        && albumsListing->sourceId == nextSource && albumsListing->provider == nextProvider
        && albumsListing->artistId == p->entityId ? albumsListing : nullptr;
    const bool emptyChanged = providers.empty() != available.empty();
    const bool pageChanged = originChanged || p != displayedPage || collections != displayedCollections || artistAlbums != displayedArtistAlbums;
    const bool pageReplaced = p != displayedPage;
    const auto updateContent = [&]
    {
        providers = std::move (available);
        provider.clear (juce::dontSendNotification);
        for (size_t i = 0; i < providers.size(); ++i) provider.addItem (providers[i].name, static_cast<int> (i) + 1);
        provider.setSelectedItemIndex (selectedIndex, juce::dontSendNotification);
        if (originChanged)
        {
            selectedCollection.clear();
            actionFeedback.clear();
            requestedCollections.clear();
        }
        sourceId = nextSource;
        providerId = nextProvider;
        provider.setTextWhenNothingSelected ("Choose catalogue");
        provider.setTooltip (provider.getText());
        if (p != displayedPage)
        {
            rememberPageView();
            results.deselectAllRows(); selectedResource.clear(); actionFeedback.clear();
            displayedPage = p;
            if (p && p->action == "search") query.setText (p->input, false);
            searchGroup.setSelectedId (sources.view().searchGroup, juce::dontSendNotification);
            updateSearchGroup();
        }
        if (collections != displayedCollections)
        {
            const auto previousCategory = originChanged ? juce::String {} : collectionKind.getText();
            displayedCollections = collections;
            juce::StringArray categories;
            if (collections)
                for (const auto& item : collections->items) categories.addIfNotAlreadyThere (collectionCategory (item));
            collectionKind.clear (juce::dontSendNotification);
            collectionKind.addItem ("All collections", 1);
            collectionKind.addItemList (categories, 2);
            collectionKind.setSelectedId (juce::jmax (1, 2 + categories.indexOf (previousCategory)), juce::dontSendNotification);
            updateCollectionRows();
        }
        if (artistAlbums != displayedArtistAlbums)
        {
            displayedArtistAlbums = artistAlbums;
            artistAlbumList.updateContent();
            artistAlbumList.deselectAllRows();
            artistAlbumList.repaint();
        }
        const auto collectionId = p && p->action == "playlist" ? p->playlistId : juce::String {};
        if (collectionId != selectedCollection)
        {
            selectedCollection = collectionId;
            updateCollectionRows();
        }
        results.updateContent();
        results.repaint();
        matchingPlaylists.clear();
        if (p && p->action == "playlist")
            for (const auto& saved : controller.getLibrary().getPlaylists())
                if (saved.catalogSourceId == p->sourceId && saved.catalogProvider == p->provider && saved.catalogPlaylistId == p->playlistId)
                    matchingPlaylists.add (saved.id);
        updateActions();
        if (pageReplaced) restorePageView();
    };
    if (emptyChanged || pageChanged)
        contentTransition.replace (emptyChanged ? getLocalBounds() : contentBounds, updateContent);
    else updateContent();
    const auto* catalog = OnlineMusicCatalog::selected (config, providerId, false);
    const auto identity = catalog ? catalog->id + "|" + catalog->digest + "|" + providerId : juce::String {};
    if (isShowing() && catalog && OnlineMusicCatalog::supports (*catalog, providerId, "collections") && requestedCollections != identity
        && ! sources.view().busy)
    {
        requestedCollections = identity;
        if (! displayedCollections) browseCollections();
    }
}
void OnlineMusicPanel::handleAsyncUpdate()
{
    if (isShowing()) refresh();
}

void OnlineMusicPanel::chooseProvider()
{
    if (const auto* target = choice(); target && sources.selectCatalogue (target->provider, target->sourceId).wasOk())
    {
        refreshForProvider (target->provider);
        return;
    }
    refresh();
}
void OnlineMusicPanel::searchCatalog (const juce::String& text, int group)
{
    const auto trimmed = text.trim();
    if (trimmed.isEmpty() || ! supports ("search")) return;
    query.setText (trimmed, false);
    searchGroup.setSelectedId (group, juce::dontSendNotification);
    actionFeedback.clear();
    selectedCollection.clear();
    updateCollectionRows();
    sources.search (sourceId, providerId, trimmed, group);
    refresh();
    query.record ({ "online", sourceId, providerId, trimmed, juce::String (group) });
}
void OnlineMusicPanel::searchTrackCell (int row, int column, juce::Point<int> at)
{
    const auto& track = displayedPage->items[static_cast<size_t> (row)].track;
    if (column == 4) { searchCatalog (track.album); return; }
    const auto artists = track.artistNames();
    if (artists.size() == 1) { searchCatalog (artists[0]); return; }
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    MenuActions items;
    for (const auto& name : artists)
        items.add (menu, name, [name] (auto& panel) { panel.searchCatalog (name); });
    showMenu (menu, juce::PopupMenu::Options().withTargetScreenArea ({ at.x, at.y, 1, 1 }), std::move (items));
}
void OnlineMusicPanel::openArtist (const juce::String& artistId)
{
    if (! choice() || artistId.isEmpty()) return;
    actionFeedback.clear();
    selectedCollection.clear();
    updateCollectionRows();
    sources.artist (sourceId, providerId, artistId);
    refresh();
}
void OnlineMusicPanel::openAlbum (const juce::String& albumId)
{
    if (! choice() || albumId.isEmpty()) return;
    actionFeedback.clear();
    selectedCollection.clear();
    updateCollectionRows();
    sources.album (sourceId, providerId, albumId);
    refresh();
}
void OnlineMusicPanel::showArtistSection (bool albums)
{
    if (! pageIsCurrent() || displayedPage->action != "artist" || showingArtistAlbums() == albums) return;
    actionFeedback.clear();
    contentTransition.replace (contentBounds, [this, albums]
    {
        sources.setShowingArtistAlbums (albums);
        updateActions();
    });
    if (albums && (! displayedArtistAlbums || displayedArtistAlbums->artistId != displayedPage->entityId)
        && ! sources.view().busy)
        loadArtistAlbums (false);
}
void OnlineMusicPanel::loadArtistAlbums (bool loadMore)
{
    if (! choice() || ! displayedPage || displayedPage->action != "artist") return;
    actionFeedback.clear();
    sources.artistAlbums (sourceId, providerId, displayedPage->entityId, loadMore);
    refresh();
}
void OnlineMusicPanel::navigateBack()
{
    if (! sources.view().canNavigateBack) return;
    actionFeedback.clear();
    sources.navigateBack();
    refresh();
}
void OnlineMusicPanel::navigateForward()
{
    if (! sources.view().canNavigateForward) return;
    actionFeedback.clear();
    sources.navigateForward();
    refresh();
}
void OnlineMusicPanel::playSelection (CatalogTrackAction action)
{
    const auto rows = selectedRows();
    if (rows.empty()) return;
    if (action == CatalogTrackAction::play && rows.size() == 1) { playFromRow (rows.front()); return; }
    const auto result = sources.useTracks (rows, action);
    if (result.wasOk())
    {
        const auto count = static_cast<int> (rows.size());
        const auto tracks = juce::String (count) + (count == 1 ? " track" : " tracks");
        if (action == CatalogTrackAction::playNext) actionFeedback = "Queued " + tracks + " to play next";
        else if (action == CatalogTrackAction::library) actionFeedback = "Added " + tracks + " to library";
        else if (action == CatalogTrackAction::favourite) actionFeedback = "Added " + tracks + " to favourites";
        else if (action == CatalogTrackAction::enqueue) actionFeedback = "Added " + tracks + " to queue";
        else actionFeedback.clear();
    }
    else actionFeedback.clear();
    updateActions();
}

void OnlineMusicPanel::playFromRow (int row)
{
    if (! pageIsCurrent() || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return;
    actionFeedback.clear();
    std::vector<int> rows;
    rows.reserve (displayedPage->items.size());
    for (size_t i = 0; i < displayedPage->items.size(); ++i) rows.push_back (static_cast<int> (i));
    sources.useTracks (rows, CatalogTrackAction::play, {}, row);
    updateActions();
}

void OnlineMusicPanel::addSelectionToPlaylist (const juce::String& playlistId)
{
    const auto rows = selectedRows();
    if (rows.empty() || playlistId.isEmpty()) return;
    const auto result = sources.useTracks (rows, CatalogTrackAction::library, playlistId);
    if (result.wasOk())
    {
        const auto* saved = controller.getLibrary().getPlaylist (playlistId);
        const auto count = static_cast<int> (rows.size());
        const auto name = saved ? saved->name : juce::String ("playlist");
        actionFeedback = "Added " + juce::String (count) + (count == 1 ? " track to " : " tracks to ") + name;
    }
    else actionFeedback.clear();
    updateActions();
}

void OnlineMusicPanel::addSelectionToNewPlaylist()
{
    if (selectedRows().empty()) return;
    const auto created = controller.createSavedPlaylist ("New playlist");
    if (created.isEmpty()) return;
    addSelectionToPlaylist (created);
}

void OnlineMusicPanel::MenuActions::add (juce::PopupMenu& menu, juce::String text, Callback invoke,
                                          bool enabled, Scope scope, bool ticked)
{
    actions.push_back ({ scope, std::move (invoke) });
    menu.addItem (static_cast<int> (actions.size()), std::move (text), enabled, ticked);
}

void OnlineMusicPanel::addPlaylistMenuItems (juce::PopupMenu& menu, MenuActions& items) const
{
    for (const auto& saved : controller.getLibrary().getPlaylists())
        if (! saved.smartRules)
            items.add (menu, saved.name, [id = saved.id] (auto& panel) { panel.addSelectionToPlaylist (id); });
    if (menu.getNumItems() > 0) menu.addSeparator();
    items.add (menu, juce::String::fromUTF8 ("New playlist…"), [] (auto& panel) { panel.addSelectionToNewPlaylist(); });
}

void OnlineMusicPanel::addTrackMenuItems (juce::PopupMenu& menu, bool includeDirectButtons, MenuActions& items) const
{
    const auto hasSelection = results.getNumSelectedRows() > 0;
    const auto includePlayback = includeDirectButtons || ! play.isVisible();
    if (includePlayback)
        items.add (menu, play.getTitle(), [] (auto& panel) { if (panel.play.isEnabled()) panel.play.onClick(); }, play.isEnabled());
    items.add (menu, "Play next", [] (auto& panel) { panel.playSelection (CatalogTrackAction::playNext); }, hasSelection);
    if (includePlayback)
        items.add (menu, enqueue.getButtonText(), [] (auto& panel) { if (panel.enqueue.isEnabled()) panel.enqueue.onClick(); }, enqueue.isEnabled());
    menu.addSeparator();
    items.add (menu, "Add to library", [] (auto& panel) { panel.playSelection (CatalogTrackAction::library); }, hasSelection);
    items.add (menu, "Add to favourites", [] (auto& panel) { panel.playSelection (CatalogTrackAction::favourite); }, hasSelection);
    juce::PopupMenu playlists;
    addPlaylistMenuItems (playlists, items);
    menu.addSubMenu ("Add to playlist", playlists, hasSelection);

    const auto& config = sources.view().configuration;
    const auto* cat = OnlineMusicCatalog::selected (config, providerId, false);
    const auto allowed = [&] (const char* action)
    { return cat && cat->id == sourceId && OnlineMusicCatalog::supports (*cat, providerId, action); };
    if (const auto* item = selectedCatalogTrack())
    {
        bool addedBrowseSeparator = false;
        const auto ensureSeparator = [&]
        {
            if (! addedBrowseSeparator) { menu.addSeparator(); addedBrowseSeparator = true; }
        };
        if (allowed ("artist") && ! item->artistRefs.empty())
        {
            ensureSeparator();
            const auto& targets = item->artistRefs;
            if (targets.size() == 1)
                items.add (menu, "View artist: " + targets.front().name,
                    [id = targets.front().id] (auto& panel) { panel.openArtist (id); });
            else
            {
                juce::PopupMenu artists;
                for (const auto& target : targets)
                    items.add (artists, target.name, [id = target.id] (auto& panel) { panel.openArtist (id); });
                menu.addSubMenu ("View artist", artists);
            }
        }
        else if (allowed ("search"))
        {
            const auto names = item->track.artistNames();
            if (! names.isEmpty())
            {
                ensureSeparator();
                if (names.size() == 1)
                    items.add (menu, "Search artist: " + names[0],
                        [name = names[0]] (auto& panel) { panel.searchCatalog (name); });
                else
                {
                    juce::PopupMenu artists;
                    for (const auto& name : names)
                        items.add (artists, name, [name] (auto& panel) { panel.searchCatalog (name); });
                    menu.addSubMenu ("Search artist", artists);
                }
            }
        }
        if (allowed ("album") && item->albumRef.has_value())
        {
            ensureSeparator();
            items.add (menu, "View album: " + item->albumRef->name,
                [id = item->albumRef->id] (auto& panel) { panel.openAlbum (id); });
        }
        else if (allowed ("search") && item->track.album.trim().isNotEmpty())
        {
            ensureSeparator();
            const auto name = item->track.album.trim();
            items.add (menu, "Search album: " + name, [name] (auto& panel) { panel.searchCatalog (name); });
        }
    }

    menu.addSeparator();
    items.add (menu, link.getButtonText(), [] (auto& panel) { if (panel.link.isEnabled()) panel.link.onClick(); }, link.isEnabled());
}

void OnlineMusicPanel::showMenu (juce::PopupMenu& menu, const juce::PopupMenu::Options& options, MenuActions items)
{
    menu.showMenuAsync (options,
        [safe = juce::Component::SafePointer<OnlineMusicPanel> (this), page = displayedPage,
         selection = results.getSelectedRows(), fromCompact = options.getTargetComponent() == &more,
         actions = std::move (items.actions)] (int id)
        {
            if (! safe || ! safe->isShowing() || (fromCompact && ! safe->more.isShowing())
                || id <= 0 || static_cast<size_t> (id) > actions.size()) return;
            const auto& action = actions[static_cast<size_t> (id - 1)];
            if (action.scope != MenuActions::Scope::panel && (! safe->pageIsCurrent() || safe->displayedPage != page)) return;
            if (action.scope == MenuActions::Scope::selection
                && (! safe->results.isShowing() || safe->results.getSelectedRows() != selection)) return;
            action.invoke (*safe);
        });
}

void OnlineMusicPanel::showAddToPlaylistMenu (juce::Button& anchor)
{
    if (! pageIsCurrent() || results.getNumSelectedRows() <= 0) return;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    MenuActions items;
    addPlaylistMenuItems (menu, items);
    showMenu (menu, juce::PopupMenu::Options().withTargetComponent (&anchor), std::move (items));
}

void OnlineMusicPanel::showRowContextMenu (int row, juce::Point<int> screenPosition)
{
    if (! pageIsCurrent() || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    MenuActions items;
    addTrackMenuItems (menu, true, items);
    showMenu (menu, juce::PopupMenu::Options().withTargetScreenArea ({ screenPosition.x, screenPosition.y, 1, 1 }), std::move (items));
}

void OnlineMusicPanel::showCompactActions()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    MenuActions items;
    const auto& config = sources.view().configuration;
    const auto* cat = OnlineMusicCatalog::selected (config, providerId, false);
    const bool supportsArtist = cat && cat->id == sourceId && OnlineMusicCatalog::supports (*cat, providerId, "artist");
    if (pageIsCurrent())
    {
        const auto albumsMode = showingArtistAlbums();
        if (results.isVisible()) addTrackMenuItems (menu, false, items);
        if (displayedPage->action == "artist" && (! artistSongs.isVisible() || ! artistAlbumsTab.isVisible()))
        {
            if (menu.getNumItems() > 0) menu.addSeparator();
            items.add (menu, "Show artist songs", [] (auto& panel) { panel.showArtistSection (false); },
                true, MenuActions::Scope::page, ! albumsMode);
            items.add (menu, "Show artist albums", [] (auto& panel) { panel.showArtistSection (true); },
                true, MenuActions::Scope::page, albumsMode);
        }
        if (displayedPage->action == "album" && supportsArtist && ! displayedPage->artistRefs.empty())
        {
            if (menu.getNumItems() > 0) menu.addSeparator();
            const auto& targets = displayedPage->artistRefs;
            if (targets.size() == 1)
                items.add (menu, "View album artist: " + targets.front().name,
                    [id = targets.front().id] (auto& panel) { panel.openArtist (id); }, true, MenuActions::Scope::page);
            else
            {
                juce::PopupMenu artists;
                for (const auto& target : targets)
                    items.add (artists, target.name, [id = target.id] (auto& panel) { panel.openArtist (id); }, true, MenuActions::Scope::page);
                menu.addSubMenu ("View album artist", artists);
            }
        }
        if (displayedPage->action == "playlist" && (! save.isVisible() || ! update.isVisible()))
        {
            menu.addSeparator();
            if (! save.isVisible())
                items.add (menu, save.getButtonText(), [] (auto& panel) { if (panel.save.isEnabled()) panel.save.onClick(); },
                    save.isEnabled(), MenuActions::Scope::page);
            if (! update.isVisible() && ! matchingPlaylists.isEmpty())
                items.add (menu, update.getButtonText(), [] (auto& panel) { if (panel.update.isEnabled()) panel.updatePlaylist (panel.more); },
                    update.isEnabled(), MenuActions::Scope::page);
        }
        if (menu.getNumItems() > 0) menu.addSeparator();
    }
    if (displayedCollections && displayedCollections->nextCursor.isNotEmpty() && ! moreCollections.isVisible())
        items.add (menu, "Load more collections", [] (auto& panel) { panel.browseCollections (true); },
            ! sources.view().busy, MenuActions::Scope::panel);
    items.add (menu, manage.getButtonText(), [] (auto& panel) { if (panel.onManageSources) panel.onManageSources (false); },
        true, MenuActions::Scope::panel);
    showMenu (menu, juce::PopupMenu::Options().withTargetComponent (&more), std::move (items));
}

void OnlineMusicPanel::updatePlaylist (juce::Button& anchor)
{
    if (! pageIsCurrent()) return;
    if (matchingPlaylists.size() == 1) { sources.importPlaylist (matchingPlaylists[0]); return; }
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    MenuActions items;
    for (const auto& id : matchingPlaylists)
        if (const auto* p = controller.getLibrary().getPlaylist (id))
            items.add (menu, p->name, [id] (auto& panel) { panel.sources.importPlaylist (id); }, true, MenuActions::Scope::page);
    showMenu (menu, juce::PopupMenu::Options().withTargetComponent (&anchor), std::move (items));
}
void OnlineMusicPanel::updateActions()
{
    const auto& v = sources.view();
    const auto* cat = OnlineMusicCatalog::selected (v.configuration, providerId, false);
    const auto* playback = OnlineMusicCatalog::selected (v.configuration, providerId, true);
    const auto usablePlayback = playback && (playback->protocol != MusicSourceProtocol::lxDesktop
        || (cat && OnlineMusicCatalog::supports (*cat, providerId, "details")));
    const auto allowed = [&] (const char* action)
    { return cat && cat->id == sourceId && OnlineMusicCatalog::supports (*cat, providerId, action); };
    const auto populated = ! providers.empty();
    bool enabledPlayback = false;
    catalogueCanBeEnabled = false;
    for (const auto& source : v.configuration.importedSources)
        for (const auto& [id, info] : source.providers)
        {
            enabledPlayback |= source.enabled && info.actions.contains ("resolve");
            catalogueCanBeEnabled |= ! source.enabled && (info.actions.contains ("search") || info.actions.contains ("collections"));
        }
    juce::String emptyHeading, guidance;
    if (catalogueCanBeEnabled)
    {
        emptyHeading = "Enable a catalogue extension";
        guidance = "Open Music sources and enable a catalogue to search or browse online music.";
    }
    else if (enabledPlayback)
    {
        emptyHeading = "Playback sources are enabled";
        guidance = "Add a catalogue extension to search music or browse collections.";
    }
    else
    {
        emptyHeading = v.configuration.importedSources.empty() ? "Add an online catalogue" : "Add a catalogue extension";
        guidance = "Import an extension with search or collections to find music here.";
    }
    emptyGuidance.setText (guidance, juce::dontSendNotification);
    emptyGuidance.setTooltip (guidance);
    emptyGuidance.setVisible (! populated);
    for (auto* c : std::initializer_list<juce::Component*> { &provider, &query, &search, &history, &previous, &next })
        c->setVisible (populated);
    import.setVisible (! populated);
    const auto ready = query.getText().trim().isNotEmpty() && ! v.busy;
    query.setReadOnly (! allowed ("search"));
    search.setEnabled (ready && allowed ("search"));
    const auto& p = displayedPage;
    const auto albumsMode = showingArtistAlbums();
    const bool artistPage = populated && p && p->action == "artist";
    const bool grouped = showingSearchEntities();
    reviseSearch.setVisible (populated && ! v.busy && v.error.isEmpty() && pageIsCurrent()
        && p && p->action == "search" && (grouped ? searchEntityModel.getNumRows() == 0 : p->items.empty()));
    searchGroup.setVisible (p && p->action == "search");
    searchGroup.setEnabled (! v.busy);
    results.setVisible (populated && ! albumsMode && ! grouped);
    artistAlbumList.setVisible (albumsMode || grouped);
    moreArtistAlbums.setVisible (albumsMode && displayedArtistAlbums && displayedArtistAlbums->nextCursor.isNotEmpty());
    moreArtistAlbums.setEnabled (! v.busy);
    navigateBackButton.setVisible (populated);
    navigateForwardButton.setVisible (populated);
    navigateBackButton.setEnabled (v.canNavigateBack);
    navigateForwardButton.setEnabled (v.canNavigateForward);
    navigateBackButton.setTooltip (v.canNavigateBack ? "Back to " + sources.navigationTitle (false) : "No previous online view");
    navigateForwardButton.setTooltip (v.canNavigateForward ? "Forward to " + sources.navigationTitle (true) : "No next online view");
    artistSongs.setToggleState (! albumsMode, juce::dontSendNotification);
    artistAlbumsTab.setToggleState (albumsMode, juce::dontSendNotification);
    artistSongs.setEnabled (! v.busy);
    artistAlbumsTab.setEnabled (! v.busy);
    const auto* selected = results.isVisible() ? selectedTrack() : nullptr;
    const auto hasSelection = results.isVisible() && pageIsCurrent() && results.getNumSelectedRows() > 0;
    play.setEnabled (hasSelection && usablePlayback);
    enqueue.setEnabled (hasSelection);
    addToPlaylist.setEnabled (hasSelection);
    link.setEnabled (selected && selected->externalUrl.isNotEmpty());
    previous.setEnabled (p && ! albumsMode && v.canGoBack && ! v.busy);
    next.setEnabled (p && ! albumsMode && p->nextCursor.isNotEmpty() && ! v.busy);
    manage.setVisible (! populated);
    save.setEnabled (pageIsCurrent() && ! v.busy); update.setEnabled (pageIsCurrent() && ! v.busy);
    const bool browsable = allowed ("collections");
    for (auto* c : std::initializer_list<juce::Component*> { &collectionKind, &collectionList,
        &collectionStatus, &reloadCollections, &moreCollections }) c->setVisible (browsable);
    reloadCollections.setEnabled (! v.busy);
    moreCollections.setVisible (browsable && displayedCollections && displayedCollections->nextCursor.isNotEmpty());
    moreCollections.setEnabled (! v.busy);
    const auto collectionMessage = v.busy ? "" : ! displayedCollections ? "Refresh to load collections."
        : collectionRows.empty() ? "No collections in this category." : "";
    collectionStatus.setText (juce::String::fromUTF8 (collectionMessage), juce::dontSendNotification);
    const auto albumsMessage = ! albumsMode || v.busy ? juce::String {}
        : ! displayedArtistAlbums ? juce::String ("No albums loaded.")
        : displayedArtistAlbums->items.empty() ? juce::String ("No albums available.") : juce::String {};
    artistAlbumsStatus.setText (albumsMessage, juce::dontSendNotification);
    if (v.error.isNotEmpty() || v.busy)
        actionFeedback.clear();
    const auto& historyError = sources.searchHistory().storageError();
    auto message = v.error.isNotEmpty() ? v.error
        : v.busy ? juce::String::fromUTF8 (v.searchingQuery.isNotEmpty() ? "Searching…" : "Loading…")
        : historyError.isNotEmpty() ? historyError : actionFeedback;
    if (message.isEmpty())
    {
        if (! populated) message = emptyHeading;
        else if (! cat) message = "Choose a catalogue provider.";
        else if (albumsMode)
        {
            if (displayedArtistAlbums)
            {
                const auto count = static_cast<int> (displayedArtistAlbums->items.size());
                message = juce::String (count) + (count == 1 ? " album" : " albums")
                    + (displayedArtistAlbums->total ? juce::String::fromUTF8 (" · ") + juce::String (*displayedArtistAlbums->total) + " total" : juce::String {});
            }
        }
        else if (p && p->action == "search" && p->items.empty()) message = juce::String::fromUTF8 ("No results for “") + p->input + juce::String::fromUTF8 ("”.");
        else if (grouped)
        {
            const auto count = searchEntityModel.getNumRows();
            const bool artists = searchGroup.getSelectedId() == 2;
            message = juce::String (count) + (artists ? (count == 1 ? " artist" : " artists")
                                                       : (count == 1 ? " album" : " albums")) + " on this page";
        }
        else if (p)
        {
            juce::StringArray details;
            if (p->action == "album")
            {
                if (! p->artists.isEmpty()) details.add (p->artists.joinIntoString (", "));
                if (p->year > 0) details.add (juce::String (p->year));
            }
            else if (artistPage) details.add ("Artist");
            details.add (juce::String (static_cast<int> (p->items.size()))
                + (p->items.size() == 1 ? " song" : " songs"));
            if (p->total && *p->total != static_cast<int> (p->items.size())) details.add (juce::String (*p->total) + " total");
            message = details.joinIntoString (juce::String::fromUTF8 (" · "));
        }
        else if (browsable) message = "Choose a collection.";
        else message = "Search the catalogue.";
        if (selected && ! usablePlayback)
            message += playback && playback->protocol == MusicSourceProtocol::lxDesktop
                ? juce::String::fromUTF8 (" · LX playback requires a catalogue with details.")
                : juce::String::fromUTF8 (" · Choose a playback source.");
    }
    auto heading = p ? (p->action == "search" ? p->input : p->name) : juce::String ("Browse music");
    if (p && heading.isEmpty()) heading = p->action == "playlist" ? "Playlist" : p->action == "artist" ? "Artist" : "Album";
    resultsHeading.setText (heading, juce::dontSendNotification);
    resultsHeading.setTooltip (resultsHeading.getText());
    resultsHeading.setVisible (populated && resultsHeading.getText().isNotEmpty());
    status.setText (message, juce::dontSendNotification); status.setTooltip (message);
    pagePosition.setText ("Page " + juce::String (v.pageNumber), juce::dontSendNotification);
    resized();
}
void OnlineMusicPanel::browseCollections (bool loadMore)
{
    if (! choice()) return;
    actionFeedback.clear();
    sources.collections (sourceId, providerId, loadMore);
    refresh();
}

int OnlineMusicPanel::ArtistAlbumListModel::getNumRows()
{
    return owner.displayedArtistAlbums ? static_cast<int> (owner.displayedArtistAlbums->items.size()) : 0;
}

void OnlineMusicPanel::ArtistAlbumListModel::paintListBoxItem (int row, juce::Graphics& graphics, int width, int height, bool selected)
{
    if (! owner.displayedArtistAlbums || ! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto& album = owner.displayedArtistAlbums->items[static_cast<size_t> (row)];
    juce::StringArray parts;
    if (album.year > 0) parts.add (juce::String (album.year));
    if (album.trackCount)
        parts.add (juce::String (*album.trackCount) + (*album.trackCount == 1 ? " track" : " tracks"));
    if (! album.artists.isEmpty())
    {
        const auto joined = album.artists.joinIntoString (", ");
        if (joined != owner.displayedArtistAlbums->name) parts.add (joined);
    }
    const auto subtitle = parts.isEmpty() ? juce::String ("Album") : parts.joinIntoString (juce::String::fromUTF8 (" · "));
    const auto title = juce::Rectangle<float> (0, 0, static_cast<float> (width), static_cast<float> (height) * 0.55f);
    const auto detail = juce::Rectangle<float> (0, title.getBottom(), static_cast<float> (width), static_cast<float> (height) - title.getHeight());
    owner.adapter.drawListBoxRow (graphics, owner.artistAlbumList, row, width, height, selected, album.name,
        subtitle, {}, JuceSkinAdapter::ListBoxRowGeometry { title, detail, {} });
}

void OnlineMusicPanel::ArtistAlbumListModel::listBoxItemClicked (int row, const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu()) return;
    returnKeyPressed (row);
}

void OnlineMusicPanel::ArtistAlbumListModel::returnKeyPressed (int row)
{
    if (! owner.pageIsCurrent() || ! owner.showingArtistAlbums() || ! owner.displayedArtistAlbums
        || owner.displayedArtistAlbums != owner.sources.view().artistAlbums || ! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto& album = owner.displayedArtistAlbums->items[static_cast<size_t> (row)];
    const auto* cat = OnlineMusicCatalog::selected (owner.sources.view().configuration, owner.providerId, false);
    if (cat && cat->id == owner.sourceId && OnlineMusicCatalog::supports (*cat, owner.providerId, "album"))
        owner.openAlbum (album.id);
    else if (cat && cat->id == owner.sourceId && OnlineMusicCatalog::supports (*cat, owner.providerId, "search"))
        owner.searchCatalog (album.name);
}

juce::String OnlineMusicPanel::ArtistAlbumListModel::getTooltipForRow (int row)
{
    if (! owner.displayedArtistAlbums || ! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& album = owner.displayedArtistAlbums->items[static_cast<size_t> (row)];
    juce::StringArray lines { album.name };
    juce::StringArray meta;
    if (album.year > 0) meta.add (juce::String (album.year));
    if (album.trackCount)
        meta.add (juce::String (*album.trackCount) + (*album.trackCount == 1 ? " track" : " tracks"));
    if (! meta.isEmpty()) lines.add (meta.joinIntoString (juce::String::fromUTF8 (" · ")));
    if (album.description.isNotEmpty()) lines.add (album.description);
    return lines.joinIntoString ("\n");
}

int OnlineMusicPanel::getNumRows() { return static_cast<int> (collectionRows.size()); }

void OnlineMusicPanel::paintListBoxItem (int row, juce::Graphics& graphics, int width, int height, bool selected)
{
    if (! displayedCollections || ! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto& item = displayedCollections->items[collectionRows[static_cast<size_t> (row)]];
    const auto title = juce::Rectangle<float> (0, 0, static_cast<float> (width), static_cast<float> (height) * 0.55f);
    const auto detail = juce::Rectangle<float> (0, title.getBottom(), static_cast<float> (width), static_cast<float> (height) - title.getHeight());
    adapter.drawListBoxRow (graphics, collectionList, row, width, height, selected, item.name,
        collectionCategory (item), {}, JuceSkinAdapter::ListBoxRowGeometry { title, detail, {} });
}

void OnlineMusicPanel::selectedRowsChanged (int row)
{
    if (updatingCollectionSelection || ! displayedCollections || displayedCollections != sources.view().collections
        || ! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto& item = displayedCollections->items[collectionRows[static_cast<size_t> (row)]];
    actionFeedback.clear();
    selectedCollection = item.id;
    sources.playlist (sourceId, providerId, item.id);
    refresh();
}

juce::String OnlineMusicPanel::getNameForRow (int row)
{
    if (! displayedCollections || ! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& item = displayedCollections->items[collectionRows[static_cast<size_t> (row)]];
    return item.name;
}

void OnlineMusicPanel::SearchEntityListModel::rebuild (const CatalogPage& page, bool artists)
{
    rows.clear();
    using NameKey = std::pair<juce::String, juce::String>;
    std::map<NameKey, juce::String> idsByName;
    std::vector<Row> candidates;
    const auto nameKey = [] (const Row& row) -> NameKey
    {
        return { row.entity.name.trim().toLowerCase(), row.detail.toLowerCase() };
    };
    const auto add = [&] (CatalogEntityRef entity, const juce::String& detail)
    {
        if (entity.name.trim().isEmpty()) return;
        const auto& row = candidates.emplace_back (Row { std::move (entity), detail });
        if (row.entity.id.isNotEmpty())
        {
            auto [match, inserted] = idsByName.try_emplace (nameKey (row), row.entity.id);
            if (! inserted && match->second != row.entity.id) match->second.clear();
        }
    };
    for (const auto& item : page.items)
    {
        const auto names = item.track.artistNames();
        if (! artists)
        {
            add (item.albumRef.value_or (CatalogEntityRef { {}, item.track.album }), names.joinIntoString (", "));
            continue;
        }
        for (const auto& ref : item.artistRefs) add (ref, {});
        for (const auto& name : names)
            if (std::none_of (item.artistRefs.begin(), item.artistRefs.end(),
                              [&] (const auto& ref) { return name.equalsIgnoreCase (ref.name); }))
                add ({ {}, name }, {});
    }
    std::set<juce::String> seenIds;
    std::set<NameKey> seenNames;
    for (auto& row : candidates)
    {
        if (row.entity.id.isEmpty())
        {
            const auto key = nameKey (row);
            if (const auto match = idsByName.find (key); match != idsByName.end()) row.entity.id = match->second;
            if (row.entity.id.isEmpty() && ! seenNames.insert (key).second) continue;
        }
        if (row.entity.id.isNotEmpty() && ! seenIds.insert (row.entity.id).second) continue;
        rows.push_back (std::move (row));
    }
}

juce::String OnlineMusicPanel::SearchEntityListModel::getNameForRow (int row)
{
    if (! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& item = rows[static_cast<size_t> (row)];
    return item.detail.isEmpty() ? item.entity.name : item.entity.name + ", " + item.detail;
}

void OnlineMusicPanel::SearchEntityListModel::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto& item = rows[static_cast<size_t> (row)];
    auto bounds = juce::Rectangle<float> (static_cast<float> (width), static_cast<float> (height));
    const auto detail = item.detail.isEmpty() ? juce::Rectangle<float> {} : bounds.removeFromBottom (bounds.getHeight() * 0.45f);
    owner.adapter.drawListBoxRow (g, owner.artistAlbumList, row, width, height, selected, item.entity.name,
                                  item.detail, {}, JuceSkinAdapter::ListBoxRowGeometry { bounds, detail, {} });
}

void OnlineMusicPanel::SearchEntityListModel::listBoxItemClicked (int row, const juce::MouseEvent& event)
{
    if (! event.mods.isPopupMenu()) returnKeyPressed (row);
}

void OnlineMusicPanel::SearchEntityListModel::returnKeyPressed (int row)
{
    if (! owner.pageIsCurrent() || ! owner.showingSearchEntities() || ! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto entity = rows[static_cast<size_t> (row)].entity;
    const bool artist = owner.searchGroup.getSelectedId() == 2;
    if (entity.id.isNotEmpty() && owner.supports (artist ? "artist" : "album"))
    {
        if (artist) owner.openArtist (entity.id);
        else owner.openAlbum (entity.id);
    }
    else owner.searchCatalog (entity.name);
}

void OnlineMusicPanel::updateCollectionRows()
{
    juce::ScopedValueSetter<bool> guard (updatingCollectionSelection, true);
    collectionRows.clear();
    int selectedRow = -1;
    if (displayedCollections)
        for (size_t i = 0; i < displayedCollections->items.size(); ++i)
        {
            const auto& item = displayedCollections->items[i];
            if (collectionKind.getSelectedId() > 1 && collectionCategory (item) != collectionKind.getText()) continue;
            if (item.id == selectedCollection) selectedRow = static_cast<int> (collectionRows.size());
            collectionRows.push_back (i);
        }
    collectionList.updateContent();
    collectionList.deselectAllRows();
    if (selectedRow >= 0) collectionList.selectRow (selectedRow, true, true);
    collectionList.repaint();
}

void OnlineMusicPanel::focusSearch() { if (query.isShowing()) { query.grabKeyboardFocus(); query.selectAll(); } }
void OnlineMusicPanel::lookAndFeelChanged() { resized(); }
void OnlineMusicPanel::applyStyles()
{
    const auto target = SkinRenderTarget::onlineCatalog;
    const auto icon = [&] (juce::TextButton& button, const char* glyph)
    {
        const auto* role = &button == (catalogueCanBeEnabled ? &manage : &import) ? "action.primary" : "action.secondary";
        adapter.applyActionIcon (button, *this, target, "action.icon", adapter.hasSlotStyle (*this, target, role) ? role : "action", glyph);
    };
    icon (search, "search"); icon (history, "history"); icon (navigateBackButton, "previousPage"); icon (navigateForwardButton, "nextPage"); icon (previous, "previousPage"); icon (next, "nextPage");
    adapter.applySlotStyle (reviseSearch, *this, target, "action.secondary", "action");
    icon (artistSongs, "song"); icon (artistAlbumsTab, "album"); icon (moreArtistAlbums, "loadMore");
    icon (play, "play"); icon (enqueue, "queue"); icon (addToPlaylist, "playlistAdd"); icon (more, "more");
    icon (save, "import"); icon (update, "reload"); icon (reloadCollections, "reload"); icon (moreCollections, "loadMore");
    icon (import, "import"); icon (manage, "settings");
    for (auto* c : getChildren())
    {
        if (c == &contentTransition || dynamic_cast<juce::TextButton*> (c)) continue;
        if (c == &resultsHeading || (c == &status && providers.empty()))
            adapter.applySlotStyle (*c, *this, target, "heading", "status");
        else adapter.applySlotStyle (*c, *this, target, (c == &provider || c == &collectionKind || c == &searchGroup) ? "provider" : c == &query ? "query"
            : (c == &results || c == &collectionList || c == &artistAlbumList) ? "results" : "status");
    }
    adapter.configureTextEditor (query);
    adapter.configureListBox (results);
    adapter.configureListBox (collectionList);
    adapter.configureListBox (artistAlbumList);
    query.setTextToShowWhenEmpty ("Search songs, artists or albums", query.findColour (juce::TextEditor::textColourId));
}
void OnlineMusicPanel::resized()
{
    if (getLocalBounds().isEmpty()) return;
    if (getParentComponent()) applyStyles();
    const auto metrics = adapter.controlStyleFor (*this, SkinRenderTarget::onlineCatalog);
    const int gap = juce::roundToInt (metrics && metrics->itemGap ? *metrics->itemGap : 6);
    const int sectionGap = juce::jmax (16, gap * 3);
    auto area = getLocalBounds().reduced (juce::roundToInt (metrics && metrics->padding ? *metrics->padding : 10));
    const bool populated = ! providers.empty();
    const bool artistPage = displayedPage && displayedPage->action == "artist";
    const bool albumsMode = showingArtistAlbums();
    const bool entities = albumsMode || showingSearchEntities();
    const bool pageable = ! albumsMode && displayedPage
        && (sources.view().canGoBack || displayedPage->nextCursor.isNotEmpty());
    const int tableMinimum = results.getHeaderHeight() + results.getRowHeight()
        + 2 * results.getOutlineThickness() + results.getViewport()->getScrollBarThickness();
    const int minimumExpandedHeight = tableMinimum + 4 * 32 + 22 + sectionGap + 4 * gap;
    const bool compact = area.getHeight() < minimumExpandedHeight;
    collectionList.setRowHeight (compact ? 32 : 52);
    moreCollections.setVisible (! compact && collectionList.isVisible()
        && displayedCollections && displayedCollections->nextCursor.isNotEmpty());
    previous.setVisible (populated && pageable);
    next.setVisible (populated && pageable);
    pagePosition.setVisible (populated && pageable);
    for (auto* control : { &play, &enqueue, &addToPlaylist, &link, &save, &update, &artistSongs, &artistAlbumsTab })
        control->setVisible (false);
    more.setVisible (populated);
    if (! populated)
    {
        status.setVisible (true);
        contentBounds = getLocalBounds();
        status.setBounds (area.removeFromTop (32));
        emptyGuidance.setBounds (area.removeFromTop (48));
        area.removeFromTop (gap);
        auto actions = area.removeFromTop (32);
        if (catalogueCanBeEnabled) placeSourceActions (adapter, actions, gap, { &manage, &import });
        else placeSourceActions (adapter, actions, gap, { &import, &manage });
        manage.setExplicitFocusOrder (catalogueCanBeEnabled ? 1 : 2);
        import.setExplicitFocusOrder (catalogueCanBeEnabled ? 2 : 1);
        return;
    }
    int order = 1;
    auto top = area.removeFromTop (32);
    const int navigationWidth = juce::jmax (sourceActionWidth (adapter, navigateBackButton, 32),
                                           sourceActionWidth (adapter, navigateForwardButton, 32));
    navigateBackButton.setBounds (top.removeFromLeft (navigationWidth));
    top.removeFromLeft (gap);
    navigateForwardButton.setBounds (top.removeFromLeft (navigationWidth));
    top.removeFromLeft (gap);
    navigateBackButton.setExplicitFocusOrder (order++);
    navigateForwardButton.setExplicitFocusOrder (order++);
    const int searchWidth = sourceActionWidth (adapter, search, 32);
    const int historyWidth = sourceActionWidth (adapter, history, 32);
    if (compact && searchGroup.isVisible())
    {
        searchGroup.setBounds (top.removeFromRight (juce::jmin (112, top.getWidth() / 2)));
        top.removeFromRight (gap);
    }
    const bool singleLine = top.getWidth() >= 174 + 180 + searchWidth + historyWidth + 3 * gap;
    provider.setBounds (top.removeFromLeft (singleLine ? juce::jmin (240, top.getWidth() / 3) : top.getWidth()));
    provider.setExplicitFocusOrder (order++);
    if (compact && searchGroup.isVisible()) searchGroup.setExplicitFocusOrder (order++);
    if (singleLine) top.removeFromLeft (gap);
    else { area.removeFromTop (gap); top = area.removeFromTop (32); }
    placeSourceActions (adapter, top, gap, { &history, &search }, true);
    top.removeFromRight (gap);
    query.setBounds (top);
    query.setExplicitFocusOrder (order++);
    history.setExplicitFocusOrder (order++);
    search.setExplicitFocusOrder (order++);
    const int resultGap = compact ? juce::jlimit (0, gap, area.getHeight() - 32 - tableMinimum) : gap;
    const int compactSectionGap = juce::jlimit (0, gap, area.getHeight() - 32 - resultGap - tableMinimum);
    area.removeFromTop (compact ? compactSectionGap : sectionGap);
    contentBounds = getLocalBounds().withTrimmedTop (area.getY());
    const auto compactHeading = compact ? area.removeFromTop (32) : juce::Rectangle<int> {};
    if (compact) area.removeFromTop (resultGap);
    if (collectionList.isVisible())
    {
        auto sidebar = area.removeFromLeft (juce::jlimit (140, 220, area.getWidth() / 4));
        area.removeFromLeft (sectionGap);
        auto header = sidebar.removeFromTop (32);
        placeSourceActions (adapter, header, gap, { &reloadCollections }, true);
        header.removeFromRight (gap);
        collectionKind.setBounds (header);
        sidebar.removeFromTop (gap);
        if (moreCollections.isVisible())
        {
            auto paging = sidebar.removeFromBottom (32);
            placeSourceActions (adapter, paging, gap, { &moreCollections }, true);
            sidebar.removeFromBottom (gap);
        }
        collectionStatus.setBounds (sidebar.withHeight (juce::jmin (64, sidebar.getHeight())));
        collectionStatus.setVisible (collectionStatus.getText().isNotEmpty());
        collectionList.setBounds (sidebar);
        collectionKind.setExplicitFocusOrder (order++);
        reloadCollections.setExplicitFocusOrder (order++);
        collectionList.setExplicitFocusOrder (order++);
        if (moreCollections.isVisible()) moreCollections.setExplicitFocusOrder (order++);
    }
    auto heading = compact ? compactHeading : area.removeFromTop (32);
    placeSourceActions (adapter, heading, gap, { &more }, true);
    heading.removeFromRight (gap);
    if (compact && moreArtistAlbums.isVisible())
    {
        placeSourceActions (adapter, heading, gap, { &moreArtistAlbums }, true);
        heading.removeFromRight (gap);
        moreArtistAlbums.setExplicitFocusOrder (order++);
    }
    const auto placePaging = [&] (juce::Rectangle<int> bounds)
    {
        placeSourceActions (adapter, bounds, gap, { &previous });
        bounds.removeFromLeft (gap);
        placeSourceActions (adapter, bounds, gap, { &next }, true);
        bounds.removeFromRight (gap);
        pagePosition.setBounds (bounds);
        previous.setExplicitFocusOrder (order++); next.setExplicitFocusOrder (order++);
    };
    const int pageNavWidth = sourceActionWidth (adapter, previous, 32) + sourceActionWidth (adapter, next, 32) + 52 + 2 * gap;
    if (compact && pageable)
    {
        placePaging (heading.removeFromLeft (pageNavWidth));
        heading.removeFromLeft (gap);
    }
    if (displayedPage && displayedPage->action == "playlist"
        && ! compact && heading.getWidth() >= sourceActionWidth (adapter, save, 32) + gap + 260)
    {
        save.setVisible (true);
        const bool canShowUpdate = ! matchingPlaylists.isEmpty()
            && heading.getWidth() >= sourceActionWidth (adapter, save, 32) + sourceActionWidth (adapter, update, 32) + 2 * gap + 260;
        update.setVisible (canShowUpdate);
        if (canShowUpdate) placeSourceActions (adapter, heading, gap, { &save, &update }, true);
        else placeSourceActions (adapter, heading, gap, { &save }, true);
        heading.removeFromRight (gap);
    }
    const int actionWidth = sourceActionWidth (adapter, play, 32) + sourceActionWidth (adapter, enqueue, 32)
        + sourceActionWidth (adapter, addToPlaylist, 32) + 3 * gap;
    if (! compact && ! entities && heading.getWidth() >= actionWidth + 140)
    {
        play.setVisible (true); enqueue.setVisible (true); addToPlaylist.setVisible (true);
        placeSourceActions (adapter, heading, gap, { &play, &enqueue, &addToPlaylist }, true);
        heading.removeFromRight (gap);
    }
    for (auto* button : { &play, &enqueue, &addToPlaylist, &save, &update, &more })
        if (button->isVisible()) button->setExplicitFocusOrder (order++);
    resultsHeading.setBounds (heading);
    const bool urgentStatus = sources.view().busy || sources.view().error.isNotEmpty() || actionFeedback.isNotEmpty()
                           || sources.searchHistory().storageError().isNotEmpty();
    status.setVisible (! compact || urgentStatus);
    resultsHeading.setVisible (! compact || ! urgentStatus);
    status.setBounds (compact ? heading : area.removeFromTop (22));
    if (! compact) area.removeFromTop (resultGap);
    if (! compact && (searchGroup.isVisible() || artistPage))
    {
        auto tabs = area.removeFromTop (32);
        if (searchGroup.isVisible())
        {
            searchGroup.setBounds (tabs.removeFromLeft (juce::jmin (150, tabs.getWidth())));
            searchGroup.setExplicitFocusOrder (order++);
        }
        else
        {
            const int width = sourceActionWidth (adapter, artistSongs, 32) + gap + sourceActionWidth (adapter, artistAlbumsTab, 32);
            const bool fits = tabs.getWidth() >= width;
            artistSongs.setVisible (fits); artistAlbumsTab.setVisible (fits);
            if (fits)
            {
                placeSourceActions (adapter, tabs, gap, { &artistSongs, &artistAlbumsTab });
                artistSongs.setExplicitFocusOrder (order++); artistAlbumsTab.setExplicitFocusOrder (order++);
            }
        }
        area.removeFromTop (gap);
    }
    if (pageable && ! compact)
    {
        auto footer = area.removeFromBottom (32);
        footer = footer.withSizeKeepingCentre (juce::jmin (footer.getWidth(), pageNavWidth), 32);
        placePaging (footer);
        area.removeFromBottom (gap);
    }
    if (moreArtistAlbums.isVisible() && ! compact)
    {
        auto footer = area.removeFromBottom (32);
        placeSourceActions (adapter, footer, gap, { &moreArtistAlbums }, true);
        moreArtistAlbums.setExplicitFocusOrder (order++);
        area.removeFromBottom (gap);
    }
    artistAlbumsStatus.setVisible (albumsMode && artistAlbumsStatus.getText().isNotEmpty());
    artistAlbumsStatus.setBounds (area.withHeight (juce::jmin (64, area.getHeight())));
    artistAlbumList.setBounds (area);
    artistAlbumList.setExplicitFocusOrder (order++);
    results.setBounds (area);
    results.setExplicitFocusOrder (order++);
    if (reviseSearch.isVisible())
    {
        const auto width = juce::jmin (area.getWidth(), sourceActionWidth (adapter, reviseSearch, 32));
        reviseSearch.setBounds (area.withTrimmedTop (juce::jmin (results.getHeaderHeight(), area.getHeight()))
                                   .withSizeKeepingCentre (width, 32));
        reviseSearch.setExplicitFocusOrder (order++);
        reviseSearch.toFront (false);
    }
}
