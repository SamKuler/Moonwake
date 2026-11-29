#include "OnlineMusicPanel.h"
#include "SourcePanelActions.h"
#include "app/PlayerController.h"

OnlineMusicPanel::OnlineMusicPanel (PlayerController& owner, JuceSkinAdapter& skin)
    : controller (owner), sources (owner.musicSources()), adapter (skin), results (skin, "Title", "Artist", "Time")
{
    int order = 0;
    for (auto* c : std::initializer_list<juce::Component*> { &query, &search, &provider, &preview, &navigateBackButton,
        &artistSongs, &artistAlbumsTab, &results, &artistAlbumList, &moreArtistAlbums,
        &previous, &next, &play, &enqueue, &addToPlaylist, &link, &save, &update, &more, &import, &manage, &status, &collectionKind, &collectionList,
        &resultsHeading, &collectionStatus, &artistAlbumsStatus, &reloadCollections, &moreCollections, &emptyGuidance })
    {
        addAndMakeVisible (c);
        if (c != &status && c != &emptyGuidance && c != &collectionStatus && c != &artistAlbumsStatus) c->setExplicitFocusOrder (++order);
    }
    status.setTitle ("Online catalogue status");
    emptyGuidance.setTitle ("Online catalogue guidance");
    provider.setTitle ("Catalogue provider and extension");
    query.setTitle ("Search terms or playlist link");
    results.setTitle ("Catalogue results");
    results.setMultipleSelectionEnabled (true);
    results.getHeader().addColumn ("Album", 4, 160, 70, -1);
    results.showPageRowNumbers();
    resultsHeading.setTitle ("Catalogue page title");
    collectionKind.setTitle ("Collection type");
    collectionKind.addItem ("All collections", 1);
    collectionKind.addItem ("Charts", 2);
    collectionKind.addItem ("Playlists", 3);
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
    moreCollections.onClick = [this] { browseCollections (true); };
    reloadCollections.onClick = [this] { browseCollections(); };
    navigateBackButton.setTitle ("Previous view");
    navigateBackButton.setTooltip ("Return to previous online catalogue view");
    navigateBackButton.onClick = [this] { navigateBack(); };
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
    query.onTextChange = [this] { updateActions(); };
    query.onReturnKey = [this] { if (search.isEnabled()) submit (false); };
    search.onClick = [this] { submit (false); };
    preview.onClick = [this] { submit (true); };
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
            + ":" + juce::String (seconds % 60).paddedLeft ('0', 2), t.album, choice() ? choice()->name : providerId };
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
    results.deselectAllRows();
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
            if (source.enabled && (info.actions.contains ("search") || info.actions.contains ("playlist")))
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
            results.deselectAllRows(); selectedResource.clear(); actionFeedback.clear();
            displayedPage = p;
        }
        if (collections != displayedCollections)
        {
            displayedCollections = collections;
            updateCollectionRows();
        }
        if (artistAlbums != displayedArtistAlbums)
        {
            displayedArtistAlbums = artistAlbums;
            artistAlbumList.updateContent();
            artistAlbumList.deselectAllRows();
            artistAlbumList.repaint();
        }
        if (p && p->action == "playlist" && p->playlistId != selectedCollection)
        {
            selectedCollection = p->playlistId;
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
void OnlineMusicPanel::submit (bool playlist)
{
    if (! choice()) return;
    actionFeedback.clear();
    selectedCollection.clear();
    updateCollectionRows();
    if (playlist) sources.playlist (sourceId, providerId, query.getText().trim());
    else sources.search (sourceId, providerId, query.getText().trim());
    refresh();
}
void OnlineMusicPanel::searchCatalog (const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.isEmpty() || ! choice()) return;
    query.setText (trimmed, false);
    submit (false);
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
    if (! pageIsCurrent() || ! sources.view().canNavigateBack) return;
    actionFeedback.clear();
    sources.navigateBack();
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

void OnlineMusicPanel::showMenu (const juce::PopupMenu& menu, const juce::PopupMenu::Options& options, MenuActions items)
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
                && (safe->showingArtistAlbums() || safe->results.getSelectedRows() != selection)) return;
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
        if (! albumsMode) addTrackMenuItems (menu, false, items);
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
            catalogueCanBeEnabled |= ! source.enabled && (info.actions.contains ("search") || info.actions.contains ("playlist"));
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
        guidance = "Playback resolves known tracks. Add a catalogue extension for search and playlists.";
    }
    else
    {
        emptyHeading = v.configuration.importedSources.empty() ? "Add an online catalogue" : "Add a catalogue extension";
        guidance = "Import an extension with search or playlist access to find music here.";
    }
    emptyGuidance.setText (guidance, juce::dontSendNotification);
    emptyGuidance.setTooltip (guidance);
    emptyGuidance.setVisible (! populated);
    for (auto* c : std::initializer_list<juce::Component*> { &provider, &query, &search, &preview, &previous, &next })
        c->setVisible (populated);
    import.setVisible (! populated);
    const auto ready = query.getText().trim().isNotEmpty() && ! v.busy;
    search.setEnabled (ready && allowed ("search")); preview.setEnabled (ready && allowed ("playlist"));
    const auto& p = displayedPage;
    const auto albumsMode = showingArtistAlbums();
    const bool artistPage = populated && p && p->action == "artist";
    results.setVisible (populated && ! albumsMode);
    artistAlbumList.setVisible (albumsMode);
    moreArtistAlbums.setVisible (albumsMode && displayedArtistAlbums && displayedArtistAlbums->nextCursor.isNotEmpty());
    moreArtistAlbums.setEnabled (! v.busy);
    navigateBackButton.setVisible (p && p == v.page && v.canNavigateBack);
    navigateBackButton.setEnabled (! v.busy);
    artistSongs.setToggleState (! albumsMode, juce::dontSendNotification);
    artistAlbumsTab.setToggleState (albumsMode, juce::dontSendNotification);
    artistSongs.setEnabled (! v.busy);
    artistAlbumsTab.setEnabled (! v.busy);
    const auto* selected = albumsMode ? nullptr : selectedTrack();
    const auto hasSelection = ! albumsMode && pageIsCurrent() && results.getNumSelectedRows() > 0;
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
    const auto collectionMessage = ! displayedCollections ? (v.busy ? "Loading collections…" : "Refresh to load collections.")
        : collectionRows.empty() ? "No collections in this category." : "";
    collectionStatus.setText (juce::String::fromUTF8 (collectionMessage), juce::dontSendNotification);
    const auto albumsMessage = ! albumsMode ? juce::String {}
        : ! displayedArtistAlbums ? (v.busy ? juce::String::fromUTF8 ("Loading albums…") : juce::String ("No albums loaded."))
        : displayedArtistAlbums->items.empty() ? juce::String ("No albums available.") : juce::String {};
    artistAlbumsStatus.setText (albumsMessage, juce::dontSendNotification);
    if (v.error.isNotEmpty() || v.busy || ! populated || ! cat || ! p)
        actionFeedback.clear();
    auto message = v.error.isNotEmpty() ? v.error : v.busy ? juce::String::fromUTF8 ("Loading…") : actionFeedback;
    if (message.isEmpty())
    {
        if (! populated) message = emptyHeading;
        else if (! cat) message = "Choose a catalogue provider.";
        else if (albumsMode)
        {
            if (displayedArtistAlbums)
            {
                const auto count = static_cast<int> (displayedArtistAlbums->items.size());
                message = juce::String (count) + (count == 1 ? " album loaded" : " albums loaded")
                    + (displayedArtistAlbums->total ? juce::String::fromUTF8 (" · ") + juce::String (*displayedArtistAlbums->total) + " total" : juce::String {});
            }
            else message = juce::String::fromUTF8 ("Loading albums…");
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
                + (p->items.size() == 1 ? " accessible track on this page" : " accessible tracks on this page"));
            if (p->total) details.add (juce::String (*p->total) + " total");
            message = details.joinIntoString (juce::String::fromUTF8 (" · "));
        }
        else message = browsable ? "Choose a chart or playlist, or search the catalogue."
            : "This extension provides search or playlist links. Browsing is unavailable.";
        if (selected && ! usablePlayback)
            message += playback && playback->protocol == MusicSourceProtocol::lxDesktop
                ? juce::String::fromUTF8 (" · LX playback requires a catalogue with details.")
                : juce::String::fromUTF8 (" · Choose a playback source.");
    }
    resultsHeading.setText (p ? p->name : juce::String {}, juce::dontSendNotification);
    resultsHeading.setTooltip (resultsHeading.getText());
    resultsHeading.setVisible (populated && resultsHeading.getText().isNotEmpty());
    status.setText (message, juce::dontSendNotification); status.setTooltip (message);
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
        item.kind == "chart" ? "Chart" : "Playlist", {}, JuceSkinAdapter::ListBoxRowGeometry { title, detail, {} });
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

juce::String OnlineMusicPanel::getTooltipForRow (int row)
{
    if (! displayedCollections || ! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& item = displayedCollections->items[collectionRows[static_cast<size_t> (row)]];
    return item.name + (item.description.isEmpty() ? juce::String {} : "\n" + item.description);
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
            if ((collectionKind.getSelectedId() == 2 && item.kind != "chart")
                || (collectionKind.getSelectedId() == 3 && item.kind != "playlist")) continue;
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
    for (auto* c : getChildren())
    {
        if (c == &contentTransition) continue;
        const char* glyph = c == &search ? "search" : c == &previous ? "previousPage" : c == &next ? "nextPage"
            : c == &play ? "play" : c == &reloadCollections ? "reload" : c == &more ? "more" : nullptr;
        if (glyph) adapter.applyActionIcon (*static_cast<juce::TextButton*> (c), *this, target, "action.icon", "action", glyph);
        else if (auto* button = dynamic_cast<juce::TextButton*> (c))
            adapter.applySlotStyle (*button, *this, target,
                                    c == (catalogueCanBeEnabled ? &manage : &import) ? "action.primary" : "action.secondary", "action");
        else if (c == &resultsHeading || (c == &status && providers.empty()))
            adapter.applySlotStyle (*c, *this, target, "heading", "status");
        else adapter.applySlotStyle (*c, *this, target, (c == &provider || c == &collectionKind) ? "provider" : c == &query ? "query"
            : (c == &results || c == &collectionList || c == &artistAlbumList) ? "results" : "status");
    }
    adapter.configureTextEditor (query);
    adapter.configureListBox (results);
    adapter.configureListBox (collectionList);
    adapter.configureListBox (artistAlbumList);
    query.setTextToShowWhenEmpty ("Search or paste a playlist link", query.findColour (juce::TextEditor::textColourId));
}
void OnlineMusicPanel::resized()
{
    if (getLocalBounds().isEmpty()) return;
    if (getParentComponent()) applyStyles();
    auto metrics = adapter.controlStyleFor (*this, SkinRenderTarget::onlineCatalog);
    const int gap = juce::roundToInt (metrics && metrics->itemGap ? *metrics->itemGap : 6);
    auto area = getLocalBounds().reduced (juce::roundToInt (metrics && metrics->padding ? *metrics->padding : 10));
    const auto minTable = results.getHeaderHeight() + results.getRowHeight() + 2 * results.getOutlineThickness();
    const auto playlist = displayedPage && displayedPage->action == "playlist";
    const auto artistPage = displayedPage && displayedPage->action == "artist";
    const auto albumsMode = showingArtistAlbums();
    const int previewWidth = sourceActionWidth (adapter, preview, 32);
    const int searchWidth = sourceActionWidth (adapter, search, 32);
    const bool singleLine = area.getWidth() >= 174 + 230 + searchWidth + previewWidth + 3 * gap;
    const int queryHeight = singleLine ? 32 : 64 + gap;
    const bool compact = area.getHeight() < queryHeight + 64 + 3 * gap + minTable
        || (playlist && area.getWidth() < 560);
    const bool populated = ! providers.empty();
    const int tracksWidth = area.getWidth() - (collectionList.isVisible() ? juce::jlimit (174, 230, area.getWidth() / 4) + 2 * gap : 0);
    const bool direct = populated && ! compact;
    const bool directTracks = direct && ! albumsMode;
    const bool compactMore = compact || albumsMode;
    const int playWidth = sourceActionWidth (adapter, play, 32);
    const int enqueueWidth = sourceActionWidth (adapter, enqueue, 32);
    const int addToPlaylistWidth = sourceActionWidth (adapter, addToPlaylist, 32);
    const int moreWidth = sourceActionWidth (adapter, more, 32);
    const int saveWidth = sourceActionWidth (adapter, save, 32);
    const int updateWidth = sourceActionWidth (adapter, update, 32);
    int leftWidth = playWidth + gap + enqueueWidth + gap + moreWidth;
    const bool showAddToPlaylist = directTracks && leftWidth + gap + addToPlaylistWidth <= tracksWidth;
    if (showAddToPlaylist) leftWidth += gap + addToPlaylistWidth;
    const bool showSave = directTracks && playlist && leftWidth + gap + saveWidth <= tracksWidth;
    const bool showUpdate = showSave && ! matchingPlaylists.isEmpty()
        && leftWidth + gap + saveWidth + gap + updateWidth <= tracksWidth;
    play.setVisible (directTracks); enqueue.setVisible (directTracks); addToPlaylist.setVisible (showAddToPlaylist); link.setVisible (false);
    save.setVisible (showSave);
    update.setVisible (showUpdate);
    more.setVisible (populated);
    if (! populated)
    {
        for (auto* c : std::initializer_list<juce::Component*> { &navigateBackButton, &artistSongs, &artistAlbumsTab,
            &artistAlbumList, &moreArtistAlbums, &artistAlbumsStatus }) c->setVisible (false);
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
    auto top = area.removeFromTop (32);
    if (singleLine)
    {
        provider.setBounds (top.removeFromLeft (juce::jmin (220, top.getWidth() / 4)));
        top.removeFromLeft (gap);
        query.setBounds (top.removeFromLeft (top.getWidth() - searchWidth - previewWidth - 2 * gap));
        top.removeFromLeft (gap);
        placeSourceActions (adapter, top, gap, { &search, &preview });
    }
    else
    {
        placeSourceActions (adapter, top, gap, { &search }, true);
        top.removeFromRight (gap); query.setBounds (top);
        area.removeFromTop (gap);
        auto second = area.removeFromTop (32);
        provider.setBounds (second.removeFromLeft (juce::jmin (220, second.getWidth() - previewWidth - gap)));
        second.removeFromLeft (gap);
        placeSourceActions (adapter, second, gap, { &preview });
    }
    int order = 1;
    if (singleLine) provider.setExplicitFocusOrder (order++);
    query.setExplicitFocusOrder (order++); search.setExplicitFocusOrder (order++);
    if (! singleLine) provider.setExplicitFocusOrder (order++);
    preview.setExplicitFocusOrder (order++);
    area.removeFromTop (gap);
    contentBounds = getLocalBounds().withTrimmedTop (area.getY());
    if (collectionList.isVisible())
    {
        auto sidebar = area.removeFromLeft (juce::jlimit (174, 230, area.getWidth() / 4));
        area.removeFromLeft (gap * 2);
        auto heading = sidebar.removeFromTop (32);
        placeSourceActions (adapter, heading, gap, { &reloadCollections }, true);
        heading.removeFromRight (gap);
        collectionKind.setBounds (heading);
        sidebar.removeFromTop (gap);
        if (moreCollections.isVisible())
        {
            moreCollections.setBounds (sidebar.removeFromBottom (32));
            sidebar.removeFromBottom (gap);
        }
        collectionStatus.setBounds (sidebar.withHeight (juce::jmin (64, sidebar.getHeight())));
        collectionStatus.setVisible (collectionStatus.getText().isNotEmpty());
        collectionList.setBounds (sidebar);
        collectionKind.setExplicitFocusOrder (order++);
        collectionList.setExplicitFocusOrder (order++);
        reloadCollections.setExplicitFocusOrder (order++);
        moreCollections.setExplicitFocusOrder (order++);
    }
    auto feedback = area.removeFromTop (32);
    if (compactMore) { placeSourceActions (adapter, feedback, gap, { &more }, true); feedback.removeFromRight (gap); }
    const bool showBack = navigateBackButton.isVisible();
    if (showBack)
    {
        placeSourceActions (adapter, feedback, gap, { &navigateBackButton });
        feedback.removeFromLeft (gap);
    }
    const bool pageable = ! albumsMode && displayedPage && (sources.view().canGoBack || displayedPage->nextCursor.isNotEmpty());
    previous.setVisible (pageable); next.setVisible (pageable);
    const int pageNavWidth = sourceActionWidth (adapter, previous, 32) + gap + sourceActionWidth (adapter, next, 32);
    const bool inlinePaging = pageable && feedback.getWidth() >= pageNavWidth + gap + 60;
    if (inlinePaging)
    {
        placeSourceActions (adapter, feedback, gap, { &previous, &next });
        feedback.removeFromLeft (gap);
    }
    const int artistSwitchWidth = sourceActionWidth (adapter, artistSongs, 32) + gap + sourceActionWidth (adapter, artistAlbumsTab, 32);
    const bool showArtistSwitch = artistPage && feedback.getWidth() >= artistSwitchWidth + gap + 80;
    artistSongs.setVisible (showArtistSwitch);
    artistAlbumsTab.setVisible (showArtistSwitch);
    if (showArtistSwitch)
    {
        placeSourceActions (adapter, feedback, gap, { &artistSongs, &artistAlbumsTab }, true);
        feedback.removeFromRight (gap);
    }
    if (resultsHeading.isVisible())
    {
        resultsHeading.setBounds (feedback.removeFromTop (18));
        status.setBounds (feedback);
    }
    else status.setBounds (feedback);
    if (showBack) navigateBackButton.setExplicitFocusOrder (order++);
    if (inlinePaging) { previous.setExplicitFocusOrder (order++); next.setExplicitFocusOrder (order++); }
    if (showArtistSwitch) { artistSongs.setExplicitFocusOrder (order++); artistAlbumsTab.setExplicitFocusOrder (order++); }
    if (compactMore) more.setExplicitFocusOrder (order++);
    area.removeFromTop (gap);
    if (albumsMode)
    {
        if (moreArtistAlbums.isVisible())
        {
            moreArtistAlbums.setBounds (area.removeFromBottom (32));
            area.removeFromBottom (gap);
        }
        artistAlbumsStatus.setBounds (area.withHeight (juce::jmin (64, area.getHeight())));
        artistAlbumsStatus.setVisible (artistAlbumsStatus.getText().isNotEmpty());
        artistAlbumList.setBounds (area);
        artistAlbumList.setExplicitFocusOrder (order++);
        if (moreArtistAlbums.isVisible()) moreArtistAlbums.setExplicitFocusOrder (order++);
        return;
    }
    artistAlbumsStatus.setVisible (false);
    results.setExplicitFocusOrder (order++);
    if (directTracks)
    {
        auto selected = area.removeFromBottom (32);
        if (showAddToPlaylist)
            placeSourceActions (adapter, selected, gap, { &play, &enqueue, &addToPlaylist, &more });
        else
            placeSourceActions (adapter, selected, gap, { &play, &enqueue, &more });
        if (showUpdate) placeSourceActions (adapter, selected, gap, { &save, &update }, true);
        else if (showSave) placeSourceActions (adapter, selected, gap, { &save }, true);
        for (auto* button : { &play, &enqueue, &addToPlaylist, &more, &save, &update }) button->setExplicitFocusOrder (order++);
        area.removeFromBottom (gap);
    }
    if (pageable && ! inlinePaging)
    {
        auto paging = area.removeFromBottom (32);
        placeSourceActions (adapter, paging, gap, { &previous, &next });
        previous.setExplicitFocusOrder (order++); next.setExplicitFocusOrder (order++);
        area.removeFromBottom (gap);
    }
    results.setBounds (area);
}
