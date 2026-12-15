#include "MainComponent.h"
#include "ConsoleKnob.h"
#include "EqControls.h"
#include "audio/LiveAudioCapture.h"
#include "app/ProductPaths.h"

#include <cmath>

namespace
{
SourceDeck artworkDeck (ArtworkStyle style)
{
    return style == ArtworkStyle::tapeMachine ? SourceDeck::tape : SourceDeck::vinyl;
}

struct AccentPreset { const char* name; juce::uint32 argb; };
constexpr std::array accentPresets {
    AccentPreset { "Neutral", 0xff60646a }, AccentPreset { "Blue", 0xff3878bd },
    AccentPreset { "Teal", 0xff247f78 }, AccentPreset { "Violet", 0xff8064b4 },
    AccentPreset { "Rose", 0xffb75b7a }, AccentPreset { "Amber", 0xffa56c2d }
};

class ThemeColourPicker final : public juce::Component, private juce::ChangeListener
{
public:
    ThemeColourPicker (juce::Colour initial, juce::Colour background, JuceSkinAdapter& adapter,
                       std::function<void (juce::Colour)> onChange, std::function<void()> invalid)
        : selector (juce::ColourSelector::showColourAtTop | juce::ColourSelector::showColourspace),
          changed (std::move (onChange)), invalidHex (std::move (invalid)), backdrop (background)
    {
        selector.setName ("Theme color picker");
        selector.setColour (juce::ColourSelector::backgroundColourId, background);
        selector.setColour (juce::ColourSelector::labelTextColourId, background.contrasting());
        selector.setCurrentColour (initial, juce::dontSendNotification);
        selector.addChangeListener (this);
        addAndMakeVisible (selector);
        hex.setName ("Theme color hex");
        hex.setTooltip ("Hex color, for example #60646A");
        hex.setInputRestrictions (7, "#0123456789abcdefABCDEF");
        hex.setLookAndFeel (&adapter);
        addAndMakeVisible (hex);
        updateHex();
        hex.onTextChange = [this] { applyHex (false); };
        hex.onReturnKey = [this] { applyHex (true); };
        hex.onFocusLost = [this] { applyHex (true); };
        setSize (320, 340);
    }
    ~ThemeColourPicker() override
    {
        selector.removeChangeListener (this);
        hex.setLookAndFeel (nullptr);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced (16);
        hex.setBounds (area.removeFromBottom (32));
        area.removeFromBottom (12);
        selector.setBounds (area);
    }
    void paint (juce::Graphics& g) override { g.fillAll (backdrop); }
private:
    void applyHex (bool reportInvalid)
    {
        auto text = hex.getText().trim();
        if (text.startsWithChar ('#')) text = text.substring (1);
        if (text.length() != 6 || ! text.containsOnly ("0123456789abcdefABCDEF"))
        {
            if (reportInvalid)
            {
                updateHex();
                if (invalidHex) invalidHex();
            }
            return;
        }
        selector.setCurrentColour (juce::Colour (0xff000000u | static_cast<juce::uint32> (text.getHexValue32())));
    }
    void updateHex() { hex.setText ("#" + selector.getCurrentColour().toDisplayString (false), false); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        updateHex();
        if (changed) changed (selector.getCurrentColour());
    }
    juce::ColourSelector selector;
    juce::TextEditor hex;
    std::function<void (juce::Colour)> changed;
    std::function<void()> invalidHex;
    juce::Colour backdrop;
};

class ThemeColourWindow final : public juce::DocumentWindow
{
public:
    ThemeColourWindow (std::unique_ptr<juce::Component> content, juce::Colour background)
        : DocumentWindow ("Theme color", background, closeButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (content.release(), true);
        centreWithSize (320, 340);
        setVisible (true);
        toFront (true);
    }
    void closeButtonPressed() override { setVisible (false); }
};
}

void MainComponent::setThemeAccentColour (juce::Colour colour)
{
    if (controller.getThemeAccentColour() == colour.withAlpha (1.0f)) return;
    controller.setThemeAccentColour (colour);
    if (const auto session = skinManager.activeSession()) session->setAccentColour (colour);
    if (appliedSkinSession != nullptr) appliedSkinSession->setAccentColour (colour);
    skinLayoutHost.refreshAppearance();
    updateLyricsControls();
    repaint();
}

void MainComponent::showThemeColourPicker()
{
    themeColourWindow.reset();
    const juce::Component::SafePointer<MainComponent> safe (this);
    auto picker = std::make_unique<ThemeColourPicker> (controller.getThemeAccentColour(), windowBackgroundColour(), skinAdapter,
        [safe] (juce::Colour colour) { if (safe != nullptr) safe->setThemeAccentColour (colour); },
        [safe] { if (safe != nullptr) safe->showStatus ("Enter a six-digit color such as #60646A.", true); });
    themeColourWindow = std::make_unique<ThemeColourWindow> (std::move (picker), windowBackgroundColour());
}

void MainComponent::initialiseListeningControls()
{
    juce::Desktop::getInstance().addDarkModeSettingListener (this);
    controller.setSystemDarkAppearance (juce::Desktop::getInstance().isDarkModeActive());
    outputTitleLabel.setText ("Output", juce::dontSendNotification);
    appearanceHeading.setText ("Appearance", juce::dontSendNotification);
    themeHeading.setText ("Theme", juce::dontSendNotification);
    appearanceModeLabel.setText ("Color scheme", juce::dontSendNotification);
    appearanceModeBox.setTitle ("Panel appearance");
    appearanceModeBox.addItem ("Silver", 1);
    appearanceModeBox.addItem ("Graphite", 2);
    appearanceModeBox.addItem ("Follow System", 3);
    appearanceModeBox.onChange = [this]
    {
        controller.setAppearanceMode (static_cast<AppearanceMode> (appearanceModeBox.getSelectedId() - 1));
        updateTransportState();
        resized();
    };
    themeAccentLabel.setText ("Accent color", juce::dontSendNotification);
    themeAccentBox.setTitle ("Theme color");
    for (size_t index = 0; index < accentPresets.size(); ++index)
        themeAccentBox.addItem (accentPresets[index].name, static_cast<int> (index) + 1);
    themeAccentBox.addItem ("Custom", static_cast<int> (accentPresets.size()) + 1);
    themeAccentBox.onChange = [this]
    {
        const auto index = themeAccentBox.getSelectedId() - 1;
        if (index >= 0 && index < static_cast<int> (accentPresets.size()))
            setThemeAccentColour (juce::Colour (accentPresets[static_cast<size_t> (index)].argb));
        else if (index == static_cast<int> (accentPresets.size()))
            showThemeColourPicker();
    };
    themeAccentCustomButton.setTooltip ("Choose a custom theme color");
    themeAccentCustomButton.onClick = [this] { showThemeColourPicker(); };
    lyricsView.onOpenDocument = [this]
    {
        if (playerPresentation != PlayerPresentation::mini) return false;
        setWorkspaceMode (WorkspaceMode::listening);
        musicLibraryPanel.showPlayer();
        setLyricsOpen (true);
        setListeningView (ListeningView::lyrics);
        restorePresentation();
        return true;
    };
    lyricsService = std::make_unique<LyricsService> (ProductPaths::applicationDataRoot().getChildFile ("Lyrics"));
    lyricsView.setAnnotationsVisible (lyricsService->isTranslationVisible(), lyricsService->isRomanizationVisible());
    lyricsView.setAppearance (lyricsService->getAppearance());
    lyricsAppearancePanel.setAppearance (lyricsService->getAppearance());
    lyricsAppearancePanel.setAnnotationsVisible (lyricsService->isTranslationVisible(), lyricsService->isRomanizationVisible());
    lyricsAppearancePanel.onTranslationChanged = [this] (bool enabled)
    {
        const auto result = lyricsService->setTranslationVisible (enabled);
        setStatusError (StatusFeedback::ErrorSource::lyricsPreferences, result.getErrorMessage());
        lyricsView.setAnnotationsVisible (lyricsService->isTranslationVisible(), lyricsService->isRomanizationVisible());
        return result;
    };
    lyricsAppearancePanel.onRomanizationChanged = [this] (bool enabled)
    {
        const auto result = lyricsService->setRomanizationVisible (enabled);
        setStatusError (StatusFeedback::ErrorSource::lyricsPreferences, result.getErrorMessage());
        lyricsView.setAnnotationsVisible (lyricsService->isTranslationVisible(), lyricsService->isRomanizationVisible());
        return result;
    };
    lyricsAppearancePanel.onAppearancePreview = [this] (const LyricsAppearance& appearance) { lyricsView.setAppearance (appearance); };
    lyricsAppearancePanel.onAppearanceChanged = [this] (const LyricsAppearance& appearance)
    {
        const auto result = lyricsService->setAppearance (appearance);
        setStatusError (StatusFeedback::ErrorSource::lyricsPreferences, result.getErrorMessage());
        return result;
    };
    for (auto* component : std::initializer_list<juce::Component*> {
             &outputTitleLabel, &appearanceHeading, &themeHeading, &appearanceModeLabel, &appearanceModeBox, &themeAccentLabel, &themeAccentBox, &themeAccentCustomButton, &visualizerView, &visualizerTools, &lyricsView, &lyricsToggleButton, &lyricsActionsButton, &lyricsFollowButton, &artworkActionsButton,
             &fullscreenButton, &miniButton, &restorePlayerButton, &pinPlayerButton, &appearanceButton, &nowPlayingArtistLabel, &nowPlayingAlbumLabel, &nowPlayingFormatLabel,
             &nowPlayingPositionLabel, &nowPlayingFavourite, &miniExpandButton, &miniOptionsButton,
             &effectsBrowserOpenButton, &effectsBrowserCloseButton, &transportArtwork, &transportTitleLabel, &transportArtistLabel })
        addAndMakeVisible (component);
    transportArtwork.setOpenAction ([this]
    {
        if (playerPresentation == PlayerPresentation::mini) restorePresentation();
        setListeningView (controller.getPreferredListeningView());
        setWorkspaceMode (WorkspaceMode::listening);
        musicLibraryPanel.showPlayer();
    });
    lyricsToggleButton.setButtonText ("Lyrics");
    lyricsToggleButton.setTooltip ("Show or hide lyrics");
    lyricsActionsButton.setButtonText ("Lyrics options");
    lyricsActionsButton.setTooltip ("Translation, pronunciation, sources and lyric timing");
    lyricsFollowButton.setButtonText ("Follow playback");
    lyricsFollowButton.setTooltip ("Return to the current lyric");
    appearanceButton.setButtonText ("Dark appearance");
    appearanceButton.setClickingTogglesState (true);
    appearanceButton.onClick = [this]
    {
        controller.setDarkAppearance (appearanceButton.getToggleState());
        updateTransportState();
        resized();
    };
    fullscreenButton.setButtonText ("Full screen");
    fullscreenButton.setTooltip ("Open full-screen player");
    miniButton.setButtonText ("Mini player");
    miniButton.setTooltip ("Open mini player");
    restorePlayerButton.setButtonText ("Restore player");
    restorePlayerButton.setTooltip ("Return to the main player (Escape)");
    pinPlayerButton.setButtonText ("Keep on top");
    pinPlayerButton.setTooltip ("Keep mini player above other windows");
    nowPlayingArtistLabel.setInterceptsMouseClicks (false, false);
    lyricsToggleButton.onClick = [this] { setLyricsOpen (! lyricsOpen); };
    lyricsActionsButton.onClick = [this] { showLyricsActions(); };
    artworkActionsButton.setTooltip ("Choose artwork presentation");
    artworkActionsButton.onClick = [this] { showArtworkActions(); };
    albumArtwork.onSourceEffectsChange = consoleMixer.onSourceEffectsChange =
        [this] (SourceEffects fx) { applySourceEffects (fx); };
    sourceStatus.onClick = [this] { showSourceEffects (sourceStatus); };
    artworkSourceStatus.onClick = [this] { showSourceEffects (artworkSourceStatus); };
    sourceBypass.onClick = artworkSourceBypass.onClick = [this]
    {
        auto fx = controller.getSourceEffects();
        fx.toggle (controller.hasUsedSourceEffects() ? fx.selected : artworkDeck (controller.getArtworkStyle()));
        applySourceEffects (fx);
    };
    albumArtwork.onToggleTapeSleeve = [this]
    {
        auto presentation = controller.getArtworkPresentation();
        presentation.showCover = ! presentation.showCover;
        skinLayoutHost.animateNextContentChange();
        controller.setArtworkPresentation (ArtworkStyle::tapeMachine, presentation);
        resized();
    };
    lyricsFollowButton.onClick = [this] { lyricsView.setFollowing (true); };
    fullscreenButton.onClick = [this] { requestPresentation (PlayerPresentation::immersive); };
    miniButton.onClick = [this] { requestPresentation (PlayerPresentation::mini); };
    restorePlayerButton.onClick = [this] { restorePresentation(); };
    for (size_t n = 0; n < listeningViewButtons.size(); ++n)
    {
        auto& button = listeningViewButtons[n];
        addAndMakeVisible (button);
        button.setButtonText (juce::StringArray { "Deck", "Artwork", "Lyrics", "Visualizer" }[static_cast<int> (n)]);
        button.setTooltip ("Listening view: " + button.getButtonText());
        button.onClick = [this, n] { setListeningView (static_cast<ListeningView> (n)); };
    }
    for (size_t n = 0; n < settingsSectionButtons.size(); ++n)
    {
        auto& button = settingsSectionButtons[n];
        addAndMakeVisible (button);
        button.setButtonText (juce::StringArray { "Audio", "Room Calibration", "Loudness", "Music Folders", "Plug-ins", "Appearance", "Music Sources", "Playback", "Lyrics", "Menu Bar", "Shortcuts", "About & Updates" }[static_cast<int> (n)]);
        const auto section = static_cast<SettingsSection> (n);
        const auto group = settingsSectionGroup (section);
        button.setTooltip (group == SettingsSection::appearance && section != group ? "Appearance: " + button.getButtonText()
            : group == SettingsSection::audio && section != group ? "Audio: " + button.getButtonText()
            : button.getButtonText());
        button.onClick = [this, n] { setSettingsSection (static_cast<SettingsSection> (n)); };
    }
    miniExpandButton.onClick = [this]
    {
        miniExpanded = ! miniExpanded;
        miniExpandButton.setToggleState (miniExpanded, juce::dontSendNotification);
        miniExpandButton.setButtonText (miniExpanded ? "Compact player" : "Expand artwork");
        if (onMiniSizeChanged) onMiniSizeChanged();
        resized();
    };
    effectsBrowserOpenButton.setTooltip ("Choose an effect to add to the rack");
    effectsBrowserCloseButton.setTooltip ("Close effect chooser");
    miniExpandButton.setTooltip ("Expand or collapse mini player artwork");
    miniOptionsButton.setTooltip ("Artwork, lyrics, appearance and window options");
    miniOptionsButton.onClick = [this] { showMiniOptions(); };
    effectsBrowserOpenButton.onClick = [this] { openConsoleBrowser (controller.getConsoleState().selectedChannelId, 0); };
    effectsBrowserCloseButton.onClick = [this] { setEffectsBrowserOpen (false); };
    nowPlayingFavourite.onClick = [this]
    {
        const auto* track = controller.getPlaylist().getSelectedTrack();
        if (track && controller.setTrackFavourites ({ track->libraryId }, nowPlayingFavourite.getToggleState()))
            refreshPlaylist();
        else showStatus (controller.getLastStatusMessage(), true);
        updateTransportState();
    };
    inputScope.onKeyboardActivity = [this] { revealPlayerControls(); };
    addMouseListener (this, true);
    revealPlayerControls();
    pinPlayerButton.onClick = [this]
    {
        if (onPinRequested) onPinRequested (! pinPlayerButton.getToggleState());
    };
    lyricsView.onFollowingChanged = [this] (bool) { updateLyricsControls(); };
    lyricsView.onSeek = [this] (double lyricTime)
    {
        if (! canSeekLyrics()) return false;
        const auto position = juce::jmax (0.0, lyricTime - lyricsOffsetSeconds);
        const auto accepted = controller.isLiveInputSelected()
            ? seekSystemPlayback (position, lyricsTrack->fileIdentity.substring (7))
            : controller.seekToSeconds (position, lyricsTrack->id);
        if (! accepted)
        {
            if (! controller.isLiveInputSelected()) showStatus (controller.getLastStatusMessage(), true);
            return false;
        }
        updateTransportState();
        return true;
    };
    lyricsView.setStatus ("Lyrics", "Choose a song to get started.");
    updateLyricsControls();
}

bool MainComponent::supportsPresentation (PlayerPresentation mode) const
{
    if (mode == PlayerPresentation::normal) return true;
    if (mode == PlayerPresentation::immersive && listeningView == ListeningView::visualizer
        && workspaceMode == WorkspaceMode::listening) return true;
    const auto session = skinManager.activeSession();
    return session && session->compiledSkin()->layouts.contains (
        mode == PlayerPresentation::mini ? SkinLayoutEntry::mini : SkinLayoutEntry::immersive);
}

PlayerWindowSizing MainComponent::windowSizing (PlayerPresentation mode) const
{
    PlayerWindowSizing sizing;
    if (mode != PlayerPresentation::mini) return sizing;
    sizing = { 480, 200, 380, 170, 1200, 800 };
    const auto session = skinManager.activeSession();
    if (! session) return sizing;
    const auto& layouts = session->compiledSkin()->layouts;
    const auto found = layouts.find (SkinLayoutEntry::mini);
    if (found == layouts.end()) return sizing;
    const auto& layout = found->second;
    const auto& root = layout.base.common;
    if (root.minWidth > 0) sizing.minimumWidth = juce::roundToInt (root.minWidth);
    if (root.minHeight > 0) sizing.minimumHeight = juce::roundToInt (root.minHeight);
    if (std::isfinite (root.maxWidth)) sizing.maximumWidth = juce::roundToInt (root.maxWidth);
    if (std::isfinite (root.maxHeight)) sizing.maximumHeight = juce::roundToInt (root.maxHeight);
    const auto preferred = miniExpanded && layout.expandedSize ? layout.expandedSize : layout.preferredSize;
    if (preferred)
    {
        sizing.width = juce::roundToInt (preferred->x);
        sizing.height = juce::roundToInt (preferred->y);
        if (miniExpanded && layout.expandedSize)
        {
            sizing.minimumWidth = sizing.width;
            sizing.minimumHeight = sizing.height;
        }
    }
    sizing.maximumWidth = juce::jmax (sizing.minimumWidth, sizing.maximumWidth);
    sizing.maximumHeight = juce::jmax (sizing.minimumHeight, sizing.maximumHeight);
    sizing.width = juce::jlimit (sizing.minimumWidth, sizing.maximumWidth, sizing.width);
    sizing.height = juce::jlimit (sizing.minimumHeight, sizing.maximumHeight, sizing.height);
    return sizing;
}

bool MainComponent::usesIntegratedTitleBar() const
{
    const auto session = skinManager.activeSession();
    return session && session->compiledSkin()->manifest.integratedTitleBar;
}

void MainComponent::requestPresentation (PlayerPresentation mode)
{
    if (! canChangePresentation() || ! supportsPresentation (mode)) return;
    if (onPresentationRequested) onPresentationRequested (mode);
}

bool MainComponent::canChangePresentation() const
{
    return ! (smartPlaylistEditor && smartPlaylistEditor->isVisible())
        && juce::Component::getCurrentlyModalComponent() == nullptr;
}

void MainComponent::setPlayerPresentation (PlayerPresentation mode, juce::Rectangle<int> contentBounds)
{
    if (mode == playerPresentation)
    {
        setBounds (contentBounds);
        return;
    }
    const auto leavingMini = playerPresentation == PlayerPresentation::mini;
    if (mode == PlayerPresentation::mini)
        focusBeforeMini = juce::Component::getCurrentlyFocusedComponent();
    {
        const juce::ScopedValueSetter<bool> guard (changingPresentation, true);
        playerPresentation = mode;
        const auto fullScreen = mode == PlayerPresentation::immersive;
        restorePlayerButton.getProperties().set (SkinComponentBindings::iconGlyphProperty,
                                                 fullScreen ? "exitFullscreen" : "restore");
        restorePlayerButton.setButtonText (fullScreen ? "Exit full screen" : "Return to player");
        restorePlayerButton.setTooltip (fullScreen ? "Return to window (Escape)"
                                                   : "Return to the previous player view (Escape)");
        setBounds (contentBounds);
        controller.stopCalibrationTestSignal();
        controlsVisible = true;
        lastPlayerInteraction = juce::Time::getMillisecondCounterHiRes();
        applyWorkspaceVisuals();
        updateLyricsControls();
    }
    resized();
    if (leavingMini && focusBeforeMini && focusBeforeMini->isShowing() && focusBeforeMini->isEnabled())
        focusBeforeMini->grabKeyboardFocus();
    else if (playPauseButton.isShowing()) playPauseButton.grabKeyboardFocus();
}

void MainComponent::restorePresentation()
{
    if ((presentationIntent ? presentationIntent() : playerPresentation) == PlayerPresentation::mini && onRestoreRequested) onRestoreRequested();
    else requestPresentation (PlayerPresentation::normal);
}

bool MainComponent::isSystemMediaPending() const
{
    return controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID
        && ! systemNowPlayingService.snapshot()->availabilityResolved;
}

SkinLayoutState MainComponent::layoutState() const
{
    const auto systemMedia = systemNowPlayingService.snapshot();
    SkinLayoutState result { queueOpen, lyricsOpen, listeningView, settingsSection, effectsBrowserOpen,
             miniExpanded, playerPresentation == PlayerPresentation::immersive, controlsVisible, controller.isDarkAppearance(), controller.isLiveInputSelected(),
             controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID,
             controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID
                 && systemMedia->hasMedia() };
    result.systemPlaybackActive = controller.isSystemPlaybackActive();
    result.consoleInspectorExpanded = controller.getConsoleState().inspectorExpanded;
    result.consoleSmallBank = controller.hasSmallConsoleBank();
    result.consoleHidesInspector = speakerRoom.isVisible() || consoleMixer.showingSource();
    result.navigationCanGoBack = musicLibraryPanel.canGoBack();
    result.artworkStyle = controller.getArtworkStyle();
    result.skinError = skinLibraryPanel.hasError();
    result.releaseNotesAvailable = desktopIntegration && desktopIntegration->release().notes.trim().isNotEmpty();
    if (settingsDrawerOpen)
        switch (settingsSection)
        {
            case SettingsSection::music: result.settingsTaskActive = musicDirectoriesPanel.taskButtons.isActive(); break;
            case SettingsSection::plugins: result.settingsTaskActive = pluginSettingsPanel.taskButtons.isActive(); break;
            case SettingsSection::loudness: result.settingsTaskActive = loudnessControls.taskButtons.isActive(); break;
            case SettingsSection::appearance:
                result.settingsTaskActive = skinManager.isPreviewing();
                result.customAccent = std::none_of (accentPresets.begin(), accentPresets.end(), [this] (const auto& preset)
                    { return preset.argb == controller.getThemeAccentColour().getARGB(); });
                break;
            case SettingsSection::audio: case SettingsSection::calibration: case SettingsSection::sources:
            case SettingsSection::playback: case SettingsSection::lyrics: case SettingsSection::menuBar: case SettingsSection::shortcuts: case SettingsSection::about: break;
        }
    if (result.systemAudio && ! systemMedia->availabilityResolved)
    {
        result.liveInput = activeLayoutState.liveInput;
        result.systemAudio = activeLayoutState.systemAudio;
        result.systemMediaAvailable = activeLayoutState.systemMediaAvailable;
    }
    return result;
}

void MainComponent::showOnlineCatalogue()
{
    if (playerPresentation == PlayerPresentation::mini) restorePresentation();
    closeDrawers();
    musicLibraryPanel.showOnline();
    resized();
}

void MainComponent::showMusicSources()
{
    if (playerPresentation == PlayerPresentation::mini) restorePresentation();
    controller.stopCalibrationTestSignal();
    effectsDrawerOpen = false;
    settingsDrawerOpen = true;
    settingsSection = SettingsSection::sources;
    applyWorkspaceVisuals();
    resized();
}

void MainComponent::refreshSourceContent (const TrackItem* track, bool sourcesChanged)
{
    if (! track || track->source.kind != TrackSource::Kind::catalog)
    {
        contentTrackId.clear(); artworkDependency.clear(); lyricsDependency.clear(); currentSourceCover = juce::File {};
        return;
    }
    if (contentTrackId == track->id && contentArtworkUrl == track->artworkUrl
        && contentManualArtwork == track->artworkCacheKey && ! sourcesChanged) return;
    const auto changedTrack = contentTrackId != track->id;
    contentTrackId = track->id; contentArtworkUrl = track->artworkUrl; contentManualArtwork = track->artworkCacheKey;
    auto& sources = controller.musicSources();
    lyricsDependency = sources.contentKey (*track, "lyrics");
    const auto art = sources.contentKey (*track, "artwork");
    if (! changedTrack && art == artworkDependency) return;
    artworkDependency = art;
    currentSourceCover = juce::File {};
    sources.loadArtwork (*track, [safe = juce::Component::SafePointer<MainComponent> (this), id = track->id, art]
        (juce::Result result, juce::String key)
    {
        if (! safe || safe->artworkDependency != art || safe->controller.isLiveInputSelected()) return;
        const auto* current = safe->controller.getPlaylist().getSelectedTrack();
        if (! current || current->id != id) return;
        if (result.wasOk())
        {
            safe->currentSourceCover = safe->controller.resolveArtworkFile (key);
            safe->currentArtwork.setFile (id, current->title, safe->currentSourceCover);
        }
        else safe->showStatus (result.getErrorMessage(), true);
    });
}

void MainComponent::showVisualizer()
{
    if (playerPresentation == PlayerPresentation::mini) restorePresentation();
    setWorkspaceMode (WorkspaceMode::listening);
    closeDrawers();
    musicLibraryPanel.showPlayer();
    setListeningView (ListeningView::visualizer);
    resized();
}

void MainComponent::setListeningView (ListeningView view)
{
    if (listeningView == view) return;
    listeningView = view;
    controller.rememberListeningView (view);
    revealPlayerControls (false);
    updateLyricsControls();
    resized();
    if (view != ListeningView::deck && listeningViewButtons[0].isShowing()) listeningViewButtons[0].grabKeyboardFocus();
}

void MainComponent::setSettingsSection (SettingsSection section)
{
    if (settingsSection == section) return;
    controller.stopCalibrationTestSignal();
    settingsSection = section;
    updateLyricsControls();
    resized();
}

void MainComponent::setEffectsBrowserOpen (bool open)
{
    if (effectsBrowserOpen == open || (open && controller.isSystemPlaybackActive())) return;
    effectsBrowserOpen = open;
    if (open) setQueueOpen (false, false);
    revealPlayerControls (false);
    resized();
    if (open && pluginFilters.search.isShowing()) pluginFilters.search.grabKeyboardFocus();
    if (! open)
    {
        if (effectsBrowserOpenButton.isShowing()) effectsBrowserOpenButton.grabKeyboardFocus();
        else effectRackViewport.focusAddButton();
    }
}

void MainComponent::revealPlayerControls (bool updateLayout)
{
    lastPlayerInteraction = juce::Time::getMillisecondCounterHiRes();
    if (! controlsVisible) { controlsVisible = true; if (updateLayout) resized(); }
}

void MainComponent::mouseMove (const juce::MouseEvent& event)
{
    revealPlayerControls();
    if (! queueOpen) return;
    const auto p = event.getEventRelativeTo (&playlistTable).getPosition();
    const int row = playlistTable.getLocalBounds().contains (p) ? playlistTable.getRowContainingPosition (p.x, p.y) : -1;
    if (row == hoveredQueueRow) return;
    if (hoveredQueueRow >= 0) playlistTable.repaintRow (hoveredQueueRow);
    hoveredQueueRow = row;
    if (row >= 0) playlistTable.repaintRow (row);
}

void MainComponent::mouseDown (const juce::MouseEvent& event)
{
    // Embedded controls can open the queue synchronously during the same mouse-up.
    dismissQueueOnRelease = queueOpen && ! isQueueTarget (event.originalComponent);
    revealPlayerControls();
}

void MainComponent::setMiniPinned (bool pinned)
{
    pinPlayerButton.setToggleState (pinned, juce::dontSendNotification);
    pinPlayerButton.setTooltip (pinned ? "Stop keeping mini player on top" : "Keep mini player above other windows");
}

void MainComponent::setLyricsOpen (bool open)
{
    if (lyricsOpen == open) return;
    lyricsOpen = open;
    updateLyricsControls();
    resized();
    if (! open && lyricsToggleButton.isShowing()) lyricsToggleButton.grabKeyboardFocus();
}

void MainComponent::updateLyricsControls()
{
    const auto ready = restoreStatus != RestoreStatus::loading;
    lyricsView.setSeekEnabled (canSeekLyrics());
    const auto focusedArtwork = activeLayoutState.listeningView == ListeningView::artwork
        && (activeSkinLayoutEntry == SkinLayoutEntry::listening || activeSkinLayoutEntry == SkinLayoutEntry::immersive);
    albumArtwork.setDarkAppearance (activeLayoutState.darkAppearance);
    albumArtwork.setArtworkStyle (focusedArtwork ? activeLayoutState.artworkStyle : ArtworkStyle::cover,
                                  focusedArtwork ? controller.getArtworkPresentation() : ArtworkPresentation {});
    artworkActionsButton.setEnabled (ready && focusedArtwork);
    lyricsView.setDescription (playerPresentation == PlayerPresentation::mini
        ? "Open the full lyrics view."
        : "Use arrow keys to browse lyrics, Enter to seek, and Home to follow playback.");
    listeningViewButtons[0].setButtonText (activeLayoutState.listeningView == ListeningView::deck ? "Deck" : "Player");
    listeningViewButtons[0].setTooltip (activeLayoutState.listeningView == ListeningView::deck ? "Listening view: Deck" : "Return to player");
    for (size_t n = 0; n < listeningViewButtons.size(); ++n)
        listeningViewButtons[n].setToggleState (activeLayoutState.listeningView == static_cast<ListeningView> (n), juce::dontSendNotification);
    for (size_t n = 0; n < settingsSectionButtons.size(); ++n)
        settingsSectionButtons[n].setToggleState (activeLayoutState.settingsSection == static_cast<SettingsSection> (n), juce::dontSendNotification);
    lyricsToggleButton.setToggleState (lyricsOpen, juce::dontSendNotification);
    lyricsToggleButton.setTooltip (lyricsOpen ? "Hide lyrics" : "Show lyrics");
    lyricsToggleButton.setEnabled (ready);
    lyricsActionsButton.setEnabled (ready && lyricsTrack.has_value());
    lyricsFollowButton.setToggleState (lyricsView.isFollowing(), juce::dontSendNotification);
    lyricsFollowButton.setEnabled (lyricsDocument && lyricsDocument->isSynced() && ! lyricsView.isFollowing());
    appearanceModeBox.setSelectedId (static_cast<int> (controller.getAppearanceMode()) + 1, juce::dontSendNotification);
    appearanceModeBox.setEnabled (ready);
    const auto accent = controller.getThemeAccentColour();
    auto presetId = static_cast<int> (accentPresets.size()) + 1;
    for (size_t index = 0; index < accentPresets.size(); ++index)
        if (accent.getARGB() == accentPresets[index].argb) presetId = static_cast<int> (index) + 1;
    themeAccentBox.setSelectedId (presetId, juce::dontSendNotification);
    themeAccentBox.setEnabled (ready);
    themeAccentCustomButton.setEnabled (ready);
    if (const auto session = skinManager.activeSession()) session->setAccentColour (accent);
    if (appliedSkinSession != nullptr) appliedSkinSession->setAccentColour (accent);
    if (onAppearanceChanged) onAppearanceChanged (controller.isDarkAppearance());
    appearanceButton.setEnabled (ready);
    appearanceButton.setToggleState (controller.isDarkAppearance(), juce::dontSendNotification);
    appearanceButton.setTooltip (controller.isDarkAppearance() ? "Switch to light appearance" : "Switch to dark appearance");
    fullscreenButton.setEnabled (ready && supportsPresentation (PlayerPresentation::immersive));
    miniButton.setEnabled (ready && supportsPresentation (PlayerPresentation::mini));
    pinPlayerButton.setEnabled (playerPresentation == PlayerPresentation::mini);
    miniOptionsButton.setEnabled (ready && playerPresentation == PlayerPresentation::mini);
}

bool MainComponent::canSeekLyrics() const
{
    if (restoreStatus == RestoreStatus::loading || ! lyricsTrack || ! lyricsDocument || ! lyricsDocument->isSynced()) return false;
    if (! controller.isLiveInputSelected())
        return controller.getLengthInSeconds() > 0 && lyricsTrack->id == controller.getLoadedTrackId();
    const auto media = systemNowPlayingService.snapshot();
    return controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID
        && media->availabilityResolved && media->hasMedia() && media->canSeek
        && lyricsTrack->fileIdentity == "system:" + media->identity;
}

double MainComponent::systemPlaybackPosition (const SystemNowPlayingSnapshot& media)
{
    const auto now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    const auto position = media.positionAt (now);
    const auto seekAge = now - pendingSystemSeekStarted;
    const auto pendingPosition = pendingSystemSeekPosition + seekAge * media.playbackRate;
    if (pendingSystemSeekIdentity != media.identity || media.error.isNotEmpty()
        || seekAge >= 2.5 || std::abs (position - pendingPosition) < 1.0)
        pendingSystemSeekIdentity.clear();
    return pendingSystemSeekIdentity.isNotEmpty()
        ? juce::jlimit (0.0, media.durationSeconds, pendingPosition) : position;
}

bool MainComponent::seekSystemPlayback (double seconds, const juce::String& expectedIdentity)
{
    const auto media = systemNowPlayingService.snapshot();
    if (! controller.isLiveInputSelected()
        || controller.getSelectedAudioInputId() != moonwake::live::systemAudioDeviceID
        || ! media->availabilityResolved || ! media->hasMedia() || ! media->canSeek
        || media->identity != expectedIdentity) return false;
    if (! systemNowPlayingService.seekTo (seconds, expectedIdentity))
    {
        showStatus ("System player seeking is unavailable.", true);
        return false;
    }
    pendingSystemSeekIdentity = media->identity;
    pendingSystemSeekPosition = juce::jlimit (0.0, media->durationSeconds, seconds);
    pendingSystemSeekStarted = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    return true;
}

MainComponent::LyricsPlaybackPosition MainComponent::lyricsPlaybackPosition (double offsetSeconds)
{
    if (! controller.isLiveInputSelected())
    {
        const auto* selected = controller.getPlaylist().getSelectedTrack();
        if (selected == nullptr) return {};
        const auto loaded = selected->id == controller.getLoadedTrackId();
        const auto duration = loaded ? controller.getLengthInSeconds() : selected->durationSeconds;
        return { selected->id, loaded
            ? std::optional<double> (controller.getCurrentPositionSeconds() + offsetSeconds) : std::nullopt,
            duration > 0 ? duration + offsetSeconds : 0.0 };
    }
    const auto media = systemNowPlayingService.snapshot();
    if (controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID
        && media->availabilityResolved && media->hasMedia())
        return { "system:" + media->identity, systemPlaybackPosition (*media) + offsetSeconds,
                 media->durationSeconds > 0 ? media->durationSeconds + offsetSeconds : 0.0 };
    return {};
}

void MainComponent::refreshLyricsTrack()
{
    if (! lyricsService) return;
    const auto* track = controller.isLiveInputSelected() ? nullptr : controller.getPlaylist().getSelectedTrack();
    const auto systemMedia = systemNowPlayingService.snapshot();
    const auto systemAudio = controller.isLiveInputSelected()
        && controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID;
    const auto pending = systemAudio && ! systemMedia->availabilityResolved;
    const auto hasSystemMedia = systemAudio && ! pending && systemMedia->hasMedia();
    if (! pending)
    {
        nowPlayingArtistLabel.setText (hasSystemMedia ? systemMedia->artist : track ? (track->artistNames().isEmpty() ? juce::String ("Unknown artist") : track->artistNames().joinIntoString (", ")) : controller.isLiveInputSelected() ? juce::String ("Live input") : juce::String {},
                                       juce::dontSendNotification);
        nowPlayingAlbumLabel.setText (hasSystemMedia ? systemMedia->album : track ? (track->album.isEmpty() ? juce::String ("Unknown album") : track->album)
            + (track->year > 0 ? juce::String::fromUTF8 (" · ") + juce::String (track->year) : juce::String {})
            : juce::String {}, juce::dontSendNotification);
        const auto album = hasSystemMedia ? systemMedia->album : track ? track->album : juce::String {};
        albumArtwork.setCredits (album, nowPlayingArtistLabel.getText());
    }

    nowPlayingFavourite.setEnabled (track && track->libraryId.isNotEmpty());
    nowPlayingFavourite.setToggleState (track && controller.getLibrary().isFavourite (track->libraryId), juce::dontSendNotification);
    nowPlayingFavourite.setTooltip (nowPlayingFavourite.getToggleState() ? "Remove from favourites" : "Add to favourites");
    std::optional<TrackItem> systemTrack;
    const auto* sourceTrack = track;
    if (hasSystemMedia)
    {
        systemTrack.emplace();
        systemTrack->id = systemTrack->fileIdentity = "system:" + systemMedia->identity;
        systemTrack->title = systemMedia->title;
        systemTrack->artist = systemMedia->artist;
        systemTrack->album = systemMedia->album;
        systemTrack->durationSeconds = systemMedia->durationSeconds;
        sourceTrack = &*systemTrack;
    }
    if (sourceTrack == nullptr)
        lyricsView.setStatus (pending ? "Finding source player" : "Lyrics",
            pending ? "Waiting for the current song." : systemAudio ? "Play a song in your source player."
            : controller.isLiveInputSelected() ? "This input does not provide song information."
            : "Choose a song to get started.");
    const auto signature = sourceTrack ? LyricsService::trackKey (*sourceTrack) + "|" + sourceTrack->file.getFullPathName()
        + "|" + sourceTrack->title + "|" + sourceTrack->artist + "|" + sourceTrack->album
        + "|" + (hasSystemMedia ? controller.musicSources().externalLyricsKey() : lyricsDependency)
        + "|" + juce::String (controller.musicSources().lyricsDuration (*sourceTrack), 3) + "|" + juce::String (sourceTrack->fileModifiedAtMs) : juce::String {};
    if (signature == lyricsTrackSignature)
    {
        // A cached song can move into a new queue entry while retaining the same lyric identity.
        if (sourceTrack != nullptr)
        {
            if (lyricsTrack && lyricsTrack->id != sourceTrack->id && lyricsDocument)
            {
                const auto playback = lyricsPlaybackPosition (lyricsOffsetSeconds);
                lyricsView.setDocument (lyricsDocument, sourceTrack->id, playback.seconds.value_or (lyricsOffsetSeconds), playback.endSeconds);
            }
            lyricsTrack = *sourceTrack;
        }
        lyricsView.setSeekEnabled (canSeekLyrics());
        return;
    }
    lyricsTrackSignature = signature;
    lyricsService->cancel();
    lyricsLoading = false;
    ++lyricsOffsetRevision;
    lyricsOffsetSeconds = 0;
    lyricsDocument.reset();
    lyricsView.setDocument ({});
    if (sourceTrack)
    {
        lyricsTrack = *sourceTrack;
        reloadLyrics();
    }
    else
    {
        lyricsTrack.reset();
    }
    updateLyricsControls();
}

void MainComponent::reloadLyrics (bool refreshOnline)
{
    if (! lyricsTrack || lyricsPlaybackPosition().trackId != lyricsTrack->id) return;
    lyricsLoading = true;
    lyricsView.setStatus ("Finding lyrics", {});
    const auto key = LyricsService::trackKey (*lyricsTrack);
    auto completion = [safe = juce::Component::SafePointer<MainComponent> (this), key, revision = lyricsOffsetRevision]
        (LyricsLoadResult result) { if (safe) safe->applyLyricsResult (key, std::move (result), revision); };
    if (controller.isLiveInputSelected() && controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID)
        controller.musicSources().loadExternalLyrics (*lyricsService, *lyricsTrack, std::move (completion), refreshOnline);
    else
        controller.musicSources().loadLyrics (*lyricsService, *lyricsTrack, std::move (completion), refreshOnline);
}

void MainComponent::applyLyricsResult (const juce::String& key, LyricsLoadResult result, uint64_t offsetRevision)
{
    const auto playback = lyricsPlaybackPosition();
    if (! lyricsTrack || key != LyricsService::trackKey (*lyricsTrack) || playback.trackId != lyricsTrack->id) return;
    lyricsLoading = false;
    if (lyricsOffsetRevision == offsetRevision) lyricsOffsetSeconds = result.offsetSeconds;
    lyricsDocument.reset();
    if (result.state == LyricsLoadResult::State::ready)
    {
        if (result.error.isNotEmpty()) showStatus (result.error, true);
        lyricsDocument = std::make_shared<const LyricsDocument> (std::move (result.document));
        lyricsView.setStatus (lyricsDocument->instrumental ? "Instrumental" : "Lyrics",
            lyricsDocument->instrumental ? "This recording has no vocals." : juce::String {});
        lyricsView.setDocument (lyricsDocument, playback.trackId, playback.seconds.value_or (0.0) + lyricsOffsetSeconds,
                               playback.endSeconds > 0 ? playback.endSeconds + lyricsOffsetSeconds : 0.0);
    }
    else
    {
        lyricsView.setDocument ({});
        lyricsView.setStatus (result.state == LyricsLoadResult::State::notFound ? "No lyrics found" : "Lyrics unavailable",
            result.error.isNotEmpty() ? result.error : "Use Lyrics options to search online or import an LRC file.");
    }
    updateLyricsControls();
}

LyricsService::LoadCallback MainComponent::lyricsActionCallback (const TrackItem& track)
{
    return [safe = juce::Component::SafePointer<MainComponent> (this), key = LyricsService::trackKey (track),
            revision = lyricsOffsetRevision] (LyricsLoadResult result)
    {
        if (! safe) return;
        const auto current = safe->lyricsTrack && key == LyricsService::trackKey (*safe->lyricsTrack)
            && safe->lyricsPlaybackPosition().trackId == safe->lyricsTrack->id;
        if (current) safe->lyricsLoading = false;
        if (result.error.isNotEmpty() && (result.state != LyricsLoadResult::State::ready || safe->lyricsDocument || ! current))
        {
            if (current && ! safe->lyricsDocument)
                safe->lyricsView.setStatus ("Lyrics unavailable", result.error);
            if (! current || safe->lyricsDocument || ! safe->lyricsView.isShowing())
                safe->showStatus (result.error, true);
            if (current) safe->updateLyricsControls();
            return;
        }
        safe->applyLyricsResult (key, std::move (result), revision);
    };
}

void MainComponent::chooseLyricsFile (TrackItem track)
{
    lyricsFileChooser = std::make_unique<juce::FileChooser> ("Import lyrics", track.file.getParentDirectory(), "*.lrc;*.txt");
    lyricsFileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<MainComponent> (this), track] (const auto& chooser)
        {
            if (safe && chooser.getResult() != juce::File {})
                safe->lyricsService->importFile (track, chooser.getResult(), safe->lyricsActionCallback (track));
        });
}

void MainComponent::searchLyrics (TrackItem track)
{
    const auto key = LyricsService::trackKey (track);
    if (! lyricsTrack || key != LyricsService::trackKey (*lyricsTrack)
        || lyricsPlaybackPosition().trackId != lyricsTrack->id) return;
    lyricsLoading = false;
    if (! lyricsDocument) lyricsView.setStatus ("Searching online", {});
    lyricsService->search (track, {},
        [safe = juce::Component::SafePointer<MainComponent> (this), track, key] (LyricsSearchResponse response)
        {
            if (! safe || ! safe->lyricsTrack || key != LyricsService::trackKey (*safe->lyricsTrack)
                || safe->lyricsPlaybackPosition().trackId != safe->lyricsTrack->id) return;
            if (response.error.isNotEmpty())
            {
                if (! safe->lyricsDocument) safe->lyricsView.setStatus ("Search unavailable", response.error);
                if (safe->lyricsDocument || ! safe->lyricsView.isShowing()) safe->showStatus (response.error, true);
                return;
            }
            if (response.results.empty())
            {
                if (! safe->lyricsDocument) safe->lyricsView.setStatus ("No lyrics found", "Import an LRC file from Lyrics options.");
                else if (safe->lyricsView.isShowing())
                {
                    juce::PopupMenu menu;
                    menu.setLookAndFeel (&safe->lyricsActionsButton.getLookAndFeel());
                    menu.addItem (1, "No matching recordings", false);
                    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&safe->lyricsActionsButton));
                }
                return;
            }
            if (! safe->lyricsDocument) safe->lyricsView.setStatus ("Choose a recording", "Select a matching result, or import an LRC file.");
            juce::PopupMenu menu;
            menu.setLookAndFeel (&safe->lyricsActionsButton.getLookAndFeel());
            for (size_t index = 0; index < response.results.size(); ++index)
            {
                const auto& candidate = response.results[index];
                const auto seconds = juce::roundToInt (candidate.durationSeconds);
                auto caption = candidate.title + juce::String::fromUTF8 (" — ") + candidate.artist + "  (" + juce::String (seconds / 60)
                    + ":" + juce::String (seconds % 60).paddedLeft ('0', 2) + ")";
                if (candidate.document.instrumental) caption += juce::String::fromUTF8 (" · Instrumental");
                else if (! candidate.document.isSynced()) caption += juce::String::fromUTF8 (" · Plain text");
                menu.addItem (static_cast<int> (index + 1), caption);
            }
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&safe->lyricsActionsButton),
                [safe, track, candidates = std::move (response.results)] (int choice) mutable
                {
                    if (safe && juce::isPositiveAndBelow (choice - 1, static_cast<int> (candidates.size())))
                        safe->lyricsService->chooseResult (track, std::move (candidates[static_cast<size_t> (choice - 1)]),
                                                           safe->lyricsActionCallback (track));
                });
        });
}

void MainComponent::changeLyricsOffset (TrackItem track, double seconds)
{
    const auto key = LyricsService::trackKey (track);
    const auto current = lyricsTrack && key == LyricsService::trackKey (*lyricsTrack);
    const auto previous = lyricsOffsetSeconds;
    const auto revision = current ? ++lyricsOffsetRevision : lyricsOffsetRevision;
    if (current)
    {
        lyricsOffsetSeconds = seconds;
        const auto playback = lyricsPlaybackPosition (seconds);
        if (playback.seconds) lyricsView.setPlaybackPosition (*playback.seconds, playback.trackId, playback.endSeconds);
    }
    lyricsService->setTimingOffset (track, seconds,
        [safe = juce::Component::SafePointer<MainComponent> (this), key, previous, revision] (juce::Result result)
        {
            if (! safe || result.wasOk()) return;
            safe->showStatus (result.getErrorMessage(), true);
            if (safe->lyricsOffsetRevision == revision && safe->lyricsTrack && key == LyricsService::trackKey (*safe->lyricsTrack))
                safe->lyricsOffsetSeconds = previous;
        });
}

namespace
{
enum SpeedAction { linkSpeed = 30, resetSpeed, slowRpm, fastRpm, lockSpeed, trimFirst };

juce::String deckName (SourceDeck deck)
{
    return deck == SourceDeck::vinyl ? "Vinyl" : "Tape";
}

class SpeedTrimItem final : public juce::PopupMenu::CustomComponent
{
public:
    SpeedTrimItem (juce::Component& anchor, SourceDeck deck, float percent, std::function<void (float)> publish)
        : CustomComponent (false), title (deck == SourceDeck::vinyl ? "Pitch trim" : "Tape speed")
    {
        setTitle (title);
        anchor.getLookAndFeel().getIdealPopupMenuItemSize (title + "   -8.00%", false, 0, labelWidth, rowHeight);
        addAndMakeVisible (knob);
        knob.applySkin (anchor, SkinRenderTarget::textButton, {}, {}, {});
        knob.setValue (percent);
        knob.onChange = [this, change = std::move (publish)] (double value)
        {
            change (static_cast<float> (value));
            repaint();
        };
    }
    void getIdealSize (int& width, int& height) override
    {
        width = labelWidth + dialWidth;
        height = juce::jmax (rowHeight, dialWidth);
    }
    void resized() override { knob.setBounds (getLocalBounds().removeFromRight (dialWidth).reduced (2)); }
    void paint (juce::Graphics& g) override
    {
        getLookAndFeel().drawPopupMenuItem (g, getLocalBounds().withTrimmedRight (dialWidth), false, true,
            false, false, false, title + "   " + juce::String (knob.getValue(), 2) + "%", {}, nullptr, nullptr);
    }
private:
    static constexpr int dialWidth = 68;
    int labelWidth = 0, rowHeight = 0;
    juce::String title;
    ConsoleKnob knob { "Speed trim", -8, 8, 0, ConsoleKnob::Scale::bipolar, "%", 2, false };
};

void addSpeedOptions (juce::PopupMenu& menu, const SourceEffects& fx, SourceDeck deck, bool presets)
{
    menu.addItem (resetSpeed, "Reset speed");
    if (deck == SourceDeck::vinyl)
    {
        menu.addSeparator();
        menu.addItem (slowRpm, "33 1/3 RPM", true, ! fx.vinyl.fast);
        menu.addItem (fastRpm, "45 RPM", true, fx.vinyl.fast);
        menu.addItem (lockSpeed, "Lock RPM", true, fx.vinyl.locked);
    }
    if (! presets || (deck == SourceDeck::vinyl && fx.vinyl.locked)) return;
    const auto trim = fx.trim (deck);
    menu.addSeparator();
    for (int i = 0; i < 5; ++i)
    {
        const auto percent = (i - 2) * 4;
        menu.addItem (trimFirst + i, juce::String (percent > 0 ? "+" : "") + juce::String (percent) + "%",
                      true,
                      juce::approximatelyEqual (trim, static_cast<float> (percent)));
    }
}

SourceEffects changeSpeed (SourceEffects fx, SourceDeck deck, int action)
{
    if (action == linkSpeed) fx.toggle (deck);
    else if (action == resetSpeed) fx.reset (deck);
    else if (action == slowRpm || action == fastRpm) fx.vinyl.fast = action == fastRpm;
    else if (action == lockSpeed) fx.vinyl.locked = ! fx.vinyl.locked;
    else if (action >= trimFirst) fx.setTrim (deck, static_cast<float> ((action - trimFirst - 2) * 4));
    return fx;
}
}

void MainComponent::applySourceEffects (SourceEffects fx)
{
    controller.setSourceEffects (fx);
    updateSourceEffects();
}

void MainComponent::updateSourceEffects()
{
    const auto fx = controller.getSourceEffects();
    const bool available = controller.supportsSourceEffects();
    const bool used = controller.hasUsedSourceEffects();
    albumArtwork.setSourceEffects (fx, available);
    consoleMixer.refreshSourceEffects();
    const auto mounted = [this] (juce::Component& item)
    {
        return item.getParentComponent() && item.getParentComponent() != this;
    };
    const auto power = [&] (juce::TextButton& button, SourceDeck deck, bool show)
    {
        button.setVisible (show && mounted (button));
        if (! button.isVisible()) return;
        EqControls::setPower (button, fx.enabled);
        const auto title = (fx.enabled ? "Bypass " : "Enable ") + deckName (deck);
        if (button.getTitle() != title)
        {
            button.setTitle (title);
            button.setTooltip (title);
        }
    };
    const auto status = [&] (juce::TextButton& button, const juce::String& text, SourceDeck deck)
    {
        if (button.getButtonText() == text) return;
        button.setButtonText (text);
        button.setTitle (text);
        button.setTooltip ("Adjust " + deckName (deck) + " speed and playback");
    };

    sourceStatus.setVisible (used && available && mounted (sourceStatus));
    power (sourceBypass, fx.selected, used && available);
    const auto deck = artworkDeck (activeLayoutState.artworkStyle);
    const bool preview = ! available || ! fx.active (deck);
    const bool dock = sourceStatus.isVisible();
    artworkSourceStatus.setVisible (mounted (artworkSourceStatus) && (preview || ! dock));
    power (artworkSourceBypass, used ? fx.selected : deck, available && ! dock);
    if (! dock && ! artworkSourceStatus.isVisible()) return;
    const auto audible = deckName (fx.selected) + (fx.enabled
        ? " " + juce::String (fx.playbackRate(), 3) + juce::String::charToString (0xd7) : juce::String (" off"));
    if (dock)
    {
        status (sourceStatus, audible, fx.selected);
        sourceStatus.setAlpha (fx.enabled ? 1.f : .8f);
    }
    if (artworkSourceStatus.isVisible())
    {
        const auto visual = deckName (deck) + " preview";
        const auto text = ! preview ? "Audio  ·  " + audible
                        : ! dock && used && available ? visual + "  ·  " + audible
                                                     : visual + " only";
        status (artworkSourceStatus, text, deck);
    }
}

juce::PopupMenu MainComponent::sourceEffectsMenu (juce::Component& anchor, SourceDeck deck)
{
    const auto fx = controller.getSourceEffects();
    const bool available = controller.supportsSourceEffects();
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    menu.setLookAndFeel (&anchor.getLookAndFeel());
    menu.addItem (linkSpeed, ! available ? juce::String ("Visual preview only")
        : fx.active (deck) ? "Bypass " + deckName (deck) : "Use " + deckName (deck) + " for playback", available);
    if (&anchor == &sourceStatus)
    {
        menu.addSeparator();
        menu.addItem (1, "Vinyl", true, deck == SourceDeck::vinyl);
        menu.addItem (2, "Tape", true, deck == SourceDeck::tape);
    }
    menu.addSeparator();
    if (deck == SourceDeck::tape || ! fx.vinyl.locked)
    {
        auto item = std::make_unique<SpeedTrimItem> (anchor, deck, fx.trim (deck), [safe, deck] (float value)
        {
            if (! safe) return;
            auto current = safe->controller.getSourceEffects();
            current.setTrim (deck, value);
            safe->applySourceEffects (current);
        });
        menu.addCustomItem (3, std::move (item), nullptr, "Speed trim");
    }
    addSpeedOptions (menu, fx, deck, false);
    return menu;
}

void MainComponent::showSourceEffects (juce::Component& anchor)
{
    const auto fromArtwork = &anchor == &artworkSourceStatus;
    const auto deck = fromArtwork ? artworkDeck (controller.getArtworkStyle()) : controller.getSourceEffects().selected;
    sourceEffectsMenu (anchor, deck).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&anchor),
        [safe = juce::Component::SafePointer<MainComponent> (this), deck, fromArtwork] (int action)
        {
            if (! safe || action == 0) return;
            auto current = safe->controller.getSourceEffects();
            if (! fromArtwork && current.selected != deck) return;
            if (action == linkSpeed && ! safe->controller.supportsSourceEffects()) return;
            if (action == 1 || action == 2) current.selected = action == 1 ? SourceDeck::vinyl : SourceDeck::tape;
            else current = changeSpeed (current, deck, action);
            safe->applySourceEffects (current);
        });
}

void MainComponent::showArtworkActions()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&artworkActionsButton.getLookAndFeel());
    const auto style = controller.getArtworkStyle();
    auto presentation = controller.getArtworkPresentation();
    const auto systemSource = activeLayoutState.systemMediaAvailable;
    const auto machine = style == ArtworkStyle::tapeMachine
        && (! activeLayoutState.liveInput || systemSource);
    enum { queueAction = 20, shuffleAction, repeatAction, processingAction };
    const auto deck = artworkDeck (style);
    menu.addItem (1, "Cover", true, style == ArtworkStyle::cover);
    menu.addItem (2, "Vinyl", true, style == ArtworkStyle::vinyl);
    menu.addItem (3, "Tape Machine", true, style == ArtworkStyle::tapeMachine);
    menu.addSeparator();
    menu.addItem (5, "2D", true, ! presentation.threeDimensional);
    menu.addItem (6, "3D", true, presentation.threeDimensional);
    if (style != ArtworkStyle::cover)
    {
        menu.addSeparator();
        menu.addItem (7, "Show Cover", true, presentation.showCover);
        const auto fx = controller.getSourceEffects();
        const auto available = controller.supportsSourceEffects();
        const bool active = available && fx.active (deck);
        menu.addSeparator();
        const auto action = fx.enabled && ! active ? "Use " + deckName (deck) + " instead of " + deckName (fx.selected)
                                                   : juce::String ("Apply speed to playback");
        menu.addItem (linkSpeed, available ? action : "Speed is visual only for this source", available, active);
        juce::PopupMenu speed;
        addSpeedOptions (speed, fx, deck, true);
        menu.addSubMenu (deckName (deck) + " speed" + (active ? "" : " (visual only)"), speed);
    }
    if (style == ArtworkStyle::tapeMachine)
    {
        if (machine)
        {
            menu.addSeparator();
            if (! systemSource)
                menu.addItem (queueAction, queueOpen ? "Hide play queue" : "Show play queue", queueToggleButton.isEnabled());
            auto& shuffle = systemSource ? systemShuffleButton : shuffleButton;
            auto& repeat = systemSource ? systemRepeatButton : repeatButton;
            menu.addItem (shuffleAction, "Shuffle", shuffle.isEnabled(), shuffle.getToggleState());
            menu.addItem (repeatAction, repeat.getButtonText(), repeat.isEnabled(), repeat.getToggleState());
            if (systemSource)
                menu.addItem (processingAction, playPauseButton.getTooltip(), playPauseButton.isEnabled());
            menu.addSeparator();
        }
        juce::PopupMenu reference;
        for (size_t i = 0; i < vuReferenceLevelsDb.size(); ++i)
        {
            const auto db = vuReferenceLevelsDb[i];
            reference.addItem (10 + static_cast<int> (i), juce::String (db) + " dBFS", true, db == controller.getVuReferenceDb());
        }
        menu.addSubMenu ("0 VU", reference);
    }
    menu.addSeparator();
    menu.addItem (4, juce::String::fromUTF8 ("Video for Current Song…"));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&artworkActionsButton),
        [safe = juce::Component::SafePointer<MainComponent> (this), style, presentation, systemSource, deck] (int action) mutable
        {
            if (safe == nullptr || action == 0) return;
            if (action == 4) { safe->showVideoOptions(); return; }
            if (action >= linkSpeed)
            {
                if (safe->controller.getArtworkStyle() != style) return;
                if (action == linkSpeed && ! safe->controller.supportsSourceEffects()) return;
                safe->applySourceEffects (changeSpeed (safe->controller.getSourceEffects(), deck, action));
                return;
            }
            if (action >= queueAction)
            {
                if (systemSource != safe->activeLayoutState.systemMediaAvailable
                    || systemSource != safe->controller.isLiveInputSelected()) return;
                switch (action)
                {
                    case queueAction: safe->setQueueOpen (! safe->queueOpen); break;
                    case shuffleAction: (systemSource ? safe->systemShuffleButton : safe->shuffleButton).triggerClick(); break;
                    case repeatAction: (systemSource ? safe->systemRepeatButton : safe->repeatButton).triggerClick(); break;
                    case processingAction: safe->playPauseButton.triggerClick(); break;
                }
                return;
            }
            if (action >= 10)
            {
                safe->controller.setVuReferenceDb (vuReferenceLevelsDb[static_cast<size_t> (action - 10)]);
                safe->updateOutputView();
                return;
            }
            if (action >= 5)
            {
                if (action == 7) presentation.showCover = ! presentation.showCover;
                else presentation.threeDimensional = action == 6;
                safe->skinLayoutHost.animateNextContentChange();
                safe->controller.setArtworkPresentation (style, presentation);
            }
            else
                safe->controller.setArtworkStyle (action == 3 ? ArtworkStyle::tapeMachine
                    : action == 2 ? ArtworkStyle::vinyl : ArtworkStyle::cover);
            safe->resized();
        });
}

void MainComponent::showMiniOptions()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&miniOptionsButton.getLookAndFeel());
    menu.addItem (1, miniExpanded ? "Compact player" : "Expand artwork");
    menu.addItem (2, "Keep on top", true, pinPlayerButton.getToggleState());
    menu.addItem (3, "Dark appearance", true, controller.isDarkAppearance());
    menu.addSeparator();
    menu.addItem (4, "Open lyrics");
    menu.addItem (12, "Desktop Lyrics", true, desktopLyrics && desktopLyrics->preferences().open);
    menu.addItem (13, juce::String::fromUTF8 ("Desktop Lyrics Settings…"));
    menu.addItem (14, juce::String::fromUTF8 ("Song Transitions…"));
    menu.addItem (15, juce::String::fromUTF8 ("Associated Video…"));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&miniOptionsButton),
        [safe = juce::Component::SafePointer<MainComponent> (this)] (int action)
        {
            if (! safe) return;
            switch (action)
            {
                case 1: safe->miniExpandButton.triggerClick(); break;
                case 2: safe->pinPlayerButton.triggerClick(); break;
                case 3: safe->appearanceButton.triggerClick(); break;
                case 4: safe->lyricsView.onOpenDocument(); break;
                case 12: safe->toggleDesktopLyrics(); break;
                case 13: if (safe->desktopLyrics) safe->showLyricsSettings(); break;
                case 14: safe->showTransitionOptions(); break;
                case 15: safe->showVideoOptions(); break;
                default: break;
            }
        });
}

void MainComponent::showLyricsActions()
{
    if (! lyricsTrack) return;
    const auto track = *lyricsTrack;
    const auto offset = lyricsOffsetSeconds;
    const auto lookup = track.fileIdentity.startsWith ("system:")
        ? LyricsService::Lookup::externalMedia : LyricsService::Lookup::catalogue;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&lyricsActionsButton.getLookAndFeel());
    if (lyricsDocument && lyricsDocument->sourceLabel.isNotEmpty())
    {
        menu.addItem (99, lyricsDocument->sourceLabel, false);
        menu.addSeparator();
    }
    menu.addItem (9, "Show translation", true, lyricsService->isTranslationVisible());
    menu.addItem (10, "Show pronunciation", true, lyricsService->isRomanizationVisible());
    juce::PopupMenu blurMenu;
    const auto blur = lyricsService->getAppearance().blur;
    constexpr int firstBlur = 15;
    for (const auto& [level, name] : { std::pair { LyricsAppearance::Blur::off, "Off" },
                                       { LyricsAppearance::Blur::subtle, "Subtle" },
                                       { LyricsAppearance::Blur::standard, "Standard" },
                                       { LyricsAppearance::Blur::deep, "Deep" } })
        blurMenu.addItem (firstBlur + static_cast<int> (level), name, true, level == blur);
    menu.addSubMenu ("Background lyrics blur", blurMenu);
    menu.addItem (11, juce::String::fromUTF8 ("Lyrics Appearance…"));
    menu.addSeparator();
    const bool synced = lyricsDocument && lyricsDocument->isSynced();
    juce::PopupMenu timing;
    timing.addItem (5, "Show lyrics earlier (+0.25 s)", synced);
    timing.addItem (6, "Show lyrics later (-0.25 s)", synced);
    timing.addItem (7, "Reset timing", ! juce::exactlyEqual (offset, 0.0));
    menu.addSubMenu ("Timing  " + juce::String (offset, 2) + " s", timing, synced || ! juce::exactlyEqual (offset, 0.0));
    menu.addItem (1, juce::String::fromUTF8 ("Search LRCLIB…"));
    menu.addItem (2, juce::String::fromUTF8 ("Import LRC or text…"));
    menu.addItem (3, "Reload lyrics", ! lyricsLoading);
    menu.addItem (4, "Use automatic lyrics");
    menu.addItem (8, "Find online automatically", true, lyricsService->isOnlineLookupEnabled());
    menu.addSeparator();
    juce::PopupMenu desktopMenu;
    desktopMenu.addItem (12, "Show desktop lyrics", true, desktopLyrics && desktopLyrics->preferences().open);
    if (desktopLyrics && (desktopLyrics->preferences().locked || desktopLyrics->preferences().clickThrough))
        desktopMenu.addItem (14, "Unlock desktop lyrics");
    desktopMenu.addItem (13, juce::String::fromUTF8 ("Desktop Lyrics Settings…"));
    menu.addSubMenu ("Desktop Lyrics", desktopMenu, desktopLyrics != nullptr);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&lyricsActionsButton),
        [safe = juce::Component::SafePointer<MainComponent> (this), track, offset, lookup] (int action)
        {
            if (! safe) return;
            if (action >= firstBlur && action <= firstBlur + static_cast<int> (LyricsAppearance::Blur::deep))
            {
                safe->lyricsAppearancePanel.setBlur (static_cast<LyricsAppearance::Blur> (action - firstBlur));
                return;
            }
            switch (action)
            {
                case 12: safe->toggleDesktopLyrics(); break;
                case 13: if (safe->desktopLyrics) safe->showLyricsSettings(); break;
                case 14: safe->unlockDesktopLyrics(); break;
                case 11:
                    if (safe->playerPresentation == PlayerPresentation::mini) safe->restorePresentation();
                    safe->controller.stopCalibrationTestSignal();
                    safe->effectsDrawerOpen = false;
                    safe->settingsDrawerOpen = true;
                    safe->settingsSection = SettingsSection::lyrics;
                    safe->applyWorkspaceVisuals();
                    safe->resized();
                    safe->skinLayoutHost.revealComponent (safe->lyricsAppearancePanel.headingControl());
                    break;
                case 1: safe->searchLyrics (track); break;
                case 2: safe->chooseLyricsFile (track); break;
                case 3: safe->reloadLyrics (true); break;
                case 4:
                    safe->lyricsService->reset (track, [safe, track] (LyricsLoadResult result)
                    {
                        if (! safe) return;
                        if (result.error.isNotEmpty())
                            safe->lyricsActionCallback (track) (std::move (result));
                        else if (safe->lyricsTrack && LyricsService::trackKey (*safe->lyricsTrack) == LyricsService::trackKey (track))
                            safe->reloadLyrics();
                    }, lookup);
                    break;
                case 5: safe->changeLyricsOffset (track, offset + 0.25); break;
                case 6: safe->changeLyricsOffset (track, offset - 0.25); break;
                case 7: safe->changeLyricsOffset (track, 0.0); break;
                case 8:
                {
                    const auto result = safe->lyricsService->setOnlineLookupEnabled (! safe->lyricsService->isOnlineLookupEnabled());
                    safe->setStatusError (StatusFeedback::ErrorSource::lyricsPreferences, result.getErrorMessage());
                    if (result.wasOk()) safe->reloadLyrics();
                    break;
                }
                case 9:
                case 10:
                {
                    const auto result = action == 9
                        ? safe->lyricsService->setTranslationVisible (! safe->lyricsService->isTranslationVisible())
                        : safe->lyricsService->setRomanizationVisible (! safe->lyricsService->isRomanizationVisible());
                    safe->setStatusError (StatusFeedback::ErrorSource::lyricsPreferences, result.getErrorMessage());
                    if (result.wasOk())
                    {
                        safe->lyricsView.setAnnotationsVisible (safe->lyricsService->isTranslationVisible(),
                                                               safe->lyricsService->isRomanizationVisible());
                        safe->lyricsAppearancePanel.setAnnotationsVisible (safe->lyricsService->isTranslationVisible(),
                                                                          safe->lyricsService->isRomanizationVisible());
                    }
                    break;
                }
                default: break;
            }
        });
}

void MainComponent::darkModeSettingChanged()
{
    controller.setSystemDarkAppearance (juce::Desktop::getInstance().isDarkModeActive());
    updateTransportState();
    resized();
}

int MainComponent::panelTransitionDuration (bool entering) const
{
    const auto session = skinManager.activeSession();
    if (session == nullptr || session->animations().isReduceMotionEnabled()) return 0;
    if (const auto* duration = session->compiledSkin()->tokens.find<int64_t> (
            entering ? "durations.panelEnter" : "durations.panelExit"))
        return static_cast<int> (*duration);
    return entering ? 220 : 140;
}


void MainComponent::enableVisualizerWindows()
{
    visualizerWindows.setOpenAction ([this] (VisualiserPlot plot, std::optional<VisualiserOptions> options)
    {
        if (controller.isSystemPlaybackActive())
        {
            showStatus ("Analysis is unavailable during system playback.");
            return;
        }
        if (! options)
            for (const auto& panel : visualizerView.panels())
                if (panel.plot == plot) { options = panel.options; break; }
        const auto session = skinManager.sessionForListeningView (SkinLayoutEntry::listening, ListeningView::visualizer);
        if (session) visualizerWindows.open ({ makeVisualiserPanel (plot, options.value_or (VisualiserOptions {})), {} },
                                             session, layoutState());
    });
}

void MainComponent::showVisualizerWindowsMenu()
{
    auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu, create;
    menu.setLookAndFeel (&visualizerTools.getLookAndFeel());
    for (auto plot : visualiserPlots)
        create.addItem (visualiserPlotTitles[static_cast<size_t> (plot)], [safe, plot]
            { if (safe) safe->visualizerWindows.requestOpen (plot); });
    menu.addSubMenu ("New window", create);
    const auto records = visualizerWindows.records();
    if (! records.empty()) menu.addSeparator();
    std::array<int, visualiserPlots.size()> totals {}, ordinals {};
    for (const auto& record : records) ++totals[static_cast<size_t> (record.panel.plot)];
    for (const auto& record : records)
    {
        const auto plot = static_cast<size_t> (record.panel.plot);
        auto title = juce::String (visualiserPlotTitles[plot]);
        if (totals[plot] > 1) title += " " + juce::String (++ordinals[plot]);
        juce::PopupMenu item;
        item.addItem ("Open", true, visualizerWindows.isOpen (record.panel.id), [safe, record]
        {
            if (! safe || safe->controller.isSystemPlaybackActive()) return;
            const auto session = safe->skinManager.sessionForListeningView (SkinLayoutEntry::listening, ListeningView::visualizer);
            if (session) safe->visualizerWindows.open (record, session, safe->layoutState());
        });
        item.addItem ("Remove saved window", [safe, id = record.panel.id]
            { if (safe) safe->visualizerWindows.forget (id); });
        menu.addSubMenu (title, item);
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (visualizerView.toolbar()));
}
