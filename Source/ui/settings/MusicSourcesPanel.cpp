#include "MusicSourcesPanel.h"
#include "ui/SourcePanelActions.h"

namespace
{
constexpr std::array<int, 6> cacheBudgetsMiB { 256, 512, 1024, 2048, 4096, 8192 };

void label (juce::Label& l, const juce::String& text)
{
    l.setText (text, juce::dontSendNotification);
    l.setTooltip (text);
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
        { "resolve", "Playback" }, { "musicUrl", "Playback" }, { "details", "Track details" },
        { "search", "Search" }, { "playlist", "Playlists" }, { "lyrics", "Lyrics" },
        { "lyric", "Lyrics" }, { "artwork", "Cover artwork" }, { "pic", "Cover artwork" }
    };
    if (const auto found = names.find (action); found != names.end()) return found->second;
    return action.substring (0, 1).toUpperCase() + action.substring (1).replaceCharacters ("_-", "  ");
}

juce::StringArray describe (const ImportedMusicSource& source, bool showName)
{
    const auto separator = juce::String::fromUTF8 (" · ");
    juce::StringArray lines, identity;
    if (showName) identity.add (source.name);
    if (source.version.isNotEmpty()) identity.add ("Version " + source.version);
    if (source.author.isNotEmpty()) identity.add (source.author);
    if (! identity.isEmpty()) lines.add (identity.joinIntoString (separator));
    for (const auto& [id, provider] : source.providers)
    {
        juce::StringArray capabilities;
        for (const auto& action : provider.actions) capabilities.addIfNotAlreadyThere (capabilityName (action));
        auto info = provider.name + " (" + id + ")" + separator + capabilities.joinIntoString (", ");
        if (! provider.qualities.isEmpty()) info += separator + provider.qualities.joinIntoString (", ");
        lines.add (info);
    }
    return lines;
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
    label (areaLabel, "Music sources"); area.setTitle ("Music sources");
    area.addItem ("Folders", folders);
    area.addItem ("WebDAV", webDav);
    area.addItem ("Extensions", extensions);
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
    addControl (connectionLabel); addControl (connections); addControl (connectionActions);
    label (connectionLabel, "Connection"); connections.setTitle ("Saved WebDAV connection");
    const juce::StringArray names { "Name", "Server URL", "Root path", "User", "Password" };
    for (size_t i = 0; i < fields.size(); ++i)
    {
        label (fieldLabels[i], names[static_cast<int> (i)]);
        fields[i].setTitle (names[static_cast<int> (i)]);
        addControl (fieldLabels[i]); addControl (fields[i]);
        fields[i].onTextChange = [this]
        {
            if (updating) return;
            browsing = tested = false;
            items.deselectAllRows(); refresh();
        };
    }
    fields[4].setPasswordCharacter (0x2022);
    fields[4].setTooltip ("Leave blank to keep the saved password for this server and user.");
    for (auto* c : std::initializer_list<juce::Component*> { &test, &list, &save, &directory, &up, &edit, &open, &add, &items,
        &extensionLabel, &installed, &enabled, &extensionActions, &inspect, &accept, &dismiss,
        &providerLabel, &provider, &catalogueLabel, &catalogue, &playbackLabel, &playback,
        &qualityLabel, &quality, &lyricsLabel, &lyrics, &updateNotice, &homepage, &updateLink, &budgetLabel, &cacheBudget, &usage, &measure, &clear,
        &assignments, &candidate, &cacheModeLabel, &cacheMode, &preloadLabel, &preloadCount, &preloadStatus }) addControl (*c);
    label (assignments, "Online sources");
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
    lyrics.setComponentID ("musicSources.lyricsSource");
    lyrics.setTooltip ("Use an extension for this provider, or match recordings in LRCLIB.");
    items.setTitle ("WebDAV directory");
    items.getViewport()->setScrollBarsShown (true, false);
    items.rowCount = [this] { return static_cast<int> (displayedEntries.size()); };
    items.row = [this] (int i)
    {
        const auto& e = displayedEntries[static_cast<size_t> (i)];
        return SourceItemTable::Row { e.displayName, e.path, e.directory ? "Folder" : "File", {}, e.displayName + "\n" + e.path };
    };
    items.selectionChanged = [this]
    {
        if (! updating) { updateDirectoryActions(); resized(); }
    };
    items.activate = [this] (int) { drill(); };
    area.onChange = [this] { switchArea(); };
    connections.onChange = [this] { if (! updating) selectConnection(); };
    test.onClick = [this] { browse ({}, false); };
    list.onClick = [this] { browse(); };
    save.onClick = [this]
    {
        if (sources.saveConnection (draft()).failed()) { refresh(); return; }
        if (connectionId.isEmpty()) connectionId = sources.view().configuration.webDavConnections.back().id;
        fields[4].setText ({}, false);
        if (sources.view().error.isEmpty()) browse();
        else { browsing = tested = false; refresh(); }
    };
    connectionActions.onClick = [this] { confirmRemoval (true); };
    edit.onClick = [this] { browsing = false; refresh(); fields[0].grabKeyboardFocus(); };
    up.onClick = [this]
    {
        const auto& path = sources.view().directory;
        browse (path.substring (0, juce::jmax (0, path.lastIndexOfChar ('/'))));
    };
    open.onClick = [this] { drill(); };
    add.onClick = [this] { importSelection(); };
    cancel.onClick = [this] { sources.cancel(); browsing = tested = false; refresh(); };
    installed.onChange = [this]
    { if (! updating) { extensionId = extensionIds[installed.getSelectedItemIndex()]; refresh(); } };
    inspect.setTitle ("Import extension");
    inspect.setTooltip ("Add a new catalogue or playback extension.");
    inspect.onClick = [this] { chooseScript ({}); };
    dismiss.setTitle ("Cancel extension review");
    dismiss.setTooltip ("Discard this package and return to installed extensions.");
    dismiss.onClick = [this]
    {
        sources.discardInspected();
        replacementId.clear();
        refresh();
    };
    extensionActions.onClick = [this] { showExtensionActions(); };
    for (const auto& [button, name] : { std::pair { &extensionActions, "Extension actions" },
         { &connectionActions, "Connection actions" }, { &up, "Parent folder" }, { &measure, "Refresh cache usage" },
         { &edit, "Edit connection" }, { &open, "Open folder" }, { &homepage, "Homepage" }, { &updateLink, "Update link" } })
    {
        button->setTitle (name);
        button->setTooltip (name);
    }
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
    cacheMode.onChange = preloadCount.onChange = [this]
    {
        if (! updating) sources.setAudioCachePolicy (cacheMode.getSelectedId() == 2, preloadCount.getSelectedId() - 1);
    };
    measure.onClick = [this] { sources.inspectAudioCache(); };
    clear.onClick = [this] { sources.inspectAudioCache (true); };
    scroll.watchNestedViewports();
    progress.setPercentageDisplay (false);
    progress.setStyle (juce::ProgressBar::Style::circular);
    refresh();
    startTimer (500);
}
void MusicSourcesPanel::timerCallback()
{
    if (! isShowing() || area.getSelectedId() != cache) return;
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
    contentTransition.replace (contentBounds, [this]
    {
        connectionId = connectionIds[connections.getSelectedItemIndex()];
        const auto& all = sources.view().configuration.webDavConnections;
        const auto found = std::find_if (all.begin(), all.end(), [this] (const auto& c) { return c.id == connectionId; });
        const auto c = found != all.end() ? *found : WebDavConnection {};
        juce::StringArray values { c.name, c.baseUrl, c.rootPath, c.username, juce::String {} };
        for (size_t i = 0; i < fields.size(); ++i) fields[i].setText (values[static_cast<int> (i)], false);
        browsing = tested = false; items.deselectAllRows(); refresh();
    });
}
void MusicSourcesPanel::browse (juce::String path, bool showEntries)
{
    items.deselectAllRows();
    browsing = showEntries; tested = ! showEntries;
    sources.browse (draft(), std::move (path)); refresh();
}
const WebDavEntry* MusicSourcesPanel::entry() const
{
    const auto& entries = sources.view().entries;
    const auto index = items.getSelectedRow();
    return browsing && juce::isPositiveAndBelow (index, static_cast<int> (entries.size()))
        ? &entries[static_cast<size_t> (index)] : nullptr;
}
void MusicSourcesPanel::drill()
{
    if (const auto* e = entry(); e && e->directory) browse (e->path);
}
void MusicSourcesPanel::importSelection()
{
    const auto& v = sources.view();
    if (! browsing || v.browsedConnectionId.isEmpty() || v.browsedConnectionId != connectionId) return;
    if (const auto* e = entry(); e && ! e->directory) sources.importFile (v.browsedConnectionId, *e);
    else sources.importDirectory (v.browsedConnectionId, entry() ? entry()->path : v.directory);
}
void MusicSourcesPanel::switchArea()
{
    scroll.setViewPosition (0, 0);
    for (size_t i = 0; i < navigation.size(); ++i)
        navigation[i].setToggleState (area.getSelectedItemIndex() == static_cast<int> (i), juce::dontSendNotification);
    tested = false;
    completedBeforeCache.clear();
    cacheReadPending = area.getSelectedId() == cache;
    if (cacheReadPending && ! sources.view().busy)
    {
        cacheReadPending = false;
        sources.inspectAudioCache();
    }
    refresh();
}
void MusicSourcesPanel::importExtension()
{
    area.setSelectedId (extensions, juce::sendNotificationSync);
    chooseScript ({});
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
    const auto* selected = extension();
    if (! selected || sources.view().busy) return;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    menu.addItem (1, juce::String::fromUTF8 ("Replace extension…"));
    menu.addItem (2, "Roll back extension", selected->rollbackDigest.isNotEmpty());
    menu.addSeparator();
    menu.addItem (3, juce::String::fromUTF8 ("Remove extension…"));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&extensionActions),
        [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), id = extensionId, revision = selected->digest] (int action)
        {
            if (! safe || ! safe->extensionActions.isShowing() || safe->extensionId != id || safe->sources.view().busy) return;
            const auto* current = safe->extension();
            if (! current || current->digest != revision) return;
            if (action == 1) safe->chooseScript (id);
            if (action == 2 && current->rollbackDigest.isNotEmpty()) safe->sources.rollback (id);
            if (action == 3) safe->confirmRemoval (false);
        });
}

void MusicSourcesPanel::confirmRemoval (bool connection)
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    menu.addItem (1, (connection ? "Remove connection " : "Remove extension ") + (connection ? connections.getText() : installed.getText()));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (connection ? &connectionActions : &extensionActions),
        [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), id = connection ? connectionId : extensionId, connection] (int result)
        {
            if (! safe || result != 1 || safe->sources.view().busy
                || ! (connection ? safe->connectionActions : safe->extensionActions).isShowing()
                || id != (connection ? safe->connectionId : safe->extensionId)) return;
            if (connection && safe->sources.removeConnection (id).wasOk())
            {
                safe->connectionId.clear(); safe->refresh(); safe->selectConnection();
            }
            else if (! connection) safe->sources.removeSource (id);
            safe->refresh();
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
        if (OnlineMusicCatalog::supports (s, providerId, "search") || OnlineMusicCatalog::supports (s, providerId, "playlist")
            || OnlineMusicCatalog::supports (s, providerId, "details")) { catalogIds.add (s.id); names.add (s.name); }
        if (OnlineMusicCatalog::supports (s, providerId, "resolve")) { playbackIds.add (s.id); players.add (s.name); }
        if (OnlineMusicCatalog::supports (s, providerId, "lyrics")) { lyricsIds.add (s.id); lyricNames.add (s.name); }
    }
    const auto* cat = OnlineMusicCatalog::selected (config, providerId, false);
    const auto* play = OnlineMusicCatalog::selected (config, providerId, true);
    populate (catalogue, names, cat ? catalogIds.indexOf (cat->id) : -1);
    catalogue.setTextWhenNothingSelected (names.isEmpty() ? "No catalogue extension" : "Choose catalogue");
    populate (playback, players, play ? playbackIds.indexOf (play->id) : -1);
    playback.setTextWhenNothingSelected (players.isEmpty() ? "No playback extension" : "Choose playback source");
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
    const auto& v = sources.view();
    const auto& imported = v.configuration.importedSources;
    const auto selectedExtension = std::find_if (imported.begin(), imported.end(),
        [this] (const auto& source) { return source.id == extensionId; });
    const auto nextExtension = selectedExtension != imported.end() ? extensionId
        : imported.empty() ? juce::String {} : imported.front().id;
    const auto selectedArea = area.getSelectedId();
    auto identity = juce::String (selectedArea);
    if (selectedArea == webDav)
        identity += ":" + juce::String (static_cast<int> (browsing)) + ":" + connectionId + ":" + v.directory;
    else if (selectedArea == extensions)
        identity += ":" + nextExtension + ":" + (v.inspected ? v.inspected->digest : juce::String {});
    const auto sameEntry = [] (const WebDavEntry& a, const WebDavEntry& b)
    { return a.path == b.path && a.displayName == b.displayName && a.directory == b.directory; };
    const bool entriesChanged = selectedArea == webDav && browsing
        && ! std::equal (displayedEntries.begin(), displayedEntries.end(), v.entries.begin(), v.entries.end(), sameEntry);
    const bool changed = displayedContent.isNotEmpty() && (displayedContent != identity || entriesChanged);
    const auto update = [&]
    {
        displayedContent = identity;
        extensionId = nextExtension;
        if (! browsing) displayedEntries.clear();
        else if (entriesChanged) displayedEntries = v.entries;
        refreshContent();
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
        completedBeforeCache = v.error.isNotEmpty() ? v.error : v.message;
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
    connectionIds.clear(); connectionIds.add ({});
    juce::StringArray names { "New connection" };
    for (const auto& c : config.webDavConnections) { names.add (c.name); connectionIds.add (c.id); }
    populate (connections, names, connectionIds.indexOf (connectionId));
    label (connectionLabel, config.webDavConnections.empty() ? "New connection" : "Connection");
    const bool hasServer = fields[1].getText().trim().isNotEmpty();
    test.setEnabled (! v.busy && hasServer); list.setEnabled (! v.busy && hasServer);
    save.setEnabled (! v.busy && hasServer && fields[0].getText().trim().isNotEmpty());
    extensionIds.clear(); names.clear();
    for (const auto& s : config.importedSources) { names.add (s.name); extensionIds.add (s.id); }
    populate (installed, names, extensionIds.indexOf (extensionId));
    installed.setTextWhenNothingSelected ("No imported extensions");
    auto* source = extension();
    enabled.setToggleState (source && source->enabled, juce::dontSendNotification);
    enabled.setButtonText (enabled.getToggleState() ? "Enabled" : "Enable");
    enabled.setTooltip (enabled.getToggleState() ? "Disable this extension" : "Enable this extension");
    enabled.setEnabled (source && ! v.busy);
    extensionActions.setEnabled (source && ! v.busy);
    inspect.setEnabled (! v.busy);
    accept.setEnabled (v.inspected.has_value() && ! v.busy);
    dismiss.setEnabled (! v.busy);
    auto* detail = v.inspected ? &*v.inspected : source;
    const auto lines = detail ? describe (*detail, v.inspected.has_value()) : juce::StringArray {};
    const auto log = detail ? detail->updateLog : juce::String {};
    if (updateNotice.getText() != log) updateNotice.setText (log, false);
    homepage.setTooltip (detail ? detail->homepage : juce::String {});
    updateLink.setTooltip (detail ? detail->updateUrl : juce::String {});
    while (metadata.size() > lines.size()) metadata.removeLast();
    for (int i = 0; i < lines.size(); ++i)
    {
        if (i == metadata.size()) form.addAndMakeVisible (metadata.add (std::make_unique<juce::Label>()));
        label (*metadata[i], lines[i]);
    }
    candidate.setText (replacementId.isEmpty() ? "Review extension" : "Review replacement", juce::dontSendNotification);
    accept.setButtonText (replacementId.isEmpty() ? "Install" : "Install replacement");
    updatePreferences();
    updateDirectoryActions();
    connectionActions.setEnabled (! v.busy && connectionId.isNotEmpty());
    label (directory, fields[0].getText().trim() + "  /" + v.directory);
    label (status, (area.getSelectedId() == cache && completedBeforeCache.isNotEmpty() ? completedBeforeCache + " " : juce::String {})
        + (v.message.isEmpty() ? juce::String {} : v.message + " ") + (v.error.isNotEmpty() ? v.error
        : v.busy ? (v.processed > 0 ? "Processed " + juce::String (v.processed) : juce::String::fromUTF8 (area.getSelectedId() == cache && ! cacheReadPending ? "Updating audio cache…" : "Working…"))
        : tested ? juce::String ("Connection successful.") : juce::String {}));
    if (v.cacheUsage)
        label (usage, juce::File::descriptionOfSizeInBytes (v.cacheUsage->used) + " used of "
            + juce::File::descriptionOfSizeInBytes (v.cacheUsage->limit) + " · "
            + juce::File::descriptionOfSizeInBytes (v.cacheUsage->cleared) + " cleared");
    items.updateContent(); items.repaint(); resized();
}
void MusicSourcesPanel::updateDirectoryActions()
{
    const auto& v = sources.view();
    open.setEnabled (! v.busy && entry() && entry()->directory);
    add.setEnabled (! v.busy && connectionId.isNotEmpty() && v.browsedConnectionId == connectionId && browsing);
    add.setButtonText (entry() ? "Import selection" : "Import current folder");
    up.setEnabled (! v.busy && v.directory.isNotEmpty());
}

void MusicSourcesPanel::lookAndFeelChanged() { resized(); }
void MusicSourcesPanel::applyStyles()
{
    const auto target = SkinRenderTarget::musicSources;
    for (auto* c : form.getChildren())
    {
        if (c == &folderContent) continue;
        const char* slot = c == &usage ? "status" : dynamic_cast<juce::Label*> (c) ? "field.label"
            : dynamic_cast<juce::TextEditor*> (c) ? "field.editor" : dynamic_cast<juce::ComboBox*> (c) ? "selector"
            : c == &enabled ? "enabled" : c == &items ? "items" : "action";
        const char* glyph = c == &up ? "parentFolder" : c == &measure ? "reload"
            : c == &edit ? "edit" : c == &open ? "folderOpen" : c == &inspect ? "import"
            : c == &homepage ? "globe" : c == &updateLink ? "externalLink"
            : c == &extensionActions || c == &connectionActions ? "more" : nullptr;
        if (c == &cacheMode) adapter.applySlotStyle (*c, *this, target, "cache.mode", "selector");
        else if (c == &preloadCount) adapter.applySlotStyle (*c, *this, target, "cache.preload", "selector");
        else if (c == &preloadStatus) adapter.applySlotStyle (*c, *this, target, "cache.status", "status");
        else if (glyph) adapter.applyActionIcon (*static_cast<juce::TextButton*> (c), *this, target, "action.icon", "action", glyph);
        else if (c == &areaLabel) adapter.applySlotStyle (*c, *this, target, "heading", slot);
        else if (c == &extensionLabel || c == &assignments || c == &candidate || (c == &connectionLabel && connectionIds.size() == 1))
            adapter.applySlotStyle (*c, *this, target, "section", slot);
        else if (c == &updateNotice) adapter.applySlotStyle (*c, *this, target, "notice", slot);
        else if (c == &save || c == &accept || c == &add)
            adapter.applySlotStyle (*c, *this, target, "action.primary", slot);
        else if (c == &test || c == &list || c == &dismiss || c == &clear)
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
    SkinRenderContext textContext;
    textContext.bounds = textContext.contentBounds = { 0, 0, 200, 32 };
    if (const auto text = adapter.textStyleFor (status, SkinRenderTarget::label, textContext))
        progress.setColour (juce::ProgressBar::foregroundColourId, text->colour);
    progress.setColour (juce::ProgressBar::backgroundColourId, juce::Colours::transparentBlack);
    adapter.configureListBox (items);
}
void MusicSourcesPanel::resized()
{
    if (getParentComponent()) applyStyles();
    if (getLocalBounds().isEmpty()) return;
    const auto style = adapter.controlStyleFor (*this, SkinRenderTarget::musicSources);
    const int pad = juce::roundToInt (style && style->padding ? *style->padding : 10);
    const int gap = juce::roundToInt (style && style->itemGap ? *style->itemGap : 6);
    const int groupGap = juce::jmax (12, 2 * gap);
    const int fieldHeight = 16 + gap + 32;
    const int available = juce::jmax (1, getWidth() - scroll.getScrollBarThickness() - 2 * pad);
    const bool directoryVisible = area.getSelectedId() == webDav && browsing;
    const bool busy = sources.view().busy;
    const bool isFolders = area.getSelectedId() == folders;
    const bool isCache = area.getSelectedId() == cache;
    const bool hasFeedback = ! isFolders && (isCache || busy || status.getText().isNotEmpty());
    const int feedbackHeight = juce::jmax (32, 18 + gap + 6);
    const int feedbackSpace = isFolders ? 0 : feedbackHeight + gap;
    const int viewHeight = getHeight() - feedbackSpace;
    const int tableMinimum = items.getHeaderHeight() + items.getRowHeight() + 2 * items.getOutlineThickness();
    const int controlHeight = 32;
    const int rowPitch = controlHeight + gap;
    const int directoryToolsHeight = 2 * rowPitch;
    const int headerBudget = viewHeight - 2 * pad - directoryToolsHeight - tableMinimum;
    const int selectorHeaderHeight = controlHeight + groupGap;
    const bool compactPath = directoryVisible && headerBudget < selectorHeaderHeight;
    const bool tabs = available >= 430 && adapter.hasSlotStyle (*this, SkinRenderTarget::musicSources, "navigation")
        && (directoryVisible ? headerBudget >= selectorHeaderHeight + rowPitch : viewHeight >= 292);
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
        place (caption, bounds.removeFromTop (16));
        bounds.removeFromTop (gap);
        place (control, bounds);
    };
    const auto pair = [&] (juce::Label& firstLabel, juce::Component& first, juce::Label& secondLabel, juce::Component& second)
    {
        if (width < 410)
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
    if (! compactPath)
    {
        auto header = line (controlHeight);
        if (tabs)
        {
            place (areaLabel, header);
            auto nav = line (controlHeight);
            actions (nav, { &navigation[0], &navigation[1], &navigation[2], &navigation[3] });
        }
        else
        {
            place (areaLabel, header.removeFromLeft (juce::jmin (166, width / 2)));
            header.removeFromLeft (gap);
            place (area, header.removeFromLeft (juce::jmin (176, header.getWidth())));
        }
        y += groupGap - gap;
    }
    const int bodyTop = y;
    if (isFolders)
    {
        place (folderContent, { left, y, available, juce::jmax (280, viewHeight - pad - y) });
        localFolders.layoutInSources (folderContent, *this);
        y = folderContent.getBottom();
    }
    else if (area.getSelectedId() == webDav)
    {
        const bool saved = connectionIds.size() > 1;
        const int editorHeight = (saved ? fieldHeight : 24) + 5 * (fieldHeight + gap) + 32 + groupGap;
        const bool split = directoryVisible && available >= 920 && viewHeight - bodyTop - pad >= editorHeight;
        if (! directoryVisible || split)
        {
            if (split) width = 420;
            if (saved)
            {
                auto selector = line (fieldHeight);
                place (connectionLabel, selector.removeFromTop (16)); selector.removeFromTop (gap);
                if (connectionId.isNotEmpty()) { actions (selector, { &connectionActions }, true); selector.removeFromRight (gap); }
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
            place (items, { left, y, width, juce::jmax (0, viewHeight - pad - y) });
            y = viewHeight - pad;
        }
    }
    else if (area.getSelectedId() == extensions)
    {
        const bool reviewing = sources.view().inspected.has_value();
        if (reviewing)
            place (candidate, line (controlHeight));
        else
        {
            auto heading = line (controlHeight);
            if (width >= 340)
            {
                actions (heading, { &inspect }, true);
                heading.removeFromRight (gap);
                place (extensionLabel, heading);
            }
            else
            {
                place (extensionLabel, heading);
                auto importRow = line (controlHeight);
                actions (importRow, { &inspect });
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
            }
        }
        for (auto* detail : metadata) place (*detail, line (22));
        if (updateNotice.getText().isNotEmpty())
        {
            updateNotice.setSize (width, 32);
            place (updateNotice, line (juce::jmax (28, updateNotice.getTextHeight()
                + updateNotice.getBorder().getTopAndBottom() + 2 * updateNotice.getTopIndent())));
        }
        const bool hasHome = homepage.getTooltip().isNotEmpty()
            && SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (homepage.getTooltip()));
        const bool hasUpdate = updateLink.getTooltip().isNotEmpty()
            && SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (updateLink.getTooltip()));
        if (hasHome || hasUpdate)
        {
            auto links = line (32);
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
        for (auto* control : std::initializer_list<juce::Component*> { &cacheMode, &preloadCount, &cacheBudget, &measure, &clear })
            control->setExplicitFocusOrder (++cacheFocus);
        pair (cacheModeLabel, cacheMode, preloadLabel, preloadCount);
        field (line (fieldHeight).withWidth (juce::jmin (200, width)), budgetLabel, cacheBudget);
        place (preloadStatus, line (32));
        auto usageLine = line (32);
        actions (usageLine, { &measure });
        usageLine.removeFromLeft (gap);
        place (usage, usageLine);
        auto maintenance = line (32);
        actions (maintenance, { &clear });
    }
    if (area.getSelectedId() == extensions)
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
    const int contentBottom = directoryVisible ? viewHeight : y + pad;
    scroll.setBounds (0, 0, getWidth(), viewHeight);
    form.setSize (available + 2 * pad, juce::jmax (viewHeight, contentBottom));
    contentBounds = getLocalBounds().withTrimmedTop (juce::jlimit (0, getHeight(),
        getLocalPoint (&form, juce::Point<int> (0, bodyTop)).y));
    feedback.setVisible (hasFeedback);
    if (hasFeedback)
    {
        feedback.setBounds (pad, juce::jmin (viewHeight, contentBottom) + gap - (directoryVisible ? pad : 0),
                            available, feedbackHeight);
        auto bounds = feedback.getLocalBounds();
        const int cancelWidth = juce::jmin (sourceActionWidth (adapter, cancel, 32), bounds.getWidth() / 3);
        cancel.setBounds (bounds.removeFromRight (cancelWidth).withSizeKeepingCentre (cancelWidth, 32));
        bounds.removeFromRight (gap);
        if (! isCache)
        {
            progress.setBounds (bounds.removeFromLeft (18).withSizeKeepingCentre (18, 18));
            bounds.removeFromLeft (gap);
        }
        status.setBounds (bounds);
    }
    cancel.setVisible (busy); progress.setVisible (busy && ! isCache);
}
