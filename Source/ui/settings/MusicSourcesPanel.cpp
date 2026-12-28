#include "MusicSourcesPanel.h"
#include "ui/SkinMenu.h"
#include "ui/SourcePanelActions.h"

#include <cmath>

namespace
{
constexpr std::array<int, 6> cacheBudgetsMiB { 256, 512, 1024, 2048, 4096, 8192 };
constexpr auto saveBeforeImport = "Save the connection to import.";
using DownloadState = OfflineRecording::State;

bool canRetry (const OfflineRecording& item)
{
    return item.state == DownloadState::failed || item.state == DownloadState::cancelled;
}

juce::String offlineDetail (const OfflineRecording& item)
{
    switch (item.state)
    {
        case DownloadState::saved: return juce::File::descriptionOfSizeInBytes (item.bytes);
        case DownloadState::queued: return "Queued";
        case DownloadState::downloading:
            return item.bytes > 0 ? juce::String (juce::roundToInt (100.0 * static_cast<double> (item.received)
                                                    / static_cast<double> (item.bytes))) + "%"
                                  : juce::String::fromUTF8 ("Starting…");
        case DownloadState::cancelling: return juce::String::fromUTF8 ("Stopping…");
        case DownloadState::cancelled: return item.received > 0 ? "Paused" : "Cancelled";
        case DownloadState::failed: return "Failed";
    }
    return {};
}

void label (juce::Label& l, const juce::String& text)
{
    l.setText (text, juce::dontSendNotification);
    l.setTooltip (text);
}

juce::String taskFeedback (const MusicSourceView& view)
{
    // Persistent configuration errors are rendered directly from the live view.
    if (view.error.isEmpty()) return view.message;
    return view.error == view.configurationError ? juce::String {} : view.error;
}

void populate (juce::ComboBox& box, const juce::StringArray& names, int selected)
{
    bool sameItems = names.size() == box.getNumItems();
    for (int i = 0; sameItems && i < names.size(); ++i) sameItems = names[i] == box.getItemText (i);
    if (! sameItems)
    {
        box.clear (juce::dontSendNotification);
        box.addItemList (names, 1);
    }
    box.setSelectedItemIndex (selected, juce::dontSendNotification);
}

juce::String capabilityName (const juce::String& action)
{
    static const std::map<juce::String, juce::String> names {
        { "resolve", "Playback" }, { "musicUrl", "Playback" }, { "details", "Tracks" },
        { "album", "Albums" }, { "artist", "Artists" },
        { "search", "Search" }, { "playlist", "Playlists" }, { "lyrics", "Lyrics" },
        { "lyric", "Lyrics" }, { "artwork", "Cover artwork" }, { "pic", "Cover artwork" }
    };
    if (const auto found = names.find (action); found != names.end()) return found->second;
    return action.substring (0, 1).toUpperCase() + action.substring (1).replaceCharacters ("_-", "  ");
}

juce::String summarise (const ImportedMusicSource& source)
{
    juce::StringArray summary;
    if (source.version.isNotEmpty()) summary.add ("v" + source.version.trimCharactersAtStart ("vV"));
    summary.add (juce::String (static_cast<int> (source.providers.size()))
                 + (source.providers.size() == 1 ? " provider" : " providers"));
    return summary.joinIntoString (juce::String::fromUTF8 (" · "));
}

void describe (const ImportedMusicSource& source, bool reviewing, const auto& add)
{
    const auto separator = juce::String::fromUTF8 (" · ");
    juce::StringArray identity;
    if (reviewing) identity.add (source.name);
    if (reviewing && source.version.isNotEmpty()) identity.add ("v" + source.version.trimCharactersAtStart ("vV"));
    if (source.author.isNotEmpty()) identity.add (source.author);
    if (! identity.isEmpty()) add (identity.joinIntoString (separator));
    for (const auto& [id, provider] : source.providers)
    {
        const auto name = provider.name.equalsIgnoreCase (id) ? provider.name : provider.name + " (" + id + ")";
        add (name, true);
        juce::StringArray browse, details, media;
        for (const auto& action : provider.actions)
        {
            auto& group = action == "search" || action == "collections" || action == "playlist" ? browse
                        : action == "artist" || action == "album" || action == "details" ? details : media;
            group.addIfNotAlreadyThere (capabilityName (action));
        }
        if (! browse.isEmpty()) add ("Browse" + separator + browse.joinIntoString (", "));
        if (! details.isEmpty()) add ("Details" + separator + details.joinIntoString (", "));
        if (! media.isEmpty()) add ("Media" + separator + media.joinIntoString (", "));
        if (! provider.qualities.isEmpty()) add ("Quality" + separator + provider.qualities.joinIntoString (", "));
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (provider.hasValidAccount (source.protocol))
        {
            const auto& account = provider.account;
            add ((account.usesWebsite() ? "Website (WebKit)" : "Account API") + separator + account.serviceUrl);
            const auto& features = account.capabilities;
            const bool legacy = features.isEmpty();
            juce::StringArray access { account.usesWebsite() ? "Sign in" : "QR sign-in" }, library { "Playlists" };
            if (features.contains ("account")) access.add ("Profile");
            access.add ("Disconnect");
            if (features.contains ("liked") || (legacy && account.website.likedPage.isNotEmpty())) library.add ("Liked songs");
            if (features.contains ("daily") || (legacy && account.website.dailyPage.isNotEmpty())) library.add ("Daily picks");
            if (features.contains ("recommendations")) library.add ("Recommendations");
            add ("Account" + separator + access.joinIntoString (", "));
            add ("Library" + separator + library.joinIntoString (", "));
            if (account.scope.isNotEmpty()) add ("Requested access" + separator + account.scope);
        }
       #endif
    }
}
}

MusicSourcesPanel::MusicSourcesPanel (PlayerMusicSources& s, JuceSkinAdapter& skin, MusicDirectoriesPanel& directories, OpenLink opener)
    : sources (s), adapter (skin), localFolders (directories), openLink (std::move (opener)), items (skin, "Item", "Path", "Type")
{
    addAndMakeVisible (scroll);
    addChildComponent (feedback);
    scroll.setViewedComponent (&form, false);
    scroll.setScrollBarsShown (true, false);
    int order = 0;
    const auto addControl = [&] (juce::Component& c)
    {
        form.addAndMakeVisible (c);
        if (! dynamic_cast<juce::Label*> (&c)) c.setExplicitFocusOrder (++order);
    };
    addControl (areaLabel); addControl (area);
    label (areaLabel, "Music Sources"); area.setTitle ("Music Sources");
    area.addItem ("Folders", folders);
    area.addItem ("WebDAV", webDav);
    if (MusicSourceRuntime::available) area.addItem ("Extensions", extensions);
    area.addItem ("Cache", cache);
    area.setSelectedId (folders, juce::dontSendNotification);
    form.addChildComponent (folderContent);
    folderContent.setTitle ("Local music folders");
    localFolders.addTo (folderContent);
    for (size_t i = 0; i < navigation.size(); ++i)
    {
        auto& tab = navigation[i];
        tab.setRadioGroupId (1); tab.setClickingTogglesState (true);
        tab.setButtonText (area.getItemText (static_cast<int> (i)));
        tab.setTitle (tab.getButtonText() + " settings");
        tab.setToggleState (i == 0, juce::dontSendNotification);
        tab.onClick = [this, i] { area.setSelectedItemIndex (static_cast<int> (i), juce::sendNotificationSync); };
        addControl (tab);
    }
    addControl (connectionLabel); addControl (connections); addControl (removeConnection);
    label (connectionLabel, "Connection"); connections.setTitle ("Saved WebDAV connection");
    const juce::StringArray names { "Name", "Server URL", "Root path", "User", "Password" };
    for (size_t i = 0; i < fields.size(); ++i)
    {
        const auto& fieldName = names[static_cast<int> (i)];
        label (fieldLabels[i], i < 2 ? fieldName + " (required)" : fieldName);
        fields[i].setTitle (fieldName);
        addControl (fieldLabels[i]); addControl (fields[i]);
        fields[i].onTextChange = [this]
        {
            if (updating) return;
            resetWebDavListing();
            refresh();
        };
    }
    fields[0].setDescription ("Required to save a connection.");
    fields[1].setDescription ("Required to test, browse or save a connection.");
    fields[4].setPasswordCharacter (0x2022);
    fields[4].setTooltip ("Leave blank to keep the saved password for this server and user.");
    test.setTooltip ("Check the server and credentials before saving.");
    list.setTooltip ("Browse folders before or after saving the connection.");
    for (auto* c : std::initializer_list<juce::Component*> { &test, &list, &save, &directory, &up, &edit, &open, &add, &items,
        &budgetLabel, &cacheBudget, &usage, &measure, &clear, &cacheModeLabel, &cacheMode, &preloadLabel, &preloadCount, &preloadStatus,
        &playbackHeading, &storageHeading, &offlineHeading, &coverBudgetLabel, &coverBudget, &coverUsage, &coverDetail, &cleanCovers, &clearCoverCache }) addControl (*c);
    if constexpr (MusicSourceRuntime::available)
        for (auto* c : std::initializer_list<juce::Component*> { &extensionLabel, &installed, &enabled, &extensionActions,
            &guide, &inspect, &importTitle, &scriptLabel, &trustHint, &scriptUrl, &inspectLink, &chooseFile, &closeImport,
            &updateStatus, &checkUpdate, &accept, &dismiss, &providerLabel, &provider, &catalogueLabel, &catalogue, &playbackLabel,
            &playback, &qualityLabel, &quality, &lyricsLabel, &lyrics, &updateNotice, &homepage, &updateLink,
            &assignments, &candidate, &extensionSummary, &extensionDetails }) addControl (*c);
    label (assignments, "Online Sources");
    label (candidate, "Package to install");
    status.setTitle ("Source task status"); progress.setTitle ("Source task progress");
    feedback.addAndMakeVisible (status); feedback.addAndMakeVisible (progress); feedback.addAndMakeVisible (cancel);
    cancel.setTitle ("Cancel source task");
    cancel.setTooltip ("Cancel the active source task");
    cancel.setExplicitFocusOrder (++order);
    for (const auto& [l, box, name] : { std::tuple { &extensionLabel, &installed, "Installed extensions" },
        { &providerLabel, &provider, "Provider" }, { &catalogueLabel, &catalogue, "Catalogue source" },
        { &playbackLabel, &playback, "Playback source" }, { &qualityLabel, &quality, "Audio quality" },
        { &lyricsLabel, &lyrics, "Lyrics source" }, { &budgetLabel, &cacheBudget, "Audio cache budget" },
        { &cacheModeLabel, &cacheMode, "Current track caching" }, { &preloadLabel, &preloadCount, "Upcoming tracks" } })
    { label (*l, name); box->setTitle (name); }
    cacheMode.setComponentID ("musicSources.cacheMode");
    preloadCount.setComponentID ("musicSources.preloadCount");
    preloadStatus.setComponentID ("musicSources.preloadStatus");
    preloadStatus.setTitle ("Audio preload status");
    cacheMode.setTooltip ("Cache the current recording in the background, or fetch audio as playback needs it.");
    preloadCount.setTooltip ("Preload upcoming recordings in playback order, including shuffle and Play Next.");
    provider.setTooltip ("Pair extensions that use the same track IDs.");
    catalogue.setTooltip ("Find music and read playlists, album credits and track details.");
    playback.setTooltip ("If this source fails to provide a playback link or returns non-audio content, Moonwake tries other enabled sources for this provider.\n"
                         "LX playback requires catalogue details.");
    lyrics.setComponentID ("musicSources.lyricsSource");
    lyrics.setTooltip ("Use an extension for this provider, or match recordings in LRCLIB.");
    items.setTitle ("WebDAV directory");
    items.getViewport()->setScrollBarsShown (true, false);
    items.rowCount = [this]
    {
        return static_cast<int> (displayedArea == cache ? displayedOffline.size() : displayedEntries.size());
    };
    items.row = [this] (int i)
    {
        if (displayedArea == cache)
        {
            const auto& recording = displayedOffline[static_cast<size_t> (i)];
            const auto detail = offlineDetail (recording);
            auto tip = recording.title + "\n" + recording.connection + "\n" + detail;
            if (recording.state != DownloadState::saved && recording.bytes > 0)
                tip += "  " + juce::File::descriptionOfSizeInBytes (recording.received)
                    + " / " + juce::File::descriptionOfSizeInBytes (recording.bytes);
            if (recording.error.isNotEmpty()) tip += "\n" + recording.error;
            return SourceItemTable::Row { recording.title, recording.connection, detail, {}, tip };
        }
        const auto& e = displayedEntries[static_cast<size_t> (i)];
        return SourceItemTable::Row { e.displayName, e.path, e.directory ? "Folder" : "File", {}, e.displayName + "\n" + e.path };
    };
    items.selectionChanged = [this]
    {
        if (updating) return;
        if (displayedArea == cache) updateOfflineActions();
        else updateDirectoryActions();
        resized();
    };
    items.activate = [this] (int i)
    {
        if (displayedArea == cache)
        {
            if (juce::isPositiveAndBelow (i, static_cast<int> (displayedOffline.size())))
            {
                const auto& item = displayedOffline[static_cast<size_t> (i)];
                if (canRetry (item)) sources.retryOffline (item.key);
                else if (item.state == DownloadState::saved && sources.canPlayOffline (item.key)) sources.playOffline (item.key);
                refresh();
            }
        }
        else drill();
    };
    area.onChange = [this] { switchArea(); };
    connections.onChange = [this] { if (! updating) selectConnection(); };
    test.onClick = [this] { browse ({}, false); };
    list.onClick = [this] { browse(); };
    save.onClick = [this] { saveConnection(); };
    removeConnection.onClick = [this] { confirmRemoval (RemovalTarget::webDavConnection); };
    edit.onClick = [this] { resetWebDavListing(); refresh(); fields[0].grabKeyboardFocus(); };
    up.onClick = [this]
    {
        const auto& path = sources.view().directory;
        browse (path.substring (0, juce::jmax (0, path.lastIndexOfChar ('/'))));
    };
    open.onClick = [this]
    {
        if (displayedArea == cache)
        {
            if (const auto* entry = offlineEntry())
            {
                if (entry->state == DownloadState::saved) sources.playOffline (entry->key);
                else if (canRetry (*entry)) sources.retryOffline (entry->key);
                else sources.cancelOffline (entry->key);
            }
            refresh();
        }
        else drill();
    };
    add.onClick = [this]
    {
        if (displayedArea == cache)
        {
            if (const auto* entry = offlineEntry())
            {
                if (entry->state == DownloadState::saved) sources.removeOffline (entry->key);
                else sources.discardOfflineDownload (entry->key);
            }
            refresh();
        }
        else importSelection();
    };
    cancel.onClick = [this]
    {
        if (displayedArea == cache && sources.view().offlineProgress >= 0) sources.cancelOffline();
        else { sources.cancel(); resetWebDavListing(); }
        refresh();
    };
    installed.onChange = [this]
    { if (! updating) { extensionId = extensionIds[installed.getSelectedItemIndex()]; refresh(); } };
    guide.setComponentID ("musicSources.extensionGuide");
    guide.setTitle ("Music source developer guide");
    guide.setTooltip ("Write a music source extension and save an offline example");
    guide.onClick = [this] { if (onOpenExtensionGuide) onOpenExtensionGuide(); };
    inspect.setTitle ("Import extension");
    inspect.setTooltip ("Import an extension from an HTTPS link or a local JavaScript file.");
    inspect.onClick = [this] { beginScriptImport ({}); };
    label (scriptLabel, "Direct JavaScript link (HTTPS)");
    label (trustHint, "Only inspect extensions you trust.");
    scriptUrl.setTitle ("Extension URL");
    scriptUrl.setMultiLine (false);
    scriptUrl.setReturnKeyStartsNewLine (false);
    scriptUrl.setTooltip ("Paste the HTTPS link to the raw JavaScript file, up to 2 MiB.");
    scriptUrl.onTextChange = [this]
    {
        inspectLink.setEnabled (! sources.view().busy && scriptUrl.getText().trim().isNotEmpty());
    };
    inspectLink.setTitle ("Inspect extension link");
    inspectLink.setTooltip ("Download and inspect this extension before installing.");
    inspectLink.onClick = [this]
    {
        const auto url = scriptUrl.getText().trim();
        if (sources.view().busy || url.isEmpty()) return;
        sources.inspectUrl (url);
        refresh();
    };
    scriptUrl.onReturnKey = inspectLink.onClick;
    chooseFile.setButtonText (juce::String::fromUTF8 ("Choose file…"));
    chooseFile.setTitle ("Choose local extension file");
    chooseFile.setTooltip ("Inspect a local .js file");
    chooseFile.onClick = [this] { chooseScript (replacementId); };
    closeImport.setTitle ("Cancel extension import");
    closeImport.setTooltip (closeImport.getTitle() + " (Esc)");
    closeImport.onClick = [this]
    {
        if (sources.view().busy) return;
        importingScript = false;
        scriptUrl.clear();
        replacementId.clear();
        sources.discardInspected();
        refresh();
        if (inspect.isShowing()) inspect.grabKeyboardFocus();
    };
    scriptUrl.onEscapeKey = closeImport.onClick;
    updateStatus.setTitle ("Extension update status");
    updateStatus.setJustificationType (juce::Justification::centredRight);
    checkUpdate.getProperties().set (SkinComponentBindings::iconNameProperty, "reload");
    checkUpdate.setTitle ("Check for extension updates");
    checkUpdate.onClick = [this]
    {
        const auto* source = extension();
        if (! source || sources.view().busy || sources.view().inspected) return;
        if (source->scriptUrl.isEmpty()) return beginScriptImport (source->id);
        if (source->updateAvailable)
        {
            replacementId = source->id;
            sources.inspectUrl (source->scriptUrl);
        }
        else sources.checkSourceUpdate (source->id);
        refresh();
    };
    dismiss.setTitle ("Cancel extension review");
    dismiss.setTooltip ("Discard this package and return to installed extensions.");
    dismiss.onClick = [this]
    {
        sources.discardInspected();
        replacementId.clear();
        refresh();
    };
    extensionDetails.setComponentID ("musicSources.extensionDetails");
    extensionDetails.setTitle ("Extension details");
    extensionDetails.setClickingTogglesState (true);
    extensionDetails.onClick = [this] { refresh(); };
    extensionActions.onClick = [this] { showExtensionActions(); };
    for (const auto& [button, name] : { std::pair { &extensionActions, "Extension actions" },
         { &removeConnection, "Remove WebDAV connection" }, { &up, "Parent folder" }, { &measure, "Refresh cache usage" },
         { &edit, "Edit connection" }, { &open, "Open folder" }, { &homepage, "Homepage" }, { &updateLink, "Update link" } })
    {
        button->setTitle (name);
        button->setTooltip (name);
    }
    extensionActions.setTooltip ("Replace, roll back or remove this extension.\nAllow HTTP enables unencrypted traffic.");
    extensionActions.setDescription ("Manage this extension and its network settings. Allow HTTP also applies to audio links.");
    accept.onClick = [this]
    {
        if (sources.acceptInspected (replacementId).wasOk())
        {
            extensionId = replacementId.isEmpty() ? sources.view().configuration.importedSources.back().id : replacementId;
            replacementId.clear();
        }
        refresh();
    };
    enabled.setTitle ("Enable extension");
    enabled.onClick = [this] { sources.setEnabled (extensionId, enabled.getToggleState()); refresh(); };
    updateNotice.setTitle ("Source update");
    updateNotice.setReadOnly (true);
    updateNotice.setMultiLine (true, true);
    updateNotice.setCaretVisible (false);
    updateNotice.setScrollbarsShown (false);
    homepage.onClick = [this] { openSourceLink (false); };
    updateLink.onClick = [this] { openSourceLink (true); };
    provider.onChange = [this]
    { if (! updating) { providerId = providerIds[provider.getSelectedItemIndex()]; refresh(); } };
    catalogue.onChange = [this]
    {
        if (! updating)
        {
            sources.selectCatalogue (providerId, catalogIds[catalogue.getSelectedItemIndex()]);
            refresh();
        }
    };
    playback.onChange = quality.onChange = [this] { if (! updating) preferencesChanged(); };
    lyrics.onChange = [this]
    {
        if (updating) return;
        const auto& preferences = sources.view().configuration.preferences;
        const auto entry = preferences.find (providerId);
        auto choice = entry != preferences.end() ? entry->second : MusicSourcePreference {};
        choice.lyrics = lyricsIds[lyrics.getSelectedItemIndex()];
        sources.selectSources (providerId, choice);
        refresh();
    };
    for (auto mib : cacheBudgetsMiB)
        cacheBudget.addItem (mib < 1024 ? juce::String (mib) + " MiB" : juce::String (mib / 1024) + " GiB", mib);
    cacheBudget.onChange = [this]
    {
        if (! updating && cacheBudget.getSelectedId() > 0)
            sources.setAudioCacheBudget (static_cast<juce::int64> (cacheBudget.getSelectedId()) * 1024 * 1024);
        refresh();
    };
    cacheMode.addItem ("Buffer as needed", 1);
    cacheMode.addItem ("Cache entire track", 2);
    for (const int count : { 0, 1, 2, 3, 5 })
        preloadCount.addItem (count == 0 ? "Off" : juce::String (count) + (count == 1 ? " track" : " tracks"), count + 1);
    cacheMode.onChange = [this]
    {
        if (! updating) sources.setAudioCachePolicy (cacheMode.getSelectedId() == 2, std::nullopt);
    };
    preloadCount.onChange = [this]
    {
        if (! updating) sources.setAudioCachePolicy (std::nullopt, preloadCount.getSelectedId() - 1);
    };
    label (playbackHeading, "Playback");
    label (storageHeading, "Storage");
    label (offlineHeading, "Offline");
    label (budgetLabel, "Audio cache limit");
    label (coverBudgetLabel, "Online cover limit");
    coverBudget.setTitle (coverBudgetLabel.getText());
    coverBudget.setComponentID ("musicSources.coverBudget");
    coverBudget.setTooltip ("Remove older online covers above the limit. Covers download again on demand.");
    coverBudget.addItem ("Unlimited", 1);
    for (const int mib : { 64, 128, 256, 512, 1024, 2048 })
        coverBudget.addItem (mib < 1024 ? juce::String (mib) + " MiB" : juce::String (mib / 1024) + " GiB", mib);
    coverBudget.onChange = [this]
    {
        const auto mib = coverBudget.getSelectedId();
        if (updating || mib == 0) return;
        if (sources.setArtworkCacheBudget (mib == 1 ? 0 : mib * 1024LL * 1024).wasOk())
            inspectCovers (ArtworkStore::Action::measure);
        refresh();
    };
    coverUsage.setComponentID ("musicSources.coverUsage");
    coverUsage.setTitle ("Cover storage");
    coverDetail.setComponentID ("musicSources.coverDetail");
    coverDetail.setTitle ("Cover cache details");
    cleanCovers.setComponentID ("musicSources.cleanCovers");
    clearCoverCache.setComponentID ("musicSources.clearOnline");
    cleanCovers.setTitle (cleanCovers.getButtonText());
    clearCoverCache.setTitle (clearCoverCache.getButtonText());
    cleanCovers.setTooltip ("Keep covers used by your library, queue, playlists and saved sessions. Share identical PNG data.");
    clearCoverCache.setTooltip ("Remove cached covers, including the current cover and recoverable local album art. Keep custom playlist covers, original files and offline audio.");
    clear.setTitle (clear.getButtonText());
    clear.setTooltip ("Remove unused audio from the cache. Saved offline recordings stay available.");
    measure.setTooltip ("Refresh audio and cover storage");
    cleanCovers.onClick = [this] { inspectCovers (ArtworkStore::Action::cleanUnused); };
    clearCoverCache.onClick = [this] { inspectCovers (ArtworkStore::Action::clearCache); };
    measure.onClick = [this] { sources.inspectAudioCache(); inspectCovers (ArtworkStore::Action::measure); };
    clear.onClick = [this] { sources.inspectAudioCache (true); };
    scroll.watchNestedViewports();
    progress.setPercentageDisplay (false);
    progress.setStyle (juce::ProgressBar::Style::circular);
    refresh();
    startTimer (500);
}
void MusicSourcesPanel::timerCallback()
{
    if constexpr (MusicSourceRuntime::available)
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (now >= nextUpdatePoll)
        {
            nextUpdatePoll = now + 15 * 60 * 1000;
            sources.checkForSourceUpdates();
        }
    }
    if (! isShowing() || displayedArea != cache) return;
    const auto text = sources.audioPreloadStatus();
    if (preloadStatus.getText() != text)
    {
        label (preloadStatus, text);
        preloadStatus.setTooltip (text);
    }
}
MusicSourcesPanel::~MusicSourcesPanel() { scroll.setViewedComponent (nullptr); }

WebDavDraft MusicSourcesPanel::draft() const
{
    WebDavDraft d { connectionId, fields[0].getText(), fields[1].getText(), fields[2].getText(), fields[3].getText(), {} };
    if (fields[4].getText().isNotEmpty()) d.password = fields[4].getText();
    return d;
}
void MusicSourcesPanel::selectConnection()
{
    const auto nextId = connectionIds[connections.getSelectedItemIndex()];
    if (nextId == connectionId) return;
    connectionDrafts.insert_or_assign (connectionId, draft());
    contentTransition.replace (contentBounds, [this, nextId]
    {
        showConnection (nextId);
        refresh();
    });
}
void MusicSourcesPanel::showConnection (juce::String id)
{
    resetWebDavListing();
    connectionId = std::move (id);
    connections.setSelectedItemIndex (connectionIds.indexOf (connectionId), juce::dontSendNotification);
    WebDavDraft values;
    if (auto savedDraft = connectionDrafts.extract (connectionId); ! savedDraft.empty())
        values = std::move (savedDraft.mapped());
    else
    {
        const auto& all = sources.view().configuration.webDavConnections;
        const auto saved = std::find_if (all.begin(), all.end(), [this] (const auto& c) { return c.id == connectionId; });
        if (saved != all.end()) values = { saved->id, saved->name, saved->baseUrl, saved->rootPath, saved->username, {} };
    }
    fields[0].setText (values.name, false);
    fields[1].setText (values.baseUrl, false);
    fields[2].setText (values.rootPath, false);
    fields[3].setText (values.username, false);
    // Reset both the bound text value and password undo history on a connection change.
    fields[4].setText ({}, false);
    fields[4].clear();
    fields[4].setText (values.password.value_or (juce::String {}), false);
}
void MusicSourcesPanel::saveConnection()
{
    if (! save.isEnabled() || sources.view().busy || connectionIds[connections.getSelectedItemIndex()] != connectionId) return;
    const auto submitted = draft();
    const auto result = sources.saveConnection (submitted);
    if (result.failed())
    {
        connectionFeedback = taskFeedback (sources.view());
        refresh();
        return;
    }

    const auto& v = sources.view();
    showConnection (submitted.id.isEmpty() ? v.configuration.webDavConnections.back().id : submitted.id);
    if (v.error.isEmpty()) browse();
    else
    {
        connectionFeedback = v.error;
        refresh();
    }
}
void MusicSourcesPanel::resetWebDavListing()
{
    sources.cancelBrowse (pendingWebDavListing);
    pendingWebDavListing = {};
    browsing = tested = false;
    connectionFeedback.clear();
    const juce::ScopedValueSetter<bool> guard (updating, true);
    items.deselectAllRows();
}
void MusicSourcesPanel::browse (juce::String path, bool showEntries)
{
    if (sources.view().busy) return;
    resetWebDavListing();
    browsing = showEntries; tested = ! showEntries;
    pendingWebDavListing = sources.browse (draft(), std::move (path));
    refresh();
}
const WebDavEntry* MusicSourcesPanel::entry() const
{
    const auto index = items.getSelectedRow();
    return browsing && juce::isPositiveAndBelow (index, static_cast<int> (displayedEntries.size()))
        ? &displayedEntries[static_cast<size_t> (index)] : nullptr;
}
void MusicSourcesPanel::drill()
{
    if (const auto* e = entry(); e && e->directory) browse (e->path);
}
void MusicSourcesPanel::importSelection()
{
    const auto& v = sources.view();
    if (! canImportSelection()) return;
    const auto* selected = entry();
    if (selected && ! selected->directory) sources.importFile (connectionId, *selected);
    else sources.importDirectory (connectionId, selected ? selected->path : v.directory);
}
bool MusicSourcesPanel::canImportSelection() const
{
    const auto& v = sources.view();
    return browsing && ! v.busy && connectionId.isNotEmpty() && v.browsedConnectionId == connectionId;
}
void MusicSourcesPanel::switchArea()
{
    scroll.setViewPosition (0, 0);
    for (size_t i = 0; i < navigation.size(); ++i)
        navigation[i].setToggleState (area.getSelectedItemIndex() == static_cast<int> (i), juce::dontSendNotification);
    if (area.getSelectedId() != extensions && importingScript && ! sources.view().busy)
    {
        importingScript = false;
        scriptUrl.clear();
        replacementId.clear();
    }
    if (area.getSelectedId() != webDav && (tested || sources.isBrowsePending (pendingWebDavListing))) resetWebDavListing();
    completedBeforeCache.clear();
    cacheReadPending = area.getSelectedId() == cache;
    if (cacheReadPending) inspectCovers (ArtworkStore::Action::measure);
    if (cacheReadPending && ! sources.view().busy)
    {
        cacheReadPending = false;
        sources.inspectAudioCache();
    }
    refresh();
}
void MusicSourcesPanel::importExtension()
{
    if (! MusicSourceRuntime::available) return;
    area.setSelectedId (extensions, juce::sendNotificationSync);
    beginScriptImport ({});
}

void MusicSourcesPanel::beginScriptImport (juce::String replaceId)
{
    if (sources.view().busy || sources.view().inspected) return;
    replacementId = std::move (replaceId);
    importingScript = true;
    scriptUrl.clear();
    label (importTitle, replacementId.isEmpty() ? juce::String ("Import extension")
        : "Replace " + extension()->name);
    scroll.setViewPosition (0, 0);
    refresh();
    if (scriptUrl.isShowing()) scriptUrl.grabKeyboardFocus();
}

bool MusicSourcesPanel::isInterestedInFileDrag (const juce::StringArray& files)
{
    return MusicSourceRuntime::available && ! sources.view().busy && files.size() == 1 && juce::File (files[0]).hasFileExtension ("js");
}

void MusicSourcesPanel::filesDropped (const juce::StringArray& files, int, int)
{
    if (! isInterestedInFileDrag (files)) return;
    area.setSelectedId (extensions, juce::sendNotificationSync);
    if (! importingScript) replacementId.clear();
    sources.inspect (juce::File (files[0]));
    refresh();
}

void MusicSourcesPanel::chooseScript (juce::String replaceId)
{
    chooser = std::make_unique<juce::FileChooser> ("Inspect a music source extension", juce::File {}, "*.js");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), replaceId] (const auto& fc)
        {
            if (! safe || fc.getResult() == juce::File {}) return;
            safe->replacementId = replaceId;
            safe->sources.inspect (fc.getResult()); safe->refresh();
        });
}
const ImportedMusicSource* MusicSourcesPanel::extension() const
{
    const auto& installedSources = sources.view().configuration.importedSources;
    const auto it = std::find_if (installedSources.begin(), installedSources.end(), [this] (const auto& s) { return s.id == extensionId; });
    return it == installedSources.end() ? nullptr : &*it;
}
void MusicSourcesPanel::openSourceLink (bool update)
{
    auto* source = sources.view().inspected ? &*sources.view().inspected : extension();
    if (! source) return;
    auto url = juce::URL::createWithoutParsing (update ? source->updateUrl : source->homepage);
    if (SourceHttp::isHttpUrl (url)) openLink (url);
}
void MusicSourcesPanel::showExtensionActions()
{
    auto menu = createExtensionActionsMenu();
    if (menu.getNumItems() > 0)
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&extensionActions));
}

juce::PopupMenu MusicSourcesPanel::createExtensionActionsMenu()
{
    juce::PopupMenu menu;
    const auto* selected = extension();
    if (! selected || sources.view().busy || sources.view().inspected) return menu;
    menu.setLookAndFeel (&adapter);
    const auto invoke = [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), id = extensionId,
                         revision = selected->digest, allowHttp = ! selected->allowInsecureHttp] (int action)
    {
        if (! safe || ! safe->extensionActions.isShowing() || safe->extensionId != id
            || safe->sources.view().busy || safe->sources.view().inspected) return;
        const auto* current = safe->extension();
        if (! current || current->digest != revision) return;
        if (action == 1) safe->beginScriptImport (id);
        if (action == 5)
        {
            safe->sources.setAutomaticUpdates (id, ! current->automaticUpdates);
            safe->refresh();
        }
        if (action == 6)
        {
            safe->sources.checkSourceUpdate (id);
            safe->refresh();
        }
        if (action == 2 && current->rollbackDigest.isNotEmpty()) safe->confirmRollback (*current);
        if (action == 3) safe->confirmRemoval (RemovalTarget::extension);
        if (action == 4)
        {
            safe->sources.setAllowInsecureHttp (id, allowHttp);
            safe->refresh();
        }
    };
    if (selected->scriptUrl.isNotEmpty())
    {
        menu.addItem (SkinMenu::item ("reload", "Check for updates").setID (6)
            .setEnabled (sources.view().checkingUpdateId.isEmpty()).setAction ([invoke] { invoke (6); }));
        menu.addItem (juce::PopupMenu::Item ("Check automatically each day").setID (5)
            .setTicked (selected->automaticUpdates).setAction ([invoke] { invoke (5); }));
        menu.addSeparator();
    }
    menu.addItem (SkinMenu::item ("replace", juce::String::fromUTF8 ("Replace extension…")).setID (1)
        .setAction ([invoke] { invoke (1); }));
    menu.addItem (SkinMenu::item ("undo", "Roll back extension").setID (2).setEnabled (selected->rollbackDigest.isNotEmpty())
        .setAction ([invoke] { invoke (2); }));
    menu.addSeparator();
    menu.addItem (juce::PopupMenu::Item ("Allow HTTP").setID (4).setTicked (selected->allowInsecureHttp)
        .setAction ([invoke] { invoke (4); }));
    menu.addSeparator();
    menu.addItem (SkinMenu::item ("remove", juce::String::fromUTF8 ("Remove extension…")).setID (3)
        .setAction ([invoke] { invoke (3); }));
    return menu;
}

juce::StringArray MusicSourcesPanel::replacementWarnings (const ImportedMusicSource& source)
{
    juce::StringArray warnings;
    bool signIn = false, links = false;
    for (const auto& entry : source.providers)
    {
        const auto& provider = entry.second;
        const auto& website = provider.account.website;
        links |= ! website.saved.empty();
        // Device authorisation is stored separately. Do not query the keychain while laying out the panel.
        signIn |= website.profileID.isNotEmpty() || (! provider.account.usesWebsite() && provider.hasValidAccount (source.protocol));
    }
    if (signIn) warnings.add ("Local sign-in details will be cleared. Sign in again to use your account.");
    if (links) warnings.add ("Synced website playlist links will be removed from this device.");
    return warnings;
}

void MusicSourcesPanel::confirmRollback (const ImportedMusicSource& selected)
{
    juce::PopupMenu menu;
    menu.addSectionHeader (selected.name);
    menu.addSectionHeader ("Restore the previous version of this extension?");
    for (const auto& warning : replacementWarnings (selected)) menu.addSectionHeader (warning);
    menu.addItem (1, "Cancel");
    menu.addItem (2, "Roll back extension");
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&extensionActions),
        [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), id = selected.id, revision = selected.digest,
         backup = selected.rollbackDigest, providers = selected.providers] (int result)
        {
            if (result != 2 || ! safe || ! safe->extensionActions.isShowing() || safe->extensionId != id
                || safe->sources.view().busy || safe->sources.view().inspected) return;
            const auto* current = safe->extension();
            if (! current || current->digest != revision || current->rollbackDigest != backup
                || current->providers != providers) return;
            safe->sources.rollback (id);
        });
}

MusicSourcesPanel::RemovalPrompt MusicSourcesPanel::makeRemovalPrompt (RemovalTarget target)
{
    const bool connection = target == RemovalTarget::webDavConnection;
    const auto* source = connection ? nullptr : extension();
    const auto name = connection ? connections.getText() : installed.getText();
    const auto hasAccount = source && std::any_of (source->providers.begin(), source->providers.end(),
        [source] (const auto& entry) { return entry.second.hasValidAccount (source->protocol); });
    const auto detail = connection ? "Moonwake will forget this WebDAV connection. Files on the server will be preserved."
                      : hasAccount ? "Any sign-in data saved for this extension will also be removed."
                                   : "You can import this extension again later.";

    using Role = juce::MessageBoxButtonRole;
    constexpr int removeCode = 1;
    auto options = juce::MessageBoxOptions()
        .withAssociatedComponent (this)
        .withIconType (juce::MessageBoxIconType::InfoIcon)
        .withTitle (juce::String::fromUTF8 ("Remove “") + name + juce::String::fromUTF8 ("”?"))
        .withMessage (detail)
        .withButton (juce::MessageBoxButtonOptions ("Cancel", 0).setRole (Role::cancel).setPreferredAction())
        .withButton (juce::MessageBoxButtonOptions ("Remove", removeCode).setRole (Role::destroy));

    return { std::move (options),
        [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), connection,
         id = connection ? connectionId : extensionId, revision = source ? source->digest : juce::String {}] (int result)
        {
            if (result != removeCode || ! safe || safe->sources.view().busy) return;
            if (connection)
            {
                if (! safe->removeConnection.isShowing() || safe->connectionId != id) return;
                if (safe->sources.removeConnection (id).wasOk()) safe->showConnection ({});
                const auto& view = safe->sources.view();
                safe->connectionFeedback = taskFeedback (view);
            }
            else
            {
                const auto* current = safe->extension();
                if (! safe->extensionActions.isShowing() || ! current || current->id != id
                    || current->digest != revision || safe->sources.view().inspected) return;
                safe->sources.removeSource (id);
            }
            safe->refresh();
        } };
}

void MusicSourcesPanel::confirmRemoval (RemovalTarget target)
{
    auto prompt = makeRemovalPrompt (target);
    removalDialog = juce::NativeMessageBox::showScopedAsync (prompt.options, std::move (prompt.onResult));
}

void MusicSourcesPanel::inspectCovers (ArtworkStore::Action action)
{
    if (readingCovers) return;
    readingCovers = true;
    cleanCovers.setEnabled (false);
    clearCoverCache.setEnabled (false);
    coverBudget.setEnabled (false);
    label (coverUsage, juce::String::fromUTF8 (action == ArtworkStore::Action::measure
        ? "Checking covers…" : "Cleaning covers…"));
    label (coverDetail, {});
    sources.inspectArtworkCache (action, [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), action]
        (ArtworkStore::Usage result)
    {
        if (! safe) return;
        safe->readingCovers = false;
        if (action != ArtworkStore::Action::measure && safe->onArtworkCacheCleaned)
            safe->onArtworkCacheCleaned (action == ArtworkStore::Action::clearCache && result.error.isEmpty());
        const auto separator = juce::String::fromUTF8 (" · ");
        auto summary = juce::String (result.count) + (result.count == 1 ? " cover" : " covers")
            + separator + juce::File::descriptionOfSizeInBytes (result.bytes);
        if (action != ArtworkStore::Action::measure)
            summary += separator + juce::File::descriptionOfSizeInBytes (result.freed) + " freed";
        label (safe->coverUsage, summary);
        label (safe->coverDetail, result.error.isNotEmpty() ? result.error : juce::String (result.unused)
            + " unused" + separator + juce::File::descriptionOfSizeInBytes (result.bytes - result.onlineBytes) + " local"
            + separator + juce::File::descriptionOfSizeInBytes (result.onlineBytes) + " online");
        safe->cleanCovers.setEnabled (result.error.isEmpty() && result.count > 0);
        safe->clearCoverCache.setEnabled (result.error.isEmpty() && result.clearable > 0);
        safe->coverBudget.setEnabled (! safe->sources.view().busy);
    });
}

void MusicSourcesPanel::updatePreferences()
{
    const auto& config = sources.view().configuration;
    juce::StringArray providerNames;
    providerIds.clear();
    for (const auto& s : config.importedSources)
        if (s.enabled) for (const auto& [id, p] : s.providers)
            if (! providerIds.contains (id)) { providerIds.add (id); providerNames.add (p.name); }
    if (! providerIds.contains (providerId)) providerId = providerIds[0];
    populate (provider, providerNames, providerIds.indexOf (providerId));
    juce::StringArray names, players, lyricNames { "Automatic", "LRCLIB" };
    lyricsIds = { juce::String {}, MusicSourcePreference::lrclib };
    catalogIds.clear(); playbackIds.clear();
    for (const auto& s : config.importedSources)
    {
        if (OnlineMusicCatalog::supportsCatalogue (s, providerId)) { catalogIds.add (s.id); names.add (s.name); }
        if (OnlineMusicCatalog::supports (s, providerId, "resolve")) { playbackIds.add (s.id); players.add (s.name); }
        if (OnlineMusicCatalog::supports (s, providerId, "lyrics")) { lyricsIds.add (s.id); lyricNames.add (s.name); }
    }
    const auto* cat = OnlineMusicCatalog::selected (config, providerId, false);
    const auto* play = OnlineMusicCatalog::selected (config, providerId, true);
    const auto candidates = OnlineMusicCatalog::playbackSources (config, providerId);
    juce::String pairing = "Online Sources";
    if (! candidates.empty() && candidates.front() != play)
        pairing += juce::String::fromUTF8 (" · Using ") + candidates.front()->name;
    else if (cat && ! play) pairing += juce::String::fromUTF8 (" · Playback requires a source with Resolve.");
    else if (play && ! cat) pairing += juce::String::fromUTF8 (" · Browsing requires a catalogue for this provider.");
    else if (play && cat && play->protocol == MusicSourceProtocol::lxDesktop
             && ! OnlineMusicCatalog::supports (*cat, providerId, "details"))
        pairing += juce::String::fromUTF8 (" · LX playback requires catalogue Details.");
    label (assignments, pairing);
    populate (catalogue, names, cat ? catalogIds.indexOf (cat->id) : -1);
    catalogue.setTextWhenNothingSelected (names.isEmpty() ? "No catalogue extension" : "Choose catalogue");
    populate (playback, players, play ? playbackIds.indexOf (play->id) : -1);
    playback.setTextWhenNothingSelected (players.isEmpty() ? "No playback extension" : candidates.empty() ? "Choose playback source" : "Automatic");
    auto qualities = play ? play->providers.at (providerId).qualities : juce::StringArray {};
    qualities.insert (0, "Source default");
    const auto pref = config.preferences.find (providerId);
    const auto lyricId = pref != config.preferences.end() ? pref->second.lyrics : juce::String {};
    populate (lyrics, lyricNames, lyricsIds.indexOf (lyricId));
    lyrics.setTextWhenNothingSelected ("Source unavailable (using LRCLIB)");
    const auto q = pref != config.preferences.end() ? pref->second.quality : juce::String {};
    populate (quality, qualities, juce::jmax (0, qualities.indexOf (q)));
    catalogue.setEnabled (! names.isEmpty()); playback.setEnabled (! players.isEmpty()); quality.setEnabled (qualities.size() > 1);
}
void MusicSourcesPanel::preferencesChanged()
{
    const auto& config = sources.view().configuration;
    const auto pref = config.preferences.find (providerId);
    MusicSourcePreference p { catalogIds[catalogue.getSelectedItemIndex()], playbackIds[playback.getSelectedItemIndex()], {},
                              pref != config.preferences.end() ? pref->second.lyrics : juce::String {} };
    for (const auto& s : config.importedSources)
        if (s.id == p.playback && quality.getSelectedItemIndex() > 0 && s.providers.at (providerId).qualities.contains (quality.getText()))
            p.quality = quality.getText();
    sources.selectSources (providerId, p); refresh();
}
void MusicSourcesPanel::refresh()
{
    // The selector's change notification can still be queued when a source task updates the view.
    const int selectedConnection = connections.getSelectedItemIndex();
    if (selectedConnection >= 0 && connectionIds[selectedConnection] != connectionId)
    {
        selectConnection();
        return;
    }
    const auto& v = sources.view();
    const auto& imported = v.configuration.importedSources;
    const auto selectedExtension = std::find_if (imported.begin(), imported.end(),
        [this] (const auto& source) { return source.id == extensionId; });
    const auto nextExtension = selectedExtension != imported.end() ? extensionId
        : imported.empty() ? juce::String {} : imported.front().id;
    const auto selectedArea = static_cast<Area> (area.getSelectedId());
    auto identity = juce::String (selectedArea);
    if (selectedArea == webDav)
        identity += ":" + juce::String (static_cast<int> (browsing)) + ":" + connectionId + ":" + v.directory;
    else if (selectedArea == extensions)
        identity += ":" + nextExtension + ":" + (v.inspected ? v.inspected->digest : juce::String {});
    const auto sameEntry = [] (const WebDavEntry& a, const WebDavEntry& b)
    { return a.path == b.path && a.displayName == b.displayName && a.directory == b.directory; };
    const bool entriesChanged = selectedArea == webDav && browsing
        && ! std::equal (displayedEntries.begin(), displayedEntries.end(), v.entries.begin(), v.entries.end(), sameEntry);
    const bool changed = displayedContent.isNotEmpty() && displayedContent != identity;
    const auto update = [&]
    {
        if (changed) extensionDetails.setToggleState (false, juce::dontSendNotification);
        // The selector can change before its queued notification. Keep the row model
        // and its viewport on the same page until the content is replaced.
        if ((displayedArea == cache) != (selectedArea == cache))
        {
            const juce::ScopedValueSetter<bool> guard (updating, true);
            items.deselectAllRows();
        }
        displayedArea = selectedArea;
        displayedContent = identity;
        extensionId = nextExtension;
        if (! browsing) displayedEntries.clear();
        else if (entriesChanged) displayedEntries = v.entries;
        refreshContent();
        if (changed) repaint();
    };
    if (changed) contentTransition.replace (contentBounds, update);
    else update();
}

void MusicSourcesPanel::refreshContent()
{
    const juce::ScopedValueSetter<bool> guard (updating, true);
    const auto& v = sources.view();
    if (cacheReadPending && ! v.busy)
    {
        cacheReadPending = false;
        completedBeforeCache = taskFeedback (v);
        sources.inspectAudioCache();
    }
    clear.setEnabled (! v.busy); measure.setEnabled (! v.busy);
    const auto& config = v.configuration;
    cacheMode.setEnabled (! v.busy);
    preloadCount.setEnabled (! v.busy);
    cacheMode.setSelectedId (config.cacheCurrentTrack ? 2 : 1, juce::dontSendNotification);
    preloadCount.setSelectedId (config.preloadTracks + 1, juce::dontSendNotification);
    label (preloadStatus, sources.audioPreloadStatus());
    preloadStatus.setTooltip (preloadStatus.getText());
    cacheBudget.setEnabled (! v.busy);
    cacheBudget.setSelectedId (static_cast<int> (config.audioCacheBudget / (1024 * 1024)), juce::dontSendNotification);
    cacheBudget.setTextWhenNothingSelected (juce::File::descriptionOfSizeInBytes (config.audioCacheBudget));
    coverBudget.setEnabled (! readingCovers && ! v.busy);
    coverBudget.setSelectedId (config.artworkCacheBudget == 0 ? 1 : static_cast<int> (config.artworkCacheBudget / (1024 * 1024)),
                               juce::dontSendNotification);
    coverBudget.setTextWhenNothingSelected (juce::File::descriptionOfSizeInBytes (config.artworkCacheBudget));
    connectionIds.clear(); connectionIds.add ({});
    juce::StringArray names { "New connection" };
    for (const auto& c : config.webDavConnections) { names.add (c.name); connectionIds.add (c.id); }
    populate (connections, names, connectionIds.indexOf (connectionId));
    label (connectionLabel, config.webDavConnections.empty() ? "New connection" : "Connection");
    const bool hasServer = fields[1].getText().trim().isNotEmpty();
    const bool canSave = hasServer && fields[0].getText().trim().isNotEmpty();
    test.setEnabled (! v.busy && hasServer); list.setEnabled (! v.busy && hasServer);
    save.setEnabled (! v.busy && canSave);
    save.setTooltip (canSave ? "Save the connection to browse and import music." : "Enter a Name and Server URL to save.");
    extensionIds.clear(); names.clear();
    for (const auto& s : config.importedSources) { names.add (s.name); extensionIds.add (s.id); }
    populate (installed, names, extensionIds.indexOf (extensionId));
    installed.setTextWhenNothingSelected ("No imported extensions");
    auto* source = extension();
    enabled.setToggleState (source && source->enabled, juce::dontSendNotification);
    enabled.setButtonText (enabled.getToggleState() ? "Enabled" : "Enable");
    enabled.setTooltip (enabled.getToggleState() ? "Disable this extension" : "Enable this extension");
    enabled.setEnabled (source && ! v.busy);
    extensionActions.setEnabled (source && ! v.busy && ! v.inspected);
    if (source)
    {
        const auto linked = source->scriptUrl.isNotEmpty();
        const auto pending = v.checkingUpdateId == source->id;
        const auto error = v.updateErrors.find (source->id);
        const auto failed = error != v.updateErrors.end();
        const auto changed = source->updateAvailable;
        const auto mode = source->automaticUpdates ? "Daily checks" : "Manual checks";
        const auto message = ! linked || pending ? "" : failed ? "Check failed"
                           : changed ? "" : source->lastUpdateCheckMs > 0 ? "Up to date" : mode;
        label (updateStatus, message);
        updateStatus.setTooltip (failed ? error->second : linked
            ? juce::URL::createWithoutParsing (source->scriptUrl).getDomain()
                + (source->lastUpdateCheckMs > 0 ? "\nLast checked " + juce::Time (source->lastUpdateCheckMs).toString (true, true) : juce::String {})
            : juce::String {});
        checkUpdate.setButtonText (! linked ? juce::String::fromUTF8 ("Update…")
            : pending ? juce::String::fromUTF8 ("Checking…") : changed ? "Review update" : "Check for updates");
        checkUpdate.setTooltip (! linked ? "Replace from a file or link an HTTPS script for updates."
            : pending ? "Checking the extension link for changes."
            : changed ? "Download and inspect this update before replacing the installed extension."
                      : "Check the extension link for changes now.");
        checkUpdate.setEnabled (! v.busy && ! pending && (changed || ! linked || v.checkingUpdateId.isEmpty()));
    }
    if (importingScript && v.inspected)
    {
        importingScript = false;
        scriptUrl.clear();
        scroll.setViewPosition (0, 0);
    }
    scriptUrl.setReadOnly (v.busy);
    inspectLink.setEnabled (! v.busy && scriptUrl.getText().trim().isNotEmpty());
    chooseFile.setEnabled (! v.busy);
    closeImport.setEnabled (! v.busy);
    inspect.setEnabled (! v.busy);
    accept.setEnabled (v.inspected.has_value() && ! v.busy);
    dismiss.setEnabled (! v.busy);
    const bool expanded = extensionDetails.getToggleState();
    label (extensionSummary, source ? summarise (*source) : juce::String {});
    extensionDetails.setTooltip (expanded ? "Hide extension details" : "Show providers, capabilities and audio quality");
    JuceSkinAdapter::setButtonMark (extensionDetails, expanded ? JuceSkinAdapter::ButtonMark::sectionExpanded
                                                              : JuceSkinAdapter::ButtonMark::sectionCollapsed);
    auto* detail = v.inspected ? &*v.inspected : expanded ? source : nullptr;
    int row = 0;
    const auto addDetail = [&] (const juce::String& text, bool heading = false)
    {
        if (row == metadata.size()) form.addAndMakeVisible (metadata.add (std::make_unique<DetailLabel>()));
        metadata[row]->heading = heading;
        label (*metadata[row++], text);
    };
    if (v.inspected && source && source->id == replacementId && source->digest != v.inspected->digest)
        for (const auto& warning : replacementWarnings (*source)) addDetail (warning);
    if (MusicSourceRuntime::available && ! source && ! v.inspected && displayedArea == extensions)
    {
        addDetail ("Import a trusted extension from a link or a local .js file.");
        addDetail ("Save an offline example from Developer guide to get started.");
    }
    if (detail && detail->scriptUrl.isNotEmpty())
    {
        const auto host = juce::URL::createWithoutParsing (detail->scriptUrl).getDomain();
        const auto automatic = v.inspected ? ! source || source->id != replacementId || source->scriptUrl.isEmpty()
                                            || source->automaticUpdates : detail->automaticUpdates;
        addDetail ((automatic ? "Daily checks on " : "Manual checks on ") + host);
    }
    if (detail) describe (*detail, v.inspected.has_value(), addDetail);
    while (metadata.size() > row) metadata.removeLast();
    const auto log = detail ? detail->updateLog : juce::String {};
    if (updateNotice.getText() != log) updateNotice.setText (log, false);
    homepage.setTooltip (detail ? detail->homepage : juce::String {});
    updateLink.setTooltip (detail ? detail->updateUrl : juce::String {});
    candidate.setText (replacementId.isEmpty() ? "Review extension" : "Review replacement", juce::dontSendNotification);
    const bool linking = v.inspected && source && replacementId == source->id && v.inspected->digest == source->digest
        && v.inspected->scriptUrl.isNotEmpty() && source->scriptUrl != v.inspected->scriptUrl;
    accept.setButtonText (linking ? "Link for updates" : replacementId.isEmpty() ? "Install" : "Install replacement");
    updatePreferences();
    const bool isCache = displayedArea == cache;
    if (isCache)
    {
        const auto selected = offlineEntry() ? offlineEntry()->key : juce::String {};
        const bool saved = offlineEntry() && offlineEntry()->state == DownloadState::saved;
        displayedOffline = v.offlineDownloads;
        displayedOffline.insert (displayedOffline.end(), v.offlineRecordings.begin(), v.offlineRecordings.end());
        const auto next = std::find_if (displayedOffline.begin(), displayedOffline.end(),
            [&] (const auto& item) { return item.key == selected && (item.state == DownloadState::saved) == saved; });
        items.setTitle ("WebDAV downloads and offline recordings");
        items.getHeader().setColumnName (1, "Recording");
        items.getHeader().setColumnName (2, "Connection");
        items.getHeader().setColumnName (3, "Status");
        items.updateContent();
        if (next == displayedOffline.end()) items.deselectAllRows();
        else items.selectRow (static_cast<int> (next - displayedOffline.begin()), true);
        juce::int64 bytes = 0;
        for (const auto& entry : v.offlineRecordings) bytes += entry.bytes;
        const auto separator = juce::String::fromUTF8 (" · ");
        label (directory, displayedOffline.empty() ? "No saved WebDAV recordings"
            : "WebDAV" + separator + juce::String (v.offlineDownloads.size()) + " downloads"
                + separator + juce::String (v.offlineRecordings.size()) + " saved"
                + separator + juce::File::descriptionOfSizeInBytes (bytes));
        updateOfflineActions();
    }
    else
    {
        items.setTitle ("WebDAV directory");
        items.getHeader().setColumnName (1, "Item");
        items.getHeader().setColumnName (2, "Path");
        items.getHeader().setColumnName (3, "Type");
        label (directory, fields[0].getText().trim() + "  /" + v.directory);
        updateDirectoryActions();
    }
    removeConnection.setEnabled (! v.busy && connectionId.isNotEmpty());
    juce::StringArray statusParts;
    const bool isWebDav = displayedArea == webDav;
    if (isCache && completedBeforeCache.isNotEmpty()) statusParts.add (completedBeforeCache);
    if (! isWebDav || (connectionFeedback.isEmpty() && (browsing || tested)))
    {
        if (v.message.isNotEmpty()) statusParts.add (v.message);
        if (v.error.isNotEmpty() && v.error != v.configurationError) statusParts.add (v.error);
    }
    if (v.busy && v.error.isEmpty())
        statusParts.add (v.processed > 0 ? "Processed " + juce::String (v.processed)
            : juce::String::fromUTF8 (isCache && ! cacheReadPending ? "Updating audio cache…" : "Working…"));
    else if (isWebDav && ! v.busy)
    {
        if (connectionFeedback.isNotEmpty()) statusParts.add (connectionFeedback);
        else if (v.error.isEmpty())
        {
            if (tested) statusParts.add ("Connection successful.");
            else if (browsing && ! canImportSelection()) statusParts.add (saveBeforeImport);
        }
    }
    if (isCache && v.offlineStatus.isNotEmpty()) statusParts.insert (0, v.offlineStatus);
    if (v.configurationError.isNotEmpty()) statusParts.insert (0, v.configurationError);
    const auto cancelAction = isCache && v.offlineProgress >= 0 ? "Cancel all offline downloads" : "Cancel source task";
    cancel.setTitle (cancelAction);
    cancel.setTooltip (cancelAction);
    label (status, statusParts.joinIntoString (" "));
    progressValue = isCache ? v.offlineProgress : -1;
    if (v.cacheUsage)
        label (usage, juce::File::descriptionOfSizeInBytes (v.cacheUsage->used) + " used of "
            + juce::File::descriptionOfSizeInBytes (v.cacheUsage->limit)
            + (v.cacheUsage->cleared > 0 ? juce::String::fromUTF8 (" · ")
                + juce::File::descriptionOfSizeInBytes (v.cacheUsage->cleared) + " cleared" : juce::String {}));
    items.updateContent(); items.repaint(); resized();
}
void MusicSourcesPanel::updateDirectoryActions()
{
    const auto& v = sources.view();
    const auto* selected = entry();
    const bool importable = canImportSelection();
    const bool needsSave = browsing && ! v.busy && v.error.isEmpty() && ! importable;
    open.setButtonText ("Open folder");
    open.setTitle ("Open folder");
    open.setTooltip ("Open folder");
    open.setEnabled (! v.busy && selected && selected->directory);
    add.setEnabled (importable);
    add.setButtonText (selected ? "Import selection" : "Import current folder");
    add.setTitle (add.getButtonText());
    add.setTooltip (needsSave ? saveBeforeImport : add.getButtonText());
    edit.setTooltip (needsSave ? "Edit or save this connection." : "Edit connection");
    up.setEnabled (! v.busy && v.directory.isNotEmpty());
}

const OfflineRecording* MusicSourcesPanel::offlineEntry() const
{
    const auto index = items.getSelectedRow();
    return juce::isPositiveAndBelow (index, static_cast<int> (displayedOffline.size()))
        ? &displayedOffline[static_cast<size_t> (index)] : nullptr;
}

void MusicSourcesPanel::updateOfflineActions()
{
    const auto* selected = offlineEntry();
    if (selected && selected->state != DownloadState::saved)
    {
        const bool retry = canRetry (*selected);
        const auto action = retry ? (selected->received > 0 ? "Resume download" : "Retry download") : "Cancel download";
        open.setButtonText (action);
        open.setTitle (action);
        open.setTooltip (selected->error.isNotEmpty() ? selected->error : juce::String (action));
        open.setEnabled (selected->state != DownloadState::cancelling);
        add.setButtonText ("Discard download");
        add.setTitle ("Discard download");
        add.setTooltip ("Delete the unfinished download and keep any saved copy");
        add.setEnabled (retry && ! sources.view().offlineBusy);
        return;
    }
    open.setButtonText ("Play offline");
    open.setTitle ("Play offline");
    const bool playable = selected && sources.canPlayOffline (selected->key);
    open.setTooltip (selected && ! playable && ! sources.view().offlineBusy
        ? "A matching saved copy and library entry are required."
        : "Play the selected recording from its saved copy");
    open.setEnabled (playable);
    add.setButtonText ("Remove offline copy");
    add.setTitle ("Remove offline copy");
    add.setTooltip ("Remove the local copy of the selected recording");
    add.setEnabled (selected && ! sources.view().offlineBusy);
}

void MusicSourcesPanel::paint (juce::Graphics& g)
{
    const auto target = SkinRenderTarget::musicSources;
    adapter.drawCustomComponent (g, *this, target, {});
    {
        juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (scroll.getBounds());
        paintSourceSurface (g, adapter, *this, target, "navigation.surface", getLocalArea (&form, navigationBounds));
        const auto* slot = displayedArea == folders ? "folders.surface"
                         : displayedArea == cache ? "cache.surface" : "form.surface";
        paintSourceSurface (g, adapter, *this, target, slot, getLocalArea (&form, formBounds));
    }
    if (feedback.isVisible())
        paintSourceSurface (g, adapter, *this, target, "feedback.surface", feedback.getBounds());
}

void MusicSourcesPanel::lookAndFeelChanged() { resized(); }
void MusicSourcesPanel::applyStyles()
{
    const auto target = SkinRenderTarget::musicSources;
    const bool isCache = displayedArea == cache;
    const auto* selected = extension();
    const bool reviewUpdate = selected && selected->updateAvailable && sources.view().checkingUpdateId != selected->id;
    for (auto* c : form.getChildren())
    {
        if (c == &folderContent) continue;
        const char* slot = c == &usage || c == &coverUsage || c == &coverDetail || c == &trustHint || c == &updateStatus ? "status" : dynamic_cast<juce::Label*> (c) ? "field.label"
            : dynamic_cast<juce::TextEditor*> (c) ? "field.editor" : dynamic_cast<juce::ComboBox*> (c) ? "selector"
            : c == &enabled ? "enabled" : c == &items ? "items" : "action";
        const char* glyph = c == &closeImport ? "close"
            : c == &up ? "parentFolder" : c == &measure ? "reload"
            : c == &edit ? "edit" : c == &open && ! isCache ? "folderOpen"
            : c == &homepage ? "globe" : c == &updateLink ? "externalLink"
            : c == &removeConnection ? "remove" : c == &extensionActions ? "more" : nullptr;
        if (c == &cacheMode) adapter.applySlotStyle (*c, *this, target, "cache.mode", "selector");
        else if (c == &preloadCount) adapter.applySlotStyle (*c, *this, target, "cache.preload", "selector");
        else if (c == &preloadStatus) adapter.applySlotStyle (*c, *this, target, "cache.status", "status");
        else if (glyph) adapter.applyActionIcon (*static_cast<juce::TextButton*> (c), *this, target, "action.icon", "action", glyph);
        else if (c == &areaLabel) adapter.applySlotStyle (*c, *this, target, "heading", slot);
        else if (c == &extensionLabel || c == &assignments || c == &candidate || c == &importTitle
                 || c == &storageHeading || c == &offlineHeading || c == &playbackHeading || (c == &connectionLabel && connectionIds.size() == 1))
            adapter.applySlotStyle (*c, *this, target, "section", slot);
        else if (c == &updateNotice) adapter.applySlotStyle (*c, *this, target, "notice", slot);
        else if (c == &inspect || c == &inspectLink || c == &save || c == &accept || (c == &checkUpdate && reviewUpdate)
                 || c == (isCache ? &open : &add))
            adapter.applySlotStyle (*c, *this, target, "action.primary", slot);
        else if (auto* detail = dynamic_cast<DetailLabel*> (c))
            adapter.applySlotStyle (*c, *this, target, detail->heading ? "section" : "status", slot);
        else if (c == &extensionDetails || c == &checkUpdate)
            adapter.applySlotStyle (*c, *this, target, c == &extensionDetails ? "action.disclosure" : "action.update",
                                    adapter.hasSlotStyle (*this, target, "action.secondary") ? "action.secondary" : "action");
        else if (c == &guide || c == &chooseFile || c == &test || c == &list || c == &dismiss || c == &clear
                 || c == &cleanCovers || c == &clearCoverCache || (isCache && c == &add))
            adapter.applySlotStyle (*c, *this, target, "action.secondary", slot);
        else if (std::any_of (navigation.begin(), navigation.end(), [c] (const auto& tab) { return c == &tab; }))
            adapter.applySlotStyle (*c, *this, target, "navigation", slot);
        else adapter.applySlotStyle (*c, *this, target, slot);
        if (auto* editor = dynamic_cast<juce::TextEditor*> (c)) adapter.configureTextEditor (*editor);
    }
    adapter.applySlotStyle (status, *this, target, "status");
    adapter.applySlotStyle (progress, *this, target, "progress");
    adapter.applyActionIcon (cancel, *this, target, "action.icon",
        adapter.hasSlotStyle (*this, target, "action.secondary") ? "action.secondary" : "action", "stop");
    adapter.configureListBox (items);
}
void MusicSourcesPanel::resized()
{
    if (getParentComponent()) applyStyles();
    if (getLocalBounds().isEmpty()) return;
    const auto target = SkinRenderTarget::musicSources;
    const auto style = adapter.controlStyleFor (*this, target);
    const auto length = [&] (juce::StringRef token, int fallback, int minimum, int maximum)
    {
        return sourcePanelLength (adapter, *this, target, token, fallback, minimum, maximum);
    };
    const int pad = juce::roundToInt (style && style->padding ? *style->padding : 10);
    const int gap = juce::roundToInt (style && style->itemGap ? *style->itemGap : 6);
    const int groupGap = length ("metrics.sources.groupGap", juce::jmax (12, 2 * gap), gap, 48);
    const int controlHeight = length ("metrics.sources.controlHeight", 32, 32, 48);
    const int labelHeight = length ("metrics.sources.labelHeight", 16, 16, 32);
    const int pairWidth = length ("metrics.sources.pairWidth", 410, 320, 1200);
    const int fieldHeight = labelHeight + gap + controlHeight;
    const int available = juce::jmax (1, getWidth() - scroll.getScrollBarThickness() - 2 * pad);
    const bool directoryVisible = displayedArea == webDav && browsing;
    const bool busy = sources.view().busy;
    const bool isFolders = displayedArea == folders;
    const bool isCache = displayedArea == cache;
    const bool offlineDownload = isCache && sources.view().offlineProgress >= 0;
    const bool hasFeedback = ! isFolders && (isCache || busy || status.getText().isNotEmpty());
    const int progressSize = length ("metrics.sources.progressSize", 18, 12, 36);
    const int feedbackHeight = juce::jmax (controlHeight, progressSize + gap + 6,
                                           length ("metrics.sources.feedbackHeight", 32, 28, 72));
    const int feedbackSpace = isFolders || (displayedArea == extensions && ! hasFeedback) ? 0 : feedbackHeight + gap;
    const int viewHeight = getHeight() - feedbackSpace;
    const int tableMinimum = items.getHeaderHeight() + items.getRowHeight() + 2 * items.getOutlineThickness();
    const int rowPitch = controlHeight + gap;
    const int directoryToolsHeight = 2 * rowPitch;
    const int headerBudget = viewHeight - 2 * pad - directoryToolsHeight - tableMinimum;
    const int selectorHeaderHeight = controlHeight + groupGap;
    const bool compactPath = directoryVisible && headerBudget < selectorHeaderHeight;
    const auto tabsHeight = length ("metrics.sources.tabsHeight", 292, 220, 720);
    const bool tabs = available >= length ("metrics.sources.tabsWidth", 430, 360, 1200)
        && adapter.hasSlotStyle (*this, target, "navigation")
        && (directoryVisible ? headerBudget >= selectorHeaderHeight + rowPitch : viewHeight >= tabsHeight);
    int left = pad, width = available, y = pad;
    std::set<juce::Component*> shown;
    const auto place = [&] (juce::Component& c, juce::Rectangle<int> bounds)
    {
        shown.insert (&c);
        c.setBounds (bounds);
    };
    const auto line = [&] (int height)
    {
        juce::Rectangle<int> row (left, y, width, height);
        y += height + gap;
        return row;
    };
    const auto actions = [&] (juce::Rectangle<int>& row, std::initializer_list<juce::Button*> buttons, bool trailing = false)
    {
        for (auto* button : buttons) shown.insert (button);
        placeSourceActions (adapter, row, gap, buttons, trailing);
    };
    const auto field = [&] (juce::Rectangle<int> bounds, juce::Label& caption, juce::Component& control)
    {
        place (caption, bounds.removeFromTop (labelHeight));
        bounds.removeFromTop (gap);
        place (control, bounds);
    };
    const auto pair = [&] (juce::Label& firstLabel, juce::Component& first, juce::Label& secondLabel, juce::Component& second)
    {
        if (width < pairWidth)
        {
            field (line (fieldHeight), firstLabel, first);
            field (line (fieldHeight), secondLabel, second);
            return;
        }
        auto row = line (fieldHeight);
        field (row.removeFromLeft ((width - groupGap) / 2), firstLabel, first);
        row.removeFromLeft (groupGap);
        field (row, secondLabel, second);
    };
    navigationBounds = {};
    if (! compactPath)
    {
        auto header = line (controlHeight);
        if (tabs)
        {
            place (areaLabel, header);
            auto nav = line (controlHeight);
            if constexpr (MusicSourceRuntime::available)
                actions (nav, { &navigation[0], &navigation[1], &navigation[2], &navigation[3] });
            else
                actions (nav, { &navigation[0], &navigation[1], &navigation[2] });
        }
        else
        {
            place (areaLabel, header.removeFromLeft (juce::jmin (166, juce::jmax (width / 2, width - 136))));
            header.removeFromLeft (gap);
            place (area, header.removeFromLeft (juce::jmin (176, header.getWidth())));
        }
        navigationBounds = { left, pad, available, y - gap - pad };
        y += groupGap - gap;
    }
    const int bodyTop = y;
    if (isFolders)
    {
        place (folderContent, { left, y, available, juce::jmax (280, viewHeight - pad - y) });
        localFolders.layoutInSources (folderContent, *this);
        auto requiredHeight = folderContent.getHeight();
        for (auto* child : folderContent.getChildren())
            if (child->isVisible()) requiredHeight = juce::jmax (requiredHeight, child->getBottom());
        folderContent.setSize (available, requiredHeight);
        y = folderContent.getBottom();
    }
    else if (displayedArea == webDav)
    {
        const bool saved = connectionIds.size() > 1;
        const int editorHeight = (saved ? fieldHeight : 24) + 5 * (fieldHeight + gap) + controlHeight + groupGap;
        const int editorWidth = length ("metrics.sources.connectionWidth", 420, 320, 700);
        const int splitWidth = length ("metrics.sources.splitWidth", 920, 640, 1800);
        const bool split = directoryVisible && available >= juce::jmax (splitWidth, editorWidth + groupGap + 320)
                           && viewHeight - bodyTop - pad >= editorHeight;
        if (! directoryVisible || split)
        {
            if (split) width = editorWidth;
            if (saved)
            {
                auto selector = line (fieldHeight);
                place (connectionLabel, selector.removeFromTop (labelHeight)); selector.removeFromTop (gap);
                if (connectionId.isNotEmpty()) { actions (selector, { &removeConnection }, true); selector.removeFromRight (gap); }
                place (connections, selector);
            }
            else place (connectionLabel, line (24));
            field (line (fieldHeight).withWidth (juce::jmin (320, width)), fieldLabels[0], fields[0]);
            field (line (fieldHeight), fieldLabels[1], fields[1]);
            field (line (fieldHeight), fieldLabels[2], fields[2]);
            pair (fieldLabels[3], fields[3], fieldLabels[4], fields[4]);
            y += groupGap - gap;
            auto submit = line (controlHeight);
            actions (submit, { &test, &list, &save });
        }
        if (directoryVisible)
        {
            if (split) { left += width + groupGap; y = bodyTop; }
            width = available - (left - pad);
            auto path = line (controlHeight);
            if (compactPath)
            {
                place (area, path.removeFromLeft (juce::jmin (104, width / 3)));
                path.removeFromLeft (gap);
            }
            else { actions (path, { &up }); path.removeFromLeft (gap); }
            if (! split) { actions (path, { &edit }, true); path.removeFromRight (gap); }
            place (directory, path);
            auto tools = line (controlHeight);
            if (compactPath) actions (tools, { &up, &open });
            else actions (tools, { &open });
            actions (tools, { &add }, true);
            place (items, { left, y, width, juce::jmax (tableMinimum, viewHeight - pad - y) });
            y = items.getBottom();
        }
    }
    else if (MusicSourceRuntime::available && displayedArea == extensions && importingScript)
    {
        auto heading = line (controlHeight);
        actions (heading, { &closeImport }, true);
        place (importTitle, heading.withTrimmedRight (gap));
        field (line (fieldHeight), scriptLabel, scriptUrl);
        place (trustHint, line (labelHeight));
        y += gap;
        auto controls = line (controlHeight);
        if (sourceActionWidth (adapter, inspectLink, controlHeight) + gap
            + sourceActionWidth (adapter, chooseFile, controlHeight) <= width)
            actions (controls, { &inspectLink, &chooseFile });
        else
        {
            actions (controls, { &inspectLink });
            auto local = line (controlHeight);
            actions (local, { &chooseFile });
        }
    }
    else if (MusicSourceRuntime::available && displayedArea == extensions)
    {
        const bool reviewing = sources.view().inspected.has_value();
        if (reviewing)
            place (candidate, line (controlHeight));
        else
        {
            auto heading = line (controlHeight);
            const auto actionWidth = sourceActionWidth (adapter, guide, controlHeight)
                                   + sourceActionWidth (adapter, inspect, controlHeight) + gap;
            if (width >= 160 + gap + actionWidth)
            {
                actions (heading, { &guide, &inspect }, true);
                heading.removeFromRight (gap);
                place (extensionLabel, heading);
            }
            else
            {
                place (extensionLabel, heading);
                auto importRow = line (controlHeight);
                if (width >= actionWidth)
                    actions (importRow, { &guide, &inspect });
                else
                {
                    actions (importRow, { &inspect });
                    auto guideRow = line (controlHeight);
                    actions (guideRow, { &guide });
                }
            }
            if (extension())
            {
                auto selector = line (controlHeight);
                actions (selector, { &extensionActions }, true);
                selector.removeFromRight (gap);
                const auto stateWidth = sourceActionWidth (adapter, enabled, controlHeight, "Enabled");
                place (enabled, selector.removeFromRight (stateWidth));
                selector.removeFromRight (gap);
                place (installed, selector);
                const auto detailsWidth = sourceActionWidth (adapter, extensionDetails, controlHeight);
                const bool compact = width < pairWidth + 2 * groupGap;
                auto info = compact ? line (labelHeight + gap) : juce::Rectangle<int>();
                auto commands = line (controlHeight);
                place (extensionDetails, commands.removeFromLeft (detailsWidth));
                commands.removeFromLeft (groupGap);
                actions (commands, { &checkUpdate }, true);
                if (! compact) info = commands.withTrimmedRight (gap);
                if (updateStatus.getText().isNotEmpty())
                {
                    place (updateStatus, info.removeFromRight (info.getWidth() / 2));
                    info.removeFromRight (gap);
                }
                place (extensionSummary, info);
            }
        }
        const auto indent = ! reviewing && extension() ? groupGap : 0;
        const bool paired = width >= pairWidth && std::count_if (metadata.begin(), metadata.end(),
            [] (const auto* detail) { return detail->heading; }) > 1;
        int column = 0, rowTop = y, rowBottom = y;
        for (auto* detail : metadata)
        {
            if (detail->heading)
            {
                column = paired && column == 1 ? 2 : 1;
                if (column == 1) rowTop = rowBottom + gap;
                y = rowTop;
            }
            auto bounds = juce::Rectangle<int> (left, y, width, controlHeight);
            if (paired && column != 0)
            {
                const int columnWidth = (width - groupGap) / 2;
                bounds = column == 1 ? bounds.removeFromLeft (columnWidth) : bounds.removeFromRight (columnWidth);
            }
            bounds.removeFromLeft (detail->heading ? indent : 2 * indent);
            SkinRenderContext context;
            context.bounds = bounds.withPosition (0, 0).toFloat();
            context.primaryText = detail->getText();
            const auto text = adapter.textStyleFor (*detail, SkinRenderTarget::label, context);
            int height = detail->heading ? labelHeight + gap : labelHeight;
            if (text)
            {
                const auto wraps = text->maxLines > 1
                    && juce::GlyphArrangement::getStringWidth (text->font, context.primaryText) > text->bounds.getWidth();
                const auto textHeight = text->font.getHeight() * (wraps ? 2.f : 1.f) + text->verticalInset;
                height = juce::jmax (height, static_cast<int> (std::ceil (textHeight)));
            }
            place (*detail, bounds.withHeight (height));
            y += height + gap;
            rowBottom = juce::jmax (rowBottom, y);
        }
        y = rowBottom;
        if (updateNotice.getText().isNotEmpty())
        {
            y += gap;
            updateNotice.setSize (width - indent, controlHeight);
            adapter.configureTextEditor (updateNotice);
            place (updateNotice, line (juce::jmax (28, updateNotice.getTextHeight()
                + updateNotice.getBorder().getTopAndBottom() + 2 * updateNotice.getTopIndent())).withTrimmedLeft (indent));
        }
        const bool hasHome = homepage.getTooltip().isNotEmpty()
            && SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (homepage.getTooltip()));
        const bool hasUpdate = updateLink.getTooltip().isNotEmpty()
            && SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (updateLink.getTooltip()));
        if (hasHome || hasUpdate)
        {
            auto links = line (controlHeight).withTrimmedLeft (indent);
            if (hasHome && hasUpdate) actions (links, { &homepage, &updateLink });
            else actions (links, { hasHome ? &homepage : &updateLink });
        }
        if (reviewing)
        {
            auto install = line (controlHeight);
            actions (install, { &accept, &dismiss });
        }
        if (! reviewing && ! providerIds.isEmpty())
        {
            y += groupGap;
            place (assignments, line (24));
            field (line (fieldHeight).withWidth (juce::jmin (300, width)), providerLabel, provider);
            pair (catalogueLabel, catalogue, playbackLabel, playback);
            pair (qualityLabel, quality, lyricsLabel, lyrics);
        }
    }
    else
    {
        int cacheFocus = 20;
        for (auto* control : std::initializer_list<juce::Component*> {
                 &cacheMode, &preloadCount, &measure, &cacheBudget, &clear, &coverBudget, &cleanCovers, &clearCoverCache })
            control->setExplicitFocusOrder (++cacheFocus);
        place (playbackHeading, line (22));
        pair (cacheModeLabel, cacheMode, preloadLabel, preloadCount);
        y += gap;
        auto storage = line (controlHeight);
        actions (storage, { &measure }, true);
        place (storageHeading, storage);

        const auto coverButtons = sourceActionWidth (adapter, cleanCovers, controlHeight) + gap
                                + sourceActionWidth (adapter, clearCoverCache, controlHeight);
        const auto columnMinimum = length ("metrics.sources.cacheColumnWidth", 240, 200, 800);
        const bool columns = width >= 2 * juce::jmax (columnMinimum, coverButtons) + groupGap;
        const int columnWidth = columns ? (width - groupGap) / 2 : width;
        const auto cacheColumn = [&] (int x, juce::Label& caption, juce::ComboBox& limit, juce::Label& summary, juce::Label& detail)
        {
            const auto column = [&] (int h) { return line (h).withX (x).withWidth (columnWidth); };
            field (column (fieldHeight), caption, limit);
            place (summary, column (22));
            place (detail, column (22));
            return column (controlHeight);
        };
        const int storageTop = y;
        auto audio = cacheColumn (left, budgetLabel, cacheBudget, usage, preloadStatus);
        actions (audio, { &clear });
        y = columns ? storageTop : y + groupGap;
        auto covers = cacheColumn (columns ? left + columnWidth + groupGap : left,
                                   coverBudgetLabel, coverBudget, coverUsage, coverDetail);
        if (columnWidth >= coverButtons)
            actions (covers, { &cleanCovers, &clearCoverCache });
        else
        {
            actions (covers, { &cleanCovers });
            auto onlineAction = line (controlHeight);
            actions (onlineAction, { &clearCoverCache });
        }
        y += gap;
        auto offline = line (22);
        if (columns || displayedOffline.empty())
        {
            place (offlineHeading, offline.removeFromLeft (juce::jmin (80, width / 3)));
            place (directory, offline);
        }
        else
        {
            place (offlineHeading, offline);
            place (directory, line (22));
        }
        if (! displayedOffline.empty())
        {
            items.setExplicitFocusOrder (++cacheFocus);
            open.setExplicitFocusOrder (++cacheFocus);
            add.setExplicitFocusOrder (++cacheFocus);
            const auto rows = length ("metrics.sources.cacheRows", 5, 1, 16);
            place (items, line (items.getHeaderHeight() + rows * items.getRowHeight() + 2 * items.getOutlineThickness()));
            auto offlineActions = line (controlHeight);
            actions (offlineActions, { &open, &add });
        }
    }
    if (displayedArea == extensions)
    {
        std::vector<juce::Component*> focusable;
        for (auto* child : shown)
            if (! dynamic_cast<juce::Label*> (child)) focusable.push_back (child);
        std::sort (focusable.begin(), focusable.end(), [] (const auto* first, const auto* second)
        {
            return std::pair { first->getY(), first->getX() } < std::pair { second->getY(), second->getX() };
        });
        int order = 0;
        for (auto* child : focusable) child->setExplicitFocusOrder (++order);
    }
    for (auto* c : form.getChildren()) c->setVisible (shown.contains (c));
    formBounds = { pad, bodyTop, available, y - bodyTop - (isFolders || directoryVisible ? 0 : gap) };
    const int contentBottom = y + pad;
    scroll.setBounds (0, 0, getWidth(), viewHeight);
    form.setSize (available + 2 * pad, juce::jmax (viewHeight, contentBottom));
    contentBounds = getLocalBounds().withTrimmedTop (juce::jlimit (0, getHeight(),
        getLocalPoint (&form, juce::Point<int> (0, bodyTop)).y));
    cancel.setVisible (busy || offlineDownload);
    progress.setVisible ((busy && ! isCache) || offlineDownload);
    feedback.setVisible (hasFeedback);
    if (hasFeedback)
    {
        const int trailingPadding = directoryVisible && contentBottom <= viewHeight ? pad : 0;
        feedback.setBounds (pad, juce::jmin (viewHeight, contentBottom) + gap - trailingPadding,
                            available, feedbackHeight);
        auto bounds = feedback.getLocalBounds();
        if (cancel.isVisible())
        {
            const int cancelWidth = juce::jmin (sourceActionWidth (adapter, cancel, controlHeight), bounds.getWidth() / 3);
            cancel.setBounds (bounds.removeFromRight (cancelWidth).withSizeKeepingCentre (cancelWidth, controlHeight));
            bounds.removeFromRight (gap);
        }
        if (progress.isVisible())
        {
            progress.setBounds (bounds.removeFromLeft (progressSize).withSizeKeepingCentre (progressSize, progressSize));
            bounds.removeFromLeft (gap);
        }
        status.setBounds (bounds);
    }
}
