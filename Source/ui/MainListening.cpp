#include "i18n/TranslationManager.h"
#include "MainComponent.h"
#include "ui/SkinMenu.h"
#include "ResetMenu.h"
#include "ConsoleKnob.h"
#include "EqControls.h"
#include "NowPlayingFormatDisplay.h"
#include "audio/LiveAudioCapture.h"
#include "app/ProductPaths.h"
#include "app/SystemTrackLyrics.h"

#include <cmath>

namespace
{
SourceDeck artworkDeck (ArtworkStyle style)
{
    return style == ArtworkStyle::tapeMachine ? SourceDeck::tape : SourceDeck::vinyl;
}

SourceDeck playbackDeck (const PlayerController& player)
{
    return player.hasUsedSourceEffects() ? player.getSourceEffects().selected
                                         : artworkDeck (player.getArtworkStyle());
}

struct AccentPreset { const char* name; juce::uint32 argb; };
constexpr std::array accentPresets {
    AccentPreset { "player.neutral", 0xff60646a }, AccentPreset { "player.blue", 0xff3878bd },
    AccentPreset { "player.teal", 0xff247f78 }, AccentPreset { "player.violet", 0xff8064b4 },
    AccentPreset { "player.rose", 0xffb75b7a }, AccentPreset { "player.amber", 0xffa56c2d }
};

juce::String accentPickerStyle (const juce::TextButton& button, const SkinSession& session,
                               juce::Rectangle<float> bounds, WorkspaceMode workspace, SkinLayoutState state)
{
    if (button.isVisible()) return button.getProperties().getWithDefault (JuceSkinAdapter::styleProperty, "default").toString();
    // Choosing Custom from a preset opens the picker before its button is mounted.
    const auto& layouts = session.compiledSkin()->layouts;
    if (const auto found = layouts.find (SkinLayoutEntry::settings); found != layouts.end())
    {
        state.settingsSection = SettingsSection::appearance;
        state.customAccent = true;
        const auto selected = found->second.select (bounds, 1.0f, workspace, state);
        if (const auto* node = selected.root.visibleComponent ("settings.appearance.accentCustom", state))
            return node->common.style;
    }
    return "default";
}

class ThemeColourPicker final : public juce::Component, private juce::ChangeListener
{
public:
    ThemeColourPicker (juce::Colour initial, juce::Colour background, JuceSkinAdapter& adapter, const juce::String& style,
                       std::function<void (juce::Colour)> onChange, std::function<void()> invalid)
        : skin (adapter), selector (juce::ColourSelector::showColourspace),
          changed (std::move (onChange)), invalidHex (std::move (invalid))
    {
        I18n::bind (*this, [this]
        {
            selector.setName (I18n::tr ("player.themeColorPicker"));
            hex.setName (I18n::tr ("player.themeColorHex"));
            hex.setTooltip (I18n::tr ("player.hexColorForExample60646A"));
        });
        selector.setColour (juce::ColourSelector::backgroundColourId, juce::Colours::transparentBlack);
        selector.setCurrentColour (initial, juce::dontSendNotification);
        selector.addChangeListener (this);
        addAndMakeVisible (selector);
        hex.setInputRestrictions (7, "#0123456789abcdefABCDEF");
        hex.setLookAndFeel (&adapter);
        addAndMakeVisible (hex);
        updateHex();
        hex.onTextChange = [this] { applyHex (false); };
        hex.onReturnKey = [this] { applyHex (true); };
        hex.onFocusLost = [this] { applyHex (true); };
        applySkin (background, style);
    }
    ~ThemeColourPicker() override
    {
        selector.removeChangeListener (this);
        hex.setLookAndFeel (nullptr);
    }
    void applySkin (juce::Colour background, const juce::String& style)
    {
        getProperties().set (JuceSkinAdapter::styleProperty, style);
        backdrop = skin.colourTokenFor (*this, SkinRenderTarget::textButton, "colors.accentPicker.background", background);
        swatchBorder = skin.colourTokenFor (*this, SkinRenderTarget::textButton, "colors.accentPicker.swatchBorder",
                                             juce::Colours::transparentBlack);
        skin.applySlotStyle (hex, *this, SkinRenderTarget::textButton, "picker.input");
        const auto width = metric ("width", 320, 240, 720);
        const auto height = metric ("height", 340, 280, 800);
        if (width != getWidth() || height != getHeight()) setSize (width, height);
        else resized();
        repaint();
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced (metric ("padding", 16, 0, 32));
        hex.setBounds (area.removeFromBottom (metric ("inputHeight", 32, 28, 56)));
        skin.configureTextEditor (hex);
        area.removeFromBottom (metric ("gap", 12, 0, 24));
        area.removeFromTop (4);
        swatch = area.removeFromTop (metric ("swatchHeight", 30, 22, 56)).reduced (4, 0);
        selector.setBounds (area);
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (backdrop);
        if (skin.hasSlotStyle (*this, SkinRenderTarget::textButton, "picker.surface"))
        {
            SkinRenderContext context;
            context.bounds = context.contentBounds = getLocalBounds().toFloat();
            skin.drawCustomSlot (g, *this, SkinRenderTarget::textButton, "picker.surface",
                                 SkinRenderTarget::surface, std::move (context));
        }
        const auto current = selector.getCurrentColour();
        g.setColour (current);
        g.fillRect (swatch);
        g.setColour (swatchBorder);
        g.drawRect (swatch, metric ("swatchBorderWidth", 1, 0, 6));
        g.setColour (SkinSession::readableTextColour (skin.colourTokenFor (*this, SkinRenderTarget::textButton,
            "colors.accentPicker.swatchText", current.contrasting()), current));
        g.setFont (juce::FontOptions (static_cast<float> (metric ("swatchTextSize", 14, 10, 20)), juce::Font::bold));
        g.drawText (current.toDisplayString (false), swatch, juce::Justification::centred);
    }
private:
    int metric (const char* name, float fallback, float low, float high) const
    {
        return juce::roundToInt (juce::jlimit (low, high, skin.metricTokenFor (
            *this, SkinRenderTarget::textButton, "metrics.accentPicker." + juce::String (name), fallback)));
    }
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
        repaint (swatch);
        if (changed) changed (selector.getCurrentColour());
    }
    JuceSkinAdapter& skin;
    juce::ColourSelector selector;
    juce::TextEditor hex;
    std::function<void (juce::Colour)> changed;
    std::function<void()> invalidHex;
    juce::Colour backdrop, swatchBorder;
    juce::Rectangle<int> swatch;
};

class ThemeColourWindow final : public juce::DocumentWindow
{
public:
    ThemeColourWindow (std::unique_ptr<juce::Component> content, juce::Colour background)
        : DocumentWindow ({}, background, closeButton)
    {
        I18n::bind (*this, [this] { setName (I18n::tr ("player.themeColor")); });
        setUsingNativeTitleBar (true);
        setContentOwned (content.release(), true);
        centreWithSize (getWidth(), getHeight());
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
        accentPickerStyle (themeAccentCustomButton, *appliedSkinSession, getLocalBounds().toFloat(), workspaceMode, activeLayoutState),
        [safe] (juce::Colour colour) { if (safe != nullptr) safe->setThemeAccentColour (colour); },
        [safe] { if (safe != nullptr) safe->showStatus (I18n::tr ("player.enterASixDigitColorSuchAs"), true); });
    themeColourWindow = std::make_unique<ThemeColourWindow> (std::move (picker), windowBackgroundColour());
}

void MainComponent::setInterfaceLanguage (I18n::Language language)
{
    const juce::ScopedValueSetter<bool> languageChange (changingLanguage, true);
    // JUCE changes the selected ID before asynchronously delivering onChange.
    // A language switch in between must not replace a queued choice with the
    // previous model value when the transport or settings page is refreshed.
    std::vector<std::pair<juce::ComboBox*, int>> selections;
    const auto remember = [&selections] (juce::ComboBox& box)
    {
        if (const auto id = box.getSelectedId(); id != 0) selections.emplace_back (&box, id);
    };
    for (auto* box : { &outputLayoutBox, &monitoringBox, &effectsChannel,
                       &appearanceModeBox, &themeAccentBox, &collectionLayoutBox })
        remember (*box);
    for (auto id : { "settings.playback.mode", "settings.desktop.lines", "settings.menuBar.caption",
                     "settings.loudness.mode", "settings.loudness.target" })
        if (auto* box = dynamic_cast<juce::ComboBox*> (skinBindings.find (id))) remember (*box);

    auto prefs = desktopIntegration->preferences();
    const auto previousLanguage = I18n::currentLanguage();
    languageBox.setSelectedId (static_cast<int> (language), juce::dontSendNotification);
    I18n::setLanguage (language);
    if (prefs.language != language || desktopIntegration->error().isNotEmpty())
    {
        prefs.language = language;
        desktopIntegration->change (prefs);
    }
    setStatusError (StatusFeedback::ErrorSource::desktopPreferences, desktopIntegration->error());
    if (previousLanguage == I18n::currentLanguage()) return;
    lastMonitorCapacity = -1;
    applyWorkspaceVisuals();
    refreshEffectScopes();
    refreshEffects();
    updateEmptyQueueState();
    updateTransportState();
    resized();
    for (const auto& [box, id] : selections)
        if (box->getSelectedId() != id && box->indexOfItemId (id) >= 0)
            box->setSelectedId (id, juce::dontSendNotification);
    repaint();
}

void MainComponent::initialiseListeningControls()
{
    juce::Desktop::getInstance().addDarkModeSettingListener (this);
    controller.setSystemDarkAppearance (juce::Desktop::getInstance().isDarkModeActive());
    appearanceModeBox.addItem (I18n::tr ("player.silver"), 1);
    appearanceModeBox.addItem (I18n::tr ("player.graphite"), 2);
    appearanceModeBox.addItem (I18n::tr ("player.followSystem"), 3);
    appearanceModeBox.onChange = [this]
    {
        controller.setAppearanceMode (static_cast<AppearanceMode> (appearanceModeBox.getSelectedId() - 1));
        updateTransportState();
        resized();
    };
    for (const auto& option : I18n::languageOptions)
        languageBox.addItem (option.label(), static_cast<int> (option.id));
    I18n::bind (*this, [this]
    {
        const auto selected = languageBox.getSelectedId();
        languageLabel.setText (I18n::tr ("player.language"), juce::dontSendNotification);
        languageBox.setTitle (I18n::tr ("player.language"));
        languageBox.changeItemText (static_cast<int> (I18n::Language::system), I18n::tr ("player.followSystem"));
        languageBox.setSelectedId (selected, juce::dontSendNotification);
        const juce::StringArray views { I18n::tr ("player.deck"), I18n::tr ("player.artwork"), I18n::tr ("player.lyrics"), I18n::tr ("player.visualizer") };
        for (size_t n = 0; n < listeningViewButtons.size(); ++n)
        {
            auto& button = listeningViewButtons[n];
            button.setButtonText (views[static_cast<int> (n)]);
            button.setTooltip (I18n::tr ("player.listeningView") + button.getButtonText());
        }
        const juce::StringArray sections {
            I18n::tr ("player.audioSection"), I18n::tr ("player.roomCalibration"), I18n::tr ("player.loudness"), I18n::tr ("player.musicFolders"), I18n::tr ("player.plugIns"), I18n::tr ("player.appearance"),
            I18n::tr ("player.musicSources"), I18n::tr ("player.playback"), I18n::tr ("player.lyrics"), I18n::tr ("player.menuBar"), I18n::tr ("player.shortcuts"), I18n::tr ("player.aboutUpdates")
        };
        for (size_t n = 0; n < settingsSectionButtons.size(); ++n)
        {
            auto& button = settingsSectionButtons[n];
            button.setButtonText (sections[static_cast<int> (n)]);
            const auto section = static_cast<SettingsSection> (n);
            const auto group = settingsSectionGroup (section);
            button.setTooltip (group == SettingsSection::appearance && section != group ? I18n::tr ("player.appearanceLabel") + button.getButtonText()
                : group == SettingsSection::audio && section != group ? I18n::tr ("player.audioLabel") + button.getButtonText()
                : button.getButtonText());
        }
    });
    languageBox.onChange = [this]
    {
        if (languageBox.getSelectedId() > 0)
            setInterfaceLanguage (static_cast<I18n::Language> (languageBox.getSelectedId()));
    };
    collectionLayoutBox.addItemList ({ I18n::tr ("player.largeCover"), I18n::tr ("player.compact") }, 1);
    collectionLayoutBox.onChange = [this]
    {
        controller.setCompactCollection (collectionLayoutBox.getSelectedId() == 2);
        resized();
    };
    for (size_t index = 0; index < accentPresets.size(); ++index)
        themeAccentBox.addItem (I18n::tr (accentPresets[index].name), static_cast<int> (index) + 1);
    themeAccentBox.addItem (I18n::tr ("player.customLabel"), static_cast<int> (accentPresets.size()) + 1);
    themeAccentBox.onChange = [this]
    {
        const auto index = themeAccentBox.getSelectedId() - 1;
        if (index >= 0 && index < static_cast<int> (accentPresets.size()))
            setThemeAccentColour (juce::Colour (accentPresets[static_cast<size_t> (index)].argb));
        else if (index == static_cast<int> (accentPresets.size()))
            showThemeColourPicker();
    };
    I18n::bind (*this, [this]
    {
        outputTitleLabel.setText (I18n::tr ("player.outputLabel"), juce::dontSendNotification);
        appearanceHeading.setText (I18n::tr ("player.appearance"), juce::dontSendNotification);
        themeHeading.setText (I18n::tr ("player.theme"), juce::dontSendNotification);
        appearanceModeLabel.setText (I18n::tr ("player.colorScheme"), juce::dontSendNotification);
        appearanceModeBox.setTitle (I18n::tr ("player.panelAppearance"));
        collectionLayoutLabel.setText (I18n::tr ("player.libraryLayout"), juce::dontSendNotification);
        collectionLayoutBox.setTitle (I18n::tr ("player.libraryLayout"));
        collectionLayoutBox.setTooltip (I18n::tr ("player.headerLayoutForPlaylistsAlbumsAndOther"));
        themeAccentLabel.setText (I18n::tr ("player.accentColor"), juce::dontSendNotification);
        themeAccentBox.setTitle (I18n::tr ("player.themeColor"));
        themeAccentCustomButton.setTooltip (I18n::tr ("player.chooseACustomThemeColor"));
        lyricsToggleButton.setButtonText (I18n::tr ("player.lyrics"));
        lyricsToggleButton.setTooltip (I18n::tr ("player.showOrHideLyrics"));
        lyricsActionsButton.setButtonText (I18n::tr ("player.lyricsOptions"));
        lyricsActionsButton.setTooltip (I18n::tr ("player.translationPronunciationSourcesAndLyricTiming"));
        lyricsFollowButton.setButtonText (I18n::tr ("player.followPlayback"));
        lyricsFollowButton.setTooltip (I18n::tr ("player.returnToTheCurrentLyric"));
        appearanceButton.setButtonText (I18n::tr ("player.darkAppearance"));
        fullscreenButton.setButtonText (I18n::tr ("player.fullScreen"));
        fullscreenButton.setTooltip (I18n::tr ("player.openFullScreenPlayer"));
        miniButton.setButtonText (I18n::tr ("player.miniPlayer"));
        miniButton.setTooltip (I18n::tr ("player.openMiniPlayer"));
        restorePlayerButton.setButtonText (I18n::tr ("player.restorePlayer"));
        restorePlayerButton.setTooltip (I18n::tr ("player.returnToTheMainPlayerEscape"));
        pinPlayerButton.setButtonText (I18n::tr ("player.keepOnTop"));
        pinPlayerButton.setTooltip (I18n::tr ("player.keepMiniPlayerAboveOtherWindows"));
        artworkActionsButton.setTooltip (I18n::tr ("player.chooseArtworkPresentation"));
        effectsBrowserOpenButton.setTooltip (I18n::tr ("player.chooseAnEffectToAddToThe"));
        effectsBrowserCloseButton.setTooltip (I18n::tr ("player.closeEffectChooser"));
        miniExpandButton.setTooltip (I18n::tr ("player.expandOrCollapseMiniPlayerArtwork"));
        miniOptionsButton.setTooltip (I18n::tr ("player.artworkLyricsAppearanceAndWindowOptions"));
        miniExpandButton.setButtonText (miniExpanded ? I18n::tr ("player.compactPlayer") : I18n::tr ("player.expandArtwork"));
        setMiniPinned (pinPlayerButton.getToggleState());
        const auto mode = appearanceModeBox.getSelectedId();
        appearanceModeBox.changeItemText (1, I18n::tr ("player.silver"));
        appearanceModeBox.changeItemText (2, I18n::tr ("player.graphite"));
        appearanceModeBox.changeItemText (3, I18n::tr ("player.followSystem"));
        appearanceModeBox.setSelectedId (mode, juce::dontSendNotification);
        const auto layout = collectionLayoutBox.getSelectedId();
        collectionLayoutBox.changeItemText (1, I18n::tr ("player.largeCover"));
        collectionLayoutBox.changeItemText (2, I18n::tr ("player.compact"));
        collectionLayoutBox.setSelectedId (layout, juce::dontSendNotification);
        const auto accent = themeAccentBox.getSelectedId();
        for (size_t i = 0; i < accentPresets.size(); ++i)
            themeAccentBox.changeItemText (static_cast<int> (i) + 1, I18n::tr (accentPresets[i].name));
        themeAccentBox.changeItemText (static_cast<int> (accentPresets.size()) + 1, I18n::tr ("player.customLabel"));
        themeAccentBox.setSelectedId (accent, juce::dontSendNotification);
    });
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
    lyricsAppearancePanel.playbackDefaults = [this]
    {
        return appliedSkinSession
            ? LyricsAppearancePanel::playerDefaults (lyricsView, skinManager, getLocalBounds().toFloat(),
                                                      workspaceMode, layoutState(), controller.supportsSystemPlayback(),
                                                      lyricsPlaybackPosition (lyricsOffsetSeconds).seconds)
            : std::nullopt;
    };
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
             &outputTitleLabel, &appearanceHeading, &themeHeading, &appearanceModeLabel, &appearanceModeBox, &themeAccentLabel, &themeAccentBox, &themeAccentCustomButton,
             &collectionLayoutLabel, &collectionLayoutBox, &languageLabel, &languageBox, &visualizerView, &visualizerTools, &lyricsView, &lyricsToggleButton, &lyricsActionsButton, &lyricsFollowButton, &artworkActionsButton,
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
    appearanceButton.setClickingTogglesState (true);
    appearanceButton.onClick = [this]
    {
        controller.setDarkAppearance (appearanceButton.getToggleState());
        updateTransportState();
        resized();
    };
    nowPlayingArtistLabel.setInterceptsMouseClicks (false, false);
    lyricsToggleButton.onClick = [this] { setLyricsOpen (! lyricsOpen); };
    lyricsActionsButton.onClick = [this] { showLyricsActions(); };
    artworkActionsButton.onClick = [this] { showArtworkActions(); };
    albumArtwork.onSourceEffectsChange = consoleMixer.onSourceEffectsChange =
        [this] (SourceEffects fx) { applySourceEffects (fx); };
    sourceStatus.onClick = [this] { showSourceEffects (sourceStatus); };
    artworkSourceStatus.onClick = [this] { showSourceEffects (artworkSourceStatus); };
    sourceBypass.onClick = artworkSourceBypass.onClick = [this]
    {
        auto fx = controller.getSourceEffects();
        fx.toggle (playbackDeck (controller));
        applySourceEffects (fx);
    };
    albumArtwork.onToggleTapeSleeve = [this]
    {
        auto presentation = controller.getArtworkPresentation();
        presentation.showCover = ! presentation.showCover;
        applyArtworkPresentation (ArtworkStyle::tapeMachine, presentation);
    };
    lyricsFollowButton.onClick = [this] { lyricsView.setFollowing (true); };
    fullscreenButton.onClick = [this] { requestPresentation (PlayerPresentation::immersive); };
    miniButton.onClick = [this] { requestPresentation (PlayerPresentation::mini); };
    restorePlayerButton.onClick = [this] { restorePresentation(); };
    for (size_t n = 0; n < listeningViewButtons.size(); ++n)
    {
        auto& button = listeningViewButtons[n];
        addAndMakeVisible (button);
        button.onClick = [this, n] { setListeningView (static_cast<ListeningView> (n)); };
    }
    for (size_t n = 0; n < settingsSectionButtons.size(); ++n)
    {
        auto& button = settingsSectionButtons[n];
        addAndMakeVisible (button);
        button.onClick = [this, n] { setSettingsSection (static_cast<SettingsSection> (n)); };
    }
    miniExpandButton.onClick = [this]
    {
        miniExpanded = ! miniExpanded;
        miniExpandButton.setToggleState (miniExpanded, juce::dontSendNotification);
        miniExpandButton.setButtonText (miniExpanded ? I18n::tr ("player.compactPlayer") : I18n::tr ("player.expandArtwork"));
        if (onMiniSizeChanged) onMiniSizeChanged();
        resized();
    };
    miniOptionsButton.onClick = [this] { showMiniOptions(); };
    effectsBrowserOpenButton.onClick = [this]
    {
        openConsoleBrowser (controller.getConsoleState().selectedChannelId, 0, effectsBrowserOpenButton);
    };
    effectsBrowserCloseButton.onClick = [this] { setEffectsBrowserOpen (false); };
    nowPlayingFavourite.onClick = [this]
    {
        if (controller.isLiveInputSelected()
            && (favouriteSessionIdentity.isEmpty() || systemNowPlayingService.snapshot()->identity != favouriteSessionIdentity))
        {
            refreshLyricsTrack();
            return;
        }
        if (controller.setTrackFavourites ({ favouriteLibraryId }, nowPlayingFavourite.getToggleState()))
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
        if (dopTrackId.isNotEmpty())
        {
            const auto error = controller.singleTrackDop().seek (position);
            reportDopAction (error);
            return error.isEmpty();
        }
        const auto accepted = controller.isLiveInputSelected()
            ? seekSystemPlayback (position, lyricsTrack->fileIdentity.substring (7))
            : controller.seekDisplayedTrack (position, lyricsTrack->id);
        if (! accepted)
        {
            if (! controller.isLiveInputSelected()) showStatus (controller.getLastStatusMessage(), true);
            return false;
        }
        updateTransportState();
        return true;
    };
    lyricsView.setTranslatedStatus ("player.lyrics", [] { return I18n::tr ("player.chooseASongToGetStarted"); });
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
    return ! quickSearch.isVisible() && ! (smartPlaylistEditor && smartPlaylistEditor->isVisible())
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
        restorePlayerButton.setButtonText (fullScreen ? I18n::tr ("player.exitFullScreen") : I18n::tr ("player.returnToPlayer"));
        restorePlayerButton.setTooltip (fullScreen ? I18n::tr ("player.returnToWindowEscape")
                                                   : I18n::tr ("player.returnToThePreviousPlayerViewEscape"));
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
    result.consoleMixing = consoleMixer.showingMixer();
    result.consoleSpatial = speakerRoom.isVisible();
    result.onlineCatalogue = MusicSourceRuntime::available;
    result.compactCollection = controller.isCompactCollection();
    result.librarySearch = musicLibraryPanel.page() == MusicLibraryPanel::Page::search;
    result.libraryHome = musicLibraryPanel.page() == MusicLibraryPanel::Page::home;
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
    if (! MusicSourceRuntime::available) return;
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

void MainComponent::prepareQueueArtwork (const PlayerController::DisplayPlayback& display)
{
    std::vector<juce::File> files;
    if (display.outgoing)
    {
        if (currentCoverFile != juce::File()) files.push_back (currentCoverFile);
        if (display.incoming && display.outgoing->artworkCacheKey.isNotEmpty())
            files.push_back (controller.resolveArtworkFile (display.outgoing->artworkCacheKey));
        for (const auto& entry : controller.musicSources().queuedArtwork())
            if (entry.file != juce::File()) files.push_back (entry.file);
    }
    currentArtwork.preload (std::move (files));
}

void MainComponent::updateDeckClock (const PlayerController::DisplayPlayback& display)
{
    PreparedArtwork other;
    if (display.incoming)
    {
        const auto* track = display.track() == display.incoming ? display.outgoing : display.incoming;
        other = currentArtwork.prepared (controller.resolveArtworkFile (track->artworkCacheKey));
    }
    for (auto* view : { &albumArtwork, &lyricsAmbience })
        view->setOverlap (display.overlap, other.cover, other.ambience, other.ambienceBrightness);
    if (display.track() && dopTrackId.isEmpty())
        albumArtwork.setPlaybackPosition (display.track()->id, display.position, display.duration, display.selectionRevision);
}

void MainComponent::refreshSourceContent (const TrackItem* track, bool sourcesChanged)
{
    if (! track)
    {
        contentTrackId.clear(); artworkDependency.clear(); lyricsDependency.clear();
        currentCoverFile = juce::File {};
        currentCoverPreview = {};
        return;
    }
    if (contentTrackId == track->id && contentArtworkUrl == track->artworkUrl
        && contentManualArtwork == track->artworkCacheKey && ! sourcesChanged) return;
    const auto changedTrack = contentTrackId != track->id;
    contentTrackId = track->id; contentArtworkUrl = track->artworkUrl; contentManualArtwork = track->artworkCacheKey;
    if (track->source.kind != TrackSource::Kind::catalog)
    {
        artworkDependency.clear();
        lyricsDependency.clear();
        currentCoverFile = controller.resolveArtworkFile (track->artworkCacheKey);
        currentCoverPreview = musicLibraryPanel.cachedArtwork (currentCoverFile);
        return;
    }
    auto& sources = controller.musicSources();
    lyricsDependency = sources.contentKey (*track, "lyrics");
    const auto art = sources.contentKey (*track, "artwork");
    if (! changedTrack && art == artworkDependency) return;
    artworkDependency = art;
    if (track->artworkCacheKey == art || track->artworkCacheKey == "source-" + art)
    {
        const auto file = controller.resolveArtworkFile (track->artworkCacheKey);
        if (currentArtwork.prepared (file).cover.isValid())
        {
            currentCoverFile = file;
            currentCoverPreview = {};
            return;
        }
    }
    const auto reference = sources.loadArtwork (*track, [safe = juce::Component::SafePointer<MainComponent> (this), id = track->id, art]
        (juce::Result result, juce::String key)
    {
        if (! safe || safe->artworkDependency != art || safe->controller.isLiveInputSelected()) return;
        const auto* current = safe->controller.displayPlayback().track();
        if (! current || current->id != id || safe->controller.musicSources().contentKey (*current, "artwork") != art) return;
        if (result.wasOk())
        {
            safe->currentCoverFile = safe->controller.resolveArtworkFile (key);
            if (key.isEmpty()) safe->currentCoverPreview = {};
            safe->currentArtwork.setFile (id, current->title, safe->currentCoverFile, safe->currentCoverPreview);
        }
        else safe->showStatus (result.getErrorMessage(), true);
    });
    const auto file = controller.resolveArtworkFile (reference.cacheKey);
    if (currentCoverFile != file) currentCoverFile = juce::File {};
    currentCoverPreview = musicLibraryPanel.cachedArtwork (file, reference.url);
    if (currentCoverPreview.isNull() && reference.url.isNotEmpty())
        currentCoverPreview = onlineMusicPanel.cachedArtwork (reference.url);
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
    updateInsertAction();
    if (open) setQueueOpen (false, false);
    revealPlayerControls (false);
    resized();
    if (open) pluginFilters.search.focusQuery();
    else
    {
        if (browserAnchor && browserAnchor->isShowing()) browserAnchor->grabKeyboardFocus();
        browserAnchor = nullptr;
    }
}

void MainComponent::revealPlayerControls (bool updateLayout)
{
    lastPlayerInteraction = juce::Time::getMillisecondCounterHiRes();
    if (! controlsVisible) { controlsVisible = true; if (updateLayout) resized(); }
}

void MainComponent::mouseMove (const juce::MouseEvent& event)
{
    if (quickSearch.isVisible() || event.originalComponent == &quickSearch || quickSearch.isParentOf (event.originalComponent)) return;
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
    if (quickSearch.isVisible() || event.originalComponent == &quickSearch || quickSearch.isParentOf (event.originalComponent)) return;
    // Embedded controls can open the queue synchronously during the same mouse-up.
    dismissQueueOnRelease = queueOpen && ! isQueueTarget (event.originalComponent);
    if (effectsBrowserOpen && event.originalComponent != browserAnchor.getComponent())
        if (auto* popup = skinLayoutHost.effectPopover(); popup && popup != event.originalComponent
            && ! popup->isParentOf (event.originalComponent))
            setEffectsBrowserOpen (false);
    revealPlayerControls();
}

void MainComponent::setMiniPinned (bool pinned)
{
    pinPlayerButton.setToggleState (pinned, juce::dontSendNotification);
    pinPlayerButton.setTooltip (pinned ? I18n::tr ("player.stopKeepingMiniPlayerOnTop") : I18n::tr ("player.keepMiniPlayerAboveOtherWindows"));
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
        ? I18n::tr ("player.openTheFullLyricsView")
        : I18n::tr ("player.useArrowKeysToBrowseLyricsEnter"));
    listeningViewButtons[0].setButtonText (activeLayoutState.listeningView == ListeningView::deck ? I18n::tr ("player.deck") : I18n::tr ("player.player"));
    listeningViewButtons[0].setTooltip (activeLayoutState.listeningView == ListeningView::deck ? I18n::tr ("player.listeningViewDeck") : I18n::tr ("player.returnToPlayer"));
    for (size_t n = 0; n < listeningViewButtons.size(); ++n)
        listeningViewButtons[n].setToggleState (activeLayoutState.listeningView == static_cast<ListeningView> (n), juce::dontSendNotification);
    for (size_t n = 0; n < settingsSectionButtons.size(); ++n)
        settingsSectionButtons[n].setToggleState (activeLayoutState.settingsSection == static_cast<SettingsSection> (n), juce::dontSendNotification);
    lyricsToggleButton.setToggleState (lyricsOpen, juce::dontSendNotification);
    lyricsToggleButton.setTooltip (lyricsOpen ? I18n::tr ("player.hideLyrics") : I18n::tr ("player.showLyrics"));
    lyricsToggleButton.setEnabled (ready);
    lyricsActionsButton.setEnabled (ready && lyricsTrack.has_value());
    lyricsFollowButton.setToggleState (lyricsView.isFollowing(), juce::dontSendNotification);
    lyricsFollowButton.setEnabled (lyricsDocument && lyricsDocument->isSynced() && ! lyricsView.isFollowing());
    appearanceModeBox.setSelectedId (static_cast<int> (controller.getAppearanceMode()) + 1, juce::dontSendNotification);
    appearanceModeBox.setEnabled (ready);
    collectionLayoutBox.setSelectedId (controller.isCompactCollection() ? 2 : 1, juce::dontSendNotification);
    collectionLayoutBox.setEnabled (ready);
    languageBox.setEnabled (ready);
    const auto accent = controller.getThemeAccentColour();
    auto presetId = static_cast<int> (accentPresets.size()) + 1;
    for (size_t index = 0; index < accentPresets.size(); ++index)
        if (accent.getARGB() == accentPresets[index].argb) presetId = static_cast<int> (index) + 1;
    themeAccentBox.setSelectedId (presetId, juce::dontSendNotification);
    themeAccentBox.setEnabled (ready);
    themeAccentCustomButton.setEnabled (ready);
    if (themeColourWindow && themeColourWindow->isVisible() && appliedSkinSession)
        if (auto* picker = dynamic_cast<ThemeColourPicker*> (themeColourWindow->getContentComponent()))
            picker->applySkin (windowBackgroundColour(), accentPickerStyle (
                themeAccentCustomButton, *appliedSkinSession, getLocalBounds().toFloat(), workspaceMode, activeLayoutState));
    if (const auto session = skinManager.activeSession()) session->setAccentColour (accent);
    if (appliedSkinSession != nullptr) appliedSkinSession->setAccentColour (accent);
    if (onAppearanceChanged) onAppearanceChanged (controller.isDarkAppearance());
    appearanceButton.setEnabled (ready);
    appearanceButton.setToggleState (controller.isDarkAppearance(), juce::dontSendNotification);
    appearanceButton.setTooltip (controller.isDarkAppearance() ? I18n::tr ("player.switchToLightAppearance") : I18n::tr ("player.switchToDarkAppearance"));
    fullscreenButton.setEnabled (ready && supportsPresentation (PlayerPresentation::immersive));
    miniButton.setEnabled (ready && supportsPresentation (PlayerPresentation::mini));
    pinPlayerButton.setEnabled (playerPresentation == PlayerPresentation::mini);
    miniOptionsButton.setEnabled (ready && playerPresentation == PlayerPresentation::mini);
}

bool MainComponent::canSeekLyrics() const
{
    if (restoreStatus == RestoreStatus::loading || ! lyricsTrack || ! lyricsDocument || ! lyricsDocument->isSynced()) return false;
    if (dopTrackId.isNotEmpty()) return lyricsTrack->id == dopTrackId;
    if (! controller.isLiveInputSelected())
    {
        const auto display = controller.displayPlayback();
        return display.duration > 0 && display.track() && lyricsTrack->id == display.track()->id;
    }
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
        showStatus (I18n::tr ("player.systemPlayerSeekingIsUnavailable"), true);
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
        const auto display = controller.displayPlayback();
        const auto* selected = display.track();
        if (selected == nullptr) return {};
        if (dopTrackId == selected->id)
            if (const auto dop = controller.singleTrackDop().progress(); dop.carrierRate > 0)
                return { selected->id, dop.positionSeconds + offsetSeconds, dop.lengthSeconds + offsetSeconds };
        const auto loaded = display.duration > 0 || selected->id == controller.getLoadedTrackId();
        const auto duration = loaded ? display.duration : selected->durationSeconds;
        return { selected->id, loaded
            ? std::optional<double> (display.position + offsetSeconds) : std::nullopt,
            duration > 0 ? duration + offsetSeconds : 0.0 };
    }
    const auto media = systemNowPlayingService.snapshot();
    if (controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID
        && media->availabilityResolved && media->hasMedia())
        return { "system:" + media->identity,
                 media->hasPosition ? std::optional<double> (systemPlaybackPosition (*media) + offsetSeconds) : std::nullopt,
                 media->durationSeconds > 0 ? media->durationSeconds + offsetSeconds : 0.0 };
    return {};
}

void MainComponent::updateLyricsPlayback()
{
    if (! lyricsView.isShowing())
    {
        lyricsView.suspendPlaybackUpdates();
        return;
    }
    const auto playback = lyricsPlaybackPosition();
    if (playback.trackId != (lyricsTrack ? lyricsTrack->id : juce::String {})) refreshLyricsTrack();
    lyricsView.setPlaybackPosition (playback.displaySeconds (lyricsOffsetSeconds), playback.trackId,
                                    playback.endSeconds > 0 ? playback.endSeconds + lyricsOffsetSeconds : 0.0);
}

void MainComponent::refreshLyricsTrack()
{
    if (! lyricsService) return;
    const auto* track = controller.displayPlayback().track();
    const auto systemMedia = systemNowPlayingService.snapshot();
    const auto systemAudio = controller.isLiveInputSelected()
        && controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID;
    const auto pending = systemAudio && ! systemMedia->availabilityResolved;
    const auto hasSystemMedia = systemAudio && ! pending && systemMedia->hasMedia();
    if (! pending)
    {
        nowPlayingArtistLabel.setText (hasSystemMedia ? systemMedia->artist : track ? (track->artistNames().isEmpty() ? I18n::tr ("player.unknownArtist") : track->artistNames().joinIntoString (", ")) : controller.isLiveInputSelected() ? I18n::tr ("player.liveInput") : juce::String {},
                                       juce::dontSendNotification);
        nowPlayingAlbumLabel.setText (hasSystemMedia ? systemMedia->album : track ? (track->album.isEmpty() ? I18n::tr ("player.unknownAlbum") : track->album)
            + (track->year > 0 ? juce::String::fromUTF8 (" · ") + juce::String (track->year) : juce::String {})
            : juce::String {}, juce::dontSendNotification);
        const auto album = hasSystemMedia ? systemMedia->album : track ? track->album : juce::String {};
        albumArtwork.setCredits (album, nowPlayingArtistLabel.getText());
    }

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
    const auto& library = controller.getLibrary();
    const auto* matched = systemTrack ? library.findSavedRecording (*systemTrack) : nullptr;
    favouriteLibraryId = matched ? matched->id : track ? track->libraryId : juce::String {};
    favouriteSessionIdentity = matched ? systemMedia->identity : juce::String {};
    nowPlayingFavourite.setEnabled (favouriteLibraryId.isNotEmpty());
    nowPlayingFavourite.setToggleState (library.isFavourite (favouriteLibraryId), juce::dontSendNotification);
    nowPlayingFavourite.setTooltip (hasSystemMedia && ! matched ? I18n::tr ("player.noMatchingRecordingInYourLibrary")
        : nowPlayingFavourite.getToggleState() ? I18n::tr ("player.removeFromMoonwakeFavourites") : I18n::tr ("player.addToMoonwakeFavourites"));
    if (sourceTrack == nullptr)
        lyricsView.setTranslatedStatus (pending ? "player.findingSourcePlayer" : "player.lyrics",
            [pending, systemAudio, live = controller.isLiveInputSelected()]
            {
                if (pending) return I18n::tr ("player.waitingForTheCurrentSong");
                if (systemAudio) return I18n::tr ("player.playASongOrChooseAPlayer");
                if (live) return I18n::tr ("player.thisInputDoesNotProvideSongInformation");
                return I18n::tr ("player.chooseASongToGetStarted");
            });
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
                lyricsView.setDocument (lyricsDocument, sourceTrack->id, playback.displaySeconds(), playback.endSeconds);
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

void MainComponent::selectSystemLyricsSource (LyricsService::SystemSource source)
{
    using Source = LyricsService::SystemSource;
    const auto media = systemNowPlayingService.snapshot();
    if (! lyricsTrack || ! media->hasMedia() || lyricsTrack->id != "system:" + media->identity
        || lyricsPlaybackPosition().trackId != lyricsTrack->id) return;

    const auto saved = lyricsService->setSystemSource (source);
    setStatusError (StatusFeedback::ErrorSource::lyricsPreferences, saved.getErrorMessage());
    if (saved.failed()) return;
    lyricsService->cancel();
    lyricsDocument.reset();
    lyricsView.setDocument ({});
    updateLyricsControls();
    if (source != Source::system)
    {
        reloadLyrics();
        return;
    }

    lyricsLoading = true;
    lyricsView.setTranslatedStatus ("player.systemPlayer", [] { return I18n::tr ("player.checkingAccessToTheCurrentSong"); });
    SystemTrackLyrics::requestPermission (media->source,
        [safe = juce::Component::SafePointer<MainComponent> (this), id = lyricsTrack->id] (SystemTrackLyrics::Status access)
        {
            if (! safe || ! safe->lyricsTrack || safe->lyricsTrack->id != id
                || safe->lyricsPlaybackPosition().trackId != id
                || safe->lyricsService->getSystemSource() != Source::system) return;
            if (access == SystemTrackLyrics::Status::granted) safe->reloadLyrics();
            else
            {
                safe->lyricsLoading = false;
                safe->lyricsView.setTranslatedStatus ("player.systemPlayer",
                    [access] { return SystemTrackLyrics::Result { access }.description(); });
                safe->updateLyricsControls();
            }
        });
}

void MainComponent::reloadLyrics (bool refreshOnline)
{
    if (! lyricsTrack || lyricsPlaybackPosition().trackId != lyricsTrack->id) return;
    lyricsLoading = true;
    lyricsView.setTranslatedStatus ("player.findingLyrics");
    const auto key = LyricsService::trackKey (*lyricsTrack);
    auto completion = [safe = juce::Component::SafePointer<MainComponent> (this), key, revision = lyricsOffsetRevision]
        (LyricsLoadResult result) { if (safe) safe->applyLyricsResult (key, std::move (result), revision); };
    if (controller.isLiveInputSelected() && controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID)
        controller.musicSources().loadExternalLyrics (*lyricsService, *lyricsTrack, std::move (completion), refreshOnline,
                                                       systemNowPlayingService.snapshot()->source);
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
        if (result.error.isNotEmpty()) showStatus (I18n::lyricsError (result.error), true);
        lyricsDocument = std::make_shared<const LyricsDocument> (std::move (result.document));
        if (lyricsDocument->instrumental)
            lyricsView.setTranslatedStatus ("player.instrumental", [] { return I18n::tr ("player.thisRecordingHasNoVocals"); });
        else
            lyricsView.setTranslatedStatus ("player.lyrics");
        lyricsView.setDocument (lyricsDocument, playback.trackId, playback.displaySeconds (lyricsOffsetSeconds),
                               playback.endSeconds > 0 ? playback.endSeconds + lyricsOffsetSeconds : 0.0);
    }
    else
    {
        lyricsView.setDocument ({});
        lyricsView.setTranslatedStatus (result.state == LyricsLoadResult::State::notFound ? "player.noLyricsFound" : "player.lyricsUnavailable",
            [error = result.error] { return error.isNotEmpty() ? I18n::lyricsError (error) : I18n::tr ("player.useLyricsOptionsToSearchOnlineOr"); });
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
                safe->lyricsView.setTranslatedStatus ("player.lyricsUnavailable", [error = result.error] { return I18n::lyricsError (error); });
            if (! current || safe->lyricsDocument || ! safe->lyricsView.isShowing())
                safe->showStatus (I18n::lyricsError (result.error), true);
            if (current) safe->updateLyricsControls();
            return;
        }
        if (current && safe->lyricsTrack->fileIdentity.startsWith ("system:"))
        {
            const auto source = safe->lyricsService->getSystemSource();
            if (source == LyricsService::SystemSource::system || source == LyricsService::SystemSource::external) return;
        }
        safe->applyLyricsResult (key, std::move (result), revision);
    };
}

void MainComponent::chooseLyricsFile (TrackItem track)
{
    lyricsFileChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.importLyrics"), track.file.getParentDirectory(), "*.lrc;*.txt");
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
    if (! lyricsDocument) lyricsView.setTranslatedStatus ("player.searchingOnline");
    lyricsService->search (track, {},
        [safe = juce::Component::SafePointer<MainComponent> (this), track, key] (LyricsSearchResponse response)
        {
            if (! safe || ! safe->lyricsTrack || key != LyricsService::trackKey (*safe->lyricsTrack)
                || safe->lyricsPlaybackPosition().trackId != safe->lyricsTrack->id) return;
            if (response.error.isNotEmpty())
            {
                if (! safe->lyricsDocument)
                    safe->lyricsView.setTranslatedStatus ("player.searchUnavailable", [error = response.error] { return I18n::lyricsError (error); });
                if (safe->lyricsDocument || ! safe->lyricsView.isShowing()) safe->showStatus (I18n::lyricsError (response.error), true);
                return;
            }
            if (response.results.empty())
            {
                if (! safe->lyricsDocument)
                    safe->lyricsView.setTranslatedStatus ("player.noLyricsFound", [] { return I18n::tr ("player.importAnLRCFileFromLyricsOptions"); });
                else if (safe->lyricsView.isShowing())
                {
                    juce::PopupMenu menu;
                    menu.addItem (1, I18n::tr ("player.noMatchingRecordings"), false);
                    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&safe->lyricsActionsButton));
                }
                return;
            }
            if (! safe->lyricsDocument)
                safe->lyricsView.setTranslatedStatus ("player.chooseARecording", [] { return I18n::tr ("player.selectAMatchingResultOrImportAn"); });
            juce::PopupMenu menu;
            for (size_t index = 0; index < response.results.size(); ++index)
            {
                const auto& candidate = response.results[index];
                const auto seconds = juce::roundToInt (candidate.durationSeconds);
                auto caption = candidate.title + juce::String::fromUTF8 (" — ") + candidate.artist + "  (" + juce::String (seconds / 60)
                    + ":" + juce::String (seconds % 60).paddedLeft ('0', 2) + ")";
                if (candidate.document.instrumental) caption += I18n::tr ("player.instrumentalSuffix");
                else if (! candidate.document.isSynced()) caption += I18n::tr ("player.plainText");
                menu.addItem (static_cast<int> (index + 1), caption);
            }
            SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&safe->lyricsActionsButton),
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
    return deck == SourceDeck::vinyl ? I18n::tr ("player.vinyl") : I18n::tr ("player.tape");
}

class PlaybackModeChoice final : public juce::PopupMenu::CustomComponent
{
public:
    PlaybackModeChoice (juce::Component& anchor, juce::String name, double ratio, bool selected)
        : label (std::move (name)), checked (selected)
    {
        auto& look = anchor.getLookAndFeel();
        look.getIdealPopupMenuItemSize (label + "       1.0000x", false, 0, idealWidth, idealHeight);
        setRate (ratio);
    }

    void setRate (double ratio)
    {
        rate = playbackSpeedText (ratio);
        setTitle (label + " " + rate);
        repaint();
    }

    void getIdealSize (int& w, int& h) override { w = idealWidth; h = idealHeight; }

    void paint (juce::Graphics& g) override
    {
        auto& look = getLookAndFeel();
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&look))
            adapter->drawPopupMenuValue (g, *this, checked, label, rate);
        else
            look.drawPopupMenuItem (g, getLocalBounds().expanded (look.getPopupMenuBorderSize(), 0),
                                    false, isEnabled(), isItemHighlighted(), checked, false, label, rate, nullptr, nullptr);
    }

private:
    juce::String label, rate;
    bool checked;
    int idealWidth = 0, idealHeight = 0;
};

class SpeedTrimItem final : public juce::PopupMenu::CustomComponent
{
public:
    SpeedTrimItem (juce::Component& anchor, SourceDeck deck, float percent, std::function<void (float)> publish)
        : CustomComponent (false), title (deck == SourceDeck::vinyl ? I18n::tr ("player.pitchTrim") : I18n::tr ("player.tapeSpeed"))
    {
        setTitle (title);
        anchor.getLookAndFeel().getIdealPopupMenuItemSize (title + "   -8.00%", false, 0, labelWidth, rowHeight);
        addAndMakeVisible (knob);
        knob.applySkin (anchor, SkinRenderTarget::textButton, {}, {}, {});
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&anchor.getLookAndFeel()))
        {
            dialWidth = juce::roundToInt (juce::jlimit (32.0f, 96.0f, adapter->metricTokenFor (
                *this, SkinRenderTarget::popupMenu, "metrics.menu.speedDialWidth", 54.0f)));
            knob.setAccent (adapter->colourTokenFor (anchor, SkinRenderTarget::textButton,
                "colors.console.ledNominal", anchor.findColour (juce::Slider::rotarySliderFillColourId)));
        }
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
        auto& look = getLookAndFeel();
        const auto* adapter = dynamic_cast<JuceSkinAdapter*> (&look);
        const auto separate = adapter && adapter->usesContext (*this, SkinRenderTarget::popupMenu, "text.secondary");
        const auto value = juce::String (knob.getValue(), 2) + "%";
        const auto area = getLocalBounds().withTrimmedRight (dialWidth);
        look.drawPopupMenuItem (g, area.expanded (look.getPopupMenuBorderSize(), 0), false, isEnabled(),
            isItemHighlighted(), false, false, separate ? title : title + "   " + value,
            separate ? value : juce::String {}, getItem() ? getItem()->image.get() : nullptr, nullptr);
    }
private:
    int dialWidth = 54;
    int labelWidth = 0, rowHeight = 0;
    juce::String title;
    ConsoleKnob knob { I18n::tr ("player.speedTrim"), -8, 8, 0, ConsoleKnob::Scale::bipolar, "%", 2, false };
};

void addSpeedOptions (juce::PopupMenu& menu, const SourceEffects& fx, SourceDeck deck,
                      const std::function<void (int)>& edit = {})
{
    const auto add = [&] (int action, const juce::String& text, bool ticked = false)
    {
        const auto glyph = action == resetSpeed ? "reset" : "";
        if (edit) SkinMenu::add (menu, glyph, text, true, ticked, [edit, action] { edit (action); });
        else SkinMenu::add (menu, glyph, action, text, true, ticked);
    };
    if (deck == SourceDeck::vinyl)
    {
        menu.addSectionHeader (I18n::tr ("player.baseSpeed"));
        add (slowRpm, juce::String::fromUTF8 ("33⅓ RPM   ·   1×"), ! fx.vinyl.fast);
        add (fastRpm, juce::String::fromUTF8 ("45 RPM   ·   1.35×"), fx.vinyl.fast);
        menu.addSeparator();
        add (lockSpeed, I18n::tr ("player.bypassPitchTrim"), fx.vinyl.locked);
    }
    if (! edit && (deck != SourceDeck::vinyl || ! fx.vinyl.locked))
    {
        menu.addSectionHeader (deck == SourceDeck::vinyl ? I18n::tr ("player.pitchTrim") : I18n::tr ("player.tapeSpeed"));
        const auto trim = fx.trim (deck);
        for (int i = 0; i < 5; ++i)
        {
            const auto percent = (i - 2) * 4;
            add (trimFirst + i, juce::String (percent > 0 ? "+" : "") + juce::String (percent) + "%",
                 juce::approximatelyEqual (trim, static_cast<float> (percent)));
        }
    }
    menu.addSeparator();
    add (resetSpeed, I18n::tr ("player.resetLabel") + deckName (deck) + I18n::tr ("player.to1"));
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
    albumArtwork.setSourceEffects (fx, available);
    consoleMixer.refreshSourceEffects();

    const auto mounted = [this] (const juce::Component& item)
    {
        return item.getParentComponent() && item.getParentComponent() != this;
    };
    const bool onDeck = activeLayoutState.listeningView == ListeningView::artwork
        && activeLayoutState.artworkStyle != ArtworkStyle::cover
        && (activeSkinLayoutEntry == SkinLayoutEntry::listening || activeSkinLayoutEntry == SkinLayoutEntry::immersive);
    const bool visible = available && (controller.hasUsedSourceEffects() || onDeck);
    // Use the header only when the skin omits the corresponding transport control.
    const auto place = [&] (juce::TextButton& dock, juce::TextButton& header)
    {
        dock.setVisible (visible && mounted (dock));
        header.setVisible (visible && onDeck && ! dock.isVisible() && mounted (header));
    };
    place (sourceStatus, artworkSourceStatus);
    place (sourceBypass, artworkSourceBypass);
    if (! visible) return;

    const auto deck = playbackDeck (controller);
    const auto name = deckName (deck);
    auto& power = sourceBypass.isVisible() ? sourceBypass : artworkSourceBypass;
    auto& status = sourceStatus.isVisible() ? sourceStatus : artworkSourceStatus;
    if (power.isVisible())
    {
        const auto action = fx.enabled ? I18n::tr ("player.switchToOriginal1")
            : I18n::format ("player.useDeckAtSpeed", {{ "deck", name }, { "speed", playbackSpeedText (fx.ratio (deck)) }});
        if (power.getTitle() != action)
        {
            EqControls::setPower (power, fx.enabled);
            power.setTitle (action);
            power.setTooltip (action);
        }
    }
    if (! status.isVisible()) return;
    const auto rate = playbackSpeedText (fx.playbackRate(), 3);
    const auto label = (fx.enabled ? name : I18n::tr ("player.original")) + " " + rate;
    const auto description = I18n::tr ("player.playbackMode") + label;
    if (status.getTitle() != description)
    {
        status.setButtonText (label);
        status.setTitle (description);
        status.setTooltip (I18n::tr ("player.choosePlaybackModeOriginalVinylOrTape"));
    }
}

juce::PopupMenu MainComponent::sourceEffectsMenu (juce::Component& anchor)
{
    const auto fx = controller.getSourceEffects();
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    const auto available = [safe, deck = playbackDeck (controller)]()
    {
        return safe && safe->controller.supportsSourceEffects() && playbackDeck (safe->controller) == deck;
    };
    juce::PopupMenu menu;
    menu.setLookAndFeel (&anchor.getLookAndFeel());
    menu.addSectionHeader (I18n::tr ("player.playbackModeLabel"));
    const auto choice = [&] (std::optional<SourceDeck> deck)
    {
        const auto checked = deck ? fx.active (*deck) : ! fx.enabled;
        auto* row = new PlaybackModeChoice (anchor, deck ? deckName (*deck) : I18n::tr ("player.original"),
                                     deck ? fx.ratio (*deck) : 1., checked);
        juce::PopupMenu::Item item (row->getTitle());
        item.setCustomComponent (row).setTicked (checked).setAction ([safe, available, deck]
        {
            if (! available()) return;
            auto current = safe->controller.getSourceEffects();
            current.enabled = deck.has_value();
            if (deck) current.selected = *deck;
            safe->applySourceEffects (current);
        });
        menu.addItem (std::move (item));
        return juce::Component::SafePointer<PlaybackModeChoice> (row);
    };
    choice (std::nullopt);
    const auto vinyl = choice (SourceDeck::vinyl);
    const auto tape = choice (SourceDeck::tape);
    menu.addSeparator();
    juce::PopupMenu vinylOptions, tapeOptions;
    for (const auto deck : { SourceDeck::vinyl, SourceDeck::tape })
    {
        auto& options = deck == SourceDeck::vinyl ? vinylOptions : tapeOptions;
        options.setLookAndFeel (&anchor.getLookAndFeel());
        if (deck == SourceDeck::tape || ! fx.vinyl.locked)
        {
            auto item = std::make_unique<SpeedTrimItem> (anchor, deck, fx.trim (deck),
                [safe, available, deck, row = deck == SourceDeck::vinyl ? vinyl : tape] (float value)
                {
                    if (! available()) return;
                    auto current = safe->controller.getSourceEffects();
                    current.setTrim (deck, value);
                    safe->applySourceEffects (current);
                    if (row) row->setRate (current.ratio (deck));
                });
            auto& target = fx.active (deck) ? menu : options;
            target.addCustomItem (3, std::move (item), nullptr,
                                  I18n::tr (deck == SourceDeck::vinyl ? "player.vinylSpeedTrim" : "player.tapeSpeedTrim"));
        }
        auto& settings = deck == SourceDeck::tape && fx.active (deck) ? menu : options;
        addSpeedOptions (settings, fx, deck, [safe, available, deck] (int action)
        {
            if (available()) safe->applySourceEffects (changeSpeed (safe->controller.getSourceEffects(), deck, action));
        });
    }
    SkinMenu::subMenu (menu, "settings", I18n::tr ("player.vinylSettings"), std::move (vinylOptions));
    if (! fx.active (SourceDeck::tape)) SkinMenu::subMenu (menu, "settings", I18n::tr ("player.tapeSettings"), std::move (tapeOptions));
    return menu;
}

void MainComponent::showSourceEffects (juce::Component& anchor)
{
    SkinMenu::show (sourceEffectsMenu (anchor), juce::PopupMenu::Options().withTargetComponent (&anchor));
}

void MainComponent::applyArtworkPresentation (ArtworkStyle style, ArtworkPresentation presentation)
{
    if (style != controller.getArtworkStyle() || presentation == controller.getArtworkPresentation()) return;
    skinLayoutHost.animateNextContentChange();
    controller.setArtworkPresentation (style, presentation);
    resized();
}

void MainComponent::showArtworkActions()
{
    juce::PopupMenu menu;
    const auto style = controller.getArtworkStyle();
    auto presentation = controller.getArtworkPresentation();
    const auto systemSource = activeLayoutState.systemMediaAvailable;
    const auto machine = style == ArtworkStyle::tapeMachine
        && (! activeLayoutState.liveInput || systemSource);
    enum { queueAction = 20, shuffleAction, repeatAction, processingAction };
    const auto deck = artworkDeck (style);
    menu.addItem (1, I18n::tr ("player.cover"), true, style == ArtworkStyle::cover);
    menu.addItem (2, I18n::tr ("player.vinyl"), true, style == ArtworkStyle::vinyl);
    menu.addItem (3, I18n::tr ("player.tapeMachine"), true, style == ArtworkStyle::tapeMachine);
    menu.addSeparator();
    menu.addItem (5, "2D", true, ! presentation.threeDimensional);
    menu.addItem (6, "3D", true, presentation.threeDimensional);
    if (style != ArtworkStyle::cover)
    {
        menu.addSeparator();
        menu.addItem (7, I18n::tr ("player.showCover"), true, presentation.showCover);
        const auto fx = controller.getSourceEffects();
        const auto available = controller.supportsSourceEffects();
        const bool active = available && fx.active (deck);
        menu.addSeparator();
        const auto action = fx.enabled && ! active
            ? I18n::format ("player.switchDeck", {{ "next", deckName (deck) }, { "current", deckName (fx.selected) }})
            : I18n::tr ("player.applySpeedToPlayback");
        menu.addItem (linkSpeed, available ? action : I18n::tr ("player.speedIsVisualOnlyForThisSource"), available, active);
        juce::PopupMenu speed;
        addSpeedOptions (speed, fx, deck);
        menu.addSubMenu (I18n::tr (deck == SourceDeck::vinyl ? "player.vinylSpeed" : "player.tapeSpeed")
                             + (active ? "" : I18n::tr ("player.visualOnly")), speed);
    }
    if (style == ArtworkStyle::tapeMachine)
    {
        if (machine)
        {
            menu.addSeparator();
            if (! systemSource)
                SkinMenu::add (menu, "queue", queueAction, queueOpen ? I18n::tr ("player.hidePlayQueue") : I18n::tr ("player.showPlayQueue"), queueToggleButton.isEnabled());
            auto& shuffle = systemSource ? systemShuffleButton : shuffleButton;
            auto& repeat = systemSource ? systemRepeatButton : repeatButton;
            SkinMenu::add (menu, "shuffle", shuffleAction, I18n::tr ("player.shuffle"), shuffle.isEnabled(), shuffle.getToggleState());
            SkinMenu::add (menu, "repeat", repeatAction, repeat.getButtonText(), repeat.isEnabled(), repeat.getToggleState());
            if (systemSource)
                SkinMenu::add (menu, playPauseButton.getProperties()[SkinComponentBindings::iconNameProperty].toString(),
                               processingAction, playPauseButton.getTooltip(), playPauseButton.isEnabled());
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
    SkinMenu::add (menu, "routing", 8, I18n::tr ("player.signalPath"));
    SkinMenu::add (menu, "video", 4, I18n::tr ("player.videoForCurrentSong"));
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&artworkActionsButton),
        [safe = juce::Component::SafePointer<MainComponent> (this), style, presentation, systemSource, deck] (int action) mutable
        {
            if (safe == nullptr || action == 0) return;
            if (action == 4) { safe->showVideoOptions(); return; }
            if (action == 8) { safe->showSignalPath (safe->artworkActionsButton); return; }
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
                safe->applyArtworkPresentation (style, presentation);
                return;
            }
            const auto next = action == 3 ? ArtworkStyle::tapeMachine : action == 2 ? ArtworkStyle::vinyl : ArtworkStyle::cover;
            if (next == safe->controller.getArtworkStyle()) return;
            safe->controller.setArtworkStyle (next);
            safe->resized();
        });
}

void MainComponent::showMiniOptions()
{
    juce::PopupMenu menu;
    SkinMenu::add (menu, miniExpanded ? "mini" : "restore", 1, miniExpanded ? I18n::tr ("player.compactPlayer") : I18n::tr ("player.expandArtwork"));
    menu.addItem (2, I18n::tr ("player.keepOnTop"), true, pinPlayerButton.getToggleState());
    menu.addItem (3, I18n::tr ("player.darkAppearance"), true, controller.isDarkAppearance());
    menu.addSeparator();
    SkinMenu::add (menu, "lyrics", 4, I18n::tr ("player.openLyrics"));
    menu.addItem (12, I18n::tr ("player.desktopLyrics"), true, desktopLyrics && desktopLyrics->preferences().open);
    SkinMenu::add (menu, "settings", 13, I18n::tr ("player.desktopLyricsSettings"));
    SkinMenu::add (menu, "transitions", 14, I18n::tr ("player.songTransitionsAction"));
    SkinMenu::add (menu, "video", 15, I18n::tr ("player.associatedVideo"));
    SkinMenu::add (menu, "routing", 16, I18n::tr ("player.signalPath"));
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&miniOptionsButton),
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
                case 16: safe->showSignalPath (safe->miniOptionsButton); break;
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
    if (lyricsDocument && lyricsDocument->sourceLabel.isNotEmpty())
    {
        // The source label is stored in the lyrics cache in its original form.
        auto label = lyricsDocument->sourceLabel;
        if (label == "Local LRC") label = I18n::tr ("player.localLrc");
        else if (label == "Embedded lyrics") label = I18n::tr ("player.embeddedLyrics");
        else if (label == "System player") label = I18n::tr ("player.systemPlayer");
        else if (label == "Music source") label = I18n::tr ("player.sourceLyrics");
        else if (label == "Imported lyrics") label = I18n::tr ("player.importedLyrics");
        else if (label == "LRCLIB (selected)") label = I18n::tr ("player.selectedLyrics");
        menu.addItem (99, label, false);
        menu.addSeparator();
    }
    using Source = LyricsService::SystemSource;
    const bool systemAudio = lookup == LyricsService::Lookup::externalMedia;
    const auto preferred = systemAudio ? lyricsService->getSystemSource() : Source::automatic;
    constexpr int firstSource = 40;
    if (systemAudio)
    {
        juce::PopupMenu sources;
        const auto addSource = [&] (Source source, const juce::String& title)
        {
            sources.addItem (firstSource + static_cast<int> (source), title, true, preferred == source);
        };
        addSource (Source::automatic, I18n::tr ("player.automatic"));
        sources.addSeparator();
        addSource (Source::system, I18n::tr ("player.systemPlayer"));
        addSource (Source::lrclib, "LRCLIB");
        if (MusicSourceRuntime::available) addSource (Source::external, I18n::tr ("player.musicSourceExtensions"));
        SkinMenu::subMenu (menu, "globe", I18n::tr ("player.lyricsSource"), sources);
        menu.addSeparator();
    }
    menu.addItem (9, I18n::tr ("player.showTranslation"), true, lyricsService->isTranslationVisible());
    menu.addItem (10, I18n::tr ("player.showPronunciation"), true, lyricsService->isRomanizationVisible());
    juce::PopupMenu blurMenu;
    const auto blur = lyricsService->getAppearance().blur;
    constexpr int firstBlur = 15;
    for (const auto& [level, name] : { std::pair { LyricsAppearance::Blur::off, I18n::tr ("player.off") },
                                       { LyricsAppearance::Blur::subtle, I18n::tr ("player.subtle") },
                                       { LyricsAppearance::Blur::standard, I18n::tr ("player.standard") },
                                       { LyricsAppearance::Blur::deep, I18n::tr ("player.deep") } })
        blurMenu.addItem (firstBlur + static_cast<int> (level), name, true, level == blur);
    menu.addSubMenu (I18n::tr ("player.backgroundLyricsBlur"), blurMenu);
    SkinMenu::add (menu, "settings", 11, I18n::tr ("player.lyricsAppearance"));
    menu.addSeparator();
    const bool synced = lyricsDocument && lyricsDocument->isSynced();
    juce::PopupMenu timing;
    SkinMenu::add (timing, "back", 5, I18n::tr ("player.showLyricsEarlier025S"), synced);
    SkinMenu::add (timing, "forward", 6, I18n::tr ("player.showLyricsLater025S"), synced);
    SkinMenu::add (timing, "reset", 7, I18n::tr ("player.resetTiming"), ! juce::exactlyEqual (offset, 0.0));
    SkinMenu::subMenu (menu, "history", I18n::tr ("player.timing") + juce::String (offset, 2) + I18n::tr ("player.s"), timing, synced || ! juce::exactlyEqual (offset, 0.0));
    if (preferred == Source::automatic || preferred == Source::lrclib)
        SkinMenu::add (menu, "search", 1, I18n::tr ("player.searchLRCLIB"));
    if (preferred == Source::automatic)
        SkinMenu::add (menu, "import", 2, I18n::tr ("player.importLRCOrText"));
    SkinMenu::add (menu, "reload", 3, I18n::tr ("player.reloadLyrics"), ! lyricsLoading);
    if (preferred == Source::automatic || preferred == Source::lrclib)
        SkinMenu::add (menu, systemAudio ? "remove" : "reset", 4, systemAudio ? I18n::tr ("player.clearSavedLyricsForThisSong") : I18n::tr ("player.autoLyrics"));
    if (preferred != Source::system)
        menu.addItem (8, I18n::tr ("player.findOnlineAutomatically"), true, lyricsService->isOnlineLookupEnabled());
    menu.addSeparator();
    juce::PopupMenu desktopMenu;
    desktopMenu.addItem (12, I18n::tr ("player.showDesktopLyrics"), true, desktopLyrics && desktopLyrics->preferences().open);
    if (desktopLyrics && (desktopLyrics->preferences().locked || desktopLyrics->preferences().clickThrough))
        SkinMenu::add (desktopMenu, "unlock", 14, I18n::tr ("player.unlockDesktopLyricsLabel"));
    SkinMenu::add (desktopMenu, "settings", 13, I18n::tr ("player.desktopLyricsSettings"));
    SkinMenu::subMenu (menu, "lyrics", I18n::tr ("player.desktopLyrics"), desktopMenu, desktopLyrics != nullptr);
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&lyricsActionsButton),
        [safe = juce::Component::SafePointer<MainComponent> (this), track, offset, lookup] (int action)
        {
            if (! safe) return;
            if (action >= firstSource && action <= firstSource + static_cast<int> (Source::system))
            {
                if (safe->lyricsTrack && safe->lyricsTrack->id == track.id)
                    safe->selectSystemLyricsSource (static_cast<Source> (action - firstSource));
                return;
            }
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
                    if (! safe->lyricsTrack || safe->lyricsPlaybackPosition().trackId != track.id
                        || LyricsService::trackKey (*safe->lyricsTrack) != LyricsService::trackKey (track)) return;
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

juce::String MainComponent::panelTransitionEasing (bool entering) const
{
    if (const auto session = skinManager.activeSession())
        return session->motionSetting (entering ? "panelEnterEasing" : "panelExitEasing");
    return {};
}

void MainComponent::enableVisualizerWindows()
{
    visualizerWindows.setOpenAction ([this] (VisualiserPlot plot, std::optional<VisualiserOptions> options)
    {
        if (controller.isSystemPlaybackActive())
        {
            showStatus (I18n::tr ("player.analysisIsUnavailableDuringSystemPlayback"));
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
    for (auto plot : visualiserPlots)
        create.addItem (visualiserPlotTitle (plot), [safe, plot]
            { if (safe) safe->visualizerWindows.requestOpen (plot); });
    SkinMenu::subMenu (menu, "openWindow", I18n::tr ("player.newWindow"), create);
    const auto records = visualizerWindows.records();
    if (! records.empty()) menu.addSeparator();
    std::array<int, visualiserPlots.size()> totals {}, ordinals {};
    for (const auto& record : records) ++totals[static_cast<size_t> (record.panel.plot)];
    for (const auto& record : records)
    {
        const auto plot = static_cast<size_t> (record.panel.plot);
        auto title = visualiserPlotTitle (record.panel.plot);
        if (totals[plot] > 1) title += " " + juce::String (++ordinals[plot]);
        juce::PopupMenu item;
        SkinMenu::add (item, "openWindow", I18n::tr ("player.open"), true, visualizerWindows.isOpen (record.panel.id), [safe, record]
        {
            if (! safe || safe->controller.isSystemPlaybackActive()) return;
            const auto session = safe->skinManager.sessionForListeningView (SkinLayoutEntry::listening, ListeningView::visualizer);
            if (session) safe->visualizerWindows.open (record, session, safe->layoutState());
        });
        SkinMenu::add (item, "remove", I18n::tr ("player.removeSavedWindow"), [safe, id = record.panel.id]
            { if (safe) safe->visualizerWindows.forget (id); });
        menu.addSubMenu (title, item);
    }
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (visualizerView.toolbar()));
}
