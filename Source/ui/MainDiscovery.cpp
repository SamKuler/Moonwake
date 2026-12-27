#include "MainComponent.h"
#include "i18n/TranslationManager.h"
#include "ListeningProfileMenu.h"

void MainComponent::initialiseDiscovery()
{
    for (auto* c : std::initializer_list<juce::Component*> {
            &homeButton, &searchMusicButton, &profilesButton, &radioButton, &listeningHome, &globalSearch, &quickSearch })
        addChildComponent (c);

    I18n::bind (homeButton, [this]
    {
        homeButton.setButtonText (I18n::tr ("player.home"));
        homeButton.setTitle (homeButton.getButtonText());
        searchMusicButton.setButtonText (I18n::tr ("library.search"));
        radioButton.setButtonText (I18n::tr ("player.radio"));
        profilesButton.setButtonText (I18n::tr ("studio.listeningPresets"));
        profilesButton.setTitle (I18n::tr ("player.outputProfiles"));
        homeButton.setTooltip (I18n::tr ("player.homeHint"));
        searchMusicButton.setTitle (I18n::tr ("player.searchMusic"));
        searchMusicButton.setTooltip (I18n::tr ("player.quickSearchHint") + juce::KeyPress (
            'K', juce::ModifierKeys::commandModifier, 0).getTextDescription() + ")");
        radioButton.setTitle (I18n::tr ("player.playSimilar"));
    });
    const auto refresh = [this] { refreshPlaylist(); updateTransportState(); };
    profilesButton.onClick = [this]
    {
        if (pluginInsertionInProgress) return;
        refreshPresetControls();
        ListeningProfileMenu::show (profilesButton, controller, listeningPresetControls, effectPresetControls);
    };
    for (auto* controls : { &listeningPresetControls, &effectPresetControls })
        controls->appendOutputOptions = [this, controls] (juce::PopupMenu& menu)
        {
            return ListeningProfileMenu::append (menu, controls->actions, controller, listeningPresetControls, effectPresetControls);
        };
    controller.beforeListeningProfileApply = [this] { closePluginEditors(); };
    homeButton.onClick = [this] { musicLibraryPanel.showHome(); };
    searchMusicButton.onClick = [this] { showGlobalSearch(); };
    radioButton.onClick = [this]
    {
        controller.setRadioEnabled (radioButton.getToggleState());
        updateTransportState();
    };

    listeningHome.onSearch = searchMusicButton.onClick;
    listeningHome.onOpenCollection = [this] (const auto& id) { musicLibraryPanel.selectCollection (id); };
    listeningHome.onShowPlayer = [this] { musicLibraryPanel.showPlayer(); };
    listeningHome.onOpenLibrary = [this] { musicLibraryPanel.showLibrary(); };
    listeningHome.onAddFiles = [this] { chooseFiles(); };
    listeningHome.onStatus = [this] (const auto& message, bool error) { showStatus (message, error); };
    listeningHome.onChanged = refresh;
    quickSearch.panel.onChanged = refresh;
    quickSearch.panel.onBack = [this] { closeQuickSearch(); };
    globalSearch.onChanged = refresh;
    globalSearch.onBack = [this] { musicLibraryPanel.goBack(); };
}

void MainComponent::showGlobalSearch()
{
    if (restoreStatus == RestoreStatus::loading || (smartPlaylistEditor && smartPlaylistEditor->isVisible())) return;
    if (playerPresentation == PlayerPresentation::mini) restorePresentation();
    revealPlayerControls();
    if (queueOpen) setQueueOpen (false);
    musicLibraryPanel.showSearch();
    globalSearch.focusSearch();
}

MainComponent::QuickSearchOverlay::QuickSearchOverlay (PlayerController& player, JuceSkinAdapter& skin)
    : panel (player, skin, SearchSurface::quick)
{
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    panel.getProperties().set (SkinComponentBindings::componentIdProperty, "library.quickSearch.panel");
    panel.onRowsChanged = [this] { resized(); };
    addAndMakeVisible (panel);
}

void MainComponent::QuickSearchOverlay::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.36f));
}

void MainComponent::QuickSearchOverlay::resized()
{
    auto area = getLocalBounds().reduced (24);
    if (area.isEmpty()) return;
    const auto width = juce::jmin (760, area.getWidth());
    area.removeFromTop (juce::jmax (0, (area.getHeight() - 520) / 2));
    panel.setBounds ((getWidth() - width) / 2, area.getY(), width, juce::jmin (area.getHeight(), panel.quickHeight()));
}

void MainComponent::QuickSearchOverlay::mouseDown (const juce::MouseEvent&)
{
    if (panel.onBack) panel.onBack();
}

void MainComponent::showQuickSearch()
{
    if (! quickSearch.panel.isEnabled() || restoreStatus == RestoreStatus::loading
        || (smartPlaylistEditor && smartPlaylistEditor->isVisible())) return;
    if (playerPresentation == PlayerPresentation::mini) restorePresentation();
    revealPlayerControls();
    if (! quickSearch.isVisible())
    {
        quickSearch.previousFocus = juce::Component::getCurrentlyFocusedComponent();
        quickSearch.setVisible (true);
        layoutQuickSearch();
    }
    quickSearch.panel.focusSearch();
}

void MainComponent::layoutQuickSearch()
{
    if (! quickSearch.isVisible()) return;
    if (appliedSkinSession)
    {
        const auto& layouts = appliedSkinSession->compiledSkin()->layouts;
        if (const auto found = layouts.find (SkinLayoutEntry::online); found != layouts.end())
        {
            auto state = activeLayoutState;
            for (const auto search : { true, false })
            {
                state.librarySearch = search;
                const auto layout = found->second.select (getLocalBounds().toFloat(), 1.0f, workspaceMode, state);
                if (const auto* node = layout.root.visibleComponent (search ? "library.globalSearch.panel" : "library.online.panel", state))
                {
                    quickSearch.panel.getProperties().set (JuceSkinAdapter::styleProperty, node->common.style);
                    break;
                }
            }
        }
    }
    quickSearch.setBounds (getLocalBounds());
    quickSearch.toFront (false);
    quickSearch.panel.sendLookAndFeelChange();
    quickSearch.resized();
}

void MainComponent::closeQuickSearch()
{
    quickSearch.setVisible (false);
    quickSearch.panel.resetSearch();
    if (auto* previous = quickSearch.previousFocus.getComponent(); previous && previous->isShowing() && previous->isEnabled())
        previous->grabKeyboardFocus();
    quickSearch.previousFocus = nullptr;
    if (globalSearch.isVisible()) globalSearch.refreshHistory();
}

void MainComponent::refreshDiscovery()
{
    listeningHome.updatePlayback();
    if (quickSearch.isVisible()) quickSearch.panel.refresh();
    if (globalSearch.isVisible()) globalSearch.refresh();
    if (profilesButton.isVisible())
    {
        profilesButton.setEnabled (!pluginInsertionInProgress && !controller.isPresetApplyRunning());
        profilesButton.setTooltip (I18n::tr ("player.outputProfiles") + juce::String::fromUTF8 (" · ") + ListeningProfileMenu::label (controller));
    }
    if (radioButton.isVisible())
    {
        radioButton.setToggleState (controller.isRadioEnabled(), juce::dontSendNotification);
        radioButton.setTooltip (!controller.isRadioEnabled() ? I18n::tr ("player.startRadio")
            : controller.getPlaylist().getRepeatMode() == RepeatMode::off ? I18n::tr ("player.stopRadio")
            : I18n::tr ("player.resumeRadio"));
    }
}
