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
    const CatalogPage* page() const;
    void updateActions();
    void submit (bool playlist);
    void chooseProvider();
    void playSelection (CatalogTrackAction);
    void updatePlaylist();

    PlayerController& controller;
    PlayerMusicSources& sources;
    JuceSkinAdapter& adapter;
    juce::ComboBox provider;
    juce::TextEditor query;
    juce::TextButton search { "Search" }, preview { "Preview playlist" }, import { "Import extension" },
        manage { "Music sources" }, previous { "Previous" }, next { "Next" }, play { "Play" },
        enqueue { "Add to queue" }, link { "Open source link" }, save { "Save as new" }, update { "Update playlist" };
    juce::Label status;
    SourceItemTable results;
    std::vector<Provider> providers;
    juce::String sourceId, providerId, pageIdentity;
    juce::StringArray matchingPlaylists;
    bool selecting = false;
};
