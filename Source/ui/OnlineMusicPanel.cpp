#include "OnlineMusicPanel.h"
#include "i18n/TranslationManager.h"
#include "i18n/LibraryCounts.h"
#include "MusicThumbnail.h"
#include "NativeWindowAppearance.h"
#include "ui/SkinMenu.h"
#include "PlaylistUpdateMenu.h"
#include "SourcePanelActions.h"
#include "app/PlayerController.h"
#include "skin/PlayerComponentCatalog.h"

namespace
{
constexpr int allCollections = 1;
constexpr int myPlaylists = -1;
enum SearchType { allResults, songsOnly, artistsOnly, albumsOnly };

juce::String typeName (int type)
{
    switch (type)
    {
        case songsOnly: return I18n::tr ("library.songs");
        case artistsOnly: return I18n::tr ("library.artists");
        case albumsOnly: return I18n::tr ("library.albums");
        default: return I18n::tr ("library.all");
    }
}

struct SearchTerms
{
    juce::String text;
    int type = allResults;
};

SearchTerms parseSearch (const juce::String& input)
{
    auto words = juce::StringArray::fromTokens (input.trim(), " \r\n\t", "\"");
    int type = allResults;
    for (const auto& token : words)
    {
        if (! token.startsWithIgnoreCase ("type:")) continue;
        auto name = token.substring (5).toLowerCase();
        if (name.endsWithChar ('s')) name = name.dropLastCharacters (1);
        const int found = name == "song" ? songsOnly : name == "artist" ? artistsOnly
                        : name == "album" ? albumsOnly : name == "all" ? allResults : -1;
        if (found < 0 || (type != allResults && type != found)) return { {}, -1 };
        type = found;
    }
    for (int i = words.size(); --i >= 0;)
        if (words[i].startsWithIgnoreCase ("type:")) words.remove (i);
    return { words.joinIntoString (" ").trim(), type };
}

juce::String searchText (const juce::String& text, int type)
{
    // The search grammar is locale-independent, including saved searches.
    if (type == allResults) return text;
    const auto keyword = type == songsOnly ? "songs" : type == artistsOnly ? "artists" : "albums";
    return "type:" + juce::String (keyword) + " " + text;
}

std::vector<CatalogEntityRef> artistTargets (const std::vector<CatalogEntityRef>& refs,
                                             const juce::StringArray& names)
{
    std::vector<CatalogEntityRef> targets;
    juce::StringArray seen;
    for (const auto& name : names)
    {
        const auto credit = name.trim();
        if (credit.isEmpty()) continue;
        bool matched = false;
        for (const auto& ref : refs)
            if (credit.equalsIgnoreCase (ref.name.trim()))
            {
                matched = true;
                if (! seen.contains (ref.id))
                {
                    targets.push_back ({ ref.id, credit });
                    seen.add (ref.id);
                }
            }
        if (! matched) targets.push_back ({ {}, credit });
    }
    for (const auto& ref : refs)
        if (! seen.contains (ref.id))
        {
            targets.push_back (ref);
            seen.add (ref.id);
        }
    return targets;
}

juce::String loadedSongCount (juce::int64 count)
{
    return I18n::format (count == 1 ? "library.loadedSongOne" : "library.loadedSongs", {{ "count", juce::String (count) }});
}

juce::String albumSummary (const CatalogAlbumSummary& album, const juce::String& artist)
{
    juce::StringArray parts;
    if (album.year > 0) parts.add (juce::String (album.year));
    if (album.trackCount)
        parts.add (I18n::libraryTrackCount (*album.trackCount));
    const auto credits = album.artists.joinIntoString (", ");
    if (credits.isNotEmpty() && credits != artist) parts.add (credits);
    return parts.isEmpty() ? I18n::tr ("library.album") : parts.joinIntoString (juce::String::fromUTF8 (" · "));
}
}

juce::String OnlineMusicPanel::collectionTitle (const juce::String& id, const juce::String& fallback, bool personal) const
{
    return PlayerMusicSources::collectionTitle (sources.view().configuration, sourceId, providerId, id, fallback, personal);
}

juce::String OnlineMusicPanel::collectionCategoryKey (const CatalogCollection& collection) const
{
    // Keep extension metadata separate from built-in groups, even when its
    // spelling coincides with a translated heading in just one language.
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    if (personalCollections && websiteMode)
    {
        if (collection.category == "Liked") return "library.websiteLiked";
        if (collection.category == "Created") return "library.websiteCreated";
        if (collection.category == "Saved") return "library.websiteSaved";
        if (collection.category == "Daily picks") return "library.dailyPicks";
    }
    else if (personalCollections && collection.id.startsWith ("mw.account.")) return "library.accountPersonal";
   #endif
    if (collection.category.isNotEmpty()) return "source:" + collection.category;
    if (collection.kind == "chart") return "library.charts";
    if (collection.kind == "newRelease") return "library.newReleases";
    return "library.playlists";
}

juce::String OnlineMusicPanel::collectionCategoryLabel (const juce::String& key) const
{
    const bool supplied = key.startsWith ("source:");
    const auto name = supplied ? key.substring (7) : I18n::tr (key);
    if (supplied)
    {
        if (name != I18n::tr ("library.allCollections")
            && (! collectionKind.isItemEnabled (myPlaylists) || name != I18n::tr ("library.myPlaylists"))) return name;
    }
    else if (! collectionCategoryKeys.contains ("source:" + name)) return name;

    const auto qualified = supplied ? I18n::format ("library.sourceCategory", {{ "category", name }})
                                    : I18n::format ("library.automaticCategory", {{ "category", name }});
    auto label = qualified;
    for (int n = 2; collectionCategoryKeys.contains ("source:" + label); ++n)
        label = qualified + " " + juce::String (n);
    return label;
}

OnlineMusicPanel::OnlineMusicPanel (PlayerController& owner, JuceSkinAdapter& skin)
    : OnlineMusicPanel (owner, skin, owner.musicSources()) {}

OnlineMusicPanel::OnlineMusicPanel (PlayerController& owner, JuceSkinAdapter& skin, PlayerMusicSources& service,
                                    CatalogueThumbnails::Transport artworkTransport)
    : controller (owner), sources (service), adapter (skin), results (skin, I18n::tr ("library.title"), I18n::tr ("library.artist"), I18n::tr ("library.time")),
      thumbnails (std::move (artworkTransport))
{
    int order = 0;
    for (auto* c : std::initializer_list<juce::Component*> { &query, &search, &history, &reviseSearch, &provider, &navigateBackButton, &navigateForwardButton,
        &artistSongs, &artistAlbumsTab, &albumArtist, &entityKind, &albumGrid, &playAll, &shuffleAll, &results, &artistAlbumList, &moreArtistAlbums,
        &previous, &next, &play, &enqueue, &addToPlaylist, &link, &save, &update, &more, &import, &manage, &status, &collectionKind, &collectionList,
        &resultsHeading, &collectionStatus, &artistAlbumsStatus, &reloadCollections, &retryCollections, &emptyGuidance, &pagePosition })
    {
        addAndMakeVisible (c);
        if (c != &status && c != &emptyGuidance && c != &collectionStatus && c != &artistAlbumsStatus) c->setExplicitFocusOrder (++order);
    }
    WindowDrag::enableFor (toolbar);
    WindowDrag::enableFor (onlineTitle);
    toolbar.addAndMakeVisible (onlineTitle);
    toolbar.addChildComponent (sidebarToggle);
    sidebarToggle.setComponentID ("online.sidebar");
    sidebarToggle.onClick = [this] { toggleSidebar(); };
    addChildComponent (divider);
    addChildComponent (selectionCount);
    addChildComponent (dismissSelection);
    dismissSelection.onClick = [this] { results.deselectAllRows(); };
    results.scrolled = [this]
    {
        if (displayedPage && displayedPage->nextCursor.isNotEmpty())
            triggerAsyncUpdate();
    };
    albumGrid.setComponentID ("online.artistAlbums");
    albumGrid.previewArtwork = [this] (const juce::String& url) { return thumbnails.get (url, CatalogueThumbnails::Size::cover); };
    albumGrid.onOpenCollection = [this] (const juce::String& albumId)
    {
        if (pageIsCurrent() && showingArtistAlbums() && displayedArtistAlbums == sources.view().artistAlbums)
            openAlbum (albumId);
    };
    albumArtist.setComponentID ("online.albumArtist");
    albumArtist.onClick = [this]
    {
        if (pageIsCurrent())
            browseTargets (true, artistTargets (displayedPage->artistRefs, displayedPage->artists), albumArtist.getScreenBounds());
    };
    results.setMultipleSelectionEnabled (true);
    results.getHeader().addColumn (I18n::tr ("library.album"), 4, 160, 70, -1);
    results.showPageRowNumbers();
    thumbnails.onChange = [this]
    {
        if (! coverBounds.isEmpty()) repaint (coverBounds);
        collectionList.repaint();
        if (albumGrid.isVisible()) albumGrid.refreshPreviewArtwork();
        artistAlbumList.repaint();
        for (auto* card : { &topArtist, &otherArtist, &topAlbum, &otherAlbum })
            if (card->isVisible()) card->repaint();
        results.repaint();
    };
    results.paintArtwork = [this] (juce::Graphics& g, int row, juce::Rectangle<float> cover)
    {
        drawCover (g, cover, displayedPage->items[static_cast<size_t> (row)].track.artworkUrl, "song");
    };
    for (auto* c : std::initializer_list<juce::Component*> { &artistsLink, &albumsLink, &songsLink, &topArtist, &otherArtist, &topAlbum, &otherAlbum })
        addChildComponent (*c);
    for (const auto& [button, type] : { std::pair { &artistsLink, artistsOnly }, { &albumsLink, albumsOnly }, { &songsLink, songsOnly } })
    {
        button->onClick = [this, type]
        {
            if (mixedSearch() && pageIsCurrent()) searchCatalog (displayedPage->input, type);
        };
    }
    collectionKind.onChange = [this]
    {
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        const auto scope = collectionKind.getSelectedId();
        if ((scope == myPlaylists && ! personalCollections) || (scope == allCollections && personalCollections))
        {
            switchCollectionScope (scope == myPlaylists);
            return;
        }
       #endif
        contentTransition.replace (collectionList.getBounds(), [this] { updateCollectionRows(); updateActions(); });
    };
    collectionList.setRootItemVisible (false);
    collectionList.setOpenCloseButtonsVisible (false);
    collectionList.setIndentSize (0);
    for (const auto colour : { juce::TreeView::backgroundColourId, juce::TreeView::selectedItemBackgroundColourId, juce::TreeView::oddItemsColourId,
                               juce::TreeView::evenItemsColourId })
        collectionList.setColour (colour, juce::Colours::transparentBlack);
    collectionList.getViewport()->setScrollBarsShown (true, false);
    collectionList.getViewport()->getVerticalScrollBar().addListener (this);
    artistAlbumList.setMultipleSelectionEnabled (false);
    artistAlbumList.setRowHeight (52);
    retryCollections.onClick = [this] { browseCollections (true); };
    reloadCollections.onClick = [this]
    {
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (personalCollections && websiteMode && ! sources.view().busy) { openPlaylistWebsite(); return; }
        if (personalCollections && sources.accountRequestPending())
        {
            sources.cancel();
            refresh();
            return;
        }
       #endif
        if (sources.view().busy || ! choice()) return;
        if (personalCollections) { browseCollections(); return; }
        actionFeedback.clear();
        sources.refreshCollections (sourceId, providerId);
        refresh();
    };
    navigateBackButton.onClick = [this] { navigateBack(); };
    navigateForwardButton.onClick = [this] { navigateForward(); };
    pagePosition.setJustificationType (juce::Justification::centred);
    artistSongs.onClick = [this] { showArtistSection (false); };
    artistAlbumsTab.onClick = [this] { showArtistSection (true); };
    moreArtistAlbums.onClick = [this] { loadArtistAlbums (true); };
    provider.onChange = [this] { chooseProvider(); };
    query.history = &sources.searchHistory();
    query.historyScope = "online";
    history.setComponentID ("online.history");
    history.onClick = [this] { query.showHistory (&history); };
    reviseSearch.setComponentID ("online.changeSearch");
    reviseSearch.onClick = [this]
    {
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (showingAccountSetup)
        {
            if (websiteMode && ! sources.view().busy) { openPlaylistWebsite(); return; }
            if (sources.accountRequestPending()) sources.cancel();
            else if (! sources.view().busy) sources.connectAccount (sourceId, providerId);
            refresh();
            return;
        }
        if (! displayedPage)
        {
            switchCollectionScope (true);
            return;
        }
       #endif
        query.grabKeyboardFocus();
        query.selectAll();
    };
    query.onHistoryEdited = [this] (const juce::Result&)
    {
        actionFeedback.clear();
        scheduleRefresh();
    };
    query.describe = [this] (const auto& entry)
    {
        const auto name = std::find_if (providers.begin(), providers.end(), [&] (const auto& p)
            { return p.sourceId == entry.source && p.provider == entry.provider; });
        return (name != providers.end() ? name->name : entry.provider) + " / " + typeName (entry.filter.getIntValue());
    };
    query.restore = [this] (const auto& entry)
    {
        const auto& installed = sources.view().configuration.importedSources;
        const auto source = std::find_if (installed.begin(), installed.end(), [&] (const auto& item) { return item.id == entry.source; });
        if (source == installed.end() || ! OnlineMusicCatalog::supports (*source, entry.provider, "search"))
        {
            actionFeedback = "library.savedSearchSourceUnavailable";
            status.setText (I18n::tr (actionFeedback), juce::dontSendNotification);
            status.setTooltip (status.getText());
            resized();
            return;
        }
        if (sources.selectCatalogue (entry.provider, entry.source).failed()) { refresh(); return; }
        refreshForProvider (entry.provider);
        searchCatalog (entry.query, juce::jlimit (0, 3, entry.filter.getIntValue()));
    };
    query.onTextChange = [this]
    {
        actionFeedback.clear();
        const auto& pending = sources.view().searchingQuery;
        if (pending.isNotEmpty() && pending != parseSearch (query.getText()).text) sources.cancel();
        updateActions();
    };
    search.onClick = [this]
    {
        const auto terms = parseSearch (query.getText());
        if (terms.type < 0 || terms.text.isEmpty())
        {
            actionFeedback = terms.type < 0 ? "library.searchTypeError" : "library.addANameAfterTheTypeMessage";
            updateActions();
            return;
        }
        searchCatalog (terms.text, terms.type);
    };
    query.onReturnKey = [this] { if (search.isEnabled()) search.onClick(); };
    previous.onClick = [this] { changePage (false); };
    next.onClick = [this]
    {
        if (sources.view().appendLimitReached) changePage (true);
        else if (pageIsCurrent()) sources.appendPage (true);
    };
    play.onClick = [this] { playSelection (CatalogTrackAction::play); };
    playAll.setComponentID ("online.playAll");
    shuffleAll.setComponentID ("online.shuffleAll");
    playAll.onClick = [this] { playCollection (controller.getPlaylist().isShuffleEnabled()); };
    shuffleAll.onClick = [this] { playCollection (true); };
    enqueue.onClick = [this] { playSelection (CatalogTrackAction::enqueue); };
    addToPlaylist.onClick = [this] { showAddToPlaylistMenu (addToPlaylist); };
    results.rowCount = [this] { const auto& p = displayedPage; return p ? static_cast<int> (p->items.size()) : 0; };
    results.row = [this] (int index)
    {
        const auto& t = displayedPage->items[static_cast<size_t> (index)].track;
        const int seconds = juce::roundToInt (t.durationSeconds);
        auto credits = t.artistNames();
        return SourceItemTable::Row { t.title, credits.joinIntoString (", "), juce::String (seconds / 60)
            + ":" + juce::String (seconds % 60).paddedLeft ('0', 2), t.album, {}, std::move (credits) };
    };
    results.selectionChanged = [this]
    {
        const auto row = results.getSelectedRow();
        selectedResource = displayedPage && juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))
            ? displayedPage->items[static_cast<size_t> (row)].track.source.identity() : juce::String {};
        actionFeedback.clear();
        updateActions (LayoutScope::selection);
    };
    results.activate = [this] (int row) { if (play.isEnabled()) playFromRow (row); };
    results.isLink = [this] (int row, int column)
    {
        if ((column != 2 && column != 4) || ! pageIsCurrent()
            || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return false;
        const auto& item = displayedPage->items[static_cast<size_t> (row)];
        if (column == 4) return item.track.album.containsNonWhitespaceChars()
            && ((item.albumRef && supports ("album")) || supports ("search"));
        return ! item.track.artists.isEmpty() && (supports ("search") || (supports ("artist")
            && (! item.artistRefs.empty() || supports ("details"))));
    };
    results.followLink = [this] (int row, int column, const juce::String& credit, juce::Point<int> at)
    {
        const auto& item = displayedPage->items[static_cast<size_t> (row)];
        const juce::Rectangle<int> anchor { at.x, at.y, 1, 1 };
        if (column == 4)
            browseTargets (false, { item.albumRef.value_or (CatalogEntityRef { {}, item.track.album.trim() }) }, anchor);
        else
        {
            auto targets = artistTargets (item.artistRefs, item.track.artistNames());
            if (credit.isNotEmpty())
                std::erase_if (targets, [&] (const auto& ref) { return ! ref.name.equalsIgnoreCase (credit); });
            browseTargets (true, std::move (targets), anchor, item.track.source.itemId);
        }
    };
    results.contextMenu = [this] (int row, juce::Point<int> screenPosition) { showRowContextMenu (row, screenPosition); };
    link.onClick = [this]
    {
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (showingAccountSetup)
        {
            if (const auto* prompt = accountPrompt())
                juce::URL::createWithoutParsing (prompt->url).launchInDefaultBrowser();
            return;
        }
       #endif
        if (const auto* track = selectedTrack(); track && track->externalUrl.isNotEmpty())
            juce::URL (track->externalUrl).launchInDefaultBrowser();
    };
    save.onClick = [this] { savePlaylist(); };
    update.onClick = [this] { updatePlaylist (update); };
    more.onClick = [this] { showCompactActions(); };
    import.onClick = [this] { if (onManageSources) onManageSources (true); };
    manage.onClick = [this] { if (onManageSources) onManageSources (false); };
    I18n::bind (*this, [this]
    {
        for (const auto& [control, caption] : std::initializer_list<std::pair<juce::Button*, juce::String>> {
            { &sidebarToggle, I18n::tr ("library.collections") },
            { &dismissSelection, I18n::tr ("library.deselect") },
            { &search, I18n::tr ("library.search") },
            { &history, I18n::tr ("library.recentSearches") },
            { &reviseSearch, I18n::tr ("library.changeSearch") },
            { &import, I18n::tr ("library.importExtension") },
            { &manage, I18n::tr ("library.musicSources") },
            { &navigateBackButton, I18n::tr ("library.back") },
            { &navigateForwardButton, I18n::tr ("library.forward") },
            { &artistSongs, I18n::tr ("library.songs") },
            { &artistAlbumsTab, I18n::tr ("library.albums") },
            { &moreArtistAlbums, I18n::tr ("library.loadMoreAlbums") },
            { &previous, I18n::tr ("library.previous") },
            { &next, I18n::tr ("library.next") },
            { &play, I18n::tr ("library.play") },
            { &playAll, I18n::tr ("library.playAll") },
            { &shuffleAll, I18n::tr ("library.shuffle") },
            { &enqueue, I18n::tr ("library.addToQueue") },
            { &addToPlaylist, I18n::tr ("library.addToPlaylist") },
            { &link, I18n::tr ("library.openSourceLink") },
            { &save, I18n::tr ("library.savePlaylist") },
            { &update, I18n::tr ("library.updatePlaylist") },
            { &more, I18n::tr ("library.actions") },
            { &reloadCollections, I18n::tr ("library.refresh") },
            { &retryCollections, I18n::tr ("library.retry") } })
        {
            control->setName (caption);
            control->setButtonText (caption);
        }
        toolbar.setTitle (I18n::tr ("library.onlineNavigationAndSearch"));
        onlineTitle.setText (I18n::tr ("library.online"), juce::dontSendNotification);
        dismissSelection.setTitle (I18n::tr ("library.clearTrackSelection"));
        dismissSelection.setTooltip (dismissSelection.getTitle());
        albumGrid.setTitle (I18n::tr ("library.artistDiscography"));
        entityKind.setTitle (I18n::tr ("library.catalogueItemType"));
        status.setTitle (I18n::tr ("library.onlineCatalogueStatus"));
        emptyGuidance.setTitle (I18n::tr ("library.onlineCatalogueGuidance"));
        provider.setTitle (I18n::tr ("library.catalogueProviderAndExtension"));
        provider.setTextWhenNoChoicesAvailable (I18n::tr ("native.noChoices"));
        query.setTitle (I18n::tr ("library.searchTerms"));
        results.setTitle (I18n::tr ("library.catalogueResults"));
        results.getHeader().setColumnName (1, I18n::tr ("library.title"));
        results.setMetadataHeading (I18n::tr ("library.artist"));
        results.getHeader().setColumnName (3, I18n::tr ("library.time"));
        results.getHeader().setColumnName (4, I18n::tr ("library.album"));
        for (const auto& [button, type] : { std::pair { &artistsLink, artistsOnly }, { &albumsLink, albumsOnly }, { &songsLink, songsOnly } })
        {
            button->setButtonText (juce::String (typeName (type)) + juce::String::fromUTF8 ("  ›"));
            button->setTitle (I18n::tr ("library.showAllPrefix") + juce::String (typeName (type)).toLowerCase());
            button->setTooltip (button->getTitle());
        }
        resultsHeading.setTitle (I18n::tr ("library.cataloguePageTitle"));
        collectionKind.setTitle (I18n::tr ("library.collectionType"));
        collectionList.setTitle (I18n::tr ("library.chartsAndPlaylists"));
        artistAlbumList.setTitle (I18n::tr ("library.artistAlbums"));
        artistAlbumsStatus.setTitle (I18n::tr ("library.artistAlbumsStatus"));
        reloadCollections.setTitle (I18n::tr ("library.refreshCollections"));
        reloadCollections.setTooltip (I18n::tr ("library.refreshCollectionsHint"));
        retryCollections.setTitle (I18n::tr ("library.retryLoadingCollections"));
        navigateBackButton.setTitle (I18n::tr ("library.previousView"));
        navigateBackButton.setTooltip (I18n::tr ("library.returnToPreviousOnlineCatalogueView"));
        navigateForwardButton.setTitle (I18n::tr ("library.nextView"));
        navigateForwardButton.setTooltip (I18n::tr ("library.goForwardToTheNextOnlineView"));
        pagePosition.setTitle (I18n::tr ("library.resultsPage"));
        query.setTextToShowWhenEmpty (I18n::tr ("library.searchSongsArtistsOrAlbums"), adapter.findColour (juce::TextEditor::textColourId));
        artistSongs.setTitle (I18n::tr ("library.artistSongs"));
        artistSongs.setTooltip (I18n::tr ("library.showSongsByThisArtist"));
        artistAlbumsTab.setTitle (I18n::tr ("library.artistAlbumsTab"));
        artistAlbumsTab.setTooltip (I18n::tr ("library.showAlbumsByThisArtist"));
        moreArtistAlbums.setTitle (I18n::tr ("library.loadMoreAlbums"));
        moreArtistAlbums.setTooltip (I18n::tr ("library.loadMoreAlbumsByThisArtist"));
        history.setTitle (query.recentSearchesTitle());
        history.setTooltip (query.recentSearchesTitle());
        reviseSearch.setTitle (I18n::tr ("library.changeSearch"));
        reviseSearch.setTooltip (I18n::tr ("library.editThisSearchToFindDifferentResults"));
        query.setTooltip (I18n::tr ("library.searchSyntaxHint"));
        playAll.setTitle (I18n::tr ("library.playAll"));
        shuffleAll.setTitle (I18n::tr ("library.shuffle"));
        for (const auto& [button, name] : { std::pair { &search, I18n::tr ("library.searchCatalogue") },
             { &addToPlaylist, I18n::tr ("library.addSelectedTracksToPlaylist") },
             { &previous, I18n::tr ("library.previousResultsPage") }, { &next, I18n::tr ("library.nextResultsPage") }, { &more, I18n::tr ("library.catalogueActions") } })
        {
            button->setTitle (name);
            button->setTooltip (name);
        }
        for (auto* button : { &import, &manage, &enqueue, &save, &update })
        {
            button->setTitle (button->getButtonText());
            button->setTooltip (button->getButtonText());
        }
        save.setTooltip (I18n::tr ("library.saveOnlinePlaylistHint"));
        update.setTooltip (I18n::tr ("library.updateTheTracksInASavedPlaylistFrom"));
        divider.setTitle (I18n::tr ("library.resizeCollectionsHint"));
        provider.setTextWhenNothingSelected (I18n::tr ("library.chooseCatalogue"));
        updateCollectionChoices (collectionKind.isItemEnabled (myPlaylists), collectionKind.getSelectedId());
        if (displayedCollections) updateCollectionRows (true);
        if (displayedArtistAlbums) updateAlbumGrid();
        if (showingSearchEntities())
            artistAlbumList.setTitle (displayedPage->searchGroup == artistsOnly ? I18n::tr ("library.searchArtists") : I18n::tr ("library.searchAlbums"));
        updateActions();
    });
    refresh();
}

const OnlineMusicPanel::Provider* OnlineMusicPanel::choice() const
{
    const auto index = provider.getSelectedItemIndex();
    return juce::isPositiveAndBelow (index, static_cast<int> (providers.size())) ? &providers[static_cast<size_t> (index)] : nullptr;
}

bool OnlineMusicPanel::pageIsCurrent() const
{
    const auto& view = sources.view();
    return displayedPage && ! view.busy && view.page && displayedGeneration == view.pageGeneration;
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
    return displayedPage && (displayedPage->action == "artistChoices"
        || (displayedPage->action == "search" && displayedPage->searchGroup >= artistsOnly));
}

bool OnlineMusicPanel::mixedSearch() const
{
    return displayedPage && displayedPage->action == "search" && displayedPage->searchGroup == allResults;
}

OnlineMusicPanel::SearchEntityListModel& OnlineMusicPanel::focusedEntities()
{
    return displayedPage && displayedPage->searchGroup == artistsOnly ? searchArtists : searchAlbums;
}

bool OnlineMusicPanel::supports (const char* action) const
{
    const auto* source = OnlineMusicCatalog::selected (sources.view().configuration, providerId, false);
    return source && source->id == sourceId && OnlineMusicCatalog::supports (*source, providerId, action);
}

void OnlineMusicPanel::updateSearchGroup (bool retainSelection)
{
    const bool grouped = showingSearchEntities();
    if (mixedSearch() || grouped)
    {
        searchArtists.rebuild (*displayedPage);
        searchAlbums.rebuild (*displayedPage);
    }
    if (grouped)
    {
        artistAlbumList.setTitle (displayedPage->searchGroup == artistsOnly ? I18n::tr ("library.searchArtists") : I18n::tr ("library.searchAlbums"));
        results.deselectAllRows();
    }
    else artistAlbumList.setTitle (I18n::tr ("library.artistAlbums"));
    auto* model = grouped ? static_cast<juce::ListBoxModel*> (&focusedEntities()) : &artistAlbumModel;
    if (artistAlbumList.getListBoxModel() != model) artistAlbumList.setModel (model);
    if (! retainSelection) artistAlbumList.deselectAllRows();
    artistAlbumList.updateContent();
    artistAlbumList.repaint();
}

void OnlineMusicPanel::rememberPageView()
{
    if (! displayedPage) return;
    pageViews[displayedPage->visit] = { results.getSelectedRows(), artistAlbumList.getSelectedRows(),
        results.getViewport()->getViewPositionY(), artistAlbumList.getViewport()->getViewPositionY(), albumGrid.scrollPosition() };
}

void OnlineMusicPanel::restorePageView()
{
    std::erase_if (pageViews, [] (const auto& entry) { return entry.first.expired(); });
    const auto found = displayedPage ? pageViews.find (displayedPage->visit) : pageViews.end();
    if (found == pageViews.end())
    {
        results.getViewport()->setViewPosition (0, 0);
        artistAlbumList.getViewport()->setViewPosition (0, 0);
        albumGrid.setScrollPosition (0);
        return;
    }
    albumGrid.setScrollPosition (found->second.gridScroll);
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
    std::map<juce::String, int> nameCounts;
    for (const auto& source : config.importedSources)
        for (const auto& [id, info] : source.providers)
            if (source.enabled && (info.actions.contains ("search") || info.actions.contains ("collections")))
            {
                ++nameCounts[info.name];
                available.push_back ({ source.id, id, info.name, source.name });
            }
    for (auto& item : available)
        if (nameCounts[item.name] > 1 && item.name != item.extension)
            item.name += " / " + item.extension;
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
    const auto* catalog = OnlineMusicCatalog::selected (config, nextProvider, false);
    bool personal = false;
    bool hasAccount = false;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    serviceHost.clear();
    websiteMode = false;
    websiteConnected = false;
    if (catalog && catalog->id == nextSource)
    {
        const auto& account = catalog->providers.at (nextProvider).account;
        websiteMode = account.usesWebsite();
        websiteConnected = account.website.profileID.isNotEmpty();
        hasAccount = account.serviceUrl.isNotEmpty();
        if (hasAccount) serviceHost = juce::URL::createWithoutParsing (account.serviceUrl).getDomain();
        if (originChanged && websiteConnected && ! account.website.saved.empty() && ! sources.view().busy
            && sources.view().accountSourceId.isEmpty() && ! sources.view().page && ! sources.view().collections)
            sources.accountPlaylists (nextSource, nextProvider);
    }
    personal = hasAccount && sources.view().accountSourceId == nextSource && sources.view().accountProvider == nextProvider;
   #endif
    const bool scopeChanged = personal != personalCollections;
    const auto& current = sources.view().page;
    const auto p = current && current->sourceId == nextSource && current->provider == nextProvider ? current : nullptr;
    const auto& listing = sources.view().collections;
    const auto collections = listing && listing->sourceId == nextSource && listing->provider == nextProvider
        && listing->personal == personal ? listing : nullptr;
    const auto& albumsListing = sources.view().artistAlbums;
    const auto artistAlbums = albumsListing && p && p->action == "artist"
        && albumsListing->sourceId == nextSource && albumsListing->provider == nextProvider
        && albumsListing->artistId == p->entityId ? albumsListing : nullptr;
    const bool emptyChanged = providers.empty() != available.empty();
    const bool pageReplaced = p != displayedPage;
    // Refreshes and appended directory rows update the current view in place.
    const bool pageChanged = originChanged || (pageReplaced && (! p || ! displayedPage || ! p->sameDestination (*displayedPage)));
    const bool appended = pageReplaced && ! pageChanged && displayedGeneration == sources.view().pageGeneration;
    const auto updateContent = [&]
    {
        providers = std::move (available);
        provider.clear (juce::dontSendNotification);
        for (size_t i = 0; i < providers.size(); ++i) provider.addItem (providers[i].name, static_cast<int> (i) + 1);
        provider.setSelectedItemIndex (selectedIndex, juce::dontSendNotification);
        if (originChanged || scopeChanged || (displayedCollections && (! collections
            || displayedCollections->accountBinding != collections->accountBinding
            || displayedCollections->digest != collections->digest)))
            thumbnails.clear();
        if (originChanged || scopeChanged)
        {
            selectedCollection.clear();
            actionFeedback.clear();
            requestedCollections.clear();
        }
        sourceId = nextSource;
        providerId = nextProvider;
        personalCollections = personal;
        provider.setTextWhenNothingSelected (I18n::tr ("library.chooseCatalogue"));
        provider.setTooltip (choice() ? choice()->extension : provider.getText());
        if (p != displayedPage)
        {
            if (! appended)
            {
                rememberPageView();
                results.deselectAllRows(); selectedResource.clear(); actionFeedback.clear();
            }
            displayedGeneration = sources.view().pageGeneration;
            displayedPage = p;
            if (! appended && p && p->action == "search") query.setText (searchText (p->input, p->searchGroup), false);
            updateSearchGroup (appended);
        }
        if (collections != displayedCollections || originChanged || scopeChanged || hasAccount != collectionKind.isItemEnabled (myPlaylists))
        {
            const auto previousCategory = originChanged || scopeChanged || collectionKind.getSelectedId() <= allCollections
                ? juce::String {} : collectionCategoryKeys[collectionKind.getSelectedId() - 2];
            const bool continued = collections && displayedCollections && ! originChanged && ! scopeChanged
                && collections->cursor.isNotEmpty() && collections->cursor == displayedCollections->nextCursor;
            displayedCollections = collections;
            if (collections && collections->personal)
                for (const auto& item : collections->items)
                    if (item.previewCacheKey.isNotEmpty() && item.artworkUrl.isNotEmpty())
                        thumbnails.prefetchPreview (item.artworkUrl, controller.resolveArtworkFile (item.previewCacheKey));
            updateCollectionChoices (hasAccount, personal ? myPlaylists : allCollections);
            if (const int index = collectionCategoryKeys.indexOf (previousCategory); index >= 0)
                collectionKind.setSelectedId (index + 2, juce::dontSendNotification);
            updateCollectionRows (continued);
        }
        if (artistAlbums != displayedArtistAlbums)
        {
            displayedArtistAlbums = artistAlbums;
            updateAlbumGrid();
            artistAlbumList.updateContent();
            artistAlbumList.deselectAllRows();
            artistAlbumList.repaint();
        }
        selectCollectionRow (p && p->action == "playlist" ? p->playlistId : juce::String {});
        results.setAlbumTracks (p && p->action == "album");
        results.rowOffset = p ? p->firstTrackIndex : 0;
        results.updateContent();
        results.repaint();
        matchingPlaylists.clear();
        if (p && p->action == "playlist")
            for (const auto& saved : controller.getLibrary().getPlaylists())
                if (saved.catalogSourceId == p->sourceId && saved.catalogProvider == p->provider && saved.catalogPlaylistId == p->playlistId
                    && saved.catalogAccountBinding == p->accountBinding)
                    matchingPlaylists.add (saved.id);
        updateActions();
        if (pageReplaced && ! appended) restorePageView();
        if (p && p->nextCursor.isNotEmpty()) requestMoreIfNeeded();
        if (! coverBounds.isEmpty()) repaint (coverBounds);
    };
    if (personal || personalCollections)
    {
        // Authentication screens and private lists must disappear immediately on a scope change.
        contentTransition.finish();
        updateContent();
        repaint();
    }
    else if (emptyChanged || pageChanged)
        contentTransition.replace (emptyChanged ? getLocalBounds() : contentBounds, updateContent);
    else updateContent();
    const auto identity = catalog ? catalog->id + "|" + catalog->digest + "|" + providerId : juce::String {};
    if (isShowing() && ! personal && catalog && OnlineMusicCatalog::supports (*catalog, providerId, "collections") && requestedCollections != identity
        && ! sources.view().busy)
    {
        requestedCollections = identity;
        if (! displayedCollections) browseCollections();
    }
}
void OnlineMusicPanel::handleAsyncUpdate()
{
    if (! isShowing()) return;
    if (std::exchange (refreshPending, false)) refresh();
    else requestMoreIfNeeded();
    if (needsMoreCollections()) browseCollections (true);
}

OnlineMusicPanel::~OnlineMusicPanel()
{
    // A retained selection must not refresh labels after page state is gone.
    results.rowCount = {};
    results.selectionChanged = {};
    results.scrolled = {};
    collectionList.getViewport()->getVerticalScrollBar().removeListener (this);
    collectionList.setRootItem (nullptr);
}

void OnlineMusicPanel::scrollBarMoved (juce::ScrollBar*, double)
{
    if (isShowing() && needsMoreCollections()) triggerAsyncUpdate();
}

bool OnlineMusicPanel::needsMoreCollections() const
{
    const auto& view = sources.view();
    if (! collectionList.isShowing() || ! displayedCollections || displayedCollections != view.collections
        || displayedCollections->nextCursor.isEmpty() || view.busy || view.appending
        || view.appendingCollections || view.collectionAppendError.isNotEmpty()) return false;
    const auto visible = collectionList.getViewport()->getViewArea();
    const auto contentHeight = collectionList.getViewport()->getViewedComponent()->getHeight();
    return collectionList.getHeight() > 0 && contentHeight - visible.getBottom() <= 2 * collectionHeight;
}

void OnlineMusicPanel::requestMoreIfNeeded()
{
    const auto& view = sources.view();
    if (! isShowing() || ! pageIsCurrent() || showingArtistAlbums() || displayedPage->nextCursor.isEmpty()
        || view.appending || view.appendError.isNotEmpty() || view.appendLimitReached) return;
    const auto* viewport = results.getViewport();
    const auto remaining = static_cast<int> (displayedPage->items.size()) * results.getRowHeight()
                         - viewport->getViewArea().getBottom();
    if (showingSearchEntities() || (results.isShowing() && results.getHeight() > 0 && remaining <= 4 * results.getRowHeight()))
        sources.appendPage();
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
    query.setText (searchText (trimmed, group), false);
    actionFeedback.clear();
    selectCollectionRow ({});
    sources.search (sourceId, providerId, trimmed, group);
    refresh();
    query.record ({ "online", sourceId, providerId, trimmed, juce::String (group) });
}
void OnlineMusicPanel::browseTargets (bool artist, std::vector<CatalogEntityRef> targets, juce::Rectangle<int> anchor,
                                      const juce::String& trackId)
{
    if (! pageIsCurrent()) return;
    if (targets.size() == 1)
    {
        if (artist) { openArtist (targets.front(), trackId); return; }
        if (targets.front().id.isNotEmpty() && supports ("album")) { openAlbum (targets.front().id); return; }
    }
    juce::PopupMenu menu;
    MenuActions items;
    addEntityActions (menu, items, artist, targets, false, trackId);
    if (! items.actions.empty())
        showMenu (menu, juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea (anchor), std::move (items));
}

void OnlineMusicPanel::addEntityActions (juce::PopupMenu& menu, MenuActions& items, bool artist,
                                         const std::vector<CatalogEntityRef>& targets, bool contextMenu,
                                         const juce::String& trackId) const
{
    const bool hasDetails = supports (artist ? "artist" : "album");
    const bool searchable = supports ("search");
    const auto scope = contextMenu ? MenuActions::Scope::selection : MenuActions::Scope::page;
    juce::PopupMenu choices;
    const bool nested = contextMenu && targets.size() > 1;
    auto& destination = nested ? choices : menu;
    for (const auto& target : targets)
    {
        auto name = target.name.trim();
        if (name.isEmpty()) continue;
        const bool direct = hasDetails && target.id.isNotEmpty();
        if (! direct && ! searchable && ! (artist && hasDetails && trackId.isNotEmpty() && supports ("details"))) continue;
        if (! direct)
            name = (artist ? I18n::tr ("library.findArtistPrefix") : I18n::tr ("library.searchAlbumPrefix")) + name;
        else if (targets.size() == 1)
            name = (artist ? I18n::tr ("library.viewArtistPrefix") : I18n::tr ("library.viewAlbumPrefix")) + name;
        else if (std::count_if (targets.begin(), targets.end(), [&] (const auto& other)
                 { return other.name.equalsIgnoreCase (target.name); }) > 1)
            name += " (" + target.id + ")";
        items.add (destination, nested ? "" : artist ? "artist" : "album", name, [artist, direct, target, trackId] (auto& panel)
        {
            if (artist) panel.openArtist (target, trackId);
            else if (! direct) panel.searchCatalog (target.name, songsOnly);
            else panel.openAlbum (target.id);
        }, true, scope);
    }
    if (nested && choices.getNumItems() > 0)
        SkinMenu::subMenu (menu, "artist", I18n::tr ("library.viewArtist"), choices);
}

void OnlineMusicPanel::openArtist (const CatalogEntityRef& artist, const juce::String& trackId)
{
    if (! choice()) return;
    const bool direct = artist.id.isNotEmpty() && supports ("artist");
    if (direct && displayedPage && displayedPage->action == "artist" && displayedPage->entityId == artist.id)
    {
        showArtistSection (false);
        return;
    }
    actionFeedback.clear();
    selectCollectionRow ({});
    if (direct) sources.artist (sourceId, providerId, artist.id);
    else sources.artistByName (artist.name, trackId);
    refresh();
}
void OnlineMusicPanel::openAlbum (const juce::String& albumId)
{
    if (! choice() || albumId.isEmpty()
        || (displayedPage && displayedPage->action == "album" && displayedPage->entityId == albumId)) return;
    actionFeedback.clear();
    selectCollectionRow ({});
    sources.album (sourceId, providerId, albumId);
    refresh();
}
void OnlineMusicPanel::showArtistSection (bool albums)
{
    if (! pageIsCurrent() || displayedPage->action != "artist" || displayedPage->entityId.isEmpty()
        || showingArtistAlbums() == albums) return;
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
    actionFeedback.clear();
    const auto result = sources.useTracks (rows, action);
    if (result.wasOk() && onNotice)
    {
        if (action == CatalogTrackAction::playNext) onNotice (I18n::tr ("library.playingNext"));
        else if (action == CatalogTrackAction::library) onNotice (I18n::tr ("library.addedToLibrary"));
        else if (action == CatalogTrackAction::favourite) onNotice (I18n::tr ("library.addedToFavourites"));
        else if (action == CatalogTrackAction::enqueue) onNotice (I18n::tr ("library.addedToQueue"));
    }
    updateActions();
}

bool OnlineMusicPanel::isCollection() const
{
    return displayedPage && (displayedPage->action == "playlist" || displayedPage->action == "album");
}

void OnlineMusicPanel::playCollection (bool shuffled, int startRow)
{
    if (! pageIsCurrent()) return;
    actionFeedback.clear();
    sources.playCollection (shuffled, startRow);
    updateActions();
}

void OnlineMusicPanel::playFromRow (int row)
{
    if (! pageIsCurrent() || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return;
    if (isCollection())
    {
        playCollection (controller.getPlaylist().isShuffleEnabled(), row);
        return;
    }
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
    actionFeedback.clear();
    const auto result = sources.useTracks (rows, CatalogTrackAction::library, playlistId);
    if (result.wasOk() && onNotice)
    {
        const auto* saved = controller.getLibrary().getPlaylist (playlistId);
        onNotice (saved ? I18n::tr ("library.addedToPrefix") + saved->displayName() : I18n::tr ("library.addedToPlaylist"));
    }
    updateActions();
}

void OnlineMusicPanel::addSelectionToNewPlaylist()
{
    if (selectedRows().empty()) return;
    const auto created = controller.createSavedPlaylist (I18n::tr ("library.newPlaylist"));
    if (created.isEmpty()) return;
    addSelectionToPlaylist (created);
}

void OnlineMusicPanel::MenuActions::add (juce::PopupMenu& menu, juce::StringRef glyph, juce::String text, Callback invoke,
                                          bool enabled, Scope scope, bool ticked)
{
    actions.push_back ({ scope, std::move (invoke) });
    SkinMenu::add (menu, glyph, static_cast<int> (actions.size()), std::move (text), enabled, ticked);
}

void OnlineMusicPanel::addPlaylistMenuItems (juce::PopupMenu& menu, MenuActions& items) const
{
    for (const auto& saved : controller.getLibrary().getPlaylists())
        if (! saved.smartRules)
            items.add (menu, "", saved.name, [id = saved.id] (auto& panel) { panel.addSelectionToPlaylist (id); });
    if (menu.getNumItems() > 0) menu.addSeparator();
    items.add (menu, "playlistAdd", I18n::tr ("library.newPlaylistAction"), [] (auto& panel) { panel.addSelectionToNewPlaylist(); });
}

void OnlineMusicPanel::addTrackMenuItems (juce::PopupMenu& menu, bool includeDirectButtons, MenuActions& items) const
{
    if (results.getNumSelectedRows() == 0) return;
    const auto includePlayback = includeDirectButtons || ! play.isVisible();
    if (includePlayback)
        items.add (menu, "play", play.getTitle(), [] (auto& panel) { if (panel.play.isEnabled()) panel.play.onClick(); }, play.isEnabled());
    items.add (menu, "playNext", I18n::tr ("library.playNext"), [] (auto& panel) { panel.playSelection (CatalogTrackAction::playNext); });
    if (includePlayback)
        items.add (menu, "queue", enqueue.getButtonText(), [] (auto& panel) { if (panel.enqueue.isEnabled()) panel.enqueue.onClick(); }, enqueue.isEnabled());
    menu.addSeparator();
    items.add (menu, "libraryAdd", I18n::tr ("library.addToLibrary"), [] (auto& panel) { panel.playSelection (CatalogTrackAction::library); });
    items.add (menu, "favourite", I18n::tr ("library.addToFavourites"), [] (auto& panel) { panel.playSelection (CatalogTrackAction::favourite); });
    juce::PopupMenu playlists;
    addPlaylistMenuItems (playlists, items);
    SkinMenu::subMenu (menu, "playlistAdd", I18n::tr ("library.addToPlaylist"), playlists);

    if (const auto* item = selectedCatalogTrack())
    {
        menu.addSeparator();
        addEntityActions (menu, items, true, artistTargets (item->artistRefs, item->track.artistNames()), true, item->track.source.itemId);
        addEntityActions (menu, items, false, { item->albumRef.value_or (CatalogEntityRef { {}, item->track.album }) }, true);
    }

    if (link.isEnabled())
    {
        menu.addSeparator();
        items.add (menu, "externalLink", link.getButtonText(), [] (auto& panel) { if (panel.link.isEnabled()) panel.link.onClick(); });
    }
}

void OnlineMusicPanel::showMenu (juce::PopupMenu& menu, const juce::PopupMenu::Options& options, MenuActions items)
{
    SkinMenu::show (std::move (menu), options,
        [safe = juce::Component::SafePointer<OnlineMusicPanel> (this), generation = displayedGeneration,
         source = sourceId, catalog = providerId, personal = personalCollections,
         selection = results.getSelectedRows(), fromCompact = options.getTargetComponent() == &more,
         actions = std::move (items.actions)] (int id)
        {
            if (! safe || ! safe->isShowing() || (fromCompact && ! safe->more.isShowing())
                || source != safe->sourceId || catalog != safe->providerId || personal != safe->personalCollections
                || id <= 0 || static_cast<size_t> (id) > actions.size()) return;
            const auto& action = actions[static_cast<size_t> (id - 1)];
            if (action.scope != MenuActions::Scope::panel && (! safe->pageIsCurrent() || safe->displayedGeneration != generation)) return;
            if (action.scope == MenuActions::Scope::selection
                && (! safe->results.isShowing() || safe->results.getSelectedRows() != selection)) return;
            action.invoke (*safe);
        });
}

void OnlineMusicPanel::showAddToPlaylistMenu (juce::Button& anchor)
{
    if (! pageIsCurrent() || results.getNumSelectedRows() <= 0) return;
    juce::PopupMenu menu;
    MenuActions items;
    addPlaylistMenuItems (menu, items);
    showMenu (menu, juce::PopupMenu::Options().withTargetComponent (&anchor), std::move (items));
}

void OnlineMusicPanel::showRowContextMenu (int row, juce::Point<int> screenPosition)
{
    if (! pageIsCurrent() || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return;
    juce::PopupMenu menu;
    MenuActions items;
    addTrackMenuItems (menu, true, items);
    showMenu (menu, juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea ({ screenPosition.x, screenPosition.y, 1, 1 }), std::move (items));
}

void OnlineMusicPanel::showCompactActions()
{
    juce::PopupMenu menu;
    MenuActions items;
    if (pageIsCurrent())
    {
        const auto albumsMode = showingArtistAlbums();
        if (isCollection() && ! playAll.isVisible())
        {
            items.add (menu, "play", playAll.getButtonText(), [] (auto& panel) { panel.playAll.onClick(); },
                       playAll.isEnabled(), MenuActions::Scope::page);
            items.add (menu, "shuffle", shuffleAll.getButtonText(), [] (auto& panel) { panel.playCollection (true); },
                       shuffleAll.isEnabled(), MenuActions::Scope::page);
        }
        if (displayedPage->action == "artist" && displayedPage->entityId.isNotEmpty() && (! artistSongs.isVisible() || ! artistAlbumsTab.isVisible()))
        {
            if (menu.getNumItems() > 0) menu.addSeparator();
            items.add (menu, "song", I18n::tr ("library.showArtistSongs"), [] (auto& panel) { panel.showArtistSection (false); },
                true, MenuActions::Scope::page, ! albumsMode);
            items.add (menu, "album", I18n::tr ("library.showArtistAlbums"), [] (auto& panel) { panel.showArtistSection (true); },
                true, MenuActions::Scope::page, albumsMode);
        }
        if (displayedPage->action == "album" && ((! displayedPage->artistRefs.empty() && supports ("artist")) || (! displayedPage->artists.isEmpty() && supports ("search"))))
        {
            if (menu.getNumItems() > 0) menu.addSeparator();
            const auto targets = artistTargets (displayedPage->artistRefs, displayedPage->artists);
            if (targets.size() == 1)
                items.add (menu, "artist", I18n::tr ("library.viewAlbumArtistPrefix") + targets.front().name,
                    [target = targets.front()] (auto& panel) { panel.openArtist (target); }, true, MenuActions::Scope::page);
            else
            {
                juce::PopupMenu artists;
                addEntityActions (artists, items, true, targets, false);
                SkinMenu::subMenu (menu, "artist", I18n::tr ("library.viewAlbumArtist"), artists);
            }
        }
        if (displayedPage->action == "playlist")
        {
            if (! save.isVisible())
                items.add (menu, "bookmark", save.getButtonText(), [] (auto& panel) { if (panel.save.isEnabled()) panel.save.onClick(); },
                    save.isEnabled(), MenuActions::Scope::page);
            if (! update.isVisible() && ! matchingPlaylists.isEmpty())
                items.add (menu, "reload", update.getButtonText(), [] (auto& panel) { if (panel.update.isEnabled()) panel.updatePlaylist (panel.more); },
                    update.isEnabled(), MenuActions::Scope::page);
        }
        const auto selected = results.getNumSelectedRows();
        if (results.isVisible() && selected > 0)
        {
            if (menu.getNumItems() > 0) menu.addSeparator();
            menu.addSectionHeader (selected == 1 ? I18n::tr ("library.selectedTrack") : I18n::format ("library.tracksSelectedCount", {{ "count", juce::String (selected) }}));
            addTrackMenuItems (menu, false, items);
        }
    }
    if (menu.getNumItems() > 0) menu.addSeparator();
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    juce::PopupMenu account;
    addAccountMenuItems (account, items);
    if (account.getNumItems() > 0) SkinMenu::subMenu (menu, "artist", I18n::tr ("library.account"), account);
   #endif
    items.add (menu, "settings", manage.getButtonText(), [] (auto& panel) { if (panel.onManageSources) panel.onManageSources (false); },
        true, MenuActions::Scope::panel);
    showMenu (menu, juce::PopupMenu::Options().withTargetComponent (&more), std::move (items));
}

void OnlineMusicPanel::savePlaylist (const juce::String& id)
{
    if (! pageIsCurrent()) return;
    const auto safe = juce::Component::SafePointer<OnlineMusicPanel> (this);
    const auto completed = [safe] (const auto& message, bool failed)
    {
        if (safe && ! failed && safe->onNotice) safe->onNotice (message);
    };
    if (id.isEmpty()) { sources.importPlaylist ({}, completed); return; }
    if (const auto* playlist = controller.getLibrary().getPlaylist (id))
        PlaylistUpdateMenu::show (update.isShowing() ? update : more, playlist->displayName(),
            [safe, id, completed, page = displayedPage, entries = playlist->entries] (bool keepCopy)
            {
                if (! safe || ! safe->pageIsCurrent() || page != safe->displayedPage) return;
                const auto* target = safe->controller.getLibrary().getPlaylist (id);
                if (target && target->entries == entries) safe->sources.importPlaylist (id, completed, keepCopy);
            });
}
void OnlineMusicPanel::updatePlaylist (juce::Button& anchor)
{
    if (! pageIsCurrent()) return;
    if (matchingPlaylists.size() == 1) { savePlaylist (matchingPlaylists[0]); return; }
    juce::PopupMenu menu;
    MenuActions items;
    for (const auto& id : matchingPlaylists)
        if (const auto* p = controller.getLibrary().getPlaylist (id))
            items.add (menu, "", p->name, [id] (auto& panel) { panel.savePlaylist (id); }, true, MenuActions::Scope::page);
    showMenu (menu, juce::PopupMenu::Options().withTargetComponent (&anchor), std::move (items));
}
void OnlineMusicPanel::updateActions (LayoutScope layoutScope)
{
    const auto& v = sources.view();
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    if (personalCollections && (accountPrompt() || (! displayedCollections && ! displayedPage)))
    {
        showingAccountSetup = true;
        updateAccountSetup();
        return;
    }
    if (showingAccountSetup)
    {
        showingAccountSetup = false;
        qrBounds = {};
        link.setButtonText (I18n::tr ("library.openSourceLink"));
        link.setTitle (link.getButtonText());
        link.setTooltip (link.getTitle());
        collectionStatus.setTitle (I18n::tr ("library.collectionStatus"));
        artistAlbumsStatus.setTitle (I18n::tr ("library.artistAlbumsStatus"));
        collectionKind.setEnabled (true);
    }
   #endif
    const auto* cat = OnlineMusicCatalog::selected (v.configuration, providerId, false);
    const auto* playback = OnlineMusicCatalog::selected (v.configuration, providerId, true);
    const auto usablePlayback = OnlineMusicCatalog::canPlay (v.configuration, providerId);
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
        emptyHeading = I18n::tr ("library.enableACatalogueExtension");
        guidance = I18n::tr ("library.enableCatalogueHint");
    }
    else if (enabledPlayback)
    {
        emptyHeading = I18n::tr ("library.playbackSourcesAreEnabled");
        guidance = I18n::tr ("library.catalogueSearchHint");
    }
    else
    {
        emptyHeading = v.configuration.importedSources.empty() ? I18n::tr ("library.addAnOnlineCatalogue") : I18n::tr ("library.addACatalogueExtension");
        guidance = I18n::tr ("library.emptyCatalogueHint");
    }
    emptyGuidance.setText (guidance, juce::dontSendNotification);
    emptyGuidance.setTooltip (guidance);
    emptyGuidance.setVisible (! populated);
    for (auto* c : std::initializer_list<juce::Component*> { &provider, &history, &previous, &next })
        c->setVisible (populated);
    import.setVisible (! populated);
    const auto ready = query.getText().trim().isNotEmpty() && ! v.busy;
    const bool searchable = allowed ("search");
    // A public browse-only provider can still revisit a previous search
    // from the keyboard, including results from a different provider.
    query.setVisible (populated && (searchable || ! personalCollections));
    query.setReadOnly (! searchable);
    search.setVisible (query.isVisible());
    search.setEnabled (ready && searchable);
    const auto& p = displayedPage;
    const auto albumsMode = showingArtistAlbums();
    const bool grouped = showingSearchEntities();
    bool offerPlaylists = false;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    offerPlaylists = ! p && ! personalCollections && ! websiteMode && serviceHost.isNotEmpty();
    reviseSearch.setButtonText (offerPlaylists ? I18n::tr ("library.myPlaylists") : I18n::tr ("library.changeSearch"));
    reviseSearch.setTitle (reviseSearch.getButtonText());
    reviseSearch.setTooltip (offerPlaylists ? I18n::tr ("library.loadYourPlaylistsOrSignInToPrefix") + serviceHost
                                            : I18n::tr ("library.editThisSearchToFindDifferentResults"));
    reviseSearch.setEnabled (! v.busy);
   #endif
    reviseSearch.setVisible (offerPlaylists || (populated && ! v.busy && v.error.isEmpty() && pageIsCurrent()
        && p && p->action == "search" && (grouped ? focusedEntities().getNumRows() == 0 : p->items.empty()
            && (! mixedSearch() || (searchArtists.getNumRows() == 0 && searchAlbums.getNumRows() == 0)))));

    results.setVisible (populated && ! albumsMode && ! grouped);
    const bool albumPage = p && p->action == "album";
    if (albumPage)
    {
        juce::StringArray names;
        for (const auto& target : artistTargets (p->artistRefs, p->artists)) names.addIfNotAlreadyThere (target.name);
        const auto credit = names.joinIntoString (", ");
        albumArtist.setButtonText (credit);
        albumArtist.setTitle (I18n::tr ("library.viewArtistPrefix") + credit);
        albumArtist.setTooltip (albumArtist.getTitle());
        albumArtist.setEnabled (! v.busy);
    }
    moreArtistAlbums.setVisible (albumsMode && displayedArtistAlbums && displayedArtistAlbums->nextCursor.isNotEmpty());
    moreArtistAlbums.setEnabled (! v.busy);
    navigateBackButton.setVisible (populated && ! titleBar);
    navigateForwardButton.setVisible (populated && ! externalForward);
    navigateBackButton.setEnabled (v.canNavigateBack);
    navigateForwardButton.setEnabled (v.canNavigateForward);
    navigateBackButton.setTooltip (v.canNavigateBack ? I18n::tr ("library.backToPrefix") + sources.navigationTitle (false) : I18n::tr ("library.noPreviousOnlineView"));
    navigateForwardButton.setTooltip (v.canNavigateForward ? I18n::tr ("library.forwardToPrefix") + sources.navigationTitle (true) : I18n::tr ("library.noForwardHistory"));
    artistSongs.setToggleState (! albumsMode, juce::dontSendNotification);
    artistAlbumsTab.setToggleState (albumsMode, juce::dontSendNotification);
    artistSongs.setEnabled (! v.busy);
    artistAlbumsTab.setEnabled (! v.busy);
    const auto* selected = results.isVisible() ? selectedTrack() : nullptr;
    const int selectedCount = results.isVisible() && pageIsCurrent() ? results.getNumSelectedRows() : 0;
    const auto hasSelection = selectedCount > 0;
    play.setTitle (selectedCount > 1 ? I18n::format ("library.playSelectedCount", {{ "count", juce::String (selectedCount) }}) : I18n::tr ("library.playSelectedTrack"));
    play.setTooltip (! usablePlayback ? I18n::tr ("library.chooseExtensionPlayback")
                     : selectedCount > 1 ? play.getTitle() + I18n::tr ("library.playSelectionHint") : play.getTitle());
    play.setEnabled (hasSelection && usablePlayback);
    const bool canPlayAll = isCollection() && pageIsCurrent() && ! p->items.empty() && usablePlayback;
    playAll.setEnabled (canPlayAll);
    shuffleAll.setEnabled (canPlayAll);
    playAll.setTooltip (usablePlayback ? I18n::tr ("library.playCurrentMode") : I18n::tr ("library.chooseAPlaybackSourceInMusicSources"));
    shuffleAll.setTooltip (usablePlayback ? I18n::tr ("library.playAllTracksInRandomOrder") : playAll.getTooltip());
    enqueue.setEnabled (hasSelection);
    addToPlaylist.setEnabled (hasSelection);
    link.setEnabled (selected && selected->externalUrl.isNotEmpty());
    previous.setEnabled (p && ! albumsMode && v.canGoBack && ! v.busy);
    next.setEnabled (p && ! albumsMode && p->nextCursor.isNotEmpty() && ! v.busy && ! v.appending);
    manage.setVisible (! populated);
    save.setButtonText (matchingPlaylists.isEmpty() ? I18n::tr ("library.savePlaylist") : I18n::tr ("library.saveACopy"));
    save.setTitle (save.getButtonText());
    save.setEnabled (pageIsCurrent()); update.setEnabled (pageIsCurrent());
    const bool browsable = allowed ("collections") && ! sidebarHidden;
    for (auto* c : std::initializer_list<juce::Component*> { &collectionKind, &collectionList,
        &collectionStatus, &reloadCollections }) c->setVisible (browsable);
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    const bool pending = personalCollections && sources.accountRequestPending();
    reloadCollections.setEnabled (! v.busy || pending);
    reloadCollections.setButtonText (pending ? I18n::tr ("library.cancel") : I18n::tr ("library.refresh"));
    reloadCollections.setTitle (pending ? I18n::tr ("library.cancelLoadingPlaylists") : I18n::tr ("library.refreshCollections"));
    reloadCollections.setTooltip (personalCollections && websiteMode ? I18n::tr ("library.updatePlaylistsFromPrefix") + serviceHost
        : pending ? I18n::tr ("library.cancelLoadingPlaylists") : personalCollections
        ? I18n::tr ("library.refreshMyPlaylists") : I18n::tr ("library.refreshCollectionsHint"));
    collectionKind.setEnabled (serviceHost.isEmpty() || ! v.busy || pending);
   #else
    reloadCollections.setEnabled (! v.busy);
   #endif
    const bool failedAppend = browsable && displayedCollections && v.collectionAppendError.isNotEmpty();
    retryCollections.setVisible (failedAppend);
    retryCollections.setEnabled (! v.busy && ! v.appending);
    retryCollections.setTooltip (I18n::mediaError (v.collectionAppendError));
    const auto collectionMessage = failedAppend ? I18n::tr ("library.couldNotLoadMore") : v.busy ? "" : ! displayedCollections ? I18n::tr ("library.refreshToLoadCollections")
        : collectionList.getNumRowsInTree() == 0 && displayedCollections->nextCursor.isNotEmpty() ? I18n::tr ("library.loadingCollectionsAction")
        : personalCollections && displayedCollections->items.empty() ? I18n::tr ("library.noPlaylistsMessage")
        : collectionList.getNumRowsInTree() == 0 ? I18n::tr ("library.noCollectionsInThisCategoryMessage") : "";
    collectionStatus.setText (collectionMessage, juce::dontSendNotification);
    const auto albumsMessage = ! albumsMode || v.busy ? juce::String {}
        : ! displayedArtistAlbums ? I18n::tr ("library.noAlbumsLoadedMessage")
        : displayedArtistAlbums->items.empty() ? I18n::tr ("library.noAlbumsAvailableMessage") : juce::String {};
    artistAlbumsStatus.setText (albumsMessage, juce::dontSendNotification);
    if (v.error.isNotEmpty() || v.busy)
        actionFeedback.clear();
    const auto& historyError = sources.searchHistory().storageError();
    auto message = v.error.isNotEmpty() ? I18n::mediaError (v.error)
        : v.busy && isCollection() && v.processed > 0 ? I18n::tr ("library.loadingTracksPrefix") + juce::String (v.processed)
        : v.busy ? (v.searchingQuery.isNotEmpty() ? I18n::tr ("library.searchingAction") : I18n::tr ("library.loadingAction"))
        : historyError.isNotEmpty() ? I18n::diagnostic (historyError) : actionFeedback.isNotEmpty() ? I18n::tr (actionFeedback) : juce::String {};
    if (message.isEmpty() && personalCollections && displayedCollections)
        message = I18n::mediaError (displayedCollections->accountWarning);
    if (message.isEmpty())
    {
        if (! populated) message = emptyHeading;
        else if (! cat) message = I18n::tr ("library.chooseACatalogueProviderMessage");
        else if (albumsMode)
        {
            if (displayedArtistAlbums)
            {
                const auto count = static_cast<int> (displayedArtistAlbums->items.size());
                const auto total = displayedArtistAlbums->total.value_or (count);
                message = I18n::libraryAlbumCount (total);
            }
        }
        else if (p && p->action == "search" && reviseSearch.isVisible()) message = I18n::format ("library.noResultsForQuery", {{ "query", p->input }});
        else if (grouped)
        {
            const auto count = focusedEntities().getNumRows();
            const bool artists = p->searchGroup == artistsOnly;
            message = artists ? I18n::libraryArtistCount (count) : I18n::libraryAlbumCount (count);
            if (! (artists ? p->artistResultsProvided : p->albumResultsProvided))
                message += I18n::tr ("library.fromMatchingSongsSuffix");
        }
        else if (p)
        {
            juce::StringArray details;
            if (p->action == "album")
            {
                if (! p->artists.isEmpty() && (p->artistRefs.empty() || ! allowed ("artist")) && ! allowed ("search"))
                    details.add (p->artists.joinIntoString (", "));
                if (p->year > 0) details.add (juce::String (p->year));
            }
            const auto count = p->total.value_or (static_cast<juce::int64> (p->items.size()));
            details.add (! p->total && (v.canGoBack || p->nextCursor.isNotEmpty())
                             ? loadedSongCount (count)
                             : juce::String (count) + I18n::tr (count == 1 ? "library.songSuffix" : "library.songsSuffix"));
            message = details.joinIntoString (juce::String::fromUTF8 (" · "));
        }
        else if (personalCollections) message = I18n::tr ("library.chooseAPlaylistMessage");
        else if (browsable) message = I18n::tr ("library.chooseACollectionMessage");
        else message = I18n::tr ("library.searchTheCatalogueMessage");
        if (p && p->action == "artistTracks")
            message += I18n::tr ("library.matchingThisCreditSuffix");
        if (p && p->searchScope != CatalogPage::SearchScope::catalogue)
        {
            const auto scope = p->searchScope == CatalogPage::SearchScope::artist ? I18n::tr ("library.artistTracks")
                             : p->searchScope == CatalogPage::SearchScope::album ? I18n::tr ("library.albumTracks") : I18n::tr ("library.suggestions");
            message = juce::String (scope) + juce::String::fromUTF8 (" · ") + message;
        }
        if ((hasSelection || isCollection()) && ! usablePlayback)
            message += playback && playback->protocol == MusicSourceProtocol::lxDesktop
                ? I18n::tr ("library.onlineNeedsLxDetails")
                : I18n::tr ("library.chooseAPlaybackSourceSuffixMessage");
    }
    auto heading = p ? (p->action == "search" ? p->input : p->name) : I18n::tr ("library.browseMusic");
    if (p && p->action == "playlist")
        heading = collectionTitle (p->playlistId, heading, personalCollections || p->accountBinding.isNotEmpty());
    if (p && p->action == "artistChoices") heading = I18n::tr ("library.chooseAnArtist");
    if (p && p->action == "search" && p->searchGroup != allResults)
        heading = juce::String (typeName (p->searchGroup)) + juce::String::fromUTF8 (" · ") + heading;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    if (! p && personalCollections)
    {
        heading = I18n::tr ("library.myPlaylists");
        if (displayedCollections && displayedCollections->accountName.isNotEmpty())
            heading = displayedCollections->accountName + juce::String::fromUTF8 (" · ") + heading;
    }
   #endif
    if (p && heading.isEmpty()) heading = p->action == "playlist" ? I18n::tr ("library.playlist") : p->isArtist() ? I18n::tr ("library.artist") : I18n::tr ("library.album");
    resultsHeading.setText (heading, juce::dontSendNotification);
    resultsHeading.setTooltip (resultsHeading.getText());
    resultsHeading.setVisible (populated && resultsHeading.getText().isNotEmpty());
    if (p && ! albumsMode && ! v.busy && v.error.isEmpty())
    {
        if (v.appendError.isNotEmpty()) message = I18n::mediaError (v.appendError);
        else if (v.appendLimitReached) message = I18n::tr ("library.collectionLimitReached");
        else if (v.appending) message += I18n::tr ("library.loadingMoreActionSuffix");
        else if (p->nextCursor.isNotEmpty() && p->total && ! grouped && actionFeedback.isEmpty())
            message += juce::String::fromUTF8 (" · ") + loadedSongCount (static_cast<juce::int64> (p->items.size()));
    }
    status.setText (message, juce::dontSendNotification);
    status.setTooltip (message);
    next.setTitle (v.appendLimitReached ? I18n::tr ("library.continueWithNextSet") : I18n::tr ("library.retryLoadingTracks"));
    next.setTooltip (next.getTitle());
    pagePosition.setText (v.appendLimitReached ? I18n::tr ("library.more") : I18n::tr ("library.retry"), juce::dontSendNotification);
    layoutControls (layoutScope);
}
void OnlineMusicPanel::browseCollections (bool loadMore)
{
    if (! choice()) return;
    if (! loadMore) actionFeedback.clear();
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    if (personalCollections) sources.accountPlaylists (sourceId, providerId, loadMore);
    else
   #endif
        sources.collections (sourceId, providerId, loadMore);
    refresh();
}

#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
const MusicAccountPrompt* OnlineMusicPanel::accountPrompt() const
{
    const auto& prompt = sources.view().accountPrompt;
    return prompt && prompt->sourceId == sourceId && prompt->provider == providerId ? &*prompt : nullptr;
}

void OnlineMusicPanel::switchCollectionScope (bool personal)
{
    if (! choice() || serviceHost.isEmpty() || (sources.view().busy && ! sources.accountRequestPending())) return;
    actionFeedback.clear();
    if (personal) sources.accountPlaylists (sourceId, providerId);
    else sources.collections (sourceId, providerId);
    refresh();
}

void OnlineMusicPanel::addAccountMenuItems (juce::PopupMenu& menu, MenuActions& items)
{
    if (serviceHost.isEmpty() || sources.view().busy) return;
    constexpr auto scope = MenuActions::Scope::panel;
    const auto switchAccount = I18n::tr ("library.switchAccountAction");
    if (websiteMode)
    {
        const auto open = [] (OnlineMusicPanel& panel, bool change, bool manual)
        {
            if (! panel.personalCollections) panel.switchCollectionScope (true);
            panel.openPlaylistWebsite (change, manual);
        };
        items.add (menu, websiteConnected ? "reload" : "login", websiteConnected ? I18n::tr ("library.refreshMyPlaylists") : I18n::tr ("library.signInToPrefix") + serviceHost,
            [open] (auto& panel) { open (panel, false, false); }, true, scope);
        items.add (menu, "externalLink", I18n::tr ("library.browseWebsiteAction"), [open] (auto& panel) { open (panel, false, true); }, true, scope);
        if (websiteConnected || (personalCollections && displayedCollections))
        {
            menu.addSeparator();
            if (websiteConnected)
                items.add (menu, "replace", switchAccount, [open] (auto& panel) { open (panel, true, false); }, true, scope);
            juce::PopupMenu confirm;
            items.add (confirm, "unlink", I18n::tr ("library.removeLocalAccessToPrefix") + serviceHost, [] (auto& panel)
            {
                if (! panel.personalCollections) panel.switchCollectionScope (true);
                panel.sources.disconnectAccount (panel.sourceId, panel.providerId);
                panel.refresh();
            }, true, scope);
            SkinMenu::subMenu (menu, websiteConnected ? "logout" : "unlink", websiteConnected ? I18n::tr ("library.signOut") : I18n::tr ("library.clearPlaylistLinks"), confirm);
        }
        return;
    }
    if (personalCollections)
    {
        if (displayedCollections && displayedCollections->accountName.isNotEmpty())
            menu.addSectionHeader (displayedCollections->accountName);
        if (! showingAccountSetup)
            items.add (menu, displayedCollections ? "replace" : "login", displayedCollections ? switchAccount : I18n::tr ("library.signIn"), [] (auto& panel)
            {
                panel.sources.connectAccount (panel.sourceId, panel.providerId);
                panel.refresh();
            }, true, scope);
        juce::PopupMenu confirm;
        items.add (confirm, "unlink", I18n::tr ("library.disconnectFromPrefix") + serviceHost, [] (auto& panel)
        {
            panel.sources.disconnectAccount (panel.sourceId, panel.providerId);
            panel.refresh();
        }, true, scope);
        SkinMenu::subMenu (menu, "unlink", I18n::tr ("library.disconnectAccount"), confirm);
    }
}

void OnlineMusicPanel::updateAccountSetup()
{
    const auto& view = sources.view();
    const auto* prompt = accountPrompt();
    const bool pending = sources.accountRequestPending();
    if (titleBar)
    {
        query.setVisible (false);
        history.setVisible (false);
        search.setVisible (false);
        navigateForwardButton.setVisible (false);
        provider.setVisible (true);
    }
    for (auto* c : getChildren())
        c->setVisible (c == &provider || c == &collectionKind || c == &more || c == &resultsHeading
                       || c == &status || c == &emptyGuidance || c == &reviseSearch);
    collectionKind.setEnabled (! view.busy || pending);
    reloadCollections.setVisible (! websiteMode);
    reloadCollections.setEnabled (! view.busy);
    reloadCollections.setButtonText (I18n::tr ("library.refresh"));
    reloadCollections.setTitle (I18n::tr ("library.refreshCollections"));
    reloadCollections.setTooltip (I18n::tr ("library.retryLoadingMyPlaylists"));
    reviseSearch.setEnabled (! view.busy || pending);
    reviseSearch.setButtonText (pending ? I18n::tr ("library.cancel") : I18n::tr ("library.signIn"));
    reviseSearch.setTitle (reviseSearch.getButtonText());
    reviseSearch.setTooltip (pending ? I18n::tr ("library.cancelThisRequest") : websiteMode ? I18n::tr ("library.signInOnPrefix") + serviceHost
                                                                          : I18n::tr ("library.requestASignInCodeFromPrefix") + serviceHost);
    link.setVisible (prompt != nullptr);
    link.setEnabled (prompt && ! prompt->scanned);
    link.setButtonText (I18n::tr ("library.openPage"));
    link.setTitle (I18n::tr ("library.openSignInPage"));
    link.setTooltip (I18n::tr ("library.openTheVerificationPageAtPrefix") + serviceHost);
    const auto address = prompt ? prompt->url.upToFirstOccurrenceOf ("?", false, false)
                                         .upToFirstOccurrenceOf ("#", false, false) : serviceHost;
    status.setText (address, juce::dontSendNotification);
    status.setTooltip (address);
    collectionStatus.setTitle (I18n::tr ("library.verificationCode"));
    collectionStatus.setVisible (prompt && prompt->code.isNotEmpty());
    collectionStatus.setText (prompt ? prompt->code : juce::String {}, juce::dontSendNotification);
    artistAlbumsStatus.setTitle (I18n::tr ("library.signInStatus"));
    artistAlbumsStatus.setVisible (prompt != nullptr);
    juce::String message = pending ? I18n::tr ("library.connectingAction") : view.error.isNotEmpty() ? I18n::mediaError (view.error)
        : view.message.isNotEmpty() ? I18n::mediaError (view.message) : I18n::tr ("library.signInToLoadYourPlaylistsMessage");
    if (websiteMode && ! pending && view.error.isEmpty()) message = I18n::tr ("library.signInToSeeYourPlaylistsOnThisMessage");
    if (prompt)
    {
        const auto seconds = prompt->expiresIn;
        message = prompt->scanned ? I18n::tr ("library.reviewTheRequestedPermissionsMessage")
                                  : prompt->code.isNotEmpty() ? I18n::tr ("library.checkTheSiteAndCodeFirstMessage") : I18n::tr ("library.checkTheSiteBeforeApprovingMessage");
        const auto duration = seconds % 60 == 0 ? juce::String (seconds / 60) + I18n::tr ("library.minSuffix") : juce::String (seconds) + I18n::tr ("library.sSuffix");
        artistAlbumsStatus.setText (prompt->scanned ? I18n::tr ("library.codeScanned")
            : I18n::tr ("library.waitingForApprovalValidForPrefix") + duration, juce::dontSendNotification);
    }
    emptyGuidance.setText (message, juce::dontSendNotification);
    emptyGuidance.setTooltip (message);
    resized();
}

void OnlineMusicPanel::layoutAccountSetup (juce::Rectangle<int> area, int gap)
{
    auto header = area.removeFromTop (32);
    if (! titleBar) regions.toolbar = header;
    placeSourceActions (adapter, header, gap, { &more }, true);
    header.removeFromRight (gap);
    if (reloadCollections.isVisible())
    {
        placeSourceActions (adapter, header, gap, { &reloadCollections }, true);
        header.removeFromRight (gap);
    }
    const int scopeWidth = juce::jmin (156, (header.getWidth() - gap) / 2);
    if (! titleBar)
    {
        provider.setBounds (header.removeFromLeft (juce::jmin (240, header.getWidth() - gap - scopeWidth)));
        header.removeFromLeft (gap);
    }
    collectionKind.setBounds (header.removeFromLeft (scopeWidth));
    area.removeFromTop (gap);
    int order = 1;
    for (auto* c : std::initializer_list<juce::Component*> { &provider, &collectionKind, &reloadCollections, &more, &link, &reviseSearch })
        if (c->isVisible()) c->setExplicitFocusOrder (order++);

    const auto* prompt = accountPrompt();
    const int spacing = length ("metrics.online.account.gap", juce::jmax (18, 3 * gap), 4, 48);
    const int sideLimit = length ("metrics.online.account.qrSize", 208, 128, 420);
    const int available = juce::jmax (0, juce::jmin (area.getHeight(), area.getWidth() - 210 - spacing));
    const auto modules = prompt ? prompt->qr.getWidth() : 0;
    const bool framed = adapter.hasSlotStyle (*this, SkinRenderTarget::onlineCatalog, "account.qrFrame");
    const int padding = juce::jmin (length ("metrics.online.account.qrPadding", framed ? 6 : 0, 0, 32),
                                    juce::jmax (0, (available - modules) / 2));
    const int maximum = juce::jmin (available - 2 * padding, juce::jmax (sideLimit, modules));
    const auto side = modules > 0 ? modules * (maximum / modules) : 0;
    const auto frame = side > 0 ? side + 2 * padding : 0;
    const auto qrWidth = frame > 0 ? frame + spacing : 0;
    resultsHeading.setText (prompt ? (prompt->scanned ? I18n::tr ("library.confirmOnYourPhone") : side > 0 ? I18n::tr ("library.scanToSignIn") : I18n::tr ("library.openTheSignInPage")) : I18n::tr ("library.myPlaylists"),
                            juce::dontSendNotification);
    resultsHeading.setTooltip (resultsHeading.getText());
    int textWidth = prompt ? 232 : 180;
    for (auto* label : { &status, &resultsHeading, &collectionStatus, &artistAlbumsStatus, &emptyGuidance })
    {
        if (! label->isVisible()) continue;
        SkinRenderContext context;
        context.bounds = context.contentBounds = { 0, 0, 360.0f, 28.0f };
        context.primaryText = label->getText();
        if (const auto style = adapter.textStyleFor (*label, SkinRenderTarget::label, context))
            textWidth = juce::jmax (textWidth, juce::GlyphArrangement::getStringWidthInt (style->font, context.primaryText) + gap);
    }
    const auto width = juce::jmin (area.getWidth(), qrWidth + textWidth);
    const auto height = juce::jmin (area.getHeight(), prompt ? (prompt->code.isNotEmpty() ? 180 : 144) : 126);
    auto text = area.withSizeKeepingCentre (width, height);
    regions.qrFrame = text.removeFromLeft (qrWidth).withWidth (frame).withSizeKeepingCentre (frame, frame);
    qrBounds = regions.qrFrame.withSizeKeepingCentre (side, side);
    regions.account = regions.qrFrame.getUnion (text);
    resultsHeading.setBounds (text.removeFromTop (26));
    status.setBounds (text.removeFromTop (20));
    if (prompt)
    {
        if (collectionStatus.isVisible())
            collectionStatus.setBounds (text.removeFromTop (juce::jlimit (0, 36, text.getHeight() - 72 - gap)));
        artistAlbumsStatus.setBounds (text.removeFromTop (20));
    }
    auto actions = text.removeFromBottom (32);
    text.removeFromBottom (gap);
    emptyGuidance.setBounds (text);
    if (prompt) placeSourceActions (adapter, actions, gap, { &link, &reviseSearch });
    else placeSourceActions (adapter, actions, gap, { &reviseSearch });
}

#endif

void OnlineMusicPanel::drawCover (juce::Graphics& g, juce::Rectangle<float> bounds,
                                  const juce::String& url, const char* glyph, const juce::File& preview)
{
    const auto size = bounds.getWidth() > 64 ? CatalogueThumbnails::Size::cover : CatalogueThumbnails::Size::row;
    const auto image = thumbnails.get (url, size, preview);
    const auto style = adapter.slotTextStyleFor (*this, SkinRenderTarget::onlineCatalog, "status", {});
    drawMusicThumbnail (g, adapter, *this, SkinRenderTarget::onlineCatalog, bounds, image, glyph,
                        style ? style->colour : findColour (juce::Label::textColourId));
}

void OnlineMusicPanel::paint (juce::Graphics& g)
{
    const auto target = SkinRenderTarget::onlineCatalog;
    adapter.drawCustomComponent (g, *this, target, {});
    const auto surface = [&] (const char* slot, juce::Rectangle<int> bounds)
    {
        paintSourceSurface (g, adapter, *this, target, slot, bounds);
    };
    surface ("toolbar.surface", regions.toolbar);
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    if (showingAccountSetup)
    {
        surface ("account.surface", regions.account);
        const auto* prompt = accountPrompt();
        if (! prompt || qrBounds.isEmpty()) return;
        surface ("account.qrFrame", regions.qrFrame);
        // The image includes the quiet zone. Draw it last, at an integer scale.
        g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality);
        g.drawImage (prompt->qr, qrBounds.toFloat());
        return;
    }
   #endif
    surface ("navigation.surface", regions.navigation);
    surface ("entity.surface", regions.entity);
    surface ("results.surface", regions.results);
    surface ("pagination.surface", regions.pagination);
    if (coverBounds.isEmpty() || ! displayedPage) return;
    auto url = displayedPage->artworkUrl;
    if (displayedPage->isArtist())
    {
        if (url.isEmpty() && displayedArtistAlbums) url = displayedArtistAlbums->artworkUrl;
        drawCover (g, coverBounds.toFloat(), url, "artist");
        return;
    }
    if (url.isEmpty() && displayedCollections && displayedPage->action == "playlist")
        for (const auto& item : displayedCollections->items)
            if (item.id == displayedPage->playlistId) { url = item.artworkUrl; break; }
    if (url.isEmpty() && ! displayedPage->items.empty())
        url = displayedPage->items.front().track.artworkUrl;
    drawCover (g, coverBounds.toFloat(), url, "album");
}

void OnlineMusicPanel::drawAlbumRow (juce::Graphics& g, juce::Component& list, int row, int width, int height, bool selected,
                                     const juce::String& title, const juce::String& detail, const juce::String& artwork,
                                     bool artist, bool hover, bool down, const juce::File& preview)
{
    auto text = juce::Rectangle<float> (static_cast<float> (width), static_cast<float> (height));
    const auto cover = takeMusicThumbnail (text, adapter, *this, SkinRenderTarget::onlineCatalog);
    if (detail.isNotEmpty()) text = text.reduced (0, juce::jmax (0.f, (text.getHeight() - 38.f) * .5f));
    const auto subtitle = detail.isEmpty() ? juce::Rectangle<float>() : text.removeFromBottom (text.getHeight() * .46f);
    adapter.drawListBoxRow (g, list, row, width, height, selected, title, detail, {},
                            JuceSkinAdapter::ListBoxRowGeometry { text, subtitle, {} }, hover, down);
    drawCover (g, cover, artwork, artist ? "artist" : "album", preview);
}

int OnlineMusicPanel::ArtistAlbumListModel::getNumRows()
{
    return owner.displayedArtistAlbums ? static_cast<int> (owner.displayedArtistAlbums->items.size()) : 0;
}

juce::String OnlineMusicPanel::ArtistAlbumListModel::getNameForRow (int row)
{
    if (! owner.displayedArtistAlbums || ! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& album = owner.displayedArtistAlbums->items[static_cast<size_t> (row)];
    const auto subtitle = albumSummary (album, owner.displayedArtistAlbums->name);
    return subtitle.isEmpty() ? album.name : album.name + ", " + subtitle;
}

void OnlineMusicPanel::ArtistAlbumListModel::paintListBoxItem (int row, juce::Graphics& graphics, int width, int height, bool selected)
{
    if (! owner.displayedArtistAlbums || ! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto& album = owner.displayedArtistAlbums->items[static_cast<size_t> (row)];
    const auto subtitle = albumSummary (album, owner.displayedArtistAlbums->name);
    owner.drawAlbumRow (graphics, owner.artistAlbumList, row, width, height, selected, album.name, subtitle, album.artworkUrl);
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
    owner.browseTargets (false, { { album.id, album.name } },
                         owner.artistAlbumList.localAreaToGlobal (owner.artistAlbumList.getRowPosition (row, true)));
}

juce::String OnlineMusicPanel::ArtistAlbumListModel::getTooltipForRow (int row)
{
    if (! owner.displayedArtistAlbums || ! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& album = owner.displayedArtistAlbums->items[static_cast<size_t> (row)];
    juce::StringArray lines { album.name };
    juce::StringArray meta;
    if (album.year > 0) meta.add (juce::String (album.year));
    if (album.trackCount)
        meta.add (I18n::libraryTrackCount (*album.trackCount));
    if (! meta.isEmpty()) lines.add (meta.joinIntoString (juce::String::fromUTF8 (" · ")));
    if (album.description.isNotEmpty()) lines.add (album.description);
    return lines.joinIntoString ("\n");
}

bool OnlineMusicPanel::DirectoryView::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::homeKey || (key == juce::KeyPress::downKey && ! getSelectedItem (0)))
    {
        for (int i = 0; i < getNumRowsInTree(); ++i)
            if (auto* item = getItemOnRow (i); item && item->canBeSelected())
            {
                getViewport()->setViewPosition (0, 0);
                item->setSelected (true, true);
                return true;
            }
    }
    return juce::TreeView::keyPressed (key);
}

struct OnlineMusicPanel::CollectionItem final : juce::TreeViewItem
{
    CollectionItem (OnlineMusicPanel& panel, const CatalogCollection& item, bool heading, int position)
        : owner (panel), id (heading ? juce::String {} : item.id), categoryKey (panel.collectionCategoryKey (item)),
          category (panel.collectionCategoryLabel (categoryKey)),
          title (heading ? category : panel.collectionTitle (item.id, item.name, panel.personalCollections)),
          artwork (item.artworkUrl),
          preview (panel.controller.resolveArtworkFile (item.previewCacheKey)), row (position) {}

    bool mightContainSubItems() override { return false; }
    bool canBeSelected() const override { return id.isNotEmpty(); }
    int getItemHeight() const override { return canBeSelected() ? owner.collectionHeight : owner.categoryHeight; }
    juce::String getAccessibilityName() override { return title; }
    juce::String getTooltip() override
    {
        return title.equalsIgnoreCase (category) ? title : title + "\n" + category;
    }

    void itemSelectionChanged (bool selected) override
    {
        if (selected) owner.openCollection (id);
    }

    void paintItem (juce::Graphics& g, int width, int height) override
    {
        if (canBeSelected())
        {
            auto url = artwork;
            const auto& page = owner.displayedPage;
            if (page && page->action == "playlist" && page->playlistId == id && owner.displayedCollections
                && page->accountBinding == owner.displayedCollections->accountBinding)
            {
                if (page->artworkUrl.isNotEmpty()) url = page->artworkUrl;
                if (url.isEmpty() && ! page->items.empty()) url = page->items.front().track.artworkUrl;
            }
            owner.drawAlbumRow (g, owner.collectionList, row, width, height, isSelected(), title, {}, url,
                                false, false, false, preview);
            return;
        }
        SkinRenderContext context;
        context.primaryText = title;
        context.bounds = context.contentBounds = juce::Rectangle<int> (width, height).reduced (6, 0).toFloat();
        const auto target = SkinRenderTarget::onlineCatalog;
        if (auto style = owner.adapter.slotTextStyleFor (owner, target, "status", context))
        {
            const auto end = context.bounds.getX() + juce::GlyphArrangement::getStringWidth (style->font, title) + 10.f;
            if (end < context.bounds.getRight())
            {
                g.setColour (style->colour.withMultipliedAlpha (0.24f));
                g.drawHorizontalLine (height / 2, end, context.bounds.getRight());
            }
        }
        owner.adapter.drawCustomSlot (g, owner, target, "status", SkinRenderTarget::label, context,
                                      "collection.section." + juce::String (row));
    }

    OnlineMusicPanel& owner;
    const juce::String id, categoryKey, category, title, artwork;
    const juce::File preview;
    const int row;
};

void OnlineMusicPanel::openCollection (const juce::String& id)
{
    if (! displayedCollections || displayedCollections != sources.view().collections) return;
    actionFeedback.clear();
    selectedCollection = id;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    if (displayedCollections->personal) sources.accountPlaylist (sourceId, providerId, selectedCollection);
    else
   #endif
        sources.playlist (sourceId, providerId, selectedCollection);
    // Finish the tree's selection callback before a page change can replace its items.
    scheduleRefresh();
}

void OnlineMusicPanel::SearchEntityListModel::rebuild (const CatalogPage& page)
{
    rows.clear();
    if (artist ? page.artistResultsProvided : page.albumResultsProvided)
    {
        const auto& summaries = artist ? page.artistResults : page.albumResults;
        std::map<juce::String, int> counts;
        if (artist)
            for (const auto& result : summaries) ++counts[result.name.trim().toLowerCase()];
        for (const auto& result : summaries)
        {
            auto detail = result.artists.joinIntoString (", ");
            if (artist && detail.isEmpty() && counts[result.name.trim().toLowerCase()] > 1)
            {
                // Use a recording only when the source explicitly credits this artist ID.
                const auto song = std::find_if (page.items.begin(), page.items.end(), [&] (const auto& item)
                {
                    return std::any_of (item.artistRefs.begin(), item.artistRefs.end(),
                                        [&] (const auto& ref) { return ref.id == result.id; });
                });
                detail = song != page.items.end() ? song->track.title : "ID " + result.id;
            }
            rows.push_back ({ { result.id, result.name }, detail, result.artworkUrl, {} });
        }
        return;
    }
    using NameKey = std::pair<juce::String, juce::String>;
    std::map<NameKey, juce::String> idsByName;
    std::vector<Row> candidates;
    const auto nameKey = [] (const Row& row) -> NameKey
    {
        return { row.entity.name.trim().toLowerCase(), row.detail.toLowerCase() };
    };
    const auto add = [&] (CatalogEntityRef entity, const juce::String& detail, const juce::String& artwork,
                          const juce::String& trackId = {})
    {
        if (entity.name.trim().isEmpty()) return;
        const auto& row = candidates.emplace_back (Row { std::move (entity), detail, artwork, trackId });
        if (row.entity.id.isNotEmpty())
        {
            auto [match, inserted] = idsByName.try_emplace (nameKey (row), row.entity.id);
            if (! inserted && match->second != row.entity.id) match->second.clear();
        }
    };
    for (const auto& item : page.items)
    {
        const auto names = item.track.artistNames();
        if (! artist)
        {
            add (item.albumRef.value_or (CatalogEntityRef { {}, item.track.album }), names.joinIntoString (", "), item.track.artworkUrl);
            continue;
        }
        for (const auto& ref : artistTargets (item.artistRefs, names)) add (ref, {}, {}, item.track.source.itemId);
    }
    std::set<juce::String> seenIds;
    std::set<NameKey> seenNames;
    for (auto& row : candidates)
    {
        if (row.entity.id.isEmpty())
        {
            const auto key = nameKey (row);
            const auto match = idsByName.find (key);
            if (match != idsByName.end() && match->second.isNotEmpty()) continue;
            if (! seenNames.insert (key).second) continue;
        }
        else
        {
            if (! seenIds.insert (row.entity.id).second) continue;
            if (artist && idsByName.at (nameKey (row)).isEmpty()) row.detail = "ID " + row.entity.id;
        }
        rows.push_back (std::move (row));
    }
    const auto rank = [&] (const Row& row)
    {
        const auto& name = row.entity.name;
        if (name.equalsIgnoreCase (page.input)) return 0;
        if (name.startsWithIgnoreCase (page.input)) return 1;
        if (name.containsIgnoreCase (page.input)) return 2;
        return 3;
    };
    std::stable_sort (rows.begin(), rows.end(), [&] (const auto& a, const auto& b) { return rank (a) < rank (b); });
    if (! rows.empty() && rank (rows.front()) < 3)
        std::erase_if (rows, [&] (const auto& row) { return rank (row) == 3; });
}

juce::String OnlineMusicPanel::SearchEntityListModel::getNameForRow (int row)
{
    if (! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& item = rows[static_cast<size_t> (row)];
    return item.detail.isEmpty() ? item.entity.name : item.entity.name + ", " + item.detail;
}

void OnlineMusicPanel::SearchEntityListModel::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    paintItem (row, g, width, height, selected, false, false);
}

void OnlineMusicPanel::SearchEntityListModel::paintItem (int row, juce::Graphics& g, int width, int height,
                                                        bool selected, bool hover, bool down)
{
    if (! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto& item = rows[static_cast<size_t> (row)];

    const bool direct = item.entity.id.isNotEmpty() && owner.supports (artist ? "artist" : "album");
    auto detail = item.detail;
    if (! direct && detail.isEmpty()) detail = artist ? I18n::tr ("library.findArtist") : I18n::tr ("library.findSongs");
    owner.drawAlbumRow (g, owner.artistAlbumList, row, width, height, selected,
                        item.entity.name, detail, item.artwork, artist, hover, down);
}

void OnlineMusicPanel::SearchEntityListModel::listBoxItemClicked (int row, const juce::MouseEvent& event)
{
    if (! event.mods.isPopupMenu()) returnKeyPressed (row);
}

void OnlineMusicPanel::SearchEntityListModel::returnKeyPressed (int row)
{
    if (owner.showingSearchEntities())
        open (row, owner.artistAlbumList.localAreaToGlobal (owner.artistAlbumList.getRowPosition (row, true)));
}

void OnlineMusicPanel::SearchEntityListModel::open (int row, juce::Rectangle<int> anchor)
{
    if (! owner.pageIsCurrent() || ! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto entity = rows[static_cast<size_t> (row)].entity;
    if (! artist && (entity.id.isEmpty() || ! owner.supports ("album")))
        owner.searchCatalog (entity.name, songsOnly);
    else owner.browseTargets (artist, { entity }, anchor, rows[static_cast<size_t> (row)].trackId);
}

OnlineMusicPanel::EntityPreview::EntityPreview (SearchEntityListModel& source, int index)
    : juce::Button (I18n::tr ("library.searchResult")), model (source), row (index)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    onClick = [this] { model.open (row, getScreenBounds()); };
}

void OnlineMusicPanel::EntityPreview::paintButton (juce::Graphics& g, bool hover, bool down)
{
    model.paintItem (row, g, getWidth(), getHeight(), JuceSkinAdapter::hasVisibleKeyboardFocus (*this), hover, down);
}

void OnlineMusicPanel::layoutSearchSections (juce::Rectangle<int>& area, int gap, int minimum, int& order)
{
    const bool artists = searchArtists.getNumRows() > 0;
    const bool albums = searchAlbums.getNumRows() > 0;
    if (! artists && ! albums) return;
    const bool hasSongs = ! displayedPage->items.empty();
    const int available = area.getHeight() - (hasSongs ? minimum : 0);
    if (available < 48 + gap) return;
    const bool headings = available >= 48 + 32 + 2 * gap;
    const bool showSongs = headings && hasSongs && available >= 68 + 64 + 3 * gap;
    const int space = available - gap - (headings ? 32 : 0) - (showSongs ? 32 + gap : 0);
    const bool stacked = (searchArtists.getNumRows() > 1 || searchAlbums.getNumRows() > 1)
        && space >= 96 && area.getWidth() < (artists && albums ? 880 : 440);
    const auto cardHeight = length ("metrics.online.entityCardHeight", stacked ? 54 : 64, 48, 96);
    const int rowHeight = juce::jlimit (48, cardHeight, stacked ? space / 2 : space);
    auto section = area.removeFromTop (rowHeight * (stacked ? 2 : 1) + (headings ? 32 : 0));
    regions.entity = section;
    const auto set = [&] (juce::Button& button, juce::Rectangle<int> bounds)
    {
        button.setBounds (bounds);
        button.setVisible (true);
        button.setEnabled (pageIsCurrent());
        button.setExplicitFocusOrder (order++);
    };
    const auto show = [&] (EntityPreview& tile, juce::Rectangle<int> bounds)
    {
        tile.setTitle (tile.model.getNameForRow (tile.row));
        tile.setTooltip (tile.getTitle());
        set (tile, bounds);
    };
    const auto placeLink = [&] (juce::Button& button, juce::Rectangle<int>& column)
    {
        auto row = column.removeFromTop (32);
        set (button, row.removeFromLeft (sourceTextActionWidth (adapter, button, row.getHeight(), 2 * gap)));
    };
    const auto group = [&] (juce::Rectangle<int> column, juce::Button& heading, EntityPreview& first, EntityPreview& second)
    {
        if (headings) placeLink (heading, column);
        const bool pair = first.model.getNumRows() > 1;
        if (stacked)
        {
            show (first, column.removeFromTop (rowHeight));
            if (pair) show (second, column);
        }
        else if (pair && column.getWidth() >= 380)
        {
            show (first, column.removeFromLeft ((column.getWidth() - gap) / 2));
            show (second, column.withTrimmedLeft (gap));
        }
        else show (first, column);
    };
    if (artists)
    {
        auto column = albums ? section.removeFromLeft ((section.getWidth() - gap) / 2) : section;
        group (column, artistsLink, topArtist, otherArtist);
        section.removeFromLeft (gap);
    }
    if (albums) group (section, albumsLink, topAlbum, otherAlbum);
    area.removeFromTop (gap);
    if (showSongs)
    {
        placeLink (songsLink, area);
        area.removeFromTop (gap);
    }
}

void OnlineMusicPanel::selectCollectionRow (juce::String id)
{
    if (id == selectedCollection) return;
    selectedCollection = std::move (id);
    collectionList.clearSelectedItems();
    if (selectedCollection.isEmpty() || ! collectionRoot) return;
    for (int i = 0; i < collectionRoot->getNumSubItems(); ++i)
    {
        auto* item = static_cast<CollectionItem*> (collectionRoot->getSubItem (i));
        if (item->id != selectedCollection) continue;
        item->setSelected (true, false, juce::dontSendNotification);
        break;
    }
}

void OnlineMusicPanel::updateCollectionChoices (bool hasAccount, int selectedId)
{
    collectionCategoryKeys.clear();
    if (displayedCollections)
        for (const auto& item : displayedCollections->items)
            collectionCategoryKeys.addIfNotAlreadyThere (collectionCategoryKey (item));

    collectionKind.clear (juce::dontSendNotification);
    collectionKind.addItem (I18n::tr ("library.allCollections"), allCollections);
    if (hasAccount)
    {
        collectionKind.addItem (I18n::tr ("library.myPlaylists"), myPlaylists);
        if (! collectionCategoryKeys.isEmpty()) collectionKind.addSeparator();
    }
    collectionKind.setScrollWheelEnabled (! hasAccount);
    collectionKind.setTooltip (personalCollections && displayedCollections ? displayedCollections->accountName : juce::String {});
    for (int i = 0; i < collectionCategoryKeys.size(); ++i)
        collectionKind.addItem (collectionCategoryLabel (collectionCategoryKeys[i]), i + 2);
    collectionKind.setSelectedId (collectionKind.isItemEnabled (selectedId) ? selectedId : allCollections,
                                  juce::dontSendNotification);
}

void OnlineMusicPanel::updateAlbumGrid()
{
    std::vector<LibraryCollectionSummary> records;
    if (displayedArtistAlbums)
        for (const auto& album : displayedArtistAlbums->items)
            records.push_back ({ album.id, album.name, albumSummary (album, displayedArtistAlbums->name),
                                 static_cast<int> (album.trackCount.value_or (0)), 0.0, 0, { album.artworkUrl } });
    albumGrid.setCollections (std::move (records), {});
}

void OnlineMusicPanel::updateCollectionRows (bool appended)
{
    auto* viewport = collectionList.getViewport();
    const int y = viewport->getViewPositionY();
    const auto* first = appended && y > 0 ? static_cast<CollectionItem*> (collectionList.getItemAt (0)) : nullptr;
    const int offset = first ? y - first->getItemPosition (false).getY() : 0;
    auto root = std::make_unique<DirectoryRoot>();
    root->setLinesDrawnForSubItems (false);
    CollectionItem* anchor = nullptr;
    const auto add = [&] (const CatalogCollection& item, bool heading)
    {
        auto* node = new CollectionItem (*this, item, heading, root->getNumSubItems());
        root->addSubItem (node);
        if (! heading && node->id == selectedCollection) node->setSelected (true, false, juce::dontSendNotification);
        if (first && node->id == first->id && node->categoryKey == first->categoryKey) anchor = node;
    };
    if (displayedCollections)
    {
        const auto& all = displayedCollections->items;
        const auto selection = collectionKind.getSelectedId();
        const auto filter = selection > allCollections ? collectionCategoryKeys[selection - 2] : juce::String {};
        std::map<juce::String, size_t> order;
        std::vector<std::vector<size_t>> groups;
        for (size_t i = 0; i < all.size(); ++i)
        {
            const auto category = collectionCategoryKey (all[i]);
            if (filter.isNotEmpty() && category != filter) continue;
            const auto [where, inserted] = order.try_emplace (category, groups.size());
            if (inserted) groups.emplace_back();
            groups[where->second].push_back (i);
        }
        for (const auto& group : groups)
        {
            if (groups.size() > 1) add (all[group.front()], true);
            for (const auto index : group) add (all[index], false);
        }
    }
    // JUCE can retain a pressed row across setRootItem. Delete its item while
    // the old root is still attached so TreeView retires the row component too.
    if (collectionRoot) collectionRoot->clearSubItems();
    collectionList.setRootItem (root.get());
    collectionRoot = std::move (root);
    if (anchor) viewport->setViewPosition (0, anchor->getItemPosition (false).getY() + offset);
    collectionList.repaint();
}

OnlineMusicPanel::SidebarDivider::SidebarDivider (OnlineMusicPanel& owner) : panel (owner)
{
    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
}

void OnlineMusicPanel::SidebarDivider::mouseDown (const juce::MouseEvent&)
{
    initialWidth = panel.collectionList.getWidth();
    repaint();
}

void OnlineMusicPanel::SidebarDivider::mouseDrag (const juce::MouseEvent& e)
{
    panel.sidebarPreference = juce::jmax (1, initialWidth + e.getDistanceFromDragStartX());
    panel.resized();
}

void OnlineMusicPanel::SidebarDivider::mouseDoubleClick (const juce::MouseEvent&)
{
    panel.sidebarPreference = 0;
    panel.resized();
}

void OnlineMusicPanel::SidebarDivider::paint (juce::Graphics& g)
{
    if (paintSourceSurface (g, panel.adapter, panel, SkinRenderTarget::onlineCatalog, "navigation.divider",
                            getLocalBounds(), isMouseOverOrDragging(), isMouseButtonDown())) return;
    const auto style = panel.adapter.slotTextStyleFor (panel, SkinRenderTarget::onlineCatalog, "status", {});
    auto ink = style ? style->colour : findColour (juce::Label::textColourId);
    const bool active = isMouseOverOrDragging();
    g.setColour (ink.withMultipliedAlpha (active ? 0.55f : 0.14f));
    g.fillRect (getWidth() / 2, 0, active ? 2 : 1, getHeight());
}

void OnlineMusicPanel::toggleSidebar()
{
    sidebarHidden = ! sidebarHidden;
    updateActions();
}

void OnlineMusicPanel::syncToolbar (bool sharedForward)
{
    externalForward = sharedForward;
    const bool docked = toolbar.isVisible() && ! toolbar.getBounds().isEmpty();
    if (titleBar != docked)
    {
        titleBar = docked;
        auto& parent = docked ? toolbar : static_cast<juce::Component&> (*this);
        for (auto* c : std::initializer_list<juce::Component*> { &navigateForwardButton, &provider, &query, &search, &history })
            parent.addChildComponent (c);
    }
    if (isVisible()) updateActions();
}

void OnlineMusicPanel::layoutToolbar (int gap)
{
    const auto target = SkinRenderTarget::onlineCatalog;
    const auto style = adapter.controlStyleFor (toolbar, target);
    const auto padding = style && style->padding ? juce::roundToInt (*style->padding) : 0;
    if (style && style->itemGap) gap = juce::roundToInt (*style->itemGap);
    const auto height = juce::jmin (toolbar.getHeight(), length ("metrics.online.toolbarHeight", 32, 32, 48));
    auto row = toolbar.getLocalBounds().withSizeKeepingCentre (toolbar.getWidth(), height).reduced (padding, 0);
    bool hasSidebar = supports ("collections");
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    hasSidebar &= ! showingAccountSetup;
   #endif
    sidebarToggle.setVisible (hasSidebar);
    sidebarToggle.setTitle (sidebarHidden ? I18n::tr ("library.showCollections") : I18n::tr ("library.hideCollections"));
    sidebarToggle.setTooltip (sidebarToggle.getTitle());
    sidebarToggle.setToggleState (sidebarHidden, juce::dontSendNotification);
    if (! externalForward)
    {
        navigateForwardButton.setBounds (row.removeFromLeft (row.getHeight()));
        navigateForwardButton.setExplicitFocusOrder (1);
        row.removeFromLeft (gap);
    }
    onlineTitle.setBounds (row.removeFromLeft (72));
    if (providers.empty()) return;
    // Keep the search group stationary when a catalogue has no collections.
    sidebarToggle.setBounds (row.removeFromRight (row.getHeight()));
    sidebarToggle.setExplicitFocusOrder (6);
    const int maxSourceWidth = length ("metrics.online.providerWidth", 184, 106, 320);
    const int maxQueryWidth = length ("metrics.online.queryWidth", 420, 160, 760);
    const auto space = juce::jmin (maxSourceWidth + 2 * gap + maxQueryWidth, row.getWidth() - 2 * gap);
    row = row.withSizeKeepingCentre (space, row.getHeight());
    const int sourceWidth = juce::jlimit (106, maxSourceWidth, row.getWidth() / 3);
    provider.setBounds (row.removeFromLeft (sourceWidth));
    provider.setExplicitFocusOrder (2);
    row.removeFromLeft (2 * gap);
    if (query.isVisible())
    {
        auto field = row;
        const bool integrated = adapter.hasSlotStyle (toolbar, target, "query.integrated");
        if (integrated)
        {
            query.setBounds (field);
            auto actionWidth = length ("metrics.online.searchActionWidth", 32, 28, 56);
            if (const auto text = adapter.textStyleFor (query, SkinRenderTarget::textEditor, {}))
            {
                const auto frame = text->bounds.getSmallestIntegerContainer();
                const auto inset = juce::jmin (frame.getX(), query.getWidth() - frame.getRight());
                actionWidth = juce::jmin (actionWidth, juce::jmax (28, inset));
            }
            search.setBounds (field.removeFromLeft (actionWidth));
            history.setBounds (field.removeFromRight (actionWidth));
        }
        else
        {
            placeSourceActions (adapter, field, gap, { &history, &search }, true);
            query.setBounds (field.withTrimmedRight (gap));
        }
        query.setExplicitFocusOrder (3);
        search.setExplicitFocusOrder (4);
    }
    else history.setBounds (row.removeFromLeft (length ("metrics.online.searchActionWidth", 32, 28, 56)));
    history.setExplicitFocusOrder (5);
}

void OnlineMusicPanel::focusSearch() { if (query.isShowing()) { query.grabKeyboardFocus(); query.selectAll(); } }
void OnlineMusicPanel::lookAndFeelChanged() { resized(); }
void OnlineMusicPanel::applyStyles()
{
    const auto target = SkinRenderTarget::onlineCatalog;
    const auto icon = [&] (juce::TextButton& button, const char* glyph)
    {
        const auto* role = &button == (catalogueCanBeEnabled ? &manage : &import) ? "action.primary" : "action.secondary";
        auto& owner = button.getParentComponent() == &toolbar ? toolbar : static_cast<juce::Component&> (*this);
        adapter.applyActionIcon (button, owner, target, "action.icon", adapter.hasSlotStyle (owner, target, role) ? role : "action", glyph);
    };
    icon (sidebarToggle, "sidebarLeft");
    icon (dismissSelection, "close");
    icon (search, "search"); icon (history, "history");
    icon (navigateBackButton, "back"); icon (navigateForwardButton, "forward");
    icon (previous, "previousPage"); icon (next, "nextPage");
    adapter.applySlotStyle (reviseSearch, *this, target, "action.secondary", "action");
    adapter.applyActionIcon (playAll, *this, target,
        adapter.hasSlotStyle (*this, target, "play.primary") ? "play.primary" : "action.icon", "action", "play");
    icon (shuffleAll, "shuffle");
    for (auto* tab : { &artistSongs, &artistAlbumsTab, &albumArtist })
        adapter.applySlotStyle (*tab, *this, target, "view.tab", "action");
    for (auto* linkButton : { &artistsLink, &albumsLink, &songsLink })
        adapter.applySlotStyle (*linkButton, *this, target, "section.link", "action");
    if (adapter.hasSlotStyle (*this, target, "album.grid"))
        adapter.applySlotStyle (albumGrid, *this, target, "album.grid");
    icon (moreArtistAlbums, "loadMore");
    icon (play, "play"); icon (enqueue, "queue"); icon (addToPlaylist, "playlistAdd"); icon (more, "more");
    icon (save, "bookmark"); icon (update, "reload");
    icon (retryCollections, "reload");
    icon (reloadCollections, personalCollections && collectionList.isVisible() && sources.accountRequestPending() ? "stop" : "reload");
    icon (import, "import"); icon (manage, "settings");
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    if (showingAccountSetup)
    {
        adapter.applySlotStyle (link, *this, target, "action.primary", "action");
        adapter.applySlotStyle (reviseSearch, *this, target, sources.view().busy ? "action.secondary" : "action.primary", "action");
    }
   #endif
    for (auto* c : getChildren())
    {
        if (dynamic_cast<EntityPreview*> (c) || c == &divider || c == &contentTransition || c == &albumGrid || dynamic_cast<juce::TextButton*> (c)) continue;
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (showingAccountSetup && c == &emptyGuidance)
        {
            adapter.applySlotStyle (*c, *this, target, "account.prompt", "status");
            continue;
        }
       #endif
        if (c == &resultsHeading || (c == &status && providers.empty())
           #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
            || (showingAccountSetup && c == &collectionStatus)
           #endif
            )
            adapter.applySlotStyle (*c, *this, target, "heading", "status");
        else adapter.applySlotStyle (*c, *this, target, (c == &provider || c == &collectionKind) ? "provider" : c == &query ? "query"
            : (c == &results || c == &collectionList || c == &artistAlbumList) ? "results" : "status");
    }
    if (titleBar)
    {
        adapter.applySlotStyle (onlineTitle, toolbar, target, "toolbar.title", "heading");
        adapter.applySlotStyle (provider, toolbar, target, "provider");
        adapter.applySlotStyle (query, toolbar, target, "query.integrated", "query");
    }
    adapter.configureTextEditor (query);
    adapter.configureListBox (results);
    adapter.configureListBox (artistAlbumList);
    query.setTextToShowWhenEmpty (I18n::tr ("library.searchSongsArtistsOrAlbums"), query.findColour (juce::TextEditor::textColourId));
}
void OnlineMusicPanel::resized()
{
    layoutControls (LayoutScope::page);
}

int OnlineMusicPanel::length (juce::StringRef token, int fallback, int minimum, int maximum) const
{
    return sourcePanelLength (adapter, *this, SkinRenderTarget::onlineCatalog, token, fallback, minimum, maximum);
}

void OnlineMusicPanel::layoutControls (LayoutScope scope)
{
    if (getLocalBounds().isEmpty()) return;
    if (scope == LayoutScope::page && getParentComponent()) applyStyles();
    const auto metrics = adapter.controlStyleFor (*this, SkinRenderTarget::onlineCatalog);
    const int gap = juce::roundToInt (metrics && metrics->itemGap ? *metrics->itemGap : 6);
    const int sectionGap = length ("metrics.online.sectionGap", juce::jmax (16, gap * 3), juce::jmax (gap, 8), 48);
    auto area = getLocalBounds().reduced (juce::roundToInt (metrics && metrics->padding ? *metrics->padding : 10));
    const juce::ScopeGuard refreshBackground ([this, before = regions] { if (before != regions) repaint(); });
    regions = {};
    coverBounds = {};
    divider.setVisible (false);
    selectionCount.setVisible (false);
    for (auto* c : std::initializer_list<juce::Component*> { &artistsLink, &albumsLink, &songsLink, &topArtist, &otherArtist, &topAlbum, &otherAlbum })
        c->setVisible (false);
    dismissSelection.setVisible (false);
    if (titleBar) layoutToolbar (gap);
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    if (showingAccountSetup)
    {
        layoutAccountSetup (area, gap);
        return;
    }
   #endif
    const bool populated = ! providers.empty();
    const bool artistPage = displayedPage && displayedPage->isArtist();
    const bool albumsMode = showingArtistAlbums();
    const bool entities = albumsMode || showingSearchEntities();
    const bool pageable = ! albumsMode && displayedPage
        && (sources.view().appendError.isNotEmpty() || sources.view().appendLimitReached || sources.view().canGoBack);
    const int tableMinimum = results.getHeaderHeight() + results.getRowHeight()
        + 2 * results.getOutlineThickness() + results.getViewport()->getScrollBarThickness();
    const auto toolbarHeight = titleBar ? 32 : length ("metrics.online.toolbarHeight", 32, 32,
        juce::jlimit (32, 48, (area.getHeight() - tableMinimum - gap - 32) / 2));
    const auto paginationHeight = pageable || moreArtistAlbums.isVisible()
        ? length ("metrics.online.paginationHeight", 32, 28, 48) : 32;
    const int minimumExpandedHeight = tableMinimum + 2 * toolbarHeight + 32 + paginationHeight + 22 + sectionGap + 4 * gap;
    const bool compact = area.getHeight() < minimumExpandedHeight;
    const bool albumPage = displayedPage && displayedPage->action == "album";
    const bool useGrid = albumsMode && ! compact && supports ("album")
        && adapter.hasSlotStyle (*this, SkinRenderTarget::onlineCatalog, "album.grid");
    entityKind.setVisible (false);
    albumArtist.setVisible (false);
    const auto directoryHeight = length ("metrics.online.sidebarRowHeight", compact ? 40 : 52, 32, 96);
    const auto headingHeight = length ("metrics.online.categoryHeight", 26, 20, 48);
    const auto albumRowHeight = length ("metrics.online.albumRowHeight", 52, 40, 96);
    if (artistAlbumList.getRowHeight() != albumRowHeight) artistAlbumList.setRowHeight (albumRowHeight);
    if (collectionHeight != directoryHeight || categoryHeight != headingHeight)
    {
        collectionHeight = directoryHeight;
        categoryHeight = headingHeight;
        if (collectionRoot) collectionRoot->treeHasChanged();
    }
    previous.setVisible (populated && pageable && sources.view().canGoBack);
    next.setVisible (populated && pageable && (sources.view().appendError.isNotEmpty() || sources.view().appendLimitReached));
    pagePosition.setVisible (populated && pageable && next.isVisible());
    for (auto* control : { &playAll, &shuffleAll, &play, &enqueue, &addToPlaylist, &link, &save, &update, &artistSongs, &artistAlbumsTab })
        control->setVisible (false);
    more.setVisible (populated);
    if (! populated)
    {
        albumGrid.setVisible (false);
        artistAlbumList.setVisible (false);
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
    const int defaultWidth = length ("metrics.online.sidebarWidth", juce::jlimit (174, 248, area.getWidth() / 4), 174, 420);
    const int sidebarWidth = juce::jlimit (174, juce::jmax (174, juce::jmin (420, area.getWidth() - sectionGap - 398)),
                                           sidebarPreference > 0 ? sidebarPreference : defaultWidth);
    if (! titleBar)
    {
        auto top = area.removeFromTop (toolbarHeight);
        regions.toolbar = top;
        const int navigationWidth = juce::jmax (sourceActionWidth (adapter, navigateBackButton, toolbarHeight),
                                               sourceActionWidth (adapter, navigateForwardButton, toolbarHeight));
        const int toolsWidth = sourceActionWidth (adapter, search, toolbarHeight) + sourceActionWidth (adapter, history, toolbarHeight) + 2 * gap;
        const int navSpace = 2 * navigationWidth + 2 * gap;
        const auto sourceWidth = length ("metrics.online.providerWidth", sidebarWidth, 106, 420);
        const bool oneLine = top.getWidth() >= sourceWidth + sectionGap + navSpace + 144 + toolsWidth;
        const auto leftWidth = juce::jmin (sourceWidth, juce::jmax (0, top.getWidth() - navSpace - sectionGap));
        provider.setBounds (top.removeFromLeft (leftWidth));
        provider.setExplicitFocusOrder (order++);
        top.removeFromLeft (sectionGap);
        navigateBackButton.setBounds (top.removeFromLeft (navigationWidth));
        top.removeFromLeft (gap);
        navigateForwardButton.setBounds (top.removeFromLeft (navigationWidth));
        top.removeFromLeft (gap);
        navigateBackButton.setExplicitFocusOrder (order++);
        navigateForwardButton.setExplicitFocusOrder (order++);
        if (query.isVisible())
        {
            if (! oneLine)
            {
                area.removeFromTop (gap);
                top = area.removeFromTop (toolbarHeight);
                regions.toolbar = regions.toolbar.getUnion (top);
            }
            top.setWidth (juce::jmin (top.getWidth(), length ("metrics.online.queryWidth", 420, 160, 760) + toolsWidth));
            placeSourceActions (adapter, top, gap, { &history, &search }, true);
            top.removeFromRight (gap);
            query.setBounds (top);
            query.setExplicitFocusOrder (order++);
        }
        else placeSourceActions (adapter, top, gap, { &history }, true);
        history.setExplicitFocusOrder (order++);
        if (search.isVisible()) search.setExplicitFocusOrder (order++);
    }
    const int resultGap = compact ? juce::jlimit (0, gap, area.getHeight() - 32 - tableMinimum) : gap;
    const int compactSectionGap = juce::jlimit (0, gap, area.getHeight() - 32 - resultGap - tableMinimum);
    if (! titleBar) area.removeFromTop (compact ? compactSectionGap : sectionGap);
    if (collectionList.isVisible())
    {
        auto sidebar = area.removeFromLeft (sidebarWidth);
        regions.navigation = sidebar;
        divider.setBounds (area.removeFromLeft (sectionGap));
        divider.setVisible (area.getWidth() >= 398);
        auto header = sidebar.removeFromTop (32);
        placeSourceActions (adapter, header, gap, { &reloadCollections }, true);
        header.removeFromRight (gap);
        collectionKind.setBounds (header);
        sidebar.removeFromTop (gap);
        if (retryCollections.isVisible())
        {
            auto paging = sidebar.removeFromBottom (32);
            placeSourceActions (adapter, paging, gap, { &retryCollections }, true);
            collectionStatus.setBounds (paging.withTrimmedRight (gap));
            sidebar.removeFromBottom (gap);
        }
        else collectionStatus.setBounds (sidebar.withHeight (juce::jmin (64, sidebar.getHeight())));
        collectionStatus.setVisible (collectionStatus.getText().isNotEmpty());
        collectionList.setBounds (sidebar);
        if (needsMoreCollections()) triggerAsyncUpdate();
        collectionKind.setExplicitFocusOrder (order++);
        reloadCollections.setExplicitFocusOrder (order++);
        collectionList.setExplicitFocusOrder (order++);
        if (retryCollections.isVisible()) retryCollections.setExplicitFocusOrder (order++);
    }
    // Keep the heading and the page transition inside the same detail column.
    if (contentBounds != area) contentTransition.finish();
    contentBounds = area;
    const bool collectionHeader = isCollection() && ! compact;
    const bool gallery = useGrid && area.getWidth() >= 360;
    albumGrid.setVisible (gallery);
    artistAlbumList.setVisible (entities && ! gallery);
    const bool detailHeader = ! compact && (artistPage || albumPage);
    const int footerSpace = ! compact && (pageable || moreArtistAlbums.isVisible()) ? paginationHeight + gap : 0;
    const int detailSpace = area.getHeight() - tableMinimum - footerSpace - (artistPage ? 32 + gap : 0);
    const auto entityHeight = length ("metrics.online.entityHeight", 92, 92, 176);
    const auto summaryHeight = length ("metrics.online.summaryHeight", 56, 50, juce::jlimit (56, 80, detailSpace - resultGap));
    const bool largeHeader = detailHeader && area.getWidth() >= 390 && area.getHeight() >= tableMinimum + entityHeight + 60
        && detailSpace >= entityHeight + sectionGap;
    auto banner = area.removeFromTop (largeHeader ? entityHeight : (detailHeader || collectionHeader) ? summaryHeight : 32);
    if (detailHeader || collectionHeader) regions.entity = banner;
    if (compact) area.removeFromTop (resultGap);
    if (getParentComponent() && adapter.hasSlotStyle (*this, SkinRenderTarget::onlineCatalog, "entity.heading") && largeHeader)
        adapter.applySlotStyle (resultsHeading, *this, SkinRenderTarget::onlineCatalog, "entity.heading");
    if ((collectionHeader || detailHeader) && banner.getWidth() >= 390)
    {
        coverBounds = banner.removeFromLeft (banner.getHeight());
        banner.removeFromLeft (largeHeader ? sectionGap : gap * 2);
    }
    if (largeHeader) banner = banner.withSizeKeepingCentre (banner.getWidth(), 92);
    auto heading = banner.withSizeKeepingCentre (banner.getWidth(), 32);
    placeSourceActions (adapter, heading, gap, { &more }, true);
    heading.removeFromRight (gap);
    if (compact && moreArtistAlbums.isVisible())
    {
        placeSourceActions (adapter, heading, gap, { &moreArtistAlbums }, true);
        regions.pagination = moreArtistAlbums.getBounds();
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
    const int pageHeight = compact ? 32 : paginationHeight;
    const auto labelWidth = length ("metrics.online.pageLabelWidth", 52, 40, 120);
    const int pageNavWidth = sourceActionWidth (adapter, previous, pageHeight)
                          + sourceActionWidth (adapter, next, pageHeight) + labelWidth + 2 * gap;
    if (compact && pageable)
    {
        regions.pagination = heading.removeFromLeft (pageNavWidth);
        placePaging (regions.pagination);
        heading.removeFromLeft (gap);
    }
    const auto playbackWidth = sourceActionWidth (adapter, playAll, 32) + sourceActionWidth (adapter, shuffleAll, 32) + 2 * gap;
    if (collectionHeader && displayedPage->action == "playlist"
        && heading.getWidth() >= sourceActionWidth (adapter, save, 32) + gap + playbackWidth + 150)
    {
        save.setVisible (true);
        const bool canShowUpdate = ! matchingPlaylists.isEmpty()
            && heading.getWidth() >= sourceActionWidth (adapter, save, 32) + sourceActionWidth (adapter, update, 32) + 2 * gap + playbackWidth + 150;
        update.setVisible (canShowUpdate);
        if (canShowUpdate) placeSourceActions (adapter, heading, gap, { &save, &update }, true);
        else placeSourceActions (adapter, heading, gap, { &save }, true);
        heading.removeFromRight (gap);
    }
    if (isCollection() && heading.getWidth() >= playbackWidth + 100)
    {
        playAll.setVisible (true);
        shuffleAll.setVisible (true);
        placeSourceActions (adapter, heading, gap, { &playAll, &shuffleAll }, true);
        heading.removeFromRight (gap);
    }
    const int actionWidth = sourceActionWidth (adapter, play, 32) + sourceActionWidth (adapter, enqueue, 32)
        + sourceActionWidth (adapter, addToPlaylist, 32) + 3 * gap;
    const bool accountShortcut = ! displayedPage && reviseSearch.isVisible();
    if (accountShortcut)
    {
        placeSourceActions (adapter, heading, gap, { &reviseSearch }, true);
        heading.removeFromRight (gap);
        reviseSearch.setExplicitFocusOrder (order++);
    }
    else if (artistPage && ! displayedPage->entityId.isEmpty() && ! compact)
    {
        const int width = sourceActionWidth (adapter, artistSongs, 32) + gap + sourceActionWidth (adapter, artistAlbumsTab, 32);
        if (heading.getWidth() >= width + 110)
        {
            artistSongs.setVisible (true);
            artistAlbumsTab.setVisible (true);
            placeSourceActions (adapter, heading, gap, { &artistSongs, &artistAlbumsTab }, true);
            heading.removeFromRight (gap);
            artistSongs.setExplicitFocusOrder (order++);
            artistAlbumsTab.setExplicitFocusOrder (order++);
        }
    }
    const bool inlineCount = ! compact && displayedPage && displayedPage->action == "search" && heading.getWidth() >= 240;
    if (results.isVisible() && results.getNumSelectedRows() > 0 && ! compact && heading.getWidth() >= actionWidth + 140)
    {
        if (collectionHeader || artistPage)
        {
            heading.removeFromRight (sectionGap - gap);
            const int clearWidth = sourceActionWidth (adapter, dismissSelection, 32);
            if (heading.getWidth() >= actionWidth + clearWidth + 240)
            {
                dismissSelection.setVisible (true);
                placeSourceActions (adapter, heading, gap, { &dismissSelection }, true);
                heading.removeFromRight (gap);
                selectionCount.setText (I18n::format ("library.selectedCount", {{ "count", juce::String (results.getNumSelectedRows()) }}), juce::dontSendNotification);
                selectionCount.setBounds (heading.removeFromRight (90));
                selectionCount.setVisible (true);
                heading.removeFromRight (gap);
            }
        }
        play.setVisible (true); enqueue.setVisible (true); addToPlaylist.setVisible (true);
        placeSourceActions (adapter, heading, gap, { &play, &enqueue, &addToPlaylist }, true);
        heading.removeFromRight (gap);
    }
    for (auto* button : { &play, &enqueue, &addToPlaylist, &dismissSelection, &playAll, &shuffleAll, &save, &update, &more })
        if (button->isVisible()) button->setExplicitFocusOrder (order++);
    if (largeHeader)
    {
        entityKind.setVisible (true);
        entityKind.setText (artistPage ? I18n::tr ("library.artistHeading") : I18n::tr ("library.albumHeading"), juce::dontSendNotification);
        entityKind.setBounds (banner.removeFromTop (24).withWidth (heading.getWidth()));
        resultsHeading.setBounds (banner.removeFromTop (36).withWidth (heading.getWidth()));
        if (albumPage && ((! displayedPage->artistRefs.empty() && supports ("artist")) || (! displayedPage->artists.isEmpty() && supports ("search")))
            && albumArtist.getButtonText().isNotEmpty() && banner.getWidth() >= 200)
        {
            const auto width = juce::jmin (banner.getWidth() / 2, sourceActionWidth (adapter, albumArtist, 32));
            albumArtist.setBounds (banner.removeFromLeft (width));
            albumArtist.setVisible (true);
            albumArtist.setExplicitFocusOrder (order++);
            banner.removeFromLeft (gap);
        }
    }
    else if (inlineCount)
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = heading.toFloat();
        context.primaryText = resultsHeading.getText();
        const auto style = adapter.textStyleFor (resultsHeading, SkinRenderTarget::label, context);
        const auto width = juce::GlyphArrangement::getStringWidthInt (style ? style->font : resultsHeading.getFont(),
                                                                       context.primaryText);
        banner.setWidth (heading.getWidth());
        resultsHeading.setBounds (banner.removeFromLeft (juce::jmin (width + gap, banner.getWidth() / 2)));
        banner.removeFromLeft (gap);
    }
    else
    {
        banner.setWidth (heading.getWidth());
        resultsHeading.setBounds ((collectionHeader || detailHeader) ? banner.removeFromTop (30) : heading);
    }
    const bool urgentStatus = sources.view().busy || sources.view().error.isNotEmpty() || actionFeedback.isNotEmpty()
                           || sources.searchHistory().storageError().isNotEmpty()
                           || (personalCollections && displayedCollections && displayedCollections->accountWarning.isNotEmpty());
    status.setVisible (! compact || urgentStatus);
    resultsHeading.setVisible (! compact || ! urgentStatus);
    status.setBounds (collectionHeader || detailHeader || inlineCount ? banner : compact ? heading : area.removeFromTop (22));
    if (! compact) area.removeFromTop (largeHeader ? sectionGap : resultGap);
    if (! compact && artistPage && displayedPage->entityId.isNotEmpty() && ! artistSongs.isVisible()
        && area.getWidth() >= sourceActionWidth (adapter, artistSongs, 32) + gap + sourceActionWidth (adapter, artistAlbumsTab, 32))
    {
        auto tabs = area.removeFromTop (32);
        artistSongs.setVisible (true);
        artistAlbumsTab.setVisible (true);
        placeSourceActions (adapter, tabs, gap, { &artistSongs, &artistAlbumsTab });
        artistSongs.setExplicitFocusOrder (order++);
        artistAlbumsTab.setExplicitFocusOrder (order++);
        area.removeFromTop (gap);
    }
    if (mixedSearch() && ! reviseSearch.isVisible())
        layoutSearchSections (area, gap, tableMinimum + footerSpace, order);
    if (pageable && ! compact)
    {
        auto footer = area.removeFromBottom (paginationHeight);
        regions.pagination = footer;
        placePaging (footer.withSizeKeepingCentre (juce::jmin (footer.getWidth(), pageNavWidth), footer.getHeight()));
        area.removeFromBottom (gap);
    }
    if (moreArtistAlbums.isVisible() && ! compact)
    {
        auto footer = area.removeFromBottom (paginationHeight);
        regions.pagination = footer;
        placeSourceActions (adapter, footer, gap, { &moreArtistAlbums }, true);
        moreArtistAlbums.setExplicitFocusOrder (order++);
        area.removeFromBottom (gap);
    }
    regions.results = area;
    const auto inset = length ("metrics.online.resultsPadding", 0, 0, 24);
    area = area.reduced (juce::jmin (inset, juce::jmax (0, (area.getWidth() - 160) / 2)),
                         juce::jmin (inset, juce::jmax (0, (area.getHeight() - tableMinimum) / 2)));
    artistAlbumsStatus.setVisible (albumsMode && artistAlbumsStatus.getText().isNotEmpty());
    artistAlbumsStatus.setBounds (area.withHeight (juce::jmin (64, area.getHeight())));
    if (gallery)
    {
        albumGrid.setBounds (area);
        albumGrid.setExplicitFocusOrder (order++);
    }
    artistAlbumList.setBounds (area);
    artistAlbumList.setExplicitFocusOrder (order++);
    // JUCE reads the selected row's column after selectionChanged returns.
    // A pending page update can shrink the viewport and destroy that row.
    if (scope == LayoutScope::page) results.setBounds (area);
    else if (area != results.getBounds()) scheduleRefresh();
    results.setExplicitFocusOrder (order++);
    if (reviseSearch.isVisible() && ! accountShortcut)
    {
        const auto width = juce::jmin (area.getWidth(), sourceActionWidth (adapter, reviseSearch, 32));
        reviseSearch.setBounds (area.withTrimmedTop (juce::jmin (results.getHeaderHeight(), area.getHeight()))
                                   .withSizeKeepingCentre (width, 32));
        reviseSearch.setExplicitFocusOrder (order++);
        reviseSearch.toFront (false);
    }
}
