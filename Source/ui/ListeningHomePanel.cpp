#include "ListeningHomePanel.h"
#include "i18n/TranslationManager.h"

#include "app/PlayerController.h"
#include "app/PlayerMusicSources.h"
#include "library/LibraryProjection.h"
#include "library/RecordingVersions.h"
#include "MusicThumbnail.h"
#include "SourcePanelActions.h"

#include <algorithm>
#include <map>
#include <set>

namespace
{
constexpr auto target = SkinRenderTarget::onlineCatalog;

juce::String songCount (int count)
{
    return juce::String (count) + (count == 1 ? I18n::tr ("library.songSuffix") : I18n::tr ("library.songsSuffix"));
}

juce::String credit (const TrackItem& track)
{
    const auto artists = track.artistNames().joinIntoString (", ");
    return artists.isNotEmpty() ? artists : track.album;
}

void caption (juce::Label& label, const juce::String& text)
{
    label.setText (text, juce::dontSendNotification);
    label.setTooltip (text);
}
}

class ListeningHomePanel::Tile final : public juce::Button
{
public:
    Tile (ListeningHomePanel& panel, bool isSong)
        : Button (isSong ? I18n::tr ("library.playSong") : I18n::tr ("library.openPlaylist")), home (panel), song (isSong)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void setItem (juce::String id, juce::String name, juce::String detail, Cover art)
    {
        itemId = std::move (id);
        title = std::move (name);
        subtitle = std::move (detail);
        cover = std::move (art);
        setTitle ((song ? I18n::tr ("library.playPrefix") : I18n::tr ("studio.open")) + title + (subtitle.isEmpty() ? juce::String{} : ", " + subtitle));
        setTooltip (getTitle());
        repaint();
    }

    void paintButton (juce::Graphics& g, bool hover, bool down) override
    {
        auto area = getLocalBounds();
        auto art = song ? area.removeFromTop (getWidth()) : area.removeFromLeft (getHeight());
        if (song) area.removeFromTop (6);
        else area = area.withSizeKeepingCentre (area.getWidth(), 38).withTrimmedLeft (10);
        auto detail = area.removeFromBottom (18);
        // Table titles can reserve a leading area for a playing indicator. Tiles use the cover edge.
        const auto cell = [&] (juce::Rectangle<int> frame, const char* slot)
        {
            SkinRenderContext context;
            context.bounds = frame.toFloat();
            if (const auto text = home.adapter.slotTextStyleFor (*this, SkinRenderTarget::table, slot, context))
                return context.bounds.translated (context.bounds.getX() - text->bounds.getX(), 0)
                    .withWidth (context.bounds.getWidth() + text->horizontalInset);
            return context.bounds;
        };
        home.adapter.drawListBoxRow (g, *this, 0, getWidth(), getHeight(), JuceSkinAdapter::hasVisibleKeyboardFocus (*this),
            title, subtitle, {}, JuceSkinAdapter::ListBoxRowGeometry { cell (area, "cell.title"), cell (detail, "cell.location"), {} }, hover, down);
        home.drawCover (g, art, cover, song ? "song" : "album");
    }

    juce::String itemId;

private:
    ListeningHomePanel& home;
    const bool song;
    juce::String title, subtitle;
    Cover cover;
};

ListeningHomePanel::ListeningHomePanel (PlayerController& player, JuceSkinAdapter& skin)
    : controller (player), adapter (skin)
{
    for (auto* label : { &featureLabel, &featureTitle, &featureArtist, &time, &mixLabel,
                         &mixTitle, &mixDetail, &recentLabel, &playlistsLabel, &playlistHint })
        addAndMakeVisible (*label);
    int order = 0;
    const auto action = [&] (juce::Button& button, const juce::String& id)
    {
        addAndMakeVisible (button);
        button.setComponentID ("home." + id);
        button.setExplicitFocusOrder (++order);
    };
    action (addFiles, "add");
    action (search, "search");
    action (resume, "resume");
    action (playMix, "playMix");
    action (openMix, "openMix");
    action (seeAll, "seeAll");
    for (size_t i = 0; i < recent.size(); ++i)
    {
        auto& tile = recent[i];
        tile = std::make_unique<Tile> (*this, true);
        action (*tile, "recent." + juce::String (i));
        tile->onClick = [this, i] { playRecent (i); };
    }
    action (library, "library");
    for (size_t i = 0; i < playlists.size(); ++i)
    {
        auto& tile = playlists[i];
        tile = std::make_unique<Tile> (*this, false);
        action (*tile, "playlist." + juce::String (i));
        tile->onClick = [this, i] { if (onOpenCollection) onOpenCollection (playlists[i]->itemId); };
    }

    search.onClick = [this] { if (onSearch) onSearch(); };
    library.onClick = [this] { if (onOpenLibrary) onOpenLibrary(); };
    addFiles.onClick = [this] { if (onAddFiles) onAddFiles(); };
    openMix.onClick = [this] { if (onOpenCollection) onOpenCollection ("daily"); };
    seeAll.onClick = [this] { if (onOpenCollection) onOpenCollection (hasRecent ? "history" : "all"); };
    playMix.onClick = [this]
    {
        std::vector<juce::String> ids;
        for (const auto& row : libraryTracks (controller.getLibrary(), controller.getPlaylist(), "daily",
                 juce::Time::currentTimeMillis(), &controller.musicSources().view().configuration,
                 controller.isSystemPlaybackEnabled()))
            ids.push_back (row.libraryId);
        playbackChanged (controller.playLibraryTracks (ids, 0, "daily"));
    };
    resume.onClick = [this]
    {
        if (playing && controller.isPlaying() && ! controller.isLiveInputSelected())
        {
            if (onShowPlayer) onShowPlayer();
            return;
        }
        const auto* selected = controller.getPlaylist().getSelectedTrack();
        if (! selected) return playRecent (0);
        if (selected->id != controller.getLoadedTrackId()
            && ! RecordingVersions::canPlay (*selected, &controller.musicSources().view().configuration,
                                             controller.isSystemPlaybackEnabled()))
        {
            if (onStatus) onStatus (I18n::tr ("library.recordingUnavailable"), true);
            return refresh();
        }
        if (controller.isLiveInputSelected()) controller.selectAudioInput ({});
        playbackChanged (! controller.isLiveInputSelected() && controller.setPlaying (true));
    };
    thumbnails.onLocalMiss = [this] (const juce::File& file)
        { if (onArtworkReadFailure) onArtworkReadFailure (file); };
    thumbnails.onChange = [this] { repaint(); };
    I18n::bind (*this, [this]
    {
        setTitle (I18n::tr ("library.listeningHome"));
        caption (mixLabel, I18n::tr ("library.forYou"));
        caption (mixTitle, I18n::tr ("library.dailyMix"));
        caption (playlistHint, I18n::tr ("library.homePlaylistHint"));
        const auto describe = [] (juce::Button& button, const juce::String& title)
        {
            button.setTitle (title);
            button.setTooltip (title);
        };
        search.setButtonText (I18n::tr ("player.searchMusic"));
        library.setButtonText (I18n::tr ("library.openLibrary"));
        playMix.setButtonText (I18n::tr ("player.play"));
        openMix.setButtonText (I18n::tr ("library.viewSongs"));
        addFiles.setButtonText (I18n::tr ("library.addMusic"));
        seeAll.setButtonText (I18n::tr ("library.viewHistory"));
        describe (addFiles, I18n::tr ("library.addMusicHint"));
        describe (search, I18n::tr ("player.searchMusic"));
        describe (resume, I18n::tr ("library.continueListening"));
        describe (playMix, I18n::tr ("library.playMix"));
        describe (openMix, I18n::tr ("library.viewMix"));
        describe (seeAll, I18n::tr ("library.viewPlayHistory"));
        describe (library, I18n::tr ("library.openLibrary"));
        for (auto& tile : recent) describe (*tile, I18n::tr ("library.playSong"));
        for (auto& tile : playlists) describe (*tile, I18n::tr ("library.openPlaylist"));
        refresh();
    });
}

ListeningHomePanel::~ListeningHomePanel() = default;

void ListeningHomePanel::playRecent (size_t index)
{
    if (index >= recentIds.size()) return;
    // Source availability and System Playback can change between presenting a tile and activating it.
    const auto& sources = controller.musicSources().view().configuration;
    auto ids = recentIds;
    std::erase_if (ids, [&] (const auto& id)
    {
        const auto* track = controller.getLibrary().getTrack (id);
        return ! track || ! RecordingVersions::canPlay (*track, &sources, controller.isSystemPlaybackEnabled());
    });
    const auto selected = std::ranges::find (ids, recentIds[index]);
    if (selected == ids.end())
    {
        if (onStatus) onStatus (I18n::tr ("library.recordingUnavailable"), true);
        return refresh();
    }
    playbackChanged (controller.playLibraryTracks (ids, static_cast<int> (selected - ids.begin()), hasRecent ? "history" : "all"));
}

void ListeningHomePanel::playbackChanged (bool success)
{
    if (! success && onStatus) onStatus (controller.getLastStatusMessage(), true);
    if (onChanged) onChanged();
    else refresh();
    if (success && onShowPlayer) onShowPlayer();
}

void ListeningHomePanel::clearThumbnails()
{
    thumbnails.clear();
    repaint();
}

void ListeningHomePanel::visibilityChanged()
{
    if (isVisible()) refresh();
}

void ListeningHomePanel::refresh()
{
    if (! isVisible()) return;
    const auto& music = controller.getLibrary();
    const auto& history = music.getPlayHistory();
    const auto& sources = controller.musicSources().view().configuration;
    systemPlayback = controller.isSystemPlaybackEnabled();
    const auto now = juce::Time::getCurrentTime();
    nextDailyRefresh = juce::Time (now.getYear(), now.getMonth(), now.getDayOfMonth() + 1, 0, 0).toMilliseconds();
    latestHistoryId = history.empty() ? juce::String{} : history.front().id;

    recentIds.clear();
    std::set<juce::String> seen;
    std::map<juce::String, int> plays;
    for (const auto& entry : history)
    {
        if (entry.sourcePlaylistId.isNotEmpty()) ++plays["playlist:" + entry.sourcePlaylistId];
        if (seen.insert (entry.trackId).second && RecordingVersions::canPlay (*music.getTrack (entry.trackId), &sources, systemPlayback))
            recentIds.push_back (entry.trackId);
    }
    hasRecent = ! recentIds.empty();
    if (! hasRecent)
    {
        const auto& tracks = music.getTracks();
        for (auto it = tracks.rbegin(); it != tracks.rend() && recentIds.size() < recent.size(); ++it)
            if (it->inLibrary && RecordingVersions::canPlay (*it, &sources, systemPlayback)) recentIds.push_back (it->id);
    }
    caption (recentLabel, hasRecent ? I18n::tr ("library.recentPlays") : I18n::tr ("library.recentAdditions"));
    seeAll.setButtonText (hasRecent ? I18n::tr ("library.viewHistory") : I18n::tr ("library.allSongs"));
    seeAll.setTitle (seeAll.getButtonText());
    seeAll.setTooltip (seeAll.getTitle());
    for (size_t i = 0; i < recent.size(); ++i)
    {
        if (i >= recentIds.size()) { recent[i]->itemId.clear(); continue; }
        const auto& track = *music.getTrack (recentIds[i]);
        recent[i]->setItem (track.id, track.title, credit (track), trackCover (track));
    }

    auto collections = libraryCollectionSummaries (music, "playlists", now.toMilliseconds(), &sources, systemPlayback);
    const auto daily = std::ranges::find (collections, juce::String ("daily"), &LibraryCollectionSummary::id);
    hasMix = daily != collections.end() && daily->trackCount > 0;
    if (hasMix)
    {
        mixCover.keys = daily->artworkKeys;
        const int minutes = static_cast<int> (daily->durationSeconds / 60);
        caption (mixDetail, songCount (daily->trackCount) + (minutes > 0
            ? juce::String::fromUTF8 (" · ") + juce::String (minutes) + I18n::tr ("library.minSuffix") : juce::String{}));
    }
    std::erase_if (collections, [] (const auto& item)
    {
        return item.trackCount == 0 || item.id == "daily" || item.id == "history";
    });
    const auto count = [&] (const auto& item)
    {
        const auto found = plays.find (item.id);
        return found != plays.end() ? found->second : 0;
    };
    std::stable_sort (collections.begin(), collections.end(), [&] (const auto& a, const auto& b) { return count (a) > count (b); });
    caption (playlistsLabel, ! collections.empty() && count (collections.front()) > 0 ? I18n::tr ("library.frequentPlaylists") : I18n::tr ("library.yourPlaylists"));
    for (size_t i = 0; i < playlists.size(); ++i)
    {
        if (i >= collections.size()) { playlists[i]->itemId.clear(); continue; }
        const auto& item = collections[i];
        playlists[i]->setItem (item.id, item.name, songCount (item.trackCount), { item.artworkKeys, {} });
    }
    updateFeature();
    resized();
    repaint();
}

void ListeningHomePanel::updateFeature()
{
    const auto* track = controller.getPlaylist().getSelectedTrack();
    selectedId = track ? track->id : juce::String{};
    playing = track && ! controller.isLiveInputSelected() && controller.isPlaying();
    if (! track && ! recentIds.empty()) track = controller.getLibrary().getTrack (recentIds.front());
    empty = track == nullptr;
    featureCover = track ? trackCover (*track) : Cover{};
    caption (featureLabel, playing ? I18n::tr ("library.playingNow") : selectedId.isEmpty() && ! hasRecent
        ? I18n::tr ("library.fromLibrary") : I18n::tr ("library.continueListening"));
    caption (featureTitle, track ? track->title : I18n::tr ("library.startListening"));
    caption (featureArtist, track ? credit (*track) : I18n::tr ("library.getStarted"));
    resume.setButtonText (playing ? I18n::tr ("library.openPlayer") : selectedId.isEmpty() ? I18n::tr ("player.play") : I18n::tr ("studio.resume"));
    resume.setTitle (resume.getButtonText() + " " + featureTitle.getText());
    resume.setTooltip (resume.getTitle());
    caption (time, selectedId.isNotEmpty() && selectedId == controller.getLoadedTrackId() && ! controller.isLiveInputSelected()
        ? controller.getPlaybackTimeText() : juce::String{});
}

void ListeningHomePanel::updatePlayback()
{
    if (! isVisible()) return;
    const auto& history = controller.getLibrary().getPlayHistory();
    if (systemPlayback != controller.isSystemPlaybackEnabled()
        || (history.empty() ? latestHistoryId.isNotEmpty() : history.front().id != latestHistoryId)
        || juce::Time::currentTimeMillis() >= nextDailyRefresh)
        return refresh();
    const auto* selected = controller.getPlaylist().getSelectedTrack();
    if ((selected ? selected->id != selectedId : selectedId.isNotEmpty())
        || playing != (selected && ! controller.isLiveInputSelected() && controller.isPlaying()))
    {
        updateFeature();
        resized();
        repaint();
    }
    else if (selected)
        caption (time, ! controller.isLiveInputSelected() && selectedId == controller.getLoadedTrackId()
            ? controller.getPlaybackTimeText() : juce::String{});
}

ListeningHomePanel::Cover ListeningHomePanel::trackCover (const TrackItem& track) const
{
    Cover cover;
    if (track.artworkCacheKey.isNotEmpty()) cover.keys.add (track.artworkCacheKey);
    if (MusicSourceRuntime::available && track.source.kind == TrackSource::Kind::catalog
        && (cover.keys.isEmpty() || track.artworkCacheKey.startsWith ("source-"))
        && OnlineMusicCatalog::selected (controller.musicSources().view().configuration, track.source.provider, false))
        cover.url = track.artworkUrl;
    return cover;
}

void ListeningHomePanel::drawCover (juce::Graphics& g, juce::Rectangle<int> area, const Cover& art, const char* glyph)
{
    const auto style = adapter.slotTextStyleFor (*this, target, "heading", {});
    const auto ink = style ? style->colour : findColour (juce::Label::textColourId);
    const int count = juce::jlimit (1, 4, art.keys.size());
    const auto cover = [&] (juce::Rectangle<int> bounds, int i)
    {
        const auto file = art.keys.isEmpty() ? juce::File{} : controller.resolveArtworkFile (art.keys[i]);
        const auto size = juce::jmax (bounds.getWidth(), bounds.getHeight()) > 64
            ? CatalogueThumbnails::Size::cover : CatalogueThumbnails::Size::row;
        drawMusicThumbnail (g, adapter, *this, target, bounds.toFloat(), thumbnails.getLocal (file, art.url, size),
                            glyph, ink, count > 1);
    };
    if (count == 1) return cover (area, 0);

    const juce::Graphics::ScopedSaveState state (g);
    juce::Path mask;
    mask.addRoundedRectangle (area.toFloat(), adapter.metricTokenFor (*this, target, "metrics.thumbnail.radius", 6.f));
    g.reduceClipRegion (mask);
    auto left = area.removeFromLeft (area.getWidth() / 2);
    if (count == 4) cover (left.removeFromTop (left.getHeight() / 2), 0);
    cover (left, count == 4 ? 2 : 0);
    if (count >= 3) cover (area.removeFromTop (area.getHeight() / 2), 1);
    cover (area, count == 2 ? 1 : count - 1);
}

void ListeningHomePanel::paint (juce::Graphics& g)
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = getLocalBounds().toFloat();
    adapter.drawCustomComponent (g, *this, target, context);
    if (! empty)
    {
        const auto style = adapter.slotTextStyleFor (*this, target, "heading", {});
        const auto ink = style ? style->colour : findColour (juce::Label::textColourId);
        const juce::Graphics::ScopedSaveState state (g);
        const auto strength = adapter.metricTokenFor (*this, target, "metrics.controlHoverOpacity", .09f);
        g.setColour (ink.withMultipliedAlpha (strength * .6f));
        g.fillRoundedRectangle (featureArea.toFloat(), adapter.metricTokenFor (*this, target, "metrics.workspaceRadius", 8.f));
    }
    drawCover (g, featureBounds, featureCover, empty ? "album" : "song");
    if (hasMix) drawCover (g, mixBounds, mixCover, "album");
}

void ListeningHomePanel::lookAndFeelChanged() { resized(); }

void ListeningHomePanel::setQueueWidth (int width)
{
    if (queueWidth == width) return;
    queueWidth = width;
    resized();
    repaint();
}

void ListeningHomePanel::resized()
{
    if (getLocalBounds().isEmpty()) return;
    const auto style = [&] (juce::Component& control, const char* slot, const char* fallback = "")
    {
        adapter.applySlotStyle (control, *this, target, slot, fallback);
    };
    for (auto* button : { &search, &openMix })
        style (*button, "action.secondary", "action");
    for (auto* button : { &resume, &addFiles, &playMix })
        style (*button, "action.primary", "action");
    style (seeAll, "section.link", "action");
    style (library, "section.link", "action");
    for (auto* label : { &featureTitle, &mixTitle })
        style (*label, "entity.heading", adapter.hasSlotStyle (*this, target, "heading") ? "heading" : "status");
    for (auto* label : { &recentLabel, &playlistsLabel })
        style (*label, "heading", "status");
    for (auto* label : { &featureLabel, &featureArtist, &time, &mixLabel, &mixDetail, &playlistHint })
        style (*label, "status");

    const auto metrics = adapter.controlStyleFor (*this, target);
    const int gap = juce::jlimit (4, 10, juce::roundToInt (metrics && metrics->itemGap ? *metrics->itemGap : 6.f));
    const int sectionGap = getHeight() >= 520 ? gap * 3 : gap * 2;
    const int gutter = gap * 2;
    auto area = getLocalBounds().reduced (juce::roundToInt (metrics && metrics->padding ? *metrics->padding : 0.f));
    if (empty && area.getWidth() - queueWidth >= 342) area.removeFromRight (queueWidth);
    const int playlistHeight = juce::jlimit (44, 72, getHeight() / 9);
    const int headingHeight = 32;
    const int captionHeight = 44;
    const int available = area.getHeight() - playlistHeight - 2 * (headingHeight + sectionGap);
    const int maxSide = juce::jlimit (80, 212, available - captionHeight - 112);
    const int maxWidth = static_cast<int> (recent.size()) * (maxSide + gutter) - gutter;
    area = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), maxWidth), juce::jmin (area.getHeight(), 760));
    const auto show = [] (bool visible, std::initializer_list<juce::Component*> controls)
    {
        for (auto* control : controls) control->setVisible (visible);
    };
    show (! empty, { &featureLabel, &resume, &playlistsLabel, &library });
    time.setVisible (selectedId.isNotEmpty());
    show (hasMix, { &mixLabel, &mixTitle, &mixDetail, &playMix, &openMix });
    show (! recentIds.empty(), { &recentLabel, &seeAll });
    show (empty, { &addFiles, &search });
    playlistHint.setVisible (! empty && playlists.front()->itemId.isEmpty());

    const auto row = [&] (auto& tiles, juce::Rectangle<int> bounds, int columns)
    {
        for (int i = 0; i < static_cast<int> (tiles.size()); ++i)
        {
            auto& tile = *tiles[static_cast<size_t> (i)];
            tile.setVisible (i < columns && ! bounds.isEmpty() && tile.itemId.isNotEmpty());
            if (! tile.isVisible()) continue;
            style (tile, "results");
            tile.setBounds (bounds.removeFromLeft ((bounds.getWidth() + gutter) / (columns - i) - gutter));
            bounds.removeFromLeft (gutter);
        }
    };
    const auto section = [&] (juce::Label& label, juce::TextButton& link)
    {
        auto line = area.removeFromBottom (headingHeight);
        placeSourceActions (adapter, line, gap, { &link }, true);
        label.setBounds (line);
        area.removeFromBottom (sectionGap);
    };
    if (! empty)
    {
        const auto list = area.removeFromBottom (playlistHeight);
        const auto columns = juce::jlimit (1, static_cast<int> (playlists.size()), (list.getWidth() + gutter) / (220 + gutter));
        row (playlists, list, columns);
        playlistHint.setBounds (list);
        section (playlistsLabel, library);
    }
    else row (playlists, {}, 0);
    if (! recentIds.empty())
    {
        // Fit whole square covers to the row. Leave the remaining height to the lead artwork.
        const int desiredSide = juce::jlimit (80, maxSide, available / 2 - captionHeight);
        const auto columns = juce::jlimit (1, static_cast<int> (recent.size()),
            (area.getWidth() + gutter + (desiredSide + gutter) / 2) / (desiredSide + gutter));
        const int side = (area.getWidth() + gutter + columns - 1) / columns - gutter;
        row (recent, area.removeFromBottom (side + captionHeight), columns);
        section (recentLabel, seeAll);
    }
    else row (recent, {}, 0);

    featureArea = area;
    if (empty)
        area = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), 342), juce::jmin (area.getHeight(), 96));
    else
        area = area.reduced (gutter, juce::jlimit (0, gutter, (area.getHeight() - 104) / 2));
    const auto feature = [&] (juce::Rectangle<int> bounds, juce::Rectangle<int>& art,
                              juce::Label& label, juce::Label& title, juce::Label& detail)
    {
        const auto side = juce::jmin (bounds.getHeight(), bounds.getWidth() / 2, 212);
        art = bounds.removeFromLeft (side).withSizeKeepingCentre (side, side);
        bounds.removeFromLeft (sectionGap);
        auto text = bounds.withSizeKeepingCentre (bounds.getWidth(), juce::jmin (bounds.getHeight(), 124));
        auto actions = text.removeFromBottom (32);
        if (label.isVisible()) label.setBounds (text.removeFromTop (19));
        title.setBounds (text.removeFromTop (juce::jmin (32, text.getHeight() - 24)));
        detail.setBounds (text.removeFromTop (21));
        return actions;
    };
    auto lead = hasMix ? area.removeFromLeft (area.getWidth() * 53 / 100) : area;
    auto controls = feature (lead, featureBounds, featureLabel, featureTitle, featureArtist);
    if (empty) placeSourceActions (adapter, controls, gap, { &addFiles, &search });
    else placeSourceActions (adapter, controls, gap, { &resume });
    time.setBounds (controls.withTrimmedLeft (gutter));
    if (hasMix)
    {
        area.removeFromLeft (sectionGap);
        auto actions = feature (area, mixBounds, mixLabel, mixTitle, mixDetail);
        placeSourceActions (adapter, actions, gap, { &playMix, &openMix });
    }
}
