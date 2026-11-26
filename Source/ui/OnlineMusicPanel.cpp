#include "OnlineMusicPanel.h"
#include "SourcePanelActions.h"
#include "app/PlayerController.h"

OnlineMusicPanel::OnlineMusicPanel (PlayerController& owner, JuceSkinAdapter& skin)
    : controller (owner), sources (owner.musicSources()), adapter (skin), results (skin, "Title", "Artist", "Time")
{
    int order = 0;
    for (auto* c : std::initializer_list<juce::Component*> { &query, &search, &provider, &preview, &results,
        &previous, &next, &play, &enqueue, &link, &save, &update, &more, &import, &manage, &status })
    {
        addAndMakeVisible (c);
        if (c != &status) c->setExplicitFocusOrder (++order);
    }
    provider.setTitle ("Catalogue provider and extension");
    query.setTitle ("Search terms or playlist link");
    results.setTitle ("Catalogue results");
    results.getHeader().addColumn ("Album", 4, 160, 70, -1);
    results.setPresentation ("table");
    provider.onChange = [this] { if (! selecting) chooseProvider(); };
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
    results.activate = [this] { if (play.isEnabled()) playSelection (CatalogTrackAction::play); };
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
    if (! pageIsCurrent() || ! juce::isPositiveAndBelow (row, static_cast<int> (displayedPage->items.size()))) return nullptr;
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
    const juce::ScopedValueSetter<bool> guard (selecting, true);
    const auto& config = sources.view().configuration;
    std::vector<Provider> available;
    for (const auto& source : config.importedSources)
        for (const auto& [id, info] : source.providers)
            if (source.enabled && (info.actions.contains ("search") || info.actions.contains ("playlist")))
                available.push_back ({ source.id, id, info.name + " / " + source.name });
    providers = std::move (available);
    provider.clear (juce::dontSendNotification);
    int selectedIndex = -1, first = -1;
    for (size_t i = 0; i < providers.size(); ++i)
    {
        const auto& item = providers[i];
        provider.addItem (item.name, static_cast<int> (i) + 1);
        const auto* catalog = OnlineMusicCatalog::selected (config, item.provider, false);
        if (catalog && catalog->id == item.sourceId)
        {
            if (first < 0) first = static_cast<int> (i);
            if (item.provider == providerId) selectedIndex = static_cast<int> (i);
        }
    }
    if (selectedIndex < 0) selectedIndex = first;
    provider.setSelectedItemIndex (selectedIndex, juce::dontSendNotification);
    sourceId = choice() ? choice()->sourceId : juce::String {};
    providerId = choice() ? choice()->provider : juce::String {};
    provider.setTextWhenNothingSelected ("Choose catalogue");
    provider.setTooltip (provider.getText());
    const auto& current = sources.view().page;
    const auto p = current && current->sourceId == sourceId && current->provider == providerId ? current : nullptr;
    if (p != displayedPage)
    {
        results.deselectAllRows(); selectedResource.clear();
        displayedPage = p;
    }
    results.updateContent();
    results.repaint();
    matchingPlaylists.clear();
    if (p && p->action == "playlist")
        for (const auto& saved : controller.getLibrary().getPlaylists())
            if (saved.catalogSourceId == p->sourceId && saved.catalogProvider == p->provider && saved.catalogPlaylistId == p->playlistId)
                matchingPlaylists.add (saved.id);
    updateActions();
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
    if (playlist) sources.playlist (sourceId, providerId, query.getText().trim());
    else sources.search (sourceId, providerId, query.getText().trim());
    refresh();
}
void OnlineMusicPanel::playSelection (CatalogTrackAction action)
{
    if (selectedTrack()) sources.useTracks ({ results.getSelectedRow() }, action);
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
        if (! save.isVisible() && displayedPage->action == "playlist")
        {
            menu.addSeparator();
            menu.addItem (4, save.getButtonText(), save.isEnabled());
            if (! matchingPlaylists.isEmpty()) menu.addItem (5, update.getButtonText(), update.isEnabled());
        }
        menu.addSeparator();
    }
    menu.addItem (6, manage.getButtonText());
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&more),
        [safe = juce::Component::SafePointer<OnlineMusicPanel> (this), page = displayedPage,
         resource = selectedResource, row = results.getSelectedRow()] (int id)
        {
            if (! safe || ! safe->more.isShowing()) return;
            if (id == 6) { if (safe->onManageSources) safe->onManageSources (false); return; }
            if (! safe->pageIsCurrent() || safe->displayedPage != page) return;
            if (id <= 3 && (safe->selectedResource != resource || safe->results.getSelectedRow() != row)) return;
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
    for (auto* c : std::initializer_list<juce::Component*> { &provider, &query, &search, &preview, &results, &previous, &next })
        c->setVisible (populated);
    import.setVisible (! populated);
    const auto ready = query.getText().trim().isNotEmpty() && ! v.busy;
    search.setEnabled (ready && allowed ("search")); preview.setEnabled (ready && allowed ("playlist"));
    const auto& p = displayedPage;
    const auto* selected = selectedTrack();
    play.setEnabled (selected && usablePlayback && ! v.busy);
    enqueue.setEnabled (selected && ! v.busy);
    link.setEnabled (selected && selected->externalUrl.isNotEmpty());
    previous.setEnabled (p && v.canGoBack && ! v.busy); next.setEnabled (p && p->nextCursor.isNotEmpty() && ! v.busy);
    manage.setVisible (! populated);
    save.setEnabled (! v.busy); update.setEnabled (! v.busy);
    auto message = v.error.isNotEmpty() ? v.error : v.busy ? juce::String::fromUTF8 ("Loading…") : juce::String {};
    if (message.isEmpty())
    {
        if (! populated) message = "Import and enable an extension with search or playlist access.";
        else if (! cat) message = "Choose a catalogue provider.";
        else if (p) message = (p->name.isEmpty() ? juce::String {} : p->name + juce::String::fromUTF8 (" · "))
            + juce::String (static_cast<int> (p->items.size())) + (p->items.size() == 1 ? " accessible track on this page" : " accessible tracks on this page")
            + (p->total ? juce::String::fromUTF8 (" · ") + juce::String (*p->total) + " total" : juce::String {});
        else message = "Enter search terms or a playlist link.";
        if (selected && ! usablePlayback)
            message += playback && playback->protocol == MusicSourceProtocol::lxDesktop
                ? juce::String::fromUTF8 (" · LX playback requires a catalogue with details.")
                : juce::String::fromUTF8 (" · Choose a playback source.");
    }
    status.setText (message, juce::dontSendNotification); status.setTooltip (message);
    resized();
}
void OnlineMusicPanel::focusSearch() { if (query.isShowing()) { query.grabKeyboardFocus(); query.selectAll(); } }
void OnlineMusicPanel::lookAndFeelChanged() { resized(); }
void OnlineMusicPanel::applyStyles()
{
    const auto target = SkinRenderTarget::onlineCatalog;
    for (auto* c : getChildren())
    {
        const char* glyph = c == &search ? "search" : c == &previous ? "previousPage" : c == &next ? "nextPage"
            : c == &play ? "play" : nullptr;
        if (glyph) adapter.applyActionIcon (*static_cast<juce::TextButton*> (c), *this, target, "action.icon", "action", glyph);
        else adapter.applySlotStyle (*c, *this, target, c == &provider ? "provider" : c == &query ? "query"
            : c == &results ? "results" : c == &status ? "status" : "action");
    }
    adapter.configureTextEditor (query); adapter.configureListBox (results);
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
    const bool direct = populated && ! compact;
    play.setVisible (direct); enqueue.setVisible (direct); link.setVisible (false);
    save.setVisible (direct && playlist); update.setVisible (save.isVisible() && ! matchingPlaylists.isEmpty());
    more.setVisible (populated);
    if (! populated)
    {
        status.setBounds (area.removeFromTop (32)); area.removeFromTop (gap);
        auto actions = area.removeFromTop (32);
        placeSourceActions (adapter, actions, gap, { &import, &manage });
        return;
    }
    auto top = area.removeFromTop (32);
    if (singleLine)
    {
        provider.setBounds (top.removeFromLeft (juce::jmin (220, top.getWidth() / 4)));
        top.removeFromLeft (gap);
        query.setBounds (top.removeFromLeft (juce::jmin (400, top.getWidth() - searchWidth - previewWidth - 2 * gap)));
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
    auto feedback = area.removeFromTop (32);
    if (compact) { placeSourceActions (adapter, feedback, gap, { &more }, true); feedback.removeFromRight (gap); }
    const bool pageable = displayedPage && (sources.view().canGoBack || displayedPage->nextCursor.isNotEmpty());
    previous.setVisible (pageable); next.setVisible (pageable);
    if (pageable)
    {
        placeSourceActions (adapter, feedback, gap, { &previous, &next });
        feedback.removeFromLeft (gap);
    }
    status.setBounds (feedback);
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
