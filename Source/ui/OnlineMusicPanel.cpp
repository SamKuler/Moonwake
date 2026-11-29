#include "OnlineMusicPanel.h"
#include "SourcePanelActions.h"
#include "app/PlayerController.h"

OnlineMusicPanel::OnlineMusicPanel (PlayerController& owner, JuceSkinAdapter& skin)
    : controller (owner), sources (owner.musicSources()), adapter (skin), results (skin, "Title", "Artist", "Time")
{
    int order = 0;
    for (auto* c : std::initializer_list<juce::Component*> { &query, &search, &provider, &preview, &results,
        &previous, &next, &play, &enqueue, &link, &save, &update, &more, &import, &manage, &status, &collectionKind, &collectionList,
        &resultsHeading, &collectionStatus, &reloadCollections, &moreCollections, &emptyGuidance })
    {
        addAndMakeVisible (c);
        if (c != &status && c != &emptyGuidance) c->setExplicitFocusOrder (++order);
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
    reloadCollections.setTitle ("Refresh collections");
    reloadCollections.setTooltip ("Refresh charts and playlists from this extension");
    moreCollections.setTitle ("Load more collections");
    moreCollections.onClick = [this] { browseCollections (true); };
    reloadCollections.onClick = [this] { browseCollections(); };
    provider.onChange = [this] { chooseProvider(); };
    query.onTextChange = [this] { updateActions(); };
    query.onReturnKey = [this] { if (search.isEnabled()) submit (false); };
    search.onClick = [this] { submit (false); };
    preview.onClick = [this] { submit (true); };
    previous.onClick = [this] { changePage (false); };
    next.onClick = [this] { changePage (true); };
    play.onClick = [this] { playSelection (CatalogTrackAction::play); };
    enqueue.onClick = [this] { playSelection (CatalogTrackAction::enqueue); };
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
        updateActions();
    };
    results.activate = [this] (int row) { if (play.isEnabled()) playFromRow (row); };
    link.onClick = [this]
    {
        if (const auto* track = selectedTrack(); track && track->externalUrl.isNotEmpty())
            juce::URL (track->externalUrl).launchInDefaultBrowser();
    };
    save.onClick = [this] { if (pageIsCurrent()) sources.importPlaylist(); };
    update.onClick = [this] { updatePlaylist (update); };
    for (const auto& [button, name] : { std::pair { &search, "Search catalogue" }, { &play, "Play selected track" },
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

const TrackItem* OnlineMusicPanel::selectedTrack() const
{
    const auto row = results.getSelectedRow();
    if (results.getNumSelectedRows() != 1 || ! pageIsCurrent()
        || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return nullptr;
    const auto& track = displayedPage->items[static_cast<size_t> (row)].track;
    return track.source.identity() == selectedResource ? &track : nullptr;
}

void OnlineMusicPanel::changePage (bool forward)
{
    if (! pageIsCurrent()) return;
    results.deselectAllRows();
    if (forward) sources.nextPage(); else sources.previousPage();
    refresh();
}

void OnlineMusicPanel::refresh()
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
            if (item.provider == providerId) selectedIndex = static_cast<int> (i);
        }
    }
    if (selectedIndex < 0) selectedIndex = first;
    const auto nextSource = selectedIndex >= 0 ? available[static_cast<size_t> (selectedIndex)].sourceId : juce::String {};
    const auto nextProvider = selectedIndex >= 0 ? available[static_cast<size_t> (selectedIndex)].provider : juce::String {};
    const auto& current = sources.view().page;
    const auto p = current && current->sourceId == nextSource && current->provider == nextProvider ? current : nullptr;
    const auto& listing = sources.view().collections;
    const auto collections = listing && listing->sourceId == nextSource && listing->provider == nextProvider ? listing : nullptr;
    const bool emptyChanged = providers.empty() != available.empty();
    const bool pageChanged = p != displayedPage || collections != displayedCollections || nextSource != sourceId || nextProvider != providerId;
    const auto updateContent = [&]
    {
        providers = std::move (available);
        provider.clear (juce::dontSendNotification);
        for (size_t i = 0; i < providers.size(); ++i) provider.addItem (providers[i].name, static_cast<int> (i) + 1);
        provider.setSelectedItemIndex (selectedIndex, juce::dontSendNotification);
        if (sourceId != nextSource || providerId != nextProvider) selectedCollection.clear();
        sourceId = nextSource;
        providerId = nextProvider;
        provider.setTextWhenNothingSelected ("Choose catalogue");
        provider.setTooltip (provider.getText());
        if (p != displayedPage)
        {
            results.deselectAllRows(); selectedResource.clear();
            displayedPage = p;
        }
        if (collections != displayedCollections)
        {
            displayedCollections = collections;
            updateCollectionRows();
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
    if (const auto* target = choice())
    {
        if (sources.selectCatalogue (target->provider, target->sourceId).wasOk()) providerId = target->provider;
    }
    refresh();
}
void OnlineMusicPanel::submit (bool playlist)
{
    if (! choice()) return;
    selectedCollection.clear();
    updateCollectionRows();
    if (playlist) sources.playlist (sourceId, providerId, query.getText().trim());
    else sources.search (sourceId, providerId, query.getText().trim());
    refresh();
}
void OnlineMusicPanel::playSelection (CatalogTrackAction action)
{
    if (! pageIsCurrent()) return;
    std::vector<int> rows;
    const auto selected = results.getSelectedRows();
    for (int i = 0; i < selected.size(); ++i) rows.push_back (selected[i]);
    if (rows.empty()) return;
    if (action == CatalogTrackAction::play && rows.size() == 1) playFromRow (rows.front());
    else sources.useTracks (rows, action);
}

void OnlineMusicPanel::playFromRow (int row)
{
    if (! pageIsCurrent() || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return;
    std::vector<int> rows;
    rows.reserve (displayedPage->items.size());
    for (size_t i = 0; i < displayedPage->items.size(); ++i) rows.push_back (static_cast<int> (i));
    sources.useTracks (rows, CatalogTrackAction::play, {}, row);
}

void OnlineMusicPanel::showCompactActions()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    if (pageIsCurrent())
    {
        if (! play.isVisible())
        {
            menu.addItem (1, play.getTitle(), play.isEnabled());
            menu.addItem (2, enqueue.getButtonText(), enqueue.isEnabled());
        }
        menu.addItem (3, link.getButtonText(), link.isEnabled());
        if (displayedPage->action == "playlist" && (! save.isVisible() || ! update.isVisible()))
        {
            menu.addSeparator();
            if (! save.isVisible()) menu.addItem (4, save.getButtonText(), save.isEnabled());
            if (! update.isVisible() && ! matchingPlaylists.isEmpty()) menu.addItem (5, update.getButtonText(), update.isEnabled());
        }
        menu.addSeparator();
    }
    menu.addItem (6, manage.getButtonText());
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&more),
        [safe = juce::Component::SafePointer<OnlineMusicPanel> (this), page = displayedPage,
         selection = results.getSelectedRows()] (int id)
        {
            if (! safe || ! safe->more.isShowing()) return;
            if (id == 6) { if (safe->onManageSources) safe->onManageSources (false); return; }
            if (! safe->pageIsCurrent() || safe->displayedPage != page) return;
            if (id <= 3 && safe->results.getSelectedRows() != selection) return;
            if (id == 5) { safe->updatePlaylist (safe->more); return; }
            const std::array<juce::Button*, 4> actions { &safe->play, &safe->enqueue, &safe->link, &safe->save };
            if (id >= 1 && id <= static_cast<int> (actions.size()))
                if (auto* action = actions[static_cast<size_t> (id - 1)]; action->isEnabled()) action->onClick();
        });
}

void OnlineMusicPanel::updatePlaylist (juce::Button& anchor)
{
    if (! pageIsCurrent()) return;
    if (matchingPlaylists.size() == 1) { sources.importPlaylist (matchingPlaylists[0]); return; }
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    for (int i = 0; i < matchingPlaylists.size(); ++i)
        if (const auto* p = controller.getLibrary().getPlaylist (matchingPlaylists[i])) menu.addItem (i + 1, p->name);
    const auto identity = displayedPage;
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&anchor),
        [safe = juce::Component::SafePointer<OnlineMusicPanel> (this), ids = matchingPlaylists, identity] (int result)
        { if (safe && safe->displayedPage == identity && safe->pageIsCurrent() && result > 0) safe->sources.importPlaylist (ids[result - 1]); });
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
    for (auto* c : std::initializer_list<juce::Component*> { &provider, &query, &search, &preview, &results, &previous, &next })
        c->setVisible (populated);
    import.setVisible (! populated);
    const auto ready = query.getText().trim().isNotEmpty() && ! v.busy;
    search.setEnabled (ready && allowed ("search")); preview.setEnabled (ready && allowed ("playlist"));
    const auto& p = displayedPage;
    const auto* selected = selectedTrack();
    const auto hasSelection = pageIsCurrent() && results.getNumSelectedRows() > 0;
    play.setEnabled (hasSelection && usablePlayback);
    enqueue.setEnabled (hasSelection);
    link.setEnabled (selected && selected->externalUrl.isNotEmpty());
    previous.setEnabled (p && v.canGoBack && ! v.busy); next.setEnabled (p && p->nextCursor.isNotEmpty() && ! v.busy);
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
    auto message = v.error.isNotEmpty() ? v.error : v.busy ? juce::String::fromUTF8 ("Loading…") : juce::String {};
    if (message.isEmpty())
    {
        if (! populated) message = emptyHeading;
        else if (! cat) message = "Choose a catalogue provider.";
        else if (p) message = juce::String (static_cast<int> (p->items.size())) + (p->items.size() == 1 ? " accessible track on this page" : " accessible tracks on this page")
            + (p->total ? juce::String::fromUTF8 (" · ") + juce::String (*p->total) + " total" : juce::String {});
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
    sources.collections (sourceId, providerId, loadMore);
    refresh();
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
            : (c == &results || c == &collectionList) ? "results" : "status");
    }
    adapter.configureTextEditor (query); adapter.configureListBox (results); adapter.configureListBox (collectionList);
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
    const int previewWidth = sourceActionWidth (adapter, preview, 32);
    const int searchWidth = sourceActionWidth (adapter, search, 32);
    const bool singleLine = area.getWidth() >= 174 + 230 + searchWidth + previewWidth + 3 * gap;
    const int queryHeight = singleLine ? 32 : 64 + gap;
    const bool compact = area.getHeight() < queryHeight + 64 + 3 * gap + minTable
        || (playlist && area.getWidth() < 560);
    const bool populated = ! providers.empty();
    const int tracksWidth = area.getWidth() - (collectionList.isVisible() ? juce::jlimit (174, 230, area.getWidth() / 4) + 2 * gap : 0);
    const bool direct = populated && ! compact;
    play.setVisible (direct); enqueue.setVisible (direct); link.setVisible (false);
    save.setVisible (direct && playlist && tracksWidth >= 500);
    update.setVisible (save.isVisible() && ! matchingPlaylists.isEmpty() && tracksWidth >= 650);
    more.setVisible (populated);
    if (! populated)
    {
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
        collectionStatus.setBounds (sidebar.withHeight (64));
        collectionStatus.setVisible (collectionStatus.getText().isNotEmpty());
        collectionList.setBounds (sidebar);
        collectionKind.setExplicitFocusOrder (order++);
        collectionList.setExplicitFocusOrder (order++);
        reloadCollections.setExplicitFocusOrder (order++);
        moreCollections.setExplicitFocusOrder (order++);
    }
    auto feedback = area.removeFromTop (32);
    if (compact) { placeSourceActions (adapter, feedback, gap, { &more }, true); feedback.removeFromRight (gap); }
    const bool pageable = displayedPage && (sources.view().canGoBack || displayedPage->nextCursor.isNotEmpty());
    previous.setVisible (pageable); next.setVisible (pageable);
    if (pageable)
    {
        placeSourceActions (adapter, feedback, gap, { &previous, &next });
        feedback.removeFromLeft (gap);
    }
    if (resultsHeading.isVisible())
    {
        resultsHeading.setBounds (feedback.removeFromTop (18));
        status.setBounds (feedback);
    }
    else status.setBounds (feedback);
    previous.setExplicitFocusOrder (order++); next.setExplicitFocusOrder (order++);
    if (compact) more.setExplicitFocusOrder (order++);
    results.setExplicitFocusOrder (order++);
    area.removeFromTop (gap);
    if (direct)
    {
        auto selected = area.removeFromBottom (32);
        placeSourceActions (adapter, selected, gap, { &play, &enqueue, &more });
        if (update.isVisible()) placeSourceActions (adapter, selected, gap, { &save, &update }, true);
        else if (save.isVisible()) placeSourceActions (adapter, selected, gap, { &save }, true);
        for (auto* button : { &play, &enqueue, &more, &save, &update }) button->setExplicitFocusOrder (order++);
        area.removeFromBottom (gap);
    }
    results.setBounds (area);
}
