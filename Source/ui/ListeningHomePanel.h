#pragma once

#include "library/CatalogueThumbnails.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <vector>

class JuceSkinAdapter;
class PlayerController;
struct TrackItem;

class ListeningHomePanel final : public juce::Component
{
public:
    ListeningHomePanel (PlayerController&, JuceSkinAdapter&);
    ~ListeningHomePanel() override;

    void refresh();
    void updatePlayback();
    void setQueueWidth (int);
    std::function<void (const juce::File&)> onArtworkReadFailure;
    void clearThumbnails();
    void resized() override;
    void paint (juce::Graphics&) override;
    void lookAndFeelChanged() override;
    void visibilityChanged() override;

    std::function<void()> onSearch, onOpenLibrary, onAddFiles, onChanged, onShowPlayer;
    std::function<void (const juce::String&)> onOpenCollection;
    std::function<void (const juce::String&, bool)> onStatus;

private:
    int queueWidth = 0;
    class Tile;
    struct Cover
    {
        juce::StringArray keys;
        juce::String url;
    };

    Cover trackCover (const TrackItem&) const;
    void drawCover (juce::Graphics&, juce::Rectangle<int>, const Cover&, const char* glyph);
    void playRecent (size_t index);
    void playbackChanged (bool success);
    void updateFeature();

    PlayerController& controller;
    JuceSkinAdapter& adapter;
    CatalogueThumbnails thumbnails;
    juce::TextButton search { "Search music" }, library { "Open library" };
    juce::TextButton resume, playMix { "Play" }, openMix { "View songs" }, addFiles { "Add music" };
    juce::TextButton seeAll { "View history" };
    juce::Label featureLabel, featureTitle, featureArtist, time;
    juce::Label mixLabel, mixTitle, mixDetail, recentLabel, playlistsLabel, playlistHint;
    std::array<std::unique_ptr<Tile>, 8> recent;
    std::array<std::unique_ptr<Tile>, 5> playlists;
    std::vector<juce::String> recentIds;
    Cover featureCover, mixCover;
    juce::Rectangle<int> featureArea, featureBounds, mixBounds;
    juce::String selectedId, latestHistoryId;
    juce::int64 nextDailyRefresh = 0;
    bool playing = false, hasMix = false, hasRecent = false, empty = true, systemPlayback = false;
};
