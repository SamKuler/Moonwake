#include "i18n/NumberFormat.h"
#include "MusicSourcesPanel.h"
#include "i18n/TranslationManager.h"
#include "i18n/LibraryCounts.h"
#include "ui/SkinMenu.h"
#include "ui/SourcePanelActions.h"

#include <cmath>

namespace
{
constexpr std::array<int, 6> cacheBudgetsMiB { 256, 512, 1024, 2048, 4096, 8192 };
using DownloadState = OfflineRecording::State;

bool canRetry (const OfflineRecording& item)
{
    return item.state == DownloadState::failed || item.state == DownloadState::cancelled;
}

juce::String offlineDetail (const OfflineRecording& item)
{
    switch (item.state)
    {
        case DownloadState::saved: return I18n::fileSize (item.bytes);
        case DownloadState::queued: return I18n::tr ("library.queued");
        case DownloadState::downloading:
            return item.bytes > 0 ? juce::String (juce::roundToInt (100.0 * static_cast<double> (item.received)
                                                    / static_cast<double> (item.bytes))) + "%"
                                  : I18n::tr ("library.startingAction");
        case DownloadState::cancelling: return I18n::tr ("library.stoppingAction");
        case DownloadState::cancelled: return item.received > 0 ? I18n::tr ("library.paused") : I18n::tr ("library.cancelled");
        case DownloadState::failed: return I18n::tr ("library.failed");
    }
    return {};
}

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
    static const std::map<juce::String, const char*> names {
        { "resolve", "library.playback" }, { "musicUrl", "library.playback" }, { "details", "library.tracks" },
        { "album", "library.albums" }, { "artist", "library.artists" },
        { "search", "library.search" }, { "collections", "library.collections" }, { "playlist", "library.playlists" },
        { "lyrics", "library.lyrics" },
        { "lyric", "library.lyrics" }, { "artwork", "library.coverArtwork" }, { "pic", "library.coverArtwork" }
    };
    if (const auto found = names.find (action); found != names.end()) return I18n::tr (found->second);
    return action.substring (0, 1).toUpperCase() + action.substring (1).replaceCharacters ("_-", "  ");
}

juce::String summarise (const ImportedMusicSource& source)
{
    juce::StringArray summary;
    if (source.version.isNotEmpty()) summary.add ("v" + source.version.trimCharactersAtStart ("vV"));
    summary.add (juce::String (static_cast<int> (source.providers.size()))
                 + (source.providers.size() == 1 ? I18n::tr ("library.providerSuffix") : I18n::tr ("library.providersSuffix")));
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
        if (! browse.isEmpty()) add (I18n::tr ("library.browse") + separator + browse.joinIntoString (", "));
        if (! details.isEmpty()) add (I18n::tr ("library.details") + separator + details.joinIntoString (", "));
        if (! media.isEmpty()) add (I18n::tr ("library.media") + separator + media.joinIntoString (", "));
        if (! provider.qualities.isEmpty()) add (I18n::tr ("library.quality") + separator + provider.qualities.joinIntoString (", "));
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        if (provider.hasValidAccount (source.protocol))
        {
            const auto& account = provider.account;
            add ((account.usesWebsite() ? I18n::tr ("library.websiteWebKit") : I18n::tr ("library.accountAPI")) + separator + account.serviceUrl);
            const auto& features = account.capabilities;
            const bool legacy = features.isEmpty();
            juce::StringArray access { account.usesWebsite() ? I18n::tr ("library.signIn") : I18n::tr ("library.qrSignIn") }, library { I18n::tr ("library.playlists") };
            if (features.contains ("account")) access.add (I18n::tr ("library.profile"));
            access.add (I18n::tr ("library.disconnect"));
            if (features.contains ("liked") || (legacy && account.website.likedPage.isNotEmpty())) library.add (I18n::tr ("library.likedSongs"));
            if (features.contains ("daily") || (legacy && account.website.dailyPage.isNotEmpty())) library.add (I18n::tr ("library.dailyPicks"));
            if (features.contains ("recommendations")) library.add (I18n::tr ("library.recommendations"));
            add (I18n::tr ("library.account") + separator + access.joinIntoString (", "));
            add (I18n::tr ("library.library") + separator + library.joinIntoString (", "));
            if (account.scope.isNotEmpty()) add (I18n::tr ("library.requestedAccess") + separator + account.scope);
        }
       #endif
    }
}
}

MusicSourcesPanel::MusicSourcesPanel (PlayerMusicSources& s, JuceSkinAdapter& skin, MusicDirectoriesPanel& directories, OpenLink opener)
    : sources (s), adapter (skin), localFolders (directories), openLink (std::move (opener)), items (skin, I18n::tr ("library.item"), I18n::tr ("library.path"), I18n::tr ("library.type"))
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
    area.addItem (I18n::tr ("library.folders"), folders);
    area.addItem ("WebDAV", webDav);
    if (MusicSourceRuntime::available) area.addItem (I18n::tr ("library.extensions"), extensions);
    area.addItem (I18n::tr ("library.cache"), cache);
    area.setSelectedId (folders, juce::dontSendNotification);
    form.addChildComponent (folderContent);
    localFolders.addTo (folderContent);
    for (size_t i = 0; i < navigation.size(); ++i)
    {
        auto& tab = navigation[i];
        tab.setRadioGroupId (1); tab.setClickingTogglesState (true);
        tab.setToggleState (i == 0, juce::dontSendNotification);
        tab.onClick = [this, i] { area.setSelectedItemIndex (static_cast<int> (i), juce::sendNotificationSync); };
        addControl (tab);
    }
    addControl (connectionLabel); addControl (connections); addControl (removeConnection);
    for (size_t i = 0; i < fields.size(); ++i)
    {
        addControl (fieldLabels[i]); addControl (fields[i]);
        fields[i].onTextChange = [this]
        {
            if (updating) return;
            resetWebDavListing();
            refresh();
        };
    }
    fields[4].setPasswordCharacter (0x2022);
    for (auto* c : std::initializer_list<juce::Component*> { &test, &list, &save, &directory, &up, &edit, &open, &add, &items,
        &budgetLabel, &cacheBudget, &usage, &measure, &clear, &cacheModeLabel, &cacheMode, &preloadLabel, &preloadCount, &preloadStatus,
        &playbackHeading, &storageHeading, &offlineHeading, &coverBudgetLabel, &coverBudget, &coverUsage, &coverDetail, &cleanCovers, &clearCoverCache }) addControl (*c);
    if constexpr (MusicSourceRuntime::available)
        for (auto* c : std::initializer_list<juce::Component*> { &extensionLabel, &installed, &enabled, &extensionActions,
            &guide, &inspect, &importTitle, &scriptLabel, &trustHint, &scriptUrl, &inspectLink, &chooseFile, &closeImport,
            &updateStatus, &checkUpdate, &accept, &dismiss, &providerLabel, &provider, &catalogueLabel, &catalogue, &playbackLabel,
            &playback, &qualityLabel, &quality, &lyricsLabel, &lyrics, &updateNotice, &homepage, &updateLink,
            &assignments, &candidate, &extensionSummary, &extensionDetails }) addControl (*c);
    feedback.addAndMakeVisible (status); feedback.addAndMakeVisible (progress); feedback.addAndMakeVisible (cancel);
    cancel.setExplicitFocusOrder (++order);
    cacheMode.setComponentID ("musicSources.cacheMode");
    preloadCount.setComponentID ("musicSources.preloadCount");
    preloadStatus.setComponentID ("musicSources.preloadStatus");
    lyrics.setComponentID ("musicSources.lyricsSource");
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
                tip += "  " + I18n::fileSize (recording.received)
                    + " / " + I18n::fileSize (recording.bytes);
            if (recording.error.isNotEmpty()) tip += "\n" + I18n::mediaError (recording.error);
            return SourceItemTable::Row { recording.title, recording.connection, detail, {}, tip };
        }
        const auto& e = displayedEntries[static_cast<size_t> (i)];
        return SourceItemTable::Row { e.displayName, e.path, e.directory ? I18n::tr ("library.folder") : I18n::tr ("library.file"), {}, e.displayName + "\n" + e.path };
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
    guide.onClick = [this] { if (onOpenExtensionGuide) onOpenExtensionGuide(); };
    inspect.onClick = [this] { beginScriptImport ({}); };
    scriptUrl.setMultiLine (false);
    scriptUrl.setReturnKeyStartsNewLine (false);
    scriptUrl.onTextChange = [this]
    {
        inspectLink.setEnabled (! sources.view().busy && scriptUrl.getText().trim().isNotEmpty());
    };
    inspectLink.onClick = [this]
    {
        const auto url = scriptUrl.getText().trim();
        if (sources.view().busy || url.isEmpty()) return;
        sources.inspectUrl (url);
        refresh();
    };
    scriptUrl.onReturnKey = inspectLink.onClick;
    chooseFile.onClick = [this] { chooseScript (replacementId); };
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
    updateStatus.setJustificationType (juce::Justification::centredRight);
    checkUpdate.getProperties().set (SkinComponentBindings::iconNameProperty, "reload");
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
    dismiss.setTitle (I18n::tr ("library.cancelExtensionReview"));
    dismiss.setTooltip (I18n::tr ("library.discardPackageHint"));
    dismiss.onClick = [this]
    {
        sources.discardInspected();
        replacementId.clear();
        refresh();
    };
    extensionDetails.setComponentID ("musicSources.extensionDetails");
    extensionDetails.setClickingTogglesState (true);
    extensionDetails.onClick = [this] { refresh(); };
    extensionActions.onClick = [this] { showExtensionActions(); };
    accept.onClick = [this]
    {
        if (sources.acceptInspected (replacementId).wasOk())
        {
            extensionId = replacementId.isEmpty() ? sources.view().configuration.importedSources.back().id : replacementId;
            replacementId.clear();
        }
        refresh();
    };
    enabled.onClick = [this] { sources.setEnabled (extensionId, enabled.getToggleState()); refresh(); };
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
    cacheMode.addItem (I18n::tr ("library.bufferAsNeeded"), 1);
    cacheMode.addItem (I18n::tr ("library.cacheEntireTrack"), 2);
    for (const int count : { 0, 1, 2, 3, 5 })
        preloadCount.addItem (count == 0 ? I18n::tr ("library.off") : I18n::libraryTrackCount (count), count + 1);
    cacheMode.onChange = [this]
    {
        if (! updating && cacheMode.getSelectedId() > 0)
            sources.setAudioCachePolicy (cacheMode.getSelectedId() == 2, std::nullopt);
    };
    preloadCount.onChange = [this]
    {
        if (! updating && preloadCount.getSelectedId() > 0)
            sources.setAudioCachePolicy (std::nullopt, preloadCount.getSelectedId() - 1);
    };
    coverBudget.setComponentID ("musicSources.coverBudget");
    coverBudget.addItem (I18n::tr ("library.unlimited"), 1);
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
    coverDetail.setComponentID ("musicSources.coverDetail");
    cleanCovers.setComponentID ("musicSources.cleanCovers");
    clearCoverCache.setComponentID ("musicSources.clearOnline");
    cleanCovers.onClick = [this] { inspectCovers (ArtworkStore::Action::cleanUnused); };
    clearCoverCache.onClick = [this] { inspectCovers (ArtworkStore::Action::clearCache); };
    measure.onClick = [this] { sources.inspectAudioCache(); inspectCovers (ArtworkStore::Action::measure); };
    clear.onClick = [this] { sources.inspectAudioCache (true); };
    scroll.watchNestedViewports();
    progress.setPercentageDisplay (false);
    progress.setStyle (juce::ProgressBar::Style::circular);
    I18n::bind (*this, [this]
    {
        for (const auto& [control, caption] : std::initializer_list<std::pair<juce::Button*, juce::String>> {
            { &cleanCovers, I18n::tr ("library.cleanUnusedCovers") },
            { &clearCoverCache, I18n::tr ("library.clearCoverCache") },
            { &extensionDetails, I18n::tr ("library.details") },
            { &test, I18n::tr ("library.test") },
            { &save, I18n::tr ("library.save") },
            { &list, I18n::tr ("library.browse") },
            { &removeConnection, I18n::tr ("library.remove") },
            { &edit, I18n::tr ("library.editConnection") },
            { &up, I18n::tr ("library.up") },
            { &open, I18n::tr ("library.openFolder") },
            { &add, I18n::tr ("library.importSelection") },
            { &cancel, I18n::tr ("library.cancel") },
            { &guide, I18n::tr ("library.developerGuide") },
            { &inspect, I18n::tr ("library.importExtension") },
            { &accept, I18n::tr ("library.install") },
            { &dismiss, I18n::tr ("library.cancel") },
            { &extensionActions, I18n::tr ("library.actions") },
            { &homepage, I18n::tr ("library.homepage") },
            { &updateLink, I18n::tr ("library.updateLink") },
            { &clear, I18n::tr ("library.clearUnusedAudio") },
            { &measure, I18n::tr ("library.refreshUsage") },
            { &enabled, I18n::tr ("library.enable") } })
        {
            control->setName (caption);
            control->setButtonText (caption);
        }
        installed.setTextWhenNoChoicesAvailable (I18n::tr ("library.noImportedExtensions"));
        for (auto* box : { &provider, &catalogue, &playback, &lyrics, &quality })
            box->setTextWhenNoChoicesAvailable (I18n::tr ("native.noChoices"));
        label (areaLabel, I18n::tr ("library.musicSources")); area.setTitle (I18n::tr ("library.musicSources"));
        scroll.setName (I18n::tr ("library.musicSourceSettings"));
        folderContent.setTitle (I18n::tr ("library.localMusicFolders"));
        label (connectionLabel, I18n::tr ("library.connection")); connections.setTitle (I18n::tr ("library.savedWebDAVConnection"));
        const juce::StringArray names { I18n::tr ("library.name"), I18n::tr ("library.serverURL"), I18n::tr ("library.rootPath"), I18n::tr ("library.user"), I18n::tr ("library.password") };
        for (size_t i = 0; i < fields.size(); ++i)
        {
            const auto& fieldName = names[static_cast<int> (i)];
            label (fieldLabels[i], i < 2 ? I18n::format ("library.requiredField", {{ "field", fieldName }}) : fieldName);
            fields[i].setTitle (fieldName);
        }
        fields[0].setDescription (I18n::tr ("library.requiredToSaveAConnectionMessage"));
        fields[1].setDescription (I18n::tr ("library.connectionRequirements"));
        fields[4].setTooltip (I18n::tr ("library.keepPasswordHint"));
        test.setTooltip (I18n::tr ("library.connectionTestHint"));
        list.setTooltip (I18n::tr ("library.webDavBrowseHint"));
        label (assignments, I18n::tr ("library.onlineSources"));
        label (candidate, I18n::tr ("library.packageToInstall"));
        status.setTitle (I18n::tr ("library.sourceTaskStatus")); progress.setTitle (I18n::tr ("library.sourceTaskProgress"));
        cancel.setTitle (I18n::tr ("library.cancelSourceTask"));
        cancel.setTooltip (I18n::tr ("library.cancelTheActiveSourceTask"));
        for (const auto& [l, box, name] : { std::tuple { &extensionLabel, &installed, I18n::tr ("library.installedExtensions") },
            { &providerLabel, &provider, I18n::tr ("library.provider") }, { &catalogueLabel, &catalogue, I18n::tr ("library.catalogueSource") },
            { &playbackLabel, &playback, I18n::tr ("library.playbackSource") }, { &qualityLabel, &quality, I18n::tr ("library.audioQuality") },
            { &lyricsLabel, &lyrics, I18n::tr ("library.lyricsSource") }, { &budgetLabel, &cacheBudget, I18n::tr ("library.audioCacheBudget") },
            { &cacheModeLabel, &cacheMode, I18n::tr ("library.currentTrackCaching") }, { &preloadLabel, &preloadCount, I18n::tr ("library.upcomingTracks") } })
        { label (*l, name); box->setTitle (name); }
        preloadStatus.setTitle (I18n::tr ("library.audioPreloadStatus"));
        cacheMode.setTooltip (I18n::tr ("library.cacheModeHint"));
        preloadCount.setTooltip (I18n::tr ("library.preloadOrderHint"));
        provider.setTooltip (I18n::tr ("library.sourcePairingHint"));
        catalogue.setTooltip (I18n::tr ("library.catalogueHint"));
        playback.setTooltip (I18n::tr ("library.playbackSourceHint"));
        lyrics.setTooltip (I18n::tr ("library.lyricsSourceHint"));
        items.setTitle (I18n::tr ("library.webdavDirectory"));
        guide.setTitle (I18n::tr ("library.musicSourceDeveloperGuide"));
        guide.setTooltip (I18n::tr ("library.writeAMusicSourceExtensionAndSaveAn"));
        inspectLink.setButtonText (I18n::tr ("library.inspectLink"));
        closeImport.setButtonText (I18n::tr ("library.cancel"));
        inspect.setTitle (I18n::tr ("library.importExtension"));
        inspect.setTooltip (I18n::tr ("library.importScriptHint"));
        label (scriptLabel, I18n::tr ("library.directLink"));
        label (trustHint, I18n::tr ("library.inspectTrusted"));
        scriptUrl.setTitle (I18n::tr ("library.extensionUrl"));
        scriptUrl.setTooltip (I18n::tr ("library.pasteRaw"));
        inspectLink.setTitle (I18n::tr ("library.inspectExtensionLink"));
        inspectLink.setTooltip (I18n::tr ("library.downloadInspect"));
        chooseFile.setButtonText (I18n::tr ("library.chooseScript"));
        chooseFile.setTitle (I18n::tr ("library.chooseLocalScript"));
        chooseFile.setTooltip (I18n::tr ("library.inspectLocal"));
        closeImport.setTitle (I18n::tr ("library.cancelImport"));
        closeImport.setTooltip (closeImport.getTitle() + " (Esc)");
        updateStatus.setTitle (I18n::tr ("library.scriptUpdateStatus"));
        checkUpdate.setTitle (I18n::tr ("library.checkScriptUpdates"));
        dismiss.setTitle (I18n::tr ("library.cancelExtensionReview"));
        dismiss.setTooltip (I18n::tr ("library.discardPackageHint"));
        extensionDetails.setTitle (I18n::tr ("library.extensionDetails"));
        for (const auto& [button, name] : { std::pair { &extensionActions, I18n::tr ("library.extensionActions") },
             { &removeConnection, I18n::tr ("library.removeConnection") }, { &up, I18n::tr ("library.parentFolder") }, { &measure, I18n::tr ("library.refreshCacheUsage") },
             { &edit, I18n::tr ("library.editConnection") }, { &open, I18n::tr ("library.openFolder") }, { &homepage, I18n::tr ("library.homepage") }, { &updateLink, I18n::tr ("library.updateLink") } })
        {
            button->setTitle (name);
            button->setTooltip (name);
        }
        extensionActions.setTooltip (I18n::tr ("library.extensionActionsHint"));
        extensionActions.setDescription (I18n::tr ("library.extensionNetworkHint"));
        enabled.setTitle (I18n::tr ("library.enableExtension"));
        updateNotice.setTitle (I18n::tr ("library.sourceUpdate"));
        label (playbackHeading, I18n::tr ("library.playback"));
        label (storageHeading, I18n::tr ("library.storage"));
        label (offlineHeading, I18n::tr ("library.offline"));
        label (budgetLabel, I18n::tr ("library.audioCacheLimit"));
        label (coverBudgetLabel, I18n::tr ("library.onlineCoverLimit"));
        coverBudget.setTitle (coverBudgetLabel.getText());
        coverBudget.setTooltip (I18n::tr ("library.coverLimitHint"));
        coverUsage.setTitle (I18n::tr ("library.coverStorage"));
        coverDetail.setTitle (I18n::tr ("library.coverCacheDetails"));
        refreshCoverLabels();
        cleanCovers.setTitle (cleanCovers.getButtonText());
        clearCoverCache.setTitle (clearCoverCache.getButtonText());
        cleanCovers.setTooltip (I18n::tr ("library.unusedCoversHint"));
        clearCoverCache.setTooltip (I18n::tr ("library.clearCoversHint"));
        clear.setTitle (clear.getButtonText());
        clear.setTooltip (I18n::tr ("library.clearAudioHint"));
        measure.setTooltip (I18n::tr ("library.refreshAudioAndCoverStorage"));
        // ComboBox already holds the user's selection while onChange is queued.
        // Snapshot before changing any item text (which invalidates getSelectedId).
        const auto remember = [] (juce::ComboBox& box, const juce::StringArray* ids = nullptr)
        {
            const auto id = box.getSelectedId();
            const auto key = ids && id > 0 ? (*ids)[id - 1] : juce::String {};
            return [&box, id, ids, key]
            {
                if (id == 0) return;
                const auto live = ids ? ids->indexOf (key) + 1 : id;
                if (live > 0 && box.indexOfItemId (live) >= 0)
                    box.setSelectedId (live, juce::dontSendNotification);
            };
        };
        const std::array restoreChoices {
            remember (connections, &connectionIds), remember (installed, &extensionIds),
            remember (provider, &providerIds), remember (catalogue, &catalogIds),
            remember (playback, &playbackIds), remember (lyrics, &lyricsIds),
            remember (quality), remember (cacheMode), remember (preloadCount),
            remember (cacheBudget), remember (coverBudget)
        };
        const auto selectedArea = area.getSelectedId();
        area.changeItemText (folders, I18n::tr ("library.folders"));
        if (MusicSourceRuntime::available) area.changeItemText (extensions, I18n::tr ("library.extensions"));
        area.changeItemText (cache, I18n::tr ("library.cache"));
        area.setSelectedId (selectedArea, juce::dontSendNotification);
        for (size_t i = 0; i < navigation.size(); ++i)
        {
            auto& tab = navigation[i];
            tab.setButtonText (area.getItemText (static_cast<int> (i)));
            tab.setTitle (I18n::format ("library.settingsFor", {{ "target", tab.getButtonText() }}));
        }
        cacheMode.changeItemText (1, I18n::tr ("library.bufferAsNeeded"));
        cacheMode.changeItemText (2, I18n::tr ("library.cacheEntireTrack"));
        for (const int count : { 0, 1, 2, 3, 5 })
            preloadCount.changeItemText (count + 1, count == 0 ? I18n::tr ("library.off") : I18n::libraryTrackCount (count));
        coverBudget.changeItemText (1, I18n::tr ("library.unlimited"));
        if (displayedContent.isEmpty()) refresh();
        else
        {
            // Keep a pending area/connection change in its own callback.
            refreshContent (true);
            for (const auto& restore : restoreChoices) restore();
        }
    });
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
MusicSourcesPanel::~MusicSourcesPanel()
{
    // The translated offline list retains its selection. Detaching its model
    // must not relayout the form after the progress bar has been destroyed.
    items.rowCount = {};
    items.selectionChanged = {};
    scroll.setViewedComponent (nullptr);
}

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
        connectionFeedback = sources.feedbackFormatter();
        refresh();
        return;
    }

    const auto& v = sources.view();
    const auto savedFeedback = sources.feedbackFormatter();
    showConnection (submitted.id.isEmpty() ? v.configuration.webDavConnections.back().id : submitted.id);
    if (v.error.isEmpty()) browse();
    else
    {
        connectionFeedback = savedFeedback;
        refresh();
    }
}
void MusicSourcesPanel::resetWebDavListing()
{
    sources.cancelBrowse (pendingWebDavListing);
    pendingWebDavListing = {};
    browsing = tested = false;
    connectionFeedback = {};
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
    completedBeforeCache = {};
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
    chooser = std::make_unique<juce::FileChooser> (I18n::tr ("library.inspectAMusicSourceExtension"), juce::File {}, "*.js");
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
        menu.addItem (SkinMenu::item ("reload", I18n::tr ("library.checkUpdates")).setID (6)
            .setEnabled (sources.view().checkingUpdateId.isEmpty()).setAction ([invoke] { invoke (6); }));
        menu.addItem (juce::PopupMenu::Item (I18n::tr ("library.dailyChecks")).setID (5)
            .setTicked (selected->automaticUpdates).setAction ([invoke] { invoke (5); }));
        menu.addSeparator();
    }
    menu.addItem (SkinMenu::item ("replace", I18n::tr ("library.replaceExtensionAction")).setID (1)
        .setAction ([invoke] { invoke (1); }));
    menu.addItem (SkinMenu::item ("undo", I18n::tr ("library.rollBackExtension")).setID (2).setEnabled (selected->rollbackDigest.isNotEmpty())
        .setAction ([invoke] { invoke (2); }));
    menu.addSeparator();
    menu.addItem (juce::PopupMenu::Item (I18n::tr ("library.allowHTTP")).setID (4).setTicked (selected->allowInsecureHttp)
        .setAction ([invoke] { invoke (4); }));
    menu.addSeparator();
    menu.addItem (SkinMenu::item ("remove", I18n::tr ("library.removeExtensionAction")).setID (3)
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
    if (signIn) warnings.add (I18n::tr ("library.extensionClearsLogin"));
    if (links) warnings.add (I18n::tr ("library.extensionClearsWebsiteLinks"));
    return warnings;
}

void MusicSourcesPanel::confirmRollback (const ImportedMusicSource& selected)
{
    juce::PopupMenu menu;
    menu.addSectionHeader (selected.name);
    menu.addSectionHeader (I18n::tr ("library.confirmExtensionRollback"));
    for (const auto& warning : replacementWarnings (selected)) menu.addSectionHeader (warning);
    menu.addItem (1, I18n::tr ("library.cancel"));
    menu.addItem (2, I18n::tr ("library.rollBackExtension"));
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
    const auto detail = connection ? I18n::tr ("library.forgetWebDav")
                      : hasAccount ? I18n::tr ("library.removeLogin")
                                   : I18n::tr ("library.reimportLater");

    using Role = juce::MessageBoxButtonRole;
    constexpr int removeCode = 1;
    auto options = juce::MessageBoxOptions()
        .withAssociatedComponent (this)
        .withIconType (juce::MessageBoxIconType::InfoIcon)
        .withTitle (I18n::format ("library.confirmRemoveName", {{ "name", name }}))
        .withMessage (detail)
        .withButton (juce::MessageBoxButtonOptions (I18n::tr ("library.cancel"), 0).setRole (Role::cancel).setPreferredAction())
        .withButton (juce::MessageBoxButtonOptions (I18n::tr ("library.remove"), removeCode).setRole (Role::destroy));

    return { std::move (options),
        [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), connection,
         id = connection ? connectionId : extensionId, revision = source ? source->digest : juce::String {}] (int result)
        {
            if (result != removeCode || ! safe || safe->sources.view().busy) return;
            if (connection)
            {
                if (! safe->removeConnection.isShowing() || safe->connectionId != id) return;
                const auto removed = safe->sources.removeConnection (id).wasOk();
                const auto removalFeedback = safe->sources.feedbackFormatter();
                if (removed) safe->showConnection ({});
                safe->connectionFeedback = removalFeedback;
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
    coverAction = action;
    cleanCovers.setEnabled (false);
    clearCoverCache.setEnabled (false);
    coverBudget.setEnabled (false);
    refreshCoverLabels();
    sources.inspectArtworkCache (action, [safe = juce::Component::SafePointer<MusicSourcesPanel> (this), action]
        (ArtworkStore::Usage result)
    {
        if (! safe) return;
        safe->readingCovers = false;
        if (action != ArtworkStore::Action::measure && safe->onArtworkCacheCleaned)
            safe->onArtworkCacheCleaned (action == ArtworkStore::Action::clearCache && result.error.isEmpty());
        safe->coverStats = result;
        safe->refreshCoverLabels();
        safe->cleanCovers.setEnabled (result.error.isEmpty() && result.count > 0);
        safe->clearCoverCache.setEnabled (result.error.isEmpty() && result.clearable > 0);
        safe->coverBudget.setEnabled (! safe->sources.view().busy);
    });
}

void MusicSourcesPanel::refreshCoverLabels()
{
    if (readingCovers)
    {
        label (coverUsage, coverAction == ArtworkStore::Action::measure
            ? I18n::tr ("library.checkingCoversAction") : I18n::tr ("library.cleaningCoversAction"));
        label (coverDetail, {});
        return;
    }
    if (! coverStats) return;
    const auto& stats = *coverStats;
    const auto separator = juce::String::fromUTF8 (" · ");
    auto summary = juce::String (stats.count) + (stats.count == 1 ? I18n::tr ("library.coverSuffix") : I18n::tr ("library.coversSuffix"))
        + separator + I18n::fileSize (stats.bytes);
    if (coverAction != ArtworkStore::Action::measure)
        summary += separator + I18n::format ("library.cacheSpaceFreed", {{ "size", I18n::fileSize (stats.freed) }});
    label (coverUsage, summary);
    label (coverDetail, stats.error.isNotEmpty() ? I18n::mediaError (stats.error)
        : I18n::format ("library.unusedCoverCount", {{ "count", juce::String (stats.unused) }})
            + separator + I18n::fileSize (stats.bytes - stats.onlineBytes) + I18n::tr ("library.localSuffix")
            + separator + I18n::fileSize (stats.onlineBytes) + I18n::tr ("library.onlineSuffix"));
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
    juce::StringArray names, players, lyricNames { I18n::tr ("library.automatic"), "LRCLIB" };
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
    juce::String pairing = I18n::tr ("library.onlineSources");
    if (! candidates.empty() && candidates.front() != play)
        pairing += I18n::format ("library.usingPlayback", {{ "source", candidates.front()->name }});
    else if (cat && ! play) pairing += I18n::tr ("library.resolveRequired");
    else if (play && ! cat) pairing += I18n::tr ("library.providerNeedsCatalogue");
    else if (play && cat && play->protocol == MusicSourceProtocol::lxDesktop
             && ! OnlineMusicCatalog::supports (*cat, providerId, "details"))
        pairing += I18n::tr ("library.sourceNeedsLxDetails");
    label (assignments, pairing);
    populate (catalogue, names, cat ? catalogIds.indexOf (cat->id) : -1);
    catalogue.setTextWhenNothingSelected (names.isEmpty() ? I18n::tr ("library.noCatalogueExtension") : I18n::tr ("library.chooseCatalogue"));
    populate (playback, players, play ? playbackIds.indexOf (play->id) : -1);
    playback.setTextWhenNothingSelected (players.isEmpty() ? I18n::tr ("library.noPlaybackExtension") : candidates.empty() ? I18n::tr ("library.choosePlaybackSource") : I18n::tr ("library.automatic"));
    auto qualities = play ? play->providers.at (providerId).qualities : juce::StringArray {};
    qualities.insert (0, I18n::tr ("library.sourceDefault"));
    const auto pref = config.preferences.find (providerId);
    const auto lyricId = pref != config.preferences.end() ? pref->second.lyrics : juce::String {};
    populate (lyrics, lyricNames, lyricsIds.indexOf (lyricId));
    lyrics.setTextWhenNothingSelected (I18n::tr ("library.sourceUnavailableUsingLRCLIB"));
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

void MusicSourcesPanel::refreshContent (bool languageOnly)
{
    const juce::ScopedValueSetter<bool> guard (updating, true);
    const auto& v = sources.view();
    if (! languageOnly && cacheReadPending && ! v.busy)
    {
        cacheReadPending = false;
        completedBeforeCache = sources.feedbackFormatter();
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
    cacheBudget.setTextWhenNothingSelected (I18n::fileSize (config.audioCacheBudget));
    coverBudget.setEnabled (! readingCovers && ! v.busy);
    coverBudget.setSelectedId (config.artworkCacheBudget == 0 ? 1 : static_cast<int> (config.artworkCacheBudget / (1024 * 1024)),
                               juce::dontSendNotification);
    coverBudget.setTextWhenNothingSelected (I18n::fileSize (config.artworkCacheBudget));
    connectionIds.clear(); connectionIds.add ({});
    juce::StringArray names { I18n::tr ("library.newConnection") };
    for (const auto& c : config.webDavConnections) { names.add (c.name); connectionIds.add (c.id); }
    populate (connections, names, connectionIds.indexOf (connectionId));
    label (connectionLabel, config.webDavConnections.empty() ? I18n::tr ("library.newConnection") : I18n::tr ("library.connection"));
    const bool hasServer = fields[1].getText().trim().isNotEmpty();
    const bool canSave = hasServer && fields[0].getText().trim().isNotEmpty();
    test.setEnabled (! v.busy && hasServer); list.setEnabled (! v.busy && hasServer);
    save.setEnabled (! v.busy && canSave);
    save.setTooltip (canSave ? I18n::tr ("library.saveToBrowseHint") : I18n::tr ("library.enterANameAndServerURLToSaveMessage"));
    extensionIds.clear(); names.clear();
    for (const auto& s : config.importedSources) { names.add (s.name); extensionIds.add (s.id); }
    populate (installed, names, extensionIds.indexOf (extensionId));
    installed.setTextWhenNothingSelected (I18n::tr ("library.noImportedExtensions"));
    auto* source = extension();
    enabled.setToggleState (source && source->enabled, juce::dontSendNotification);
    enabled.setButtonText (enabled.getToggleState() ? I18n::tr ("library.enabled") : I18n::tr ("library.enable"));
    enabled.setTooltip (enabled.getToggleState() ? I18n::tr ("library.disableThisExtension") : I18n::tr ("library.enableThisExtension"));
    enabled.setEnabled (source && ! v.busy);
    extensionActions.setEnabled (source && ! v.busy && ! v.inspected);
    if (source)
    {
        const auto linked = source->scriptUrl.isNotEmpty();
        const auto pending = v.checkingUpdateId == source->id;
        const auto error = v.updateErrors.find (source->id);
        const auto failed = error != v.updateErrors.end();
        const auto changed = source->updateAvailable;
        const auto mode = source->automaticUpdates ? I18n::tr ("library.dailyMode") : I18n::tr ("library.manualMode");
        const auto message = ! linked || pending ? "" : failed ? I18n::tr ("library.checkFailed")
                           : changed ? "" : source->lastUpdateCheckMs > 0 ? I18n::tr ("library.upToDate") : mode;
        label (updateStatus, message);
        updateStatus.setTooltip (failed ? error->second : linked
            ? juce::URL::createWithoutParsing (source->scriptUrl).getDomain()
                + (source->lastUpdateCheckMs > 0 ? I18n::tr ("library.lastChecked") + juce::Time (source->lastUpdateCheckMs).toString (true, true) : juce::String {})
            : juce::String {});
        checkUpdate.setButtonText (! linked ? I18n::tr ("library.updateScript")
            : pending ? I18n::tr ("library.checking") : changed ? I18n::tr ("library.reviewUpdate") : I18n::tr ("library.checkUpdates"));
        checkUpdate.setTooltip (! linked ? I18n::tr ("library.replaceOrLink")
            : pending ? I18n::tr ("library.checkingLink")
            : changed ? I18n::tr ("library.inspectUpdate")
                      : I18n::tr ("library.checkLinkNow"));
        checkUpdate.setEnabled (! v.busy && ! pending && (changed || ! linked || v.checkingUpdateId.isEmpty()));
    }
    if (importingScript && v.inspected)
    {
        importingScript = false;
        scriptUrl.clear();
        scroll.setViewPosition (0, 0);
    }
    if (importingScript)
        label (importTitle, replacementId.isNotEmpty() && source ? I18n::tr ("library.replacePrefix") + source->name : I18n::tr ("library.importExtension"));
    scriptUrl.setReadOnly (v.busy);
    inspectLink.setEnabled (! v.busy && scriptUrl.getText().trim().isNotEmpty());
    chooseFile.setEnabled (! v.busy);
    closeImport.setEnabled (! v.busy);
    inspect.setEnabled (! v.busy);
    accept.setEnabled (v.inspected.has_value() && ! v.busy);
    dismiss.setEnabled (! v.busy);
    const bool expanded = extensionDetails.getToggleState();
    label (extensionSummary, source ? summarise (*source) : juce::String {});
    extensionDetails.setTooltip (expanded ? I18n::tr ("library.hideExtensionDetails") : I18n::tr ("library.extensionDetailsHint"));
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
        addDetail (I18n::tr ("library.trustedScript"));
        addDetail (I18n::tr ("library.offlineExampleHint"));
    }
    if (detail && detail->scriptUrl.isNotEmpty())
    {
        const auto host = juce::URL::createWithoutParsing (detail->scriptUrl).getDomain();
        const auto automatic = v.inspected ? ! source || source->id != replacementId || source->scriptUrl.isEmpty()
                                            || source->automaticUpdates : detail->automaticUpdates;
        addDetail ((automatic ? I18n::tr ("library.dailyHost") : I18n::tr ("library.manualHost")) + host);
    }
    if (detail) describe (*detail, v.inspected.has_value(), addDetail);
    while (metadata.size() > row) metadata.removeLast();
    const auto log = detail ? detail->updateLog : juce::String {};
    if (updateNotice.getText() != log) updateNotice.setText (log, false);
    homepage.setTooltip (detail ? detail->homepage : juce::String {});
    updateLink.setTooltip (detail ? detail->updateUrl : juce::String {});
    candidate.setText (replacementId.isEmpty() ? I18n::tr ("library.reviewExtension") : I18n::tr ("library.reviewReplacement"), juce::dontSendNotification);
    const bool linking = v.inspected && source && replacementId == source->id && v.inspected->digest == source->digest
        && v.inspected->scriptUrl.isNotEmpty() && source->scriptUrl != v.inspected->scriptUrl;
    accept.setButtonText (linking ? I18n::tr ("library.linkUpdates") : replacementId.isEmpty() ? I18n::tr ("library.install") : I18n::tr ("library.installReplacement"));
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
        items.setTitle (I18n::tr ("library.webdavDownloadsAndOfflineRecordings"));
        items.getHeader().setColumnName (1, I18n::tr ("library.recording"));
        items.getHeader().setColumnName (2, I18n::tr ("library.connection"));
        items.getHeader().setColumnName (3, I18n::tr ("library.status"));
        items.updateContent();
        if (next == displayedOffline.end()) items.deselectAllRows();
        else items.selectRow (static_cast<int> (next - displayedOffline.begin()), true);
        juce::int64 bytes = 0;
        for (const auto& entry : v.offlineRecordings) bytes += entry.bytes;
        const auto separator = juce::String::fromUTF8 (" · ");
        label (directory, displayedOffline.empty() ? I18n::tr ("library.noSavedWebDAVRecordings")
            : I18n::format ("library.webDavDownloadSummary", {{ "downloads", juce::String (v.offlineDownloads.size()) },
                                                             { "saved", juce::String (v.offlineRecordings.size()) }})
                + separator + I18n::fileSize (bytes));
        updateOfflineActions();
    }
    else
    {
        items.setTitle (I18n::tr ("library.webdavDirectory"));
        items.getHeader().setColumnName (1, I18n::tr ("library.item"));
        items.getHeader().setColumnName (2, I18n::tr ("library.path"));
        items.getHeader().setColumnName (3, I18n::tr ("library.type"));
        label (directory, fields[0].getText().trim() + "  /" + v.directory);
        updateDirectoryActions();
    }
    removeConnection.setEnabled (! v.busy && connectionId.isNotEmpty());
    juce::StringArray statusParts;
    const bool isWebDav = displayedArea == webDav;
    if (isCache && completedBeforeCache)
        if (const auto text = completedBeforeCache(); text.isNotEmpty()) statusParts.add (I18n::mediaError (text));
    if (! isWebDav || (! connectionFeedback && (browsing || tested)))
    {
        if (v.message.isNotEmpty()) statusParts.add (I18n::mediaError (v.message));
        if (v.error.isNotEmpty() && v.error != v.configurationError) statusParts.add (I18n::mediaError (v.error));
    }
    if (v.busy && v.error.isEmpty())
        statusParts.add (v.processed > 0 ? I18n::tr ("library.processedPrefix") + juce::String (v.processed)
            : (isCache && ! cacheReadPending ? I18n::tr ("library.updatingAudioCacheAction") : I18n::tr ("library.workingAction")));
    else if (isWebDav && ! v.busy)
    {
        if (connectionFeedback)
        {
            if (const auto text = connectionFeedback(); text.isNotEmpty()) statusParts.add (I18n::mediaError (text));
        }
        else if (v.error.isEmpty())
        {
            if (tested) statusParts.add (I18n::tr ("library.connectionSuccessfulMessage"));
            else if (browsing && ! canImportSelection()) statusParts.add (I18n::tr ("library.saveTheConnectionToImportMessage"));
        }
    }
    if (isCache && v.offlineStatus.isNotEmpty()) statusParts.insert (0, v.offlineStatus);
    if (v.configurationError.isNotEmpty()) statusParts.insert (0, v.configurationError);
    const auto cancelAction = isCache && v.offlineProgress >= 0 ? I18n::tr ("library.cancelAllOfflineDownloads") : I18n::tr ("library.cancelSourceTask");
    cancel.setTitle (cancelAction);
    cancel.setTooltip (cancelAction);
    label (status, statusParts.joinIntoString (" "));
    progressValue = isCache ? v.offlineProgress : -1;
    if (v.cacheUsage)
    {
        auto usageText = I18n::format ("library.cacheSpaceUsed", {{ "used", I18n::fileSize (v.cacheUsage->used) },
                                                                  { "limit", I18n::fileSize (v.cacheUsage->limit) }});
        if (v.cacheUsage->cleared > 0)
            usageText += juce::String::fromUTF8 (" · ") + I18n::format ("library.cacheSpaceFreed",
                {{ "size", I18n::fileSize (v.cacheUsage->cleared) }});
        label (usage, usageText);
    }
    items.updateContent(); items.repaint(); resized();
}
void MusicSourcesPanel::updateDirectoryActions()
{
    const auto& v = sources.view();
    const auto* selected = entry();
    const bool importable = canImportSelection();
    const bool needsSave = browsing && ! v.busy && v.error.isEmpty() && ! importable;
    open.setButtonText (I18n::tr ("library.openFolder"));
    open.setTitle (I18n::tr ("library.openFolder"));
    open.setTooltip (I18n::tr ("library.openFolder"));
    open.setEnabled (! v.busy && selected && selected->directory);
    add.setEnabled (importable);
    add.setButtonText (selected ? I18n::tr ("library.importSelection") : I18n::tr ("library.importCurrentFolder"));
    add.setTitle (add.getButtonText());
    add.setTooltip (needsSave ? I18n::tr ("library.saveTheConnectionToImportMessage") : add.getButtonText());
    edit.setTooltip (needsSave ? I18n::tr ("library.editOrSaveThisConnectionMessage") : I18n::tr ("library.editConnection"));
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
        const auto action = retry ? (selected->received > 0 ? I18n::tr ("library.resumeDownload") : I18n::tr ("library.retryDownload")) : I18n::tr ("library.cancelDownload");
        open.setButtonText (action);
        open.setTitle (action);
        open.setTooltip (selected->error.isNotEmpty() ? I18n::mediaError (selected->error) : juce::String (action));
        open.setEnabled (selected->state != DownloadState::cancelling);
        add.setButtonText (I18n::tr ("library.discardDownload"));
        add.setTitle (I18n::tr ("library.discardDownload"));
        add.setTooltip (I18n::tr ("library.discardDownloadHint"));
        add.setEnabled (retry && ! sources.view().offlineBusy);
        return;
    }
    open.setButtonText (I18n::tr ("library.playOffline"));
    open.setTitle (I18n::tr ("library.playOffline"));
    const bool playable = selected && sources.canPlayOffline (selected->key);
    open.setTooltip (selected && ! playable && ! sources.view().offlineBusy
        ? I18n::tr ("library.offlineMatchRequired")
        : I18n::tr ("library.playOfflineHint"));
    open.setEnabled (playable);
    add.setButtonText (I18n::tr ("library.removeOfflineCopy"));
    add.setTitle (I18n::tr ("library.removeOfflineCopy"));
    add.setTooltip (I18n::tr ("library.removeOfflineCopyHint"));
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
                const auto stateWidth = sourceActionWidth (adapter, enabled, controlHeight, I18n::tr ("library.enabled"));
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
        // Keep the cache status line the same width when its cancel button disappears.
        if (isCache || cancel.isVisible())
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
