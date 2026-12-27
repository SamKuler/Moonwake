#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

#include "app/NowPlayingCoordinator.h"
#include "app/SystemNowPlayingService.h"
#include "app/PlayerController.h"
#include "app/AutoSaveScheduler.h"
#include "library/LibraryFilter.h"
#include "library/LibraryImportService.h"
#include "app/LibraryFileAccess.h"
#include "state/StateSaveService.h"
#include "state/StateRestoreService.h"
#include "AlbumArtworkComponent.h"
#include "CurrentArtwork.h"
#include "OutputStageComponent.h"
#include "OutputMixerComponent.h"
#include "ConsoleMixerComponent.h"
#include "ConsolePalette.h"
#include "SpeakerRoomComponent.h"
#include "ConsoleInspectorComponent.h"
#include "OutputCalibrationComponent.h"
#include "PresetControls.h"
#include "GlobalSearchPanel.h"
#include "ListeningHomePanel.h"
#include "LoudnessControls.h"
#include "LyricsComponent.h"
#include "DesktopLyricsWindow.h"
#include "app/DesktopIntegration.h"
#include "app/VideoAssociations.h"
#include "HelpPanel.h"
#include "state/SessionBackup.h"
#if JUCE_MAC
 #include "AssociatedVideoWindow.h"
#endif
#include "AudioVisualiserWindow.h"
#include "AudioVisualiserDashboard.h"
#include "AppTooltipWindow.h"
#include "PlayerPresentation.h"
#include "lyrics/LyricsService.h"
#include "SkinFallbackDiagnostic.h"
#include "SkinLayoutHost.h"
#include "StatusFeedback.h"
#include "NotificationLabel.h"
#include "UiValueAnimation.h"
#include "SkinEffectChainViewport.h"
#include "SkinTableListBox.h"
#include "SkinInputScope.h"
#include "skin/SkinManager.h"
#include "MusicLibraryPanel.h"
#include "OnlineMusicPanel.h"
#include "settings/MusicSourcesPanel.h"
#include "SmartPlaylistEditor.h"
#include "ui/settings/MusicDirectoriesPanel.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/PlaybackMetadataLabel.h"
#include "ui/SignalPathMenu.h"
#include "ui/SignalPath.h"
#include "ui/settings/AudioSettingsPanel.h"
#include "ui/settings/PluginSettingsPanel.h"
#include "ui/settings/SkinLibraryPanel.h"
#include "ui/settings/LyricsAppearancePanel.h"
#include "ui/settings/DailyListeningSettingsPanel.h"

#include <atomic>
#include <future>
#include <limits>
#include <memory>

class MainComponent final : public juce::Component,
                            public juce::DragAndDropContainer,
                            public juce::FileDragAndDropTarget,
                            private juce::TableListBoxModel,
                            private juce::MultiTimer,
                            private SkinManager::Listener,
                            private juce::DarkModeSettingListener
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void finishPresentationAnimations();
    [[nodiscard]] juce::Colour windowBackgroundColour() const;
    bool keyPressed (const juce::KeyPress& key) override;
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void importFilesAndFolders (const juce::Array<juce::File>&);
    void showVisualizer();
    void showVisualizerWindow (VisualiserPlot plot) { visualizerWindows.requestOpen (plot); }
    void showOnlineCatalogue();
    void showGlobalSearch();
    void showQuickSearch();
    void showMusicSources();
    void toggleDesktopLyrics();
    void unlockDesktopLyrics();
    void showLyricsSettings();
    void setInterfaceLanguage (I18n::Language);
    I18n::Language interfaceLanguage() const { return desktopIntegration->preferences().language; }
    void showSettings (SettingsSection section = SettingsSection::audio);
    bool isPlaybackActionEnabled (DesktopAction action) const;
    void performPlaybackAction (DesktopAction action) { performDesktopAction (action); }
   #if JUCE_MAC
    void chooseSessionBackup (bool importing, SessionBackup::Scope = SessionBackup::Scope::session);
   #endif
    void checkForUpdates();
    void copyAudioDiagnostics();
    void showHelp (std::optional<HelpTopics::Id> topic = {}, bool welcome = false);
    void exportDiagnostics();
    void checkSignalPath();
    juce::String selectedSystemPlayer() const { return systemNowPlayingService.selectedPlayer(); }
    void chooseSystemPlayer (const juce::String&);
    void showVideoOptions();
    void showTransitionOptions();
    void showStatus (const juce::String&, bool isError = false);
    void showFormattedStatus (StatusFeedback::Formatter, bool isError);
    void showExportedFile (const juce::File&);
    [[nodiscard]] bool supportsPresentation (PlayerPresentation) const;
    [[nodiscard]] PlayerWindowSizing windowSizing (PlayerPresentation) const;
    [[nodiscard]] bool usesIntegratedTitleBar() const;
    [[nodiscard]] bool canChangePresentation() const;
    void setPlayerPresentation (PlayerPresentation, juce::Rectangle<int> contentBounds);
    [[nodiscard]] PlayerPresentation getPlayerPresentation() const noexcept { return playerPresentation; }
    void setMiniPinned (bool);
    [[nodiscard]] int panelTransitionDuration (bool entering) const;
    [[nodiscard]] juce::String panelTransitionEasing (bool entering) const;
    std::function<void (PlayerPresentation)> onPresentationRequested;
    std::function<PlayerPresentation()> presentationIntent;
    std::function<void (bool)> onPinRequested;
    std::function<void()> onRestoreRequested, onMiniSizeChanged;
    std::function<void (bool)> onAppearanceChanged;
private:
    uint64_t playerRequest = 0;
    friend class ConsoleMixerTests;
    friend class HelpPanelTests;
    friend class TranslationTests;
    friend class ListeningDiscoveryTests;
    void initialiseDiscovery();
    void refreshDiscovery();
    void closeQuickSearch();
    void layoutQuickSearch();
    MainComponent (std::unique_ptr<IAudioDeviceBackend>, std::unique_ptr<NowPlayingBridge>);
    class EffectSlotRow;
    void refreshConsole();
    void selectConsoleStrip (const ConsoleChannelId&, ConsoleMixerComponent::Section = ConsoleMixerComponent::Section::none);
    void openConsoleBrowser (const ConsoleChannelId&, int replaceSlot, juce::Component& anchor);
    void insertSelectedEffect (bool keepBrowserOpen);
    void updateInsertAction();

    void timerCallback (int timerID) override;
    void initialiseListeningControls();
    void refreshInterfaceText();
    void initialiseDailyListening();
    void updateDailyListening();
    void performDesktopAction (DesktopAction);
    void refreshDesktopSkin();
    juce::String currentVideoKey() const;
   #if JUCE_MAC
    std::optional<VideoAssociation> currentVideoAssociation (const juce::String& key) const;
    void performVideoAction (const juce::String& key, ConsoleMixerComponent::VideoAction);
    void updateVideo (bool reveal = false);
    juce::String automaticVideoOccurrence;
   #endif
    void darkModeSettingChanged() override;
    void refreshLyricsTrack();
    void updateLyricsPlayback();
    void updateLyricsControls();
    [[nodiscard]] bool canSeekLyrics() const;
    struct LyricsPlaybackPosition
    {
        juce::String trackId;
        std::optional<double> seconds;
        double endSeconds = 0.0;

        // LyricsDocument treats non-finite positions as having no active cue.
        double displaySeconds (double offset = 0.0) const
        {
            return seconds ? *seconds + offset : -std::numeric_limits<double>::infinity();
        }
    };
    LyricsPlaybackPosition lyricsPlaybackPosition (double offsetSeconds = 0.0);
    double systemPlaybackPosition (const SystemNowPlayingSnapshot&);
    bool seekSystemPlayback (double seconds, const juce::String& expectedIdentity);
    void requestPresentation (PlayerPresentation);
    void setLyricsOpen (bool);
    void setListeningView (ListeningView);
    void setSettingsSection (SettingsSection);
    void setEffectsBrowserOpen (bool);
    void revealPlayerControls (bool updateLayout = true);
    void restorePresentation();
    [[nodiscard]] SkinLayoutState layoutState() const;
    [[nodiscard]] bool isSystemMediaPending() const;
    void reloadLyrics (bool refreshOnline = false);
    void selectSystemLyricsSource (LyricsService::SystemSource);
    void applyLyricsResult (const juce::String& key, LyricsLoadResult, uint64_t offsetRevision);
    LyricsService::LoadCallback lyricsActionCallback (const TrackItem&);
    void showLyricsActions();
    void showMiniOptions();
    void showArtworkActions();
    void applyArtworkPresentation (ArtworkStyle, ArtworkPresentation);
    void showSourceEffects (juce::Component&);
    SignalPath::Inputs signalInputs (const PlayerViewState&);
    void showSignalPath (juce::Component&);
    juce::PopupMenu signalResetMenu (juce::Component&);
    void appendDopActions (juce::PopupMenu&, juce::Component&, const PlayerViewState&, const TrackItem*);
    void confirmDop (juce::Component&, const DopOutput::Device&, const juce::String& trackId);
    DopOutput::Progress pollDop (PlayerViewState&);
    void reportDopAction (juce::String);
    juce::String dopTrackId, dopDeviceName;
    juce::PopupMenu sourceEffectsMenu (juce::Component&);
    void applySourceEffects (SourceEffects);
    void updateSourceEffects();
    void chooseLyricsFile (TrackItem);
    void searchLyrics (TrackItem);
    void changeLyricsOffset (TrackItem, double seconds);
    void skinChanged() override;
    int getNumRows() override;
    void paintRowBackground (juce::Graphics& g, int rowNumber, int width, int height, bool rowIsSelected) override;
    void paintCell (juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool rowIsSelected) override;
    juce::String getCellTooltip (int rowNumber, int columnId) override;
    void selectedRowsChanged (int lastRowSelected) override;
    void updateQueueSelectionActions();
    void cellDoubleClicked (int row, int column, const juce::MouseEvent&) override;
    void cellClicked (int row, int column, const juce::MouseEvent&) override;
    void returnKeyPressed (int row) override;
    void deleteKeyPressed (int) override;
    void removeQueueSelection();
    std::vector<TrackItem> selectedQueueTracks() const;
    void playQueueRow (int row);
    const PlaybackQueueEntry* queueEntryAtRow (int row) const;
    int queueSourceIndex (int row) const;
    bool canMoveQueueSelection (int direction) const;
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;

    void chooseFiles();
    void choosePlaylistImport();
    void choosePlaylistExport (std::vector<TrackItem>, int format = 0);
    std::unique_ptr<juce::Component> playlistReview;
    void chooseTrackRelocation (juce::String);
    void choosePlaylistArtwork (juce::String);
    void setQueueOpen (bool, bool updateLayout = true);
    bool isQueueTarget (const juce::Component*) const;
    void repaintPlaybackIndicators();
    void startLibraryImport (juce::Array<juce::File>,
                             LibraryImportService::InputPurpose = LibraryImportService::InputPurpose::library);
    void setLibraryImportRunning (bool);
    void choosePluginDirectory();
    void chooseSkinArchive();
    void chooseDeveloperSkinDirectory();
    void refreshPlaylist();
    void updateEmptyQueueState();
    [[nodiscard]] bool hasLibraryPages() const;
    void refreshPlugins();
    void refreshPluginLabels();
    void refreshEffects();
    void refreshChangedEffects();
    void layoutEffects (bool animationFrame = false);
    void refreshEffectScopes();
    void updateTransportState();
    void updateOutputView();
    void updateOutputResetButton();
    void refreshPresetControls();
    [[nodiscard]] bool canInsertEffect() const;
    juce::Result handlePresetAction (PlayerController::PresetKind, PresetControls::Action,
                                    const juce::String& id, const juce::String& name);
    void choosePresetFile (PlayerController::PresetKind, const juce::String& id, bool importing);
    [[nodiscard]] bool shouldDeferTransportCommands() const;
    void dispatchQueuedTransportCommands();
    void handleRemoteTransportCommand (const RemoteTransportCommand&);
    bool performPlayCommand (bool toggle);
    void openPluginEditor (int effectIndex);
    void removeEffect (int effectIndex);
    void moveEffectFromDrag (int fromIndex, int yInRackContent);
    void closePluginEditors();
    void setWorkspaceMode (WorkspaceMode mode);
    void chooseMusicDirectory();
    void musicDirectoriesChanged (bool scanNow);
    void requestMusicDirectoryScan (bool automaticOnly);
    void startMusicDirectoryScan();
    void showSmartPlaylistEditor (const juce::String& id);
    void bindSkinComponents();
    void applyWorkspaceVisuals();
    void closeDrawers();
    void updateSkinLibraryFeedback (bool revealError = false);
    void updateStatus();
    void updateStatusVisibility();
    void setStatusError (StatusFeedback::ErrorSource, const juce::String&, StatusFeedback::Formatter = nullptr);
    void updateSkinPersistenceStateFromManager();
    void handleAutoSaveCompletion (uint64_t revision,
                                   bool saved,
                                   const juce::String& errorMessage);
    void enableVisualizerWindows();
    void showVisualizerWindowsMenu();
    void finishStateRestore (StateRestoreResult, bool skipPlugins);
    void setRestoreControlsEnabled (bool);
    [[nodiscard]] juce::File getStateDirectory() const;
    [[nodiscard]] juce::File getStateFile() const;
    [[nodiscard]] juce::File getPluginListFile() const;

   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
    LibraryFileAccess libraryFileAccess { getStateDirectory().getChildFile ("LibraryAccess.plist") };
    void rememberFileAccess (const juce::File&);
   #endif
    PlayerController controller;
    NowPlayingCoordinator nowPlayingCoordinator;
    SystemNowPlayingService systemNowPlayingService;
    std::shared_ptr<std::atomic_bool> remoteCommandLifetime;
    AutoSaveScheduler autoSaveScheduler;
    StateSaveService stateSaveService;
    StateRestoreService stateRestoreService;
    enum class RestoreStatus { loading, ready, failed };
    RestoreStatus restoreStatus = RestoreStatus::loading;
    std::vector<RemoteTransportCommand> queuedTransportCommands;
    LibraryFilter libraryFilter;
    std::vector<PlaybackQueueEntry> visibleQueue;
    int currentQueueRow = -1;
    std::tuple<uint64_t, uint64_t, uint64_t, juce::String> queueViewVersion;
    LibraryImportService libraryImportService;
    MusicDirectoryScanService musicDirectoryScanService;
    std::optional<bool> pendingMusicDirectoryScan;
    bool activeDirectoryScanAutomatic = true;
    double nextDirectoryScanAt = 0.0;
    juce::int64 smartPlaylistRefreshMinute = 0;
    SkinManager skinManager;
    SkinComponentBindings skinBindings;
    SkinRenderer skinRenderer;
    std::shared_ptr<SkinSession> appliedSkinSession;
    friend struct ConsolePalette;
    ConsolePalette consolePalette;
    JuceSkinAdapter skinAdapter;
    void performHelpAction (HelpPanel::Action);
    std::unique_ptr<HelpWindow> helpWindow, privacyWindow, licencesWindow;
    std::unique_ptr<juce::FileChooser> diagnosticsChooser;
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    std::unique_ptr<juce::FileChooser> sourceGuideChooser;
   #endif
    std::future<void> diagnosticsJob;
    bool diagnosticsBusy = false;
    AudioSettingsPanel audioSettingsPanel;
    LoudnessControls loudnessControls { controller };
    PluginSettingsPanel pluginSettingsPanel;
    MusicDirectoriesPanel musicDirectoriesPanel;
    SkinLibraryPanel skinLibraryPanel;
    LyricsAppearancePanel lyricsAppearancePanel { skinAdapter };
    MusicLibraryPanel musicLibraryPanel;
    ListeningHomePanel listeningHome { controller, skinAdapter };
    juce::TextButton homeButton { "Home" }, searchMusicButton { "Search" },
                     profilesButton { "Listening presets" };
    juce::ToggleButton radioButton { "Radio" };
    GlobalSearchPanel globalSearch { controller, skinAdapter };
    struct QuickSearchOverlay final : juce::Component
    {
        QuickSearchOverlay (PlayerController&, JuceSkinAdapter&);
        void paint (juce::Graphics&) override;
        void resized() override;
        void mouseDown (const juce::MouseEvent&) override;
        GlobalSearchPanel panel;
        juce::Component::SafePointer<juce::Component> previousFocus;
    } quickSearch { controller, skinAdapter };
    OnlineMusicPanel onlineMusicPanel { controller, skinAdapter };
    MusicSourcesPanel musicSourcesPanel { controller.musicSources(), skinAdapter, musicDirectoriesPanel };
    uint64_t sourceViewRevision = 0;
    juce::String contentTrackId, contentArtworkUrl, contentManualArtwork, artworkDependency, lyricsDependency;
    juce::File currentCoverFile;
    juce::Image currentCoverPreview;
    void refreshSourceContent (const TrackItem*, bool sourcesChanged);
    void updateDeckClock (const PlayerController::DisplayPlayback&);
    void prepareQueueArtwork (const PlayerController::DisplayPlayback&);
    std::unique_ptr<SmartPlaylistEditor> smartPlaylistEditor;
    bool hasAppliedSkinLayout = false;
   #if JUCE_MAC
    void promptForBackupPassword (bool importing, const juce::File&, SessionBackup::Scope);
    void runSessionBackup (bool importing, const juce::File&, const juce::String& password, SessionBackup::Scope);
    std::unique_ptr<juce::FileChooser> backupChooser;
    std::future<void> backupJob;
    bool backupBusy = false;
   #endif
    std::unique_ptr<juce::FileChooser> fileChooser;
    std::vector<std::unique_ptr<EffectSlotRow>> effectRows, floatingRows;
    ConsoleChannelId displayedEffectChannel, browserChannel;
    juce::Component::SafePointer<juce::Component> browserAnchor;
    int browserReplaceSlot = 0;
    std::vector<ConsoleChannelId> selectableChannels;
    juce::StringArray selectableChannelLabels;
    struct PendingLibraryImport
    {
        juce::Array<juce::File> files;
        juce::File playlistFile;
        juce::String collectionId;
        juce::String relocateTrackId;
        LibraryImportService::InputPurpose purpose = LibraryImportService::InputPurpose::library;
    };
    std::vector<PendingLibraryImport> pendingLibraryImports;
    juce::StringArray selectedQueueKeys;
    juce::String selectedQueueAnchorKey;
    StatusFeedback statusFeedback;

    juce::TextButton addFilesButton;
    SearchHistoryEditor librarySearchEditor;
    juce::TextButton librarySearchHistoryButton;
    juce::TextButton studioModeButton { workspaceDisplayName (WorkspaceMode::studio) };
    juce::TextButton listeningModeButton { workspaceDisplayName (WorkspaceMode::listening) };
    juce::TextButton settingsButton;
    juce::TextButton effectsButton { I18n::tr ("player.effects") };
    juce::TextButton effectsCloseButton { I18n::tr ("player.closeEffects") };
    juce::TextButton settingsCloseButton;
    juce::TextButton removeTrackButton;
    juce::TextButton clearPlaylistButton;
    juce::TextButton moveTrackUpButton;
    juce::TextButton moveTrackDownButton;
    juce::Label pluginFilterLabel;
    PluginFilterControls pluginFilters;
    juce::StringArray catalogPluginIdentifiers;
    juce::ComboBox pluginCombo;
    PluginCatalogList pluginChooser { &skinAdapter, "player.chooseAnEffect" };
    juce::Array<int> chooserPluginIds;
    juce::ComboBox effectScopeBox;
    juce::Label effectScopeLabel;
    std::vector<EffectScope> effectScopeChoices;
    struct MeterModeBox final : juce::ComboBox
    {
        explicit MeterModeBox (MainComponent& main) : owner (main) {}
        juce::PopupMenu menuForCurrentMode() const;
        void showPopup() override;
        MainComponent& owner;
    } meterModeBox { *this };
    juce::Slider vuReferenceSlider;
    juce::TextButton resetMeterButton { I18n::tr ("player.reset") };
    juce::TextButton addEffectButton { I18n::tr ("player.addEffect") };
    juce::TextButton clearEffectTailsButton;
    juce::TextButton bypassAllEffectsButton { I18n::tr ("player.bypassAll") };
    SkinEffectChainViewport effectRackViewport;
    juce::Component effectRackContent;
    juce::TextButton previousButton;
    juce::TextButton playPauseButton;
    juce::TextButton nextButton;
    juce::TextButton systemPreviousButton;
    juce::TextButton systemPlayPauseButton { I18n::tr ("player.playSourcePlayer") };
    juce::TextButton systemNextButton;
    juce::Slider systemSeekSlider;
    SignalPath::Link systemTimeLabel;
    juce::ToggleButton systemShuffleButton;
    juce::TextButton systemRepeatButton { I18n::tr ("player.repeatSourcePlayer") };
    juce::ToggleButton shuffleButton;
    juce::ComboBox repeatModeBox;
    juce::TextButton queueActionsButton;
    juce::TextButton queueBrowseLibraryButton;
    juce::TextButton queueToggleButton;
    juce::TextButton queueOpenButton;
    juce::TextButton repeatButton { I18n::tr ("player.repeatOff") };
    juce::ComboBox outputLayoutBox, monitoringBox;
    juce::Label mixLabel { {}, I18n::tr ("player.mix") }, monitorLabel { {}, I18n::tr ("player.speakers") };
    struct ConsoleViews final : juce::Component
    {
        void paint (juce::Graphics& g) override
        {
            if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
                skin->drawCustomComponent (g, *this, SkinRenderTarget::surface, {});
        }
    } consoleViews;
    std::optional<MonitorMode> lastMonitorMode;
    int lastMonitorCapacity = -1;
    bool lastMonitorBypass = false, lastHardwareInput = false;
    void requestMix (OutputLayout, MonitorMode);
    std::optional<RepeatMode> lastSyncedRepeatMode;
    std::optional<OutputLayout> lastSyncedOutputLayout;
    juce::Label titleLabel;
    juce::Label appEyebrowLabel;
    juce::Label nowPlayingEyebrowLabel;
    juce::Label queueTitleLabel;
    juce::Label queueCountLabel;
    juce::Label emptyQueueLabel;
    PlaybackMetadataLabel nowPlayingLabel;
    juce::Label trackMetaLabel;
    SignalPath::Link artworkMetaLabel;
    juce::Label effectsSummaryLabel;
    juce::Label settingsTitleLabel;
    juce::Label calibrationTitleLabel;
    juce::Label emptyRackLabel, effectsSystemPlaybackLabel, outputUnavailableLabel, visualizerUnavailableLabel;
    bool showingSystemPlayback = false;
    SignalPath::Link deviceStatusLabel;
    juce::TextButton sourceStatus, sourceBypass { I18n::tr ("player.off") }, artworkSourceStatus, artworkSourceBypass { I18n::tr ("player.off") };
    juce::Label volumeLabel;
    juce::Label volumeValueLabel;
    SignalPath::Link timeLabel;
    juce::Label liveSignalLabel, liveStatusLabel, liveOutputLabel;
    bool liveProcessing = false;
    OutputLayout liveOutputLayout = OutputLayout::stereo;
    int liveOutputChannels = 0;
    float liveSignalLevel = 0.0f;
    OutputStageComponent liveLevelMeter;
    SkinTableListBox playlistTable;
    juce::Label effectRackTitleLabel, outputTitleLabel, appearanceHeading, themeHeading, appearanceModeLabel;
    juce::ComboBox appearanceModeBox, themeAccentBox;
    juce::Label collectionLayoutLabel;
    juce::ComboBox collectionLayoutBox;
    juce::Label languageLabel;
    juce::ComboBox languageBox;
    juce::Label themeAccentLabel;
    juce::TextButton themeAccentCustomButton;
    std::unique_ptr<juce::DocumentWindow> themeColourWindow;
    void setThemeAccentColour (juce::Colour);
    void showThemeColourPicker();
    NotificationLabel statusLabel;
    std::function<void (const juce::String&)> copyStatusText = juce::SystemClipboard::copyTextToClipboard;
    struct StatusActionsButton final : juce::TextButton
    {
        explicit StatusActionsButton (MainComponent& parent) : TextButton (I18n::tr ("player.closeNotification")), owner (parent) {}
        void clicked (const juce::ModifierKeys&) override;
        MainComponent& owner;
    };
    StatusActionsButton statusActions { *this };
    UiValueAnimation statusFade;
    bool statusShowing = false;
    float statusOpacity = 0.0f;
    juce::Slider volumeSlider;
    juce::Slider seekSlider;
    bool seekGestureInProgress = false;
    juce::String seekGestureTrackId;
    bool systemSeekGestureInProgress = false;
    juce::String systemSeekIdentity, pendingSystemSeekIdentity;
    double pendingSystemSeekPosition = 0.0, pendingSystemSeekStarted = 0.0;
    AlbumArtworkComponent albumArtwork, transportArtwork;
    AlbumArtworkComponent lyricsAmbience { AlbumArtworkComponent::Display::ambience };
    CurrentArtwork currentArtwork;
    PlaybackMetadataLabel transportTitleLabel, transportArtistLabel;
    OutputStageComponent outputStage;
    OutputMixerComponent outputMixer;
    ConsoleMixerComponent consoleMixer { controller };
    SpeakerRoomComponent speakerRoom { consoleMixer };
    ConsoleInspectorComponent consoleInspector { controller };
    juce::TextButton addConsoleChannel, consoleRacks;
    juce::ComboBox effectsChannel;
    OutputCalibrationComponent outputCalibration;
    LyricsComponent lyricsView;
    std::unique_ptr<DesktopLyricsWindow> desktopLyrics;
    std::unique_ptr<DesktopIntegration> desktopIntegration;
    std::unique_ptr<DailyListeningSettingsPanel> dailySettings;
    std::optional<SettingsSection> pendingSettingsPage;
    PlayerViewState dailyListeningState;
    std::unique_ptr<VideoAssociations> videoAssociations;
   #if JUCE_MAC
    std::unique_ptr<AssociatedVideoWindow> associatedVideo;
   #endif
    std::unique_ptr<juce::FileChooser> videoChooser;
    AudioVisualiserFeed visualizerFeed { controller.getVisualiser(), &controller.getInputVisualiser(), &controller.getMonitorVisualiser() };
    AudioVisualiserToolbar visualizerTools { visualizerFeed, skinAdapter };
    AudioVisualiserDashboard visualizerView { visualizerFeed, skinAdapter, &visualizerTools };
    AudioVisualiserWindows visualizerWindows { visualizerFeed, skinRenderer };
    juce::TextButton lyricsToggleButton, lyricsActionsButton, lyricsFollowButton;
    juce::TextButton artworkActionsButton;
    juce::TextButton fullscreenButton, miniButton, restorePlayerButton, pinPlayerButton, appearanceButton;
    PlaybackMetadataLabel nowPlayingArtistLabel;
    juce::Label nowPlayingAlbumLabel, nowPlayingPositionLabel;
    SignalPath::Link nowPlayingFormatLabel;
    juce::String favouriteLibraryId, favouriteSessionIdentity;
    juce::ToggleButton nowPlayingFavourite;
    std::array<juce::TextButton, listeningViewNames.size()> listeningViewButtons;
    std::array<juce::TextButton, settingsSectionNames.size()> settingsSectionButtons;
    juce::TextButton miniExpandButton { I18n::tr ("player.expandArtwork") };
    juce::TextButton miniOptionsButton;
    juce::TextButton effectsBrowserOpenButton, effectsBrowserCloseButton;
    ListeningView listeningView = ListeningView::deck;
    SettingsSection settingsSection = SettingsSection::audio;
    bool effectsBrowserOpen = false, miniExpanded = false, controlsVisible = true;
    double lastPlayerInteraction = 0.0;
    juce::Component::SafePointer<juce::Component> focusBeforeMini;
    std::unique_ptr<LyricsService> lyricsService;
    std::unique_ptr<juce::FileChooser> lyricsFileChooser;
    std::optional<TrackItem> lyricsTrack;
    std::shared_ptr<const LyricsDocument> lyricsDocument;
    juce::String lyricsTrackSignature;
    double lyricsOffsetSeconds = 0.0;
    uint64_t lyricsOffsetRevision = 0;
    bool lyricsLoading = false, lyricsOpen = false;
    PlayerPresentation playerPresentation = PlayerPresentation::normal;
    bool changingPresentation = false;
    bool changingLanguage = false;
    PresetControls listeningPresetControls { "Listening setup" };
    PresetControls effectPresetControls { "Effect preset" };
    SkinFallbackDiagnostic skinFallbackDiagnostic;
    SkinLayoutHost skinLayoutHost;
    AppTooltipWindow tooltipWindow { *this };

    WorkspaceMode workspaceMode = WorkspaceMode::listening;
    bool queueOpen = false;
    bool dismissQueueOnRelease = false;
    int hoveredQueueRow = -1;
    bool indicatorPlaybackActive = false;
    bool effectsDrawerOpen = false;
    bool settingsDrawerOpen = false;
    SkinLayoutEntry activeSkinLayoutEntry = SkinLayoutEntry::listening;
    SkinLayoutState activeLayoutState;
    WorkspaceMode appliedWorkspaceMode = WorkspaceMode::listening;

    uint64_t lastEffectChainRevision = 0;
    bool pluginInsertionInProgress = false;
    bool refreshingPlaylist = false;

    SkinResolvedRowLayout effectRowLayout;
    int effectRowHeight = 1;
    int effectRowGap = 0;
    SkinInputScope inputScope { *this };
};
