#pragma once

#include "app/PlayerMusicSources.h"
#include "library/CatalogueThumbnails.h"
#include "library/RecordingVersions.h"
#include "ui/SearchHistoryEditor.h"
#include "ui/SkinListBox.h"

class GlobalSearchPanel final : public juce::Component,
                                private juce::ListBoxModel,
                                private juce::KeyListener,
                                private juce::Timer
{
public:
    GlobalSearchPanel (PlayerController&, JuceSkinAdapter&, SearchSurface = SearchSurface::page);
    ~GlobalSearchPanel() override;
    void focusSearch();
    void resetSearch();
    std::function<void (const juce::File&)> onArtworkReadFailure;
    void clearThumbnails() { thumbnails.clear(); }
    void refreshHistory();
    int quickHeight() const;
    void refresh();
    void visibilityChanged() override;
    std::function<void()> onBack, onChanged, onRowsChanged;

    void resized() override;
    void paint (juce::Graphics&) override;
    void lookAndFeelChanged() override { resized(); }
    bool keyPressed (const juce::KeyPress&) override;

private:
    friend class TranslationTests;
    struct Results final : SkinListBox
    {
        explicit Results (JuceSkinAdapter& skin)
            : SkinListBox ("Search results", &skin, SkinRenderTarget::table) {}
        using SkinListBox::rowState;
        void paint (juce::Graphics& g) override
        {
            if (auto* model = getListBoxModel())
                adapter->drawListBoxBackground (g, *this, model->getNumRows());
        }
    };
    struct Recording
    {
        RecordingVersions::Group versions;
        bool expanded = false;
    };
    struct Row { size_t recording, hit; };

    struct Metrics { int inset, gap, bar, row; };
    Metrics metrics() const;
    bool isQuick() const { return surface == SearchSurface::quick; }
    bool showingHistory() const { return ! isQuick() && terms.isEmpty(); }
    void recall (int);
    void removeSearch (int);
    juce::Component* refreshComponentForRow (int, bool, juce::Component*) override;
    void search (bool online);
    void timerCallback() override;
    void updateRows (const juce::String& selection);
    void updateStatus();
    void updateActions();
    void showPlaylists();
    void perform (CatalogTrackAction, const juce::String& playlistId = {});
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void expand (int row, bool open);
    bool overDisclosure (int row, const juce::MouseEvent&) const;
    const GlobalSearchResult* resultAt (int) const;
    int getNumRows() override { return static_cast<int> (showingHistory() ? recent.size() : rows.size()); }
    juce::String getNameForRow (int) override;
    juce::String getTooltipForRow (int) override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void selectedRowsChanged (int) override;
    void listBoxItemClicked (int, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int, const juce::MouseEvent&) override;
    void returnKeyPressed (int) override;

    const SearchSurface surface;
    PlayerController& controller;
    PlayerMusicSources& sources;
    JuceSkinAdapter& adapter;
    SearchHistoryEditor query;
    juce::TextButton submit { "Search" }, history { "Recent searches" }, clear { "Clear" };
    juce::TextButton clearHistory { "Clear all" };
    std::vector<SearchHistoryEntry> recent;
    juce::Label heading, status, empty, hint;
    juce::TextButton play { "Play" }, next { "Play next" }, append { "Add to queue" },
        favourite { "Favourite" }, playlist { "Add to playlist" };
    Results results;
    CatalogueThumbnails thumbnails;
    std::vector<GlobalSearchResult> hits;
    std::vector<Recording> recordings;
    std::vector<Row> rows;
    juce::String terms;
    std::function<juce::String()> feedback;
    uint64_t revision = 0;
    bool waitingToSearch = false;
};
