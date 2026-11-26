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

juce::StringArray describe (const ImportedMusicSource& source)
{
    juce::StringArray lines { source.name + " " + source.version
        + (source.author.isEmpty() ? juce::String {} : juce::String::fromUTF8 (" · ") + source.author) };
    for (const auto& [id, p] : source.providers)
        lines.add (p.name + " (" + id + juce::String::fromUTF8 (") · ") + p.actions.joinIntoString (", ")
            + (p.qualities.isEmpty() ? juce::String {} : juce::String::fromUTF8 (" · ") + p.qualities.joinIntoString (", ")));
    return lines;
}
}

MusicSourcesPanel::MusicSourcesPanel (PlayerMusicSources& s, JuceSkinAdapter& skin, OpenLink opener)
    : sources (s), adapter (skin), openLink (std::move (opener)), items (skin, "Item", "Path", "Type")
{
    addAndMakeVisible (scroll);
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
    populate (area, { "WebDAV", "Extensions", "Cache" }, 0);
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
        &extensionLabel, &installed, &enabled, &extensionActions, &inspect, &accept,
        &providerLabel, &provider, &catalogueLabel, &catalogue, &playbackLabel, &playback,
        &qualityLabel, &quality, &updateNotice, &homepage, &updateLink, &budgetLabel, &cacheBudget, &usage, &measure, &clear, &status, &progress, &cancel }) addControl (*c);
    for (const auto& [l, box, name] : { std::tuple { &extensionLabel, &installed, "Extension" },
        { &providerLabel, &provider, "Provider" }, { &catalogueLabel, &catalogue, "Catalogue source" },
        { &playbackLabel, &playback, "Playback source" }, { &qualityLabel, &quality, "Audio quality" },
        { &budgetLabel, &cacheBudget, "Audio cache budget" } })
    { label (*l, name); box->setTitle (name); }
    items.setTitle ("WebDAV directory");
    items.getViewport()->setScrollBarsShown (true, false);
    items.rowCount = [this] { return browsing ? static_cast<int> (sources.view().entries.size()) : 0; };
    items.row = [this] (int i)
    {
        const auto& e = sources.view().entries[static_cast<size_t> (i)];
        return SourceItemTable::Row { e.displayName, e.path, e.directory ? "Folder" : "File", {}, {} };
    };
    items.selectionChanged = [this]
    {
        if (! updating) { updateDirectoryActions(); resized(); }
    };
    items.activate = [this] { drill(); };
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
    inspect.onClick = [this] { chooseScript ({}); };
    extensionActions.onClick = [this] { showExtensionActions(); };
    for (const auto& [button, name] : { std::pair { &extensionActions, "Extension actions" },
         { &connectionActions, "Connection actions" }, { &up, "Parent folder" }, { &measure, "Refresh cache usage" } })
    {
        button->setTitle (name);
        button->setTooltip (name);
    }
    accept.onClick = [this]
    {
        if (sources.acceptInspected (replacementId).wasOk())
            extensionId = replacementId.isEmpty() ? sources.view().configuration.importedSources.back().id : replacementId;
        refresh();
    };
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
    for (auto mib : cacheBudgetsMiB)
        cacheBudget.addItem (mib < 1024 ? juce::String (mib) + " MiB" : juce::String (mib / 1024) + " GiB", mib);
    cacheBudget.onChange = [this]
    {
        if (! updating && cacheBudget.getSelectedId() > 0)
            sources.setAudioCacheBudget (static_cast<juce::int64> (cacheBudget.getSelectedId()) * 1024 * 1024);
        refresh();
    };
    measure.onClick = [this] { sources.inspectAudioCache(); };
    clear.onClick = [this] { sources.inspectAudioCache (true); };
    scroll.watchNestedViewports();
    progress.setPercentageDisplay (false);
    refresh();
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
    connectionId = connectionIds[connections.getSelectedItemIndex()];
    const auto& all = sources.view().configuration.webDavConnections;
    const auto found = std::find_if (all.begin(), all.end(), [this] (const auto& c) { return c.id == connectionId; });
    const auto c = found != all.end() ? *found : WebDavConnection {};
    juce::StringArray values { c.name, c.baseUrl, c.rootPath, c.username, juce::String {} };
    for (size_t i = 0; i < fields.size(); ++i) fields[i].setText (values[static_cast<int> (i)], false);
    browsing = tested = false; items.deselectAllRows(); refresh();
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
    menu.addItem (1, "Replace extension…");
    menu.addItem (2, "Roll back extension", selected->rollbackDigest.isNotEmpty());
    menu.addSeparator();
    menu.addItem (3, "Remove extension…");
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
    juce::StringArray names, players;
    catalogIds.clear(); playbackIds.clear();
    for (const auto& s : config.importedSources)
    {
        if (OnlineMusicCatalog::supports (s, providerId, "search") || OnlineMusicCatalog::supports (s, providerId, "playlist")
            || OnlineMusicCatalog::supports (s, providerId, "details")) { catalogIds.add (s.id); names.add (s.name); }
        if (OnlineMusicCatalog::supports (s, providerId, "resolve")) { playbackIds.add (s.id); players.add (s.name); }
    }
    const auto* cat = OnlineMusicCatalog::selected (config, providerId, false);
    const auto* play = OnlineMusicCatalog::selected (config, providerId, true);
    populate (catalogue, names, cat ? catalogIds.indexOf (cat->id) : -1);
    populate (playback, players, play ? playbackIds.indexOf (play->id) : -1);
    auto qualities = play ? play->providers.at (providerId).qualities : juce::StringArray {};
    qualities.insert (0, "Source default");
    const auto pref = config.preferences.find (providerId);
    const auto q = pref != config.preferences.end() ? pref->second.quality : juce::String {};
    populate (quality, qualities, juce::jmax (0, qualities.indexOf (q)));
    catalogue.setEnabled (! names.isEmpty()); playback.setEnabled (! players.isEmpty()); quality.setEnabled (qualities.size() > 1);
}
void MusicSourcesPanel::preferencesChanged()
{
    MusicSourcePreference p { catalogIds[catalogue.getSelectedItemIndex()], playbackIds[playback.getSelectedItemIndex()], {} };
    const auto& config = sources.view().configuration;
    for (const auto& s : config.importedSources)
        if (s.id == p.playback && quality.getSelectedItemIndex() > 0 && s.providers.at (providerId).qualities.contains (quality.getText()))
            p.quality = quality.getText();
    sources.selectSources (providerId, p); refresh();
}
void MusicSourcesPanel::refresh()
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
    cacheBudget.setEnabled (! v.busy);
    cacheBudget.setSelectedId (static_cast<int> (config.audioCacheBudget / (1024 * 1024)), juce::dontSendNotification);
    cacheBudget.setTextWhenNothingSelected (juce::File::descriptionOfSizeInBytes (config.audioCacheBudget));
    connectionIds.clear(); connectionIds.add ({});
    juce::StringArray names { "New connection" };
    for (const auto& c : config.webDavConnections) { names.add (c.name); connectionIds.add (c.id); }
    populate (connections, names, connectionIds.indexOf (connectionId));
    extensionIds.clear(); names.clear();
    for (const auto& s : config.importedSources) { names.add (s.name); extensionIds.add (s.id); }
    if (! extensionIds.contains (extensionId)) extensionId = extensionIds[0];
    populate (installed, names, extensionIds.indexOf (extensionId));
    installed.setTextWhenNothingSelected ("No imported extensions");
    auto* source = extension();
    enabled.setToggleState (source && source->enabled, juce::dontSendNotification);
    enabled.setEnabled (source && ! v.busy);
    extensionActions.setEnabled (source && ! v.busy);
    auto* detail = v.inspected ? &*v.inspected : source;
    const auto lines = detail ? describe (*detail) : juce::StringArray {};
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
    accept.setButtonText (replacementId.isEmpty() ? "Install" : "Install replacement");
    updatePreferences();
    updateDirectoryActions();
    connectionActions.setEnabled (! v.busy && connectionId.isNotEmpty());
    label (directory, fields[0].getText().trim() + "  /" + v.directory);
    label (status, (area.getSelectedId() == cache && completedBeforeCache.isNotEmpty() ? completedBeforeCache + " " : juce::String {})
        + (v.message.isEmpty() ? juce::String {} : v.message + " ") + (v.error.isNotEmpty() ? v.error
        : v.busy ? (v.processed > 0 ? "Processed " + juce::String (v.processed) : juce::String::fromUTF8 ("Working…"))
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
    for (auto* c : form.getChildren())
    {
        const auto slot = c == &status || c == &usage ? "status" : dynamic_cast<juce::Label*> (c) ? "field.label"
            : dynamic_cast<juce::TextEditor*> (c) ? "field.editor" : dynamic_cast<juce::ComboBox*> (c) ? "selector"
            : c == &enabled ? "enabled" : c == &items ? "items" : c == &progress ? "progress" : "action";
        const char* glyph = c == &up ? "parentFolder" : c == &measure ? "reload"
            : c == &extensionActions || c == &connectionActions ? "more" : nullptr;
        if (glyph) adapter.applyActionIcon (*static_cast<juce::TextButton*> (c), *this,
            SkinRenderTarget::musicSources, "action.icon", "action", glyph);
        else adapter.applySlotStyle (*c, *this, SkinRenderTarget::musicSources, slot);
        if (auto* editor = dynamic_cast<juce::TextEditor*> (c)) adapter.configureTextEditor (*editor);
    }
    adapter.configureListBox (items);
}
void MusicSourcesPanel::resized()
{
    if (getParentComponent()) applyStyles();
    scroll.setBounds (getLocalBounds());
    if (getLocalBounds().isEmpty()) return;
    auto metrics = adapter.controlStyleFor (*this, SkinRenderTarget::musicSources);
    const auto pad = juce::roundToInt (metrics && metrics->padding ? *metrics->padding : 10);
    const auto gap = juce::roundToInt (metrics && metrics->itemGap ? *metrics->itemGap : 6);
    const int availableWidth = juce::jmax (1, getWidth() - scroll.getScrollBarThickness() - 2 * pad);
    int width = availableWidth, left = pad;
    int y = pad;
    std::set<juce::Component*> shown;
    const auto place = [&] (juce::Component& c, int x, int w, int h)
    { shown.insert (&c); c.setBounds (left + x, y, w, h); };
    const auto pair = [&] (juce::Component& l, juce::Component& c)
    { const int labelWidth = juce::jmin (132, width / 3); place (l, 0, labelWidth, 32);
      place (c, labelWidth + gap, width - labelWidth - gap, 32); y += 32 + gap; };
    const auto actions = [&] (juce::Rectangle<int>& line, std::initializer_list<juce::Button*> buttons, bool trailing = false)
    {
        for (auto* button : buttons) shown.insert (button);
        placeSourceActions (adapter, line, gap, buttons, trailing);
    };
    const auto row = [&] (std::initializer_list<juce::Button*> buttons)
    {
        juce::Rectangle<int> line (left, y, width, 32);
        actions (line, buttons);
        y += 32 + gap;
    };
    const auto full = [&] (juce::Component& c, int h) { place (c, 0, width, h); y += h + gap; };
    const bool directoryVisible = browsing && area.getSelectedId() == webDav;
    const bool busy = sources.view().busy;
    const bool hasStatus = status.getText().isNotEmpty();
    const int footerHeight = busy ? juce::jmax (32, 18 + gap + 6) : hasStatus ? 28 : 0;
    const int footerSpace = footerHeight > 0 ? footerHeight + gap : 0;
    const int firstY = pad + 32 + gap;
    const int tableMinimum = items.getHeaderHeight() + items.getRowHeight() + 2 * items.getOutlineThickness();
    const int columnGap = 3 * gap;
    const bool split = directoryVisible && width - columnGap >= 660
        && firstY + 7 * (32 + gap) + footerSpace + pad <= getHeight();
    const bool combinedHeader = directoryVisible && ! split
        && firstY + 32 + gap + 32 + gap + tableMinimum + footerSpace + pad > getHeight();
    if (! combinedHeader) pair (areaLabel, area);
    if (area.getSelectedId() == webDav)
    {
        if (! browsing || split)
        {
            if (split) width = (availableWidth - columnGap) / 2;
            juce::Rectangle<int> selector (left, y, width, 32);
            if (connectionId.isNotEmpty())
            {
                actions (selector, { &connectionActions }, true);
                selector.removeFromRight (gap);
            }
            const int labelWidth = juce::jmin (132, width / 3);
            place (connectionLabel, 0, labelWidth, 32);
            place (connections, labelWidth + gap, selector.getWidth() - labelWidth - gap, 32);
            y += 32 + gap;
            for (size_t i = 0; i < fields.size(); ++i) pair (fieldLabels[i], fields[i]);
            juce::Rectangle<int> submit (left, y, width, 32);
            actions (submit, { &test, &list }); actions (submit, { &save }, true);
            y += 32 + gap;
        }
        if (browsing)
        {
            if (split) { left += width + columnGap; width = availableWidth - width - columnGap; y = firstY; }
            juce::Rectangle<int> path (left, y, width, 32);
            if (combinedHeader)
            {
                shown.insert (&area);
                area.setBounds (path.removeFromLeft (juce::jmin (104, width / 3)));
                path.removeFromLeft (gap);
            }
            if (! combinedHeader) { actions (path, { &up }); path.removeFromLeft (gap); }
            if (! split) { actions (path, { &edit }, true); path.removeFromRight (gap); }
            shown.insert (&directory); directory.setBounds (path);
            y += 32 + gap;
            juce::Rectangle<int> tools (left, y, width, 32);
            if (combinedHeader) actions (tools, { &up, &open });
            else actions (tools, { &open });
            actions (tools, { &add }, true);
            y += 32 + gap;
            const int bottom = getHeight() - pad;
            place (items, 0, width, juce::jmax (0, bottom - footerSpace - y));
            left = pad; width = availableWidth;
            y = bottom - footerHeight;
            if (busy)
            {
                const int cancelWidth = juce::jmin (96, width / 3);
                const int messageWidth = width - cancelWidth - gap;
                place (cancel, width - cancelWidth, cancelWidth, 32);
                place (status, 0, messageWidth, 18);
                y += 18 + gap;
                place (progress, 0, messageWidth, 6);
            }
            else if (hasStatus) place (status, 0, width, footerHeight);
        }
    }
    else if (area.getSelectedId() == extensions)
    {
        juce::Rectangle<int> selector (left, y, width, 32);
        if (extension())
        {
            actions (selector, { &enabled, &extensionActions }, true);
            selector.removeFromRight (gap);
        }
        if (width >= 480)
        {
            shown.insert (&extensionLabel); extensionLabel.setBounds (selector.removeFromLeft (132));
            selector.removeFromLeft (gap);
        }
        shown.insert (&installed); installed.setBounds (selector);
        y += 32 + gap;
        row ({ &inspect });
        for (auto* detail : metadata) full (*detail, 22);
        if (updateNotice.getText().isNotEmpty())
        {
            updateNotice.setSize (width, 32);
            full (updateNotice, juce::jmax (32, updateNotice.getTextHeight() + updateNotice.getBorder().getTopAndBottom()
                + 2 * updateNotice.getTopIndent()));
        }
        const bool hasHome = SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (homepage.getTooltip()));
        const bool hasUpdate = SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (updateLink.getTooltip()));
        if (hasHome && hasUpdate) row ({ &homepage, &updateLink });
        else if (hasHome) row ({ &homepage });
        else if (hasUpdate) row ({ &updateLink });
        if (sources.view().inspected) row ({ &accept });
        if (! providerIds.isEmpty()) { pair (providerLabel, provider); pair (catalogueLabel, catalogue); pair (playbackLabel, playback); pair (qualityLabel, quality); }
    }
    else
    {
        pair (budgetLabel, cacheBudget);
        juce::Rectangle<int> line (left, y, width, 32);
        actions (line, { &measure }); line.removeFromLeft (gap);
        shown.insert (&usage); usage.setBounds (line);
        y += 32 + gap;
        row ({ &clear });
    }
    if (! directoryVisible)
    {
        if (busy) { full (progress, 8); row ({ &cancel }); }
        if (hasStatus) full (status, 48);
    }
    for (auto* c : form.getChildren()) c->setVisible (shown.contains (c));
    form.setSize (width + 2 * pad, directoryVisible ? getHeight() : juce::jmax (getHeight(), y + pad));
}
