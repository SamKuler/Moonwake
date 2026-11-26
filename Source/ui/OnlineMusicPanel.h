#pragma once

#include "app/PlayerMusicSources.h"
#include "ui/SourceItemTable.h"

class OnlineMusicPanel final : public juce::Component
{
public:
    OnlineMusicPanel (PlayerController&, JuceSkinAdapter&);
    void refresh();
    void focusSearch();
    void resized() override;
    void lookAndFeelChanged() override;
    std::function<void(bool import)> onManageSources;

private:
    struct Provider { juce::String sourceId, provider, name; };
    const Provider* choice() const;
    bool pageIsCurrent() const;
    const TrackItem* selectedTrack() const;
    void changePage (bool forward);
    void applyStyles();
    void updateActions();
    void submit (bool playlist);
    void chooseProvider();
    void playSelection (CatalogTrackAction);
    void updatePlaylist (juce::Button& anchor);
    void showCompactActions();

    PlayerController& controller;
    PlayerMusicSources& sources;
    JuceSkinAdapter& adapter;
    juce::ComboBox provider;
    juce::TextEditor query;
    juce::TextButton search { "Search" }, preview { "Preview playlist" }, import { "Import extension" },
        manage { "Music sources" }, previous { "Previous" }, next { "Next" }, play { "Play" },
        enqueue { "Add to queue" }, link { "Open source link" }, save { "Save as new" }, update { "Update playlist" }, more { "Actions" };
    juce::Label status;
    SourceItemTable results;
    std::vector<Provider> providers;
    juce::String sourceId, providerId, selectedResource;
    std::shared_ptr<const CatalogPage> displayedPage;
    juce::StringArray matchingPlaylists;
    bool selecting = false;
};
