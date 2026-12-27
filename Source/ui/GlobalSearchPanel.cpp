#include "ui/SkinMenu.h"
#include "i18n/TranslationManager.h"
#include "GlobalSearchPanel.h"
#include "app/PlayerController.h"
#include "ui/MusicThumbnail.h"
#include "ui/RecordingVersionDisplay.h"
#include "ui/SourcePanelActions.h"

#include <algorithm>
#include <map>

namespace
{
constexpr auto target = SkinRenderTarget::onlineCatalog;
constexpr int debounceMs = 250;
constexpr int versionWidth = 108;

juce::String sourceLabel (const GlobalSearchResult& hit)
{
    return hit.track.source.isRemote() ? hit.sourceName : I18n::tr ("studio.local");
}

juce::String credits (const TrackItem& track)
{
    juce::StringArray parts { track.artistNames().joinIntoString (", "), track.album };
    parts.removeEmptyStrings();
    return parts.joinIntoString (juce::String::fromUTF8 ("  ·  "));
}
}

GlobalSearchPanel::GlobalSearchPanel (PlayerController& player, JuceSkinAdapter& skin, SearchSurface presentation)
    : surface (presentation), controller (player), sources (player.musicSources()), adapter (skin), results (skin)
{
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    int order = 1;
    for (auto* c : std::initializer_list<juce::Component*> { &query, &submit, &history, &clear,
            &results, &play, &next, &append, &favourite, &playlist })
    {
        addAndMakeVisible (c);
        c->setExplicitFocusOrder (order++);
    }
    for (auto* label : { &heading, &status, &empty, &hint })
        addAndMakeVisible (label);

    query.setInputRestrictions (4096);
    query.history = &sources.searchHistory();
    query.historyScope = "global";
    query.restore = [this] (const auto& entry)
    {
        query.setText (entry.query, false);
        submit.onClick();
        focusSearch();
    };
    query.onHistoryEdited = [this] (const juce::Result&) { refreshHistory(); updateActions(); };
    query.onTextChange = [this] { if (query.getText().trim() != terms) search (false); };
    query.addKeyListener (this);
    history.onClick = [this] { query.showHistory (&history); };
    submit.onClick = [this]
    {
        search (true);
        query.record ({ "global", {}, {}, terms, {} });
    };
    clear.onClick = [this]
    {
        if (isQuick())
        {
            if (onBack) onBack();
            return;
        }
        resetSearch();
        focusSearch();
    };
    addChildComponent (clearHistory);
    clearHistory.setExplicitFocusOrder (order);
    clearHistory.setComponentID ("search.clearHistory");
    clearHistory.onClick = [this] { query.onHistoryEdited (sources.searchHistory().clear (query.historyScope)); };
    status.setJustificationType (juce::Justification::centredRight);
    results.setModel (this);
    results.addKeyListener (this);
    thumbnails.onLocalMiss = [this] (const juce::File& file)
        { if (onArtworkReadFailure) onArtworkReadFailure (file); };
    thumbnails.onChange = [this] { results.repaint(); };

    play.onClick = [this] { perform (CatalogTrackAction::play); };
    next.onClick = [this] { perform (CatalogTrackAction::playNext); };
    append.onClick = [this] { perform (CatalogTrackAction::enqueue); };
    favourite.onClick = [this] { perform (CatalogTrackAction::favourite); };
    playlist.onClick = [this] { showPlaylists(); };
    results.setVisible (false);
    I18n::bind (*this, [this]
    {
        submit.setButtonText (I18n::tr ("library.search"));
        history.setButtonText (I18n::tr ("library.recentSearches"));
        clear.setButtonText (I18n::tr ("studio.clear"));
        clearHistory.setButtonText (I18n::tr ("library.clearAllHistory"));
        play.setButtonText (I18n::tr ("player.play"));
        next.setButtonText (I18n::tr ("library.playNext"));
        append.setButtonText (I18n::tr ("library.addToQueue"));
        favourite.setButtonText (I18n::tr ("player.favourite"));
        playlist.setButtonText (I18n::tr ("library.addToPlaylist"));
        setTitle (isQuick() ? I18n::tr ("player.quickSearch") : I18n::tr ("player.searchMusic"));
        for (auto* button : { &submit, &history, &clear, &play, &next, &append, &favourite, &playlist })
        {
            button->setTitle (button->getButtonText());
            button->setTooltip (button->getButtonText());
        }
        query.setTitle (I18n::tr ("library.searchSongsArtistsOrAlbums"));
        query.setTooltip (I18n::tr ("library.searchAllHint"));
        history.setTitle (query.recentSearchesTitle());
        history.setTooltip (history.getTitle());
        if (isQuick()) clear.setButtonText (I18n::tr ("studio.close"));
        clear.setTitle (isQuick() ? I18n::tr ("library.closeQuick") : I18n::tr ("library.clearSearch"));
        clear.setTooltip (clear.getTitle() + " (Esc)");
        clearHistory.setTitle (I18n::tr ("library.clearRecentMusic"));
        clearHistory.setTooltip (clearHistory.getTitle());
        heading.setTitle (I18n::tr ("library.searchSummary"));
        status.setTitle (I18n::tr ("library.bySource"));
        hint.setTitle (I18n::tr ("library.searchActions"));
        results.setTitle (I18n::tr ("library.results"));
        play.setTooltip (I18n::tr ("player.play") + " (Return)");
        next.setTooltip (I18n::tr ("library.playNext") + " (Shift + Return)");
        append.setTooltip (I18n::tr ("library.addToQueue") + " (" + juce::KeyPress (juce::KeyPress::returnKey,
            juce::ModifierKeys::commandModifier, 0).getTextDescription() + ")");
        favourite.setTitle (I18n::tr ("library.addToFavourites"));
        favourite.setTooltip (favourite.getTitle());
        if (showingHistory())
        {
            heading.setText (I18n::tr ("library.recentSearches"), juce::dontSendNotification);
            results.setTitle (heading.getText());
        }
        results.updateContent();
        updateStatus();
        updateActions();
        resized();
        repaint();
    });
}

GlobalSearchPanel::~GlobalSearchPanel()
{
    stopTimer();
    results.setModel (nullptr);
    if (terms.isNotEmpty()) sources.cancelGlobalSearch (surface);
}

void GlobalSearchPanel::resetSearch()
{
    query.setText ({}, false);
    search (false);
    thumbnails.clear();
}

void GlobalSearchPanel::focusSearch()
{
    if (query.isShowing())
    {
        query.grabKeyboardFocus();
        query.selectAll();
    }
}

void GlobalSearchPanel::visibilityChanged()
{
    if (! isVisible())
    {
        stopTimer();
        if (waitingToSearch || std::ranges::any_of (sources.globalSearchView (surface).sources, &GlobalSearchSource::loading))
        {
            sources.cancelGlobalSearch (surface);
            waitingToSearch = true;
        }
        return;
    }
    if (waitingToSearch) search (false);
    else if (terms.isEmpty()) refreshHistory();
}

void GlobalSearchPanel::refreshHistory()
{
    if (! showingHistory()) return;
    recent.clear();
    for (const auto& entry : sources.searchHistory().entries())
        if (entry.scope == query.historyScope) recent.push_back (entry);
    heading.setText (I18n::tr ("library.recentSearches"), juce::dontSendNotification);
    results.setTitle (I18n::tr ("library.recentSearches"));
    results.deselectAllRows();
    results.setVisible (! recent.empty());
    results.updateContent();
    results.repaint();
    updateStatus();
}

void GlobalSearchPanel::recall (int index)
{
    if (! showingHistory() || ! juce::isPositiveAndBelow (index, getNumRows())) return;
    const auto entry = recent[static_cast<size_t> (index)];
    query.restore (entry);
}

void GlobalSearchPanel::removeSearch (int index)
{
    if (showingHistory() && juce::isPositiveAndBelow (index, getNumRows()))
        query.onHistoryEdited (sources.searchHistory().remove (recent[static_cast<size_t> (index)]));
}

juce::Component* GlobalSearchPanel::refreshComponentForRow (int index, bool, juce::Component* previous)
{
    struct HistoryAction final : juce::Component
    {
        HistoryAction()
        {
            setInterceptsMouseClicks (false, true);
            addAndMakeVisible (remove);
        }
        void resized() override
        {
            remove.setBounds (getLocalBounds().removeFromRight (getHeight()).reduced (3));
        }
        juce::TextButton remove { I18n::tr ("studio.removeLabel") };
    };
    std::unique_ptr<HistoryAction> action (static_cast<HistoryAction*> (previous));
    if (! showingHistory() || ! juce::isPositiveAndBelow (index, getNumRows())) return nullptr;
    if (! action) action = std::make_unique<HistoryAction>();
    auto& remove = action->remove;
    adapter.applyActionIcon (remove, *this, target, "action.icon", "action", "close");
    remove.setButtonText (I18n::tr ("library.remove"));
    remove.setTitle (I18n::format ("library.removeRecentMusic", {{ "query", recent[static_cast<size_t> (index)].query }}));
    remove.setTooltip (remove.getTitle());
    remove.onClick = [this, index] { removeSearch (index); };
    return action.release();
}

void GlobalSearchPanel::search (bool online)
{
    stopTimer();
    const auto text = query.getText().trim();
    if (text != terms)
    {
        terms = text;
        feedback = {};
        recordings.clear();
        hits.clear();
        rows.clear();
        results.setVerticalPosition (0);
    }
    waitingToSearch = ! online && terms.isNotEmpty();
    if (terms.isEmpty())
    {
        sources.cancelGlobalSearch (surface);
        refreshHistory();
    }
    else
        sources.globalSearch (terms, online, surface);
    refresh();
    if (waitingToSearch) startTimer (debounceMs);
}

void GlobalSearchPanel::timerCallback()
{
    if (waitingToSearch) search (true);
    else refresh();
}

void GlobalSearchPanel::refresh()
{
    const auto& view = sources.globalSearchView (surface);
    if (revision == view.revision) return;
    revision = view.revision;

    // Each catalogue can insert rows ahead of the cursor. Keep disclosure and selection by track ID.
    const auto* selected = resultAt (results.getSelectedRow());
    const auto selection = selected ? selected->track.id : juce::String {};
    std::map<juce::String, bool> previous;
    for (const auto& recording : recordings)
        if (recording.versions.size() > 1)
            previous.emplace (hits[recording.versions.front()].track.id, recording.expanded);

    hits = view.results;
    recordings.clear();
    std::vector<const TrackItem*> tracks;
    tracks.reserve (hits.size());
    for (const auto& hit : hits) tracks.push_back (&hit.track);
    for (auto& group : RecordingVersions::group (tracks))
    {
        bool expanded = false;
        if (group.size() > 1)
        {
            auto first = std::find_if (group.begin(), group.end(), [&] (auto i) { return previous.contains (tracks[i]->id); });
            if (first != group.end()) expanded = previous.at (tracks[*first]->id);
            else
            {
                const auto playable = [&] (auto i) { return tracks[i]->available; };
                first = std::find_if (group.begin(), group.end(), [&] (auto i) { return tracks[i]->id == selection; });
                if (first == group.end()) first = std::find_if (group.begin(), group.end(), playable);
                else if (! playable (*first)) expanded = std::any_of (group.begin(), group.end(), playable);
            }
            if (first != group.end()) std::rotate (group.begin(), first, first + 1);
        }
        recordings.push_back ({ std::move (group), expanded });
    }
    updateRows (selection);
    updateStatus();
    updateActions();
}

void GlobalSearchPanel::updateRows (const juce::String& selection)
{
    const auto before = results.getSelectedRow();
    auto* viewport = results.getViewport();
    const auto scroll = viewport->getViewPositionY();
    rows.clear();
    int selected = -1;
    for (size_t i = 0; i < recordings.size(); ++i)
    {
        const auto& recording = recordings[i];
        for (const auto hit : recording.versions)
        {
            if (hits[hit].track.id == selection) selected = static_cast<int> (rows.size());
            rows.push_back ({ i, hit });
            if (! recording.expanded) break;
        }
    }
    if (! showingHistory()) results.setTitle (I18n::tr ("library.results"));
    results.setVisible (getNumRows() > 0);
    if (onRowsChanged) onRowsChanged();
    results.updateContent();
    if (! rows.empty())
    {
        results.selectRow (juce::jmax (0, selected), true);
        if (selected >= 0 && before >= 0)
            viewport->setViewPosition (0, scroll + (selected - before) * results.getRowHeight());
    }
    results.repaint();
}

void GlobalSearchPanel::updateStatus()
{
    const auto& view = sources.globalSearchView (surface);
    int libraryCount = 0;
    for (const auto& item : hits)
        if (item.track.inLibrary) ++libraryCount;
    juce::StringArray summary, details;
    details.add (I18n::tr ("player.library") + " " + juce::String (libraryCount));
    summary.add (view.sources.empty() ? I18n::tr ("player.library") : details[0]);
    bool loading = false;
    for (const auto& source : view.sources)
    {
        const auto name = source.sourceName + " ";
        loading |= source.loading;
        const auto state = source.loading ? juce::String::fromUTF8 ("…") : juce::String (source.count);
        summary.add (name + (source.error.isNotEmpty() ? I18n::tr ("library.sourceFailed") : state));
        details.add (name + (source.error.isNotEmpty() ? I18n::diagnostic (source.error) : state));
    }
    if (loading) startTimer (60);
    else if (! waitingToSearch) stopTimer();

    auto count = juce::String (recordings.size()) + (recordings.size() == 1 ? I18n::tr ("library.songSuffix") : I18n::tr ("library.songsSuffix"));
    if (hits.size() > recordings.size())
        count += juce::String::fromUTF8 (" · ") + juce::String (hits.size()) + I18n::tr ("library.versionsSuffix");
    if (terms.isNotEmpty()) heading.setText (count, juce::dontSendNotification);
    status.setText (terms.isEmpty() ? I18n::tr ("library.allCatalogs")
                                   : summary.joinIntoString (juce::String::fromUTF8 ("   ·   ")), juce::dontSendNotification);
    status.setTooltip (terms.isEmpty() ? status.getText() : details.joinIntoString ("\n"));
    status.setDescription (status.getTooltip());
    empty.setVisible (rows.empty());
    empty.setText (terms.isEmpty() ? query.getTitle()
        : loading || waitingToSearch ? I18n::tr ("library.searchingAction") : I18n::tr ("library.noMatchingSongs"), juce::dontSendNotification);
    submit.setEnabled (terms.isNotEmpty());
    resized();
}

const GlobalSearchResult* GlobalSearchPanel::resultAt (int index) const
{
    if (! juce::isPositiveAndBelow (index, static_cast<int> (rows.size()))) return nullptr;
    return &hits[rows[static_cast<size_t> (index)].hit];
}

void GlobalSearchPanel::selectedRowsChanged (int)
{
    feedback = {};
    updateActions();
}

void GlobalSearchPanel::updateActions()
{
    const auto* hit = resultAt (results.getSelectedRow());
    const auto playable = hit && hit->track.available;
    for (auto* button : { &play, &next, &append })
        button->setEnabled (playable);
    favourite.setEnabled (hit != nullptr);
    playlist.setEnabled (hit != nullptr);
    auto message = I18n::diagnostic (sources.searchHistory().storageError());
    if (message.isEmpty() && feedback) message = feedback();
    if (message.isEmpty() && hit && ! playable) message = I18n::tr ("library.noPlayback");
    if (message.isEmpty() && hit)
    {
        const auto& group = recordings[rows[static_cast<size_t> (results.getSelectedRow())].recording];
        message = I18n::tr ("library.selectKeys");
        if (group.versions.size() > 1)
            message += (group.expanded ? I18n::tr ("library.collapseKeys") : I18n::tr ("library.versionsKeys"));
        message += I18n::tr ("library.playKeys");
    }
    if (rows.empty())
    {
        if (message.isNotEmpty()) empty.setText (message, juce::dontSendNotification);
        empty.setTooltip (message);
    }
    hint.setText (message, juce::dontSendNotification);
    hint.setTooltip (message);
}

void GlobalSearchPanel::perform (CatalogTrackAction action, const juce::String& playlistId)
{
    const auto* hit = resultAt (results.getSelectedRow());
    if (! hit || query.getText().trim() != terms) return;
    PlayerMusicSources::OfflineMessage failure;
    const auto result = sources.useSearchResult (*hit, action, playlistId, &failure);
    if (result.failed())
    {
        feedback = failure ? std::move (failure)
                           : [raw = result.getErrorMessage()] { return I18n::diagnostic (raw); };
        updateActions();
        return;
    }

    query.record ({ "global", {}, {}, terms, {} });
    switch (action)
    {
        case CatalogTrackAction::play: break;
        case CatalogTrackAction::playNext: feedback = [] { return I18n::tr ("library.playingNext"); }; break;
        case CatalogTrackAction::enqueue: feedback = [] { return I18n::tr ("library.addedToQueue"); }; break;
        case CatalogTrackAction::favourite: feedback = [] { return I18n::tr ("library.addedToFavourites"); }; break;
        case CatalogTrackAction::library:
            if (controller.getLibrary().getPlaylist (playlistId) != nullptr)
                feedback = [this, playlistId]
                {
                    if (const auto* list = controller.getLibrary().getPlaylist (playlistId))
                        return I18n::tr ("library.addedToPrefix") + list->name;
                    return juce::String {};
                };
            break;
    }
    updateActions();
    if (onChanged) onChanged();
    if (isQuick() && action == CatalogTrackAction::play && onBack) onBack();
}

void GlobalSearchPanel::showPlaylists()
{
    const auto* current = resultAt (results.getSelectedRow());
    if (! current) return;
    juce::PopupMenu menu;
    juce::StringArray ids;
    for (const auto& saved : controller.getLibrary().getPlaylists())
        if (! saved.smartRules)
        {
            ids.add (saved.id);
            menu.addItem (ids.size(), saved.name);
        }
    if (! ids.isEmpty()) menu.addSeparator();
    SkinMenu::add (menu, "playlistAdd", ids.size() + 1, I18n::tr ("library.newPlaylist"));
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&playlist).withDeletionCheck (*this),
        [safe = juce::Component::SafePointer<GlobalSearchPanel> (this), choices = std::move (ids),
         track = current->track.id, generation = current->generation] (int choice)
        {
            if (! safe || choice == 0) return;
            const auto* item = safe->resultAt (safe->results.getSelectedRow());
            if (! item || item->track.id != track || safe->sources.globalSearchView (safe->surface).generation != generation) return;
            const auto id = choice <= choices.size() ? choices[choice - 1] : safe->controller.createSavedPlaylist (I18n::tr ("library.newPlaylist"));
            if (id.isNotEmpty()) safe->perform (CatalogTrackAction::library, id);
        });
}

bool GlobalSearchPanel::keyPressed (const juce::KeyPress& key, juce::Component* sender)
{
    if (sender == &query)
    {
        if (key != juce::KeyPress::escapeKey && query.getText().trim() != terms) search (false);
        if (key == juce::KeyPress::downKey && terms.isEmpty() && isQuick()) return false;
        if ((key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey)
            && (query.getCaretPosition() != query.getTotalNumChars() || ! query.getHighlightedRegion().isEmpty()))
            return false;
    }
    return keyPressed (key);
}

bool GlobalSearchPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        if (isQuick() || ! query.isEmpty()) clear.onClick();
        else if (onBack) onBack();
        return true;
    }
    const int row = results.getSelectedRow();
    if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey)
    {
        if (getNumRows() > 0)
            results.selectRow (juce::jlimit (0, getNumRows() - 1, row + (key == juce::KeyPress::upKey ? -1 : 1)));
        return true;
    }
    if (showingHistory())
    {
        if (row < 0) return false;
        if (key == juce::KeyPress::returnKey) recall (row);
        else if (key == juce::KeyPress::deleteKey && results.hasKeyboardFocus (true)) removeSearch (row);
        else return false;
        return true;
    }
    const auto toggle = key == juce::KeyPress (juce::KeyPress::downKey, juce::ModifierKeys::altModifier, 0);
    if (toggle || key == juce::KeyPress::rightKey || key == juce::KeyPress::leftKey)
    {
        if (! resultAt (row)) return false;
        const auto& group = recordings[rows[static_cast<size_t> (row)].recording];
        if (group.versions.size() < 2) return false;
        const auto open = toggle ? ! group.expanded : key == juce::KeyPress::rightKey;
        if (open == group.expanded) return false;
        expand (row, open);
        return true;
    }
    if (! key.isKeyCode (juce::KeyPress::returnKey)) return false;
    if (rows.empty())
    {
        if (terms.isNotEmpty()) submit.onClick();
    }
    else
    {
        const auto mods = key.getModifiers();
        perform (mods.isShiftDown() ? CatalogTrackAction::playNext
                 : mods.isCommandDown() ? CatalogTrackAction::enqueue : CatalogTrackAction::play);
    }
    return true;
}

void GlobalSearchPanel::expand (int row, bool open)
{
    const auto& item = rows[static_cast<size_t> (row)];
    auto& recording = recordings[item.recording];
    recording.expanded = open;
    if (! open)
    {
        auto& versions = recording.versions;
        auto chosen = std::find (versions.begin(), versions.end(), item.hit);
        std::rotate (versions.begin(), chosen, chosen + 1);
    }
    updateRows (hits[item.hit].track.id);
    updateActions();
    results.scrollToEnsureRowIsOnscreen (results.getSelectedRow() + (open ? 1 : 0));
}

bool GlobalSearchPanel::overDisclosure (int index, const juce::MouseEvent& e) const
{
    const auto& row = rows[static_cast<size_t> (index)];
    const auto& group = recordings[row.recording];
    return group.versions.size() > 1 && row.hit == group.versions.front()
        && results.getLocalPoint (e.eventComponent, e.getPosition()).x >= results.getRowPosition (index, true).getRight() - versionWidth;
}

void GlobalSearchPanel::listBoxItemClicked (int index, const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || e.getNumberOfClicks() != 1) return;
    if (showingHistory()) { recall (index); return; }
    if (resultAt (index) && overDisclosure (index, e))
        expand (index, ! recordings[rows[static_cast<size_t> (index)].recording].expanded);
}

void GlobalSearchPanel::listBoxItemDoubleClicked (int index, const juce::MouseEvent& e)
{
    if (resultAt (index) && ! e.mods.isPopupMenu() && ! overDisclosure (index, e))
        returnKeyPressed (index);
}

void GlobalSearchPanel::returnKeyPressed (int index)
{
    if (showingHistory()) { recall (index); return; }
    results.selectRow (index);
    perform (CatalogTrackAction::play);
}

juce::String GlobalSearchPanel::getNameForRow (int index)
{
    if (showingHistory() && juce::isPositiveAndBelow (index, getNumRows())) return recent[static_cast<size_t> (index)].query;
    const auto* hit = resultAt (index);
    if (! hit) return {};
    const auto& row = rows[static_cast<size_t> (index)];
    const auto& group = recordings[row.recording];
    auto name = hit->track.title + ", " + hit->track.artist + ", "
        + RecordingVersions::description (hit->track, sourceLabel (*hit), &sources.view().configuration);
    if (const auto options = RecordingVersions::qualityOptions (hit->track, sources.view().configuration); options.isNotEmpty())
        name += ", " + options;
    if (row.hit == group.versions.front() && group.versions.size() > 1)
        name += ", " + juce::String (group.versions.size()) + (group.expanded ? I18n::tr ("library.expandedVersions") : I18n::tr ("library.collapsedVersions"));
    if (! hit->track.available) name += I18n::tr ("library.noPlaybackSuffix");
    return name;
}

juce::String GlobalSearchPanel::getTooltipForRow (int index)
{
    if (const auto* hit = resultAt (index))
        return getNameForRow (index) + "\n" + sources.locationDescription (hit->track);
    return {};
}

void GlobalSearchPanel::paintListBoxItem (int index, juce::Graphics& g, int width, int height, bool selected)
{
    if (showingHistory())
    {
        const auto state = results.rowState (index, selected);
        auto area = juce::Rectangle<float> (static_cast<float> (width - height), static_cast<float> (height));
        auto glyph = area.removeFromLeft (static_cast<float> (height));
        adapter.drawListBoxRow (g, results, index, width, height, selected, getNameForRow (index), {}, {},
            JuceSkinAdapter::ListBoxRowGeometry { area, {}, {}, {}, {} }, state.hover, state.pressed, true);
        if (const auto path = PlayerComponentCatalog::fallbackIconPath ("history"))
        {
            const auto style = adapter.slotTextStyleFor (*this, target, "status", {});
            g.setColour (style ? style->colour : findColour (juce::Label::textColourId));
            g.strokePath (*path, juce::PathStrokeType (1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                          path->getTransformToScaleToFit (glyph.withSizeKeepingCentre (13.f, 13.f), true));
        }
        return;
    }
    const auto* hit = resultAt (index);
    if (! hit) return;
    const auto& track = hit->track;
    const auto& row = rows[static_cast<size_t> (index)];
    const auto& group = recordings[row.recording];
    const auto child = row.hit != group.versions.front();
    const auto multiple = ! child && group.versions.size() > 1;
    auto area = juce::Rectangle<float> (static_cast<float> (width), static_cast<float> (height));
    auto end = area.removeFromRight (versionWidth);
    const auto arrow = multiple ? end.removeFromRight (18.f) : juce::Rectangle<float>();
    const auto metadata = area.removeFromRight (juce::jmin (280.f, area.getWidth() * 0.47f));
    const auto artwork = takeMusicThumbnail (area, adapter, *this, target);
    area = area.reduced (0, juce::jmax (0.f, (area.getHeight() - 40.f) * 0.5f));
    auto source = metadata.withY (area.getY()).withHeight (area.getHeight());
    auto detail = area.removeFromBottom (area.getHeight() * 0.47f);
    const auto quality = RecordingVersions::quality (track, &sources.view().configuration);
    const auto format = quality.isNotEmpty() ? source.removeFromBottom (detail.getHeight()) : juce::Rectangle<float>();
    const auto tail = multiple ? juce::String (group.versions.size()) + I18n::tr ("library.versionsSuffix")
                               : RecordingVersions::duration (track.durationSeconds);
    const auto state = results.rowState (index, selected);
    const auto& first = hits[group.versions.front()].track;
    const auto subtitle = credits (track);
    const bool sameTitle = child && track.title == first.title && subtitle == credits (first);
    const auto name = sameTitle ? sourceLabel (*hit) : track.title;
    const auto detailText = sameTitle ? quality : subtitle;
    const auto origin = sameTitle ? juce::String{} : sourceLabel (*hit);
    const auto formatText = sameTitle ? juce::String{} : quality;
    if (sameTitle)
    {
        area.setRight (metadata.getRight());
        detail.setRight (metadata.getRight());
    }
    adapter.drawListBoxRow (g, results, index, width, height, selected, name, detailText, tail,
        JuceSkinAdapter::ListBoxRowGeometry { area, detail, end, source, format },
        state.hover, state.pressed, track.available, origin, formatText);
    const auto style = adapter.tableCellTextStyleFor (results, index, selected,
        { name, detailText, tail, origin, formatText }, end, "duration", tail);
    const auto ink = style ? style->colour : results.findColour (juce::Label::textColourId);
    if (multiple)
    {
        if (const auto path = PlayerComponentCatalog::fallbackIconPath (group.expanded ? "sectionExpanded" : "sectionCollapsed"))
        {
            const juce::Graphics::ScopedSaveState saved (g);
            g.setColour (ink);
            g.strokePath (*path, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                          path->getTransformToScaleToFit (arrow.withSizeKeepingCentre (9.f, 9.f), true));
        }
    }
    if (child)
    {
        const auto x = artwork.getCentreX(), y = artwork.getCentreY();
        const auto last = row.hit == group.versions.back();
        juce::Path branch;
        branch.startNewSubPath (x, 0.f);
        branch.lineTo (x, last ? y - 5.f : static_cast<float> (height));
        if (last) branch.quadraticTo (x, y, x + 5.f, y);
        else branch.startNewSubPath (x, y);
        branch.lineTo (artwork.getRight(), y);
        g.setColour (ink.withMultipliedAlpha (.55f));
        g.strokePath (branch, juce::PathStrokeType (1.f));
        return;
    }
    const auto online = track.source.kind == TrackSource::Kind::catalog && hit->sourceId.isNotEmpty();
    const auto* saved = track.libraryId.isEmpty() ? nullptr : controller.getLibrary().getTrack (track.libraryId);
    const auto image = thumbnails.getLocal (controller.resolveArtworkFile (saved ? saved->artworkCacheKey : track.artworkCacheKey),
                                            online ? track.artworkUrl : juce::String {});
    drawMusicThumbnail (g, adapter, *this, target, artwork, image, "song", ink);
}

GlobalSearchPanel::Metrics GlobalSearchPanel::metrics() const
{
    const auto style = adapter.controlStyleFor (*this, target);
    const int inset = isQuick() ? sourcePanelLength (adapter, *this, target, "metrics.controlPaddingX", 12, 10, 24)
                    : style && style->padding ? juce::roundToInt (*style->padding) : 0;
    return { inset, juce::jlimit (4, 12, style && style->itemGap ? juce::roundToInt (*style->itemGap) : 6),
             sourcePanelLength (adapter, *this, target, "metrics.online.toolbarHeight", 34, 32, 44),
             sourcePanelLength (adapter, *this, target, "metrics.online.albumRowHeight", 52, 44, 72) };
}

int GlobalSearchPanel::quickHeight() const
{
    const auto [inset, gap, bar, row] = metrics();
    const int header = 2 * inset + bar + gap;
    if (rows.empty()) return header + 22;
    return header + 2 * bar + 3 * gap + row * static_cast<int> (juce::jmin (rows.size(), size_t{7}));
}

void GlobalSearchPanel::resized()
{
    if (getLocalBounds().isEmpty()) return;
    const auto icon = [this] (juce::TextButton& button, const char* glyph)
    {
        adapter.applyActionIcon (button, *this, target, "action.icon", "action", glyph);
    };
    icon (submit, "search");
    icon (history, "history");
    icon (clear, "close");
    icon (play, "play");
    icon (append, "queue");
    icon (favourite, "favourite");
    icon (playlist, "playlistAdd");
    const bool integrated = isIconOnlyAction (submit) && isIconOnlyAction (history)
        && adapter.hasSlotStyle (*this, target, "query.integrated");
    adapter.applySlotStyle (query, *this, target, integrated ? "query.integrated" : "query");
    adapter.applySlotStyle (clearHistory, *this, target, "section.link", "action");
    icon (next, "playNext");
    adapter.applySlotStyle (heading, *this, target, "heading", "status");
    for (auto* label : { &status, &empty, &hint })
        adapter.applySlotStyle (*label, *this, target, "status");
    adapter.applySlotStyle (results, *this, target, "results");
    adapter.configureListBox (results);
    adapter.configureListContentClip (results, SkinRenderTarget::table);

    const auto [inset, gap, barHeight, rowHeight] = metrics();
    auto body = getLocalBounds().reduced (inset);
    const bool start = terms.isEmpty();
    history.setVisible (isQuick());
    clear.setVisible (isQuick() || ! start);
    auto toolbar = body.removeFromTop (barHeight);
    if (isQuick())
    {
        placeSourceActions (adapter, toolbar, gap, { &clear }, true);
        toolbar.removeFromRight (gap);
    }
    if (integrated)
    {
        query.setBounds (toolbar);
        const int size = sourcePanelLength (adapter, *this, target, "metrics.online.searchActionWidth", 32, 28, 44);
        submit.setBounds (toolbar.removeFromLeft (size));
        if (isQuick()) history.setBounds (toolbar.removeFromRight (size));
        if (! isQuick() && ! start) clear.setBounds (toolbar.removeFromRight (size));
    }
    else
    {
        if (isQuick()) placeSourceActions (adapter, toolbar, gap, { &submit, &history }, true);
        else if (start) placeSourceActions (adapter, toolbar, gap, { &submit }, true);
        else placeSourceActions (adapter, toolbar, gap, { &submit, &clear }, true);
        query.setBounds (toolbar.withTrimmedRight (gap));
    }
    adapter.configureTextEditor (query);
    query.setTextToShowWhenEmpty (I18n::tr ("library.searchPlaceholder"), query.findColour (juce::TextEditor::textColourId).withMultipliedAlpha (.62f));

    if (integrated)
    {
        auto indents = query.getBorder();
        indents.setRight (isQuick() ? history.getWidth() : start ? indents.getRight() : clear.getWidth());
        query.setBorder (indents);
    }
    body.removeFromTop (isQuick() ? gap : 2 * gap);
    const bool showRecent = showingHistory() && ! recent.empty();
    for (auto* button : { &play, &next, &append, &favourite, &playlist })
        button->setVisible (! rows.empty());
    heading.setVisible (showRecent || ! rows.empty());
    hint.setVisible (! rows.empty());
    clearHistory.setVisible (showRecent);
    status.setVisible (! start);
    empty.setVisible (rows.empty() && (! showRecent || sources.searchHistory().storageError().isNotEmpty()));
    auto summary = body.removeFromTop (barHeight);
    const auto inlineWidth = sourceActionWidth (adapter, play, barHeight) + sourceActionWidth (adapter, next, barHeight)
        + sourceActionWidth (adapter, append, barHeight) + sourceActionWidth (adapter, favourite, barHeight)
        + sourceActionWidth (adapter, playlist, barHeight) + 5 * gap;
    const bool inlineActions = ! isQuick() && ! rows.empty() && summary.getWidth() >= inlineWidth + 210;
    if (inlineActions)
    {
        placeSourceActions (adapter, summary, gap, { &play, &next, &append, &favourite, &playlist }, true);
        summary.removeFromRight (gap);
    }
    if (heading.isVisible())
        heading.setBounds (summary.removeFromLeft (juce::jmin (summary.getWidth(), hits.size() > recordings.size() ? 196 : 138)));
    if (showRecent)
    {
        placeSourceActions (adapter, summary, gap, { &clearHistory }, true);
        if (empty.isVisible()) empty.setBounds (body.removeFromTop (barHeight));
    }
    else if (empty.isVisible())
    {
        if (start && sources.searchHistory().storageError().isEmpty())
            empty.setText (sources.searchHistory().enabled() || isQuick()
                ? I18n::tr ("library.searchAllIntro")
                : I18n::tr ("library.historyPaused"), juce::dontSendNotification);
        empty.setBounds (start ? summary : summary.removeFromLeft (summary.getWidth() / 2));
    }
    status.setBounds (summary);
    body.removeFromTop (gap);
    if (showRecent)
    {
        results.setRowHeight (barHeight + gap);
        results.setBounds (body.removeFromTop (results.getRowHeight() * getNumRows()));
    }
    if (rows.empty()) return;
    auto controls = body.removeFromBottom (barHeight);
    if (! inlineActions)
        placeSourceActions (adapter, controls, gap, { &play, &next, &append, &favourite, &playlist }, true);
    hint.setBounds (controls.withTrimmedRight (gap));
    body.removeFromBottom (2 * gap);
    results.setRowHeight (rowHeight);
    results.setBounds (body);
}

void GlobalSearchPanel::paint (juce::Graphics& g)
{
    if (isQuick())
    {
        const juce::String palette = controller.isDarkAppearance() ? "colors.studio." : "colors.listening.";
        const auto base = findColour (juce::ResizableWindow::backgroundColourId);
        const auto face = adapter.colourTokenFor (*this, target, palette + "menu", base).withAlpha (1.f);
        const auto radius = adapter.metricTokenFor (*this, target, "metrics.workspaceRadius", 6.f);
        const auto box = getLocalBounds().toFloat().reduced (.5f);
        g.setColour (face);
        g.fillRoundedRectangle (box, radius);
        g.setColour (adapter.colourTokenFor (*this, target, palette + "border", face.contrasting (.15f)));
        g.drawRoundedRectangle (box, radius, 1.f);
    }
    else
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().toFloat();
        adapter.drawCustomComponent (g, *this, target, context);
    }
    if (rows.empty() || play.getY() < results.getY()) return;
    const auto style = adapter.slotTextStyleFor (*this, target, "status", {});
    const auto ink = style ? style->colour : findColour (juce::Label::textColourId);
    g.setColour (ink.withMultipliedAlpha (.2f));
    const auto middle = results.getBounds().toFloat();
    g.drawHorizontalLine ((play.getY() + results.getBottom()) / 2, middle.getX(), middle.getRight());
}
