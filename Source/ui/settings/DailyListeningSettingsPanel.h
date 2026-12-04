#pragma once

#include "app/PlayerController.h"
#include "app/DesktopIntegration.h"
#include "ui/DesktopLyricsWindow.h"
#include "skin/SkinComponentBindings.h"
#include "LyricsFontPicker.h"

class DailyListeningSettingsPanel final : private juce::Timer
{
public:
    DailyListeningSettingsPanel (PlayerController&, DesktopIntegration&, DesktopLyricsWindow&, JuceSkinAdapter&);
    ~DailyListeningSettingsPanel() override;
    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void refresh();
    void setActiveSection (std::optional<SettingsSection>);

private:
    class ShortcutRecorder final : public juce::TextButton
    {
    public:
        std::function<void()> onFocusLost;
        void focusLost (FocusChangeType type) override
        {
            juce::TextButton::focusLost (type);
            if (onFocusLost) onFocusLost();
        }
    };
    void timerCallback() override;
    void changeTransition (const std::function<void (SongTransitionSettings&)>&);
    void changeLyrics (const std::function<void (DesktopLyricsPreferences&)>&);
    void changeDesktop (const std::function<void (DesktopPreferences&)>&);
    void refreshShortcuts();
    void refreshSliderValues();
    struct Control { const char* id; juce::Component* component; };
    std::vector<Control> controls;
    PlayerController& controller;
    DesktopIntegration& desktop;
    DesktopLyricsWindow& lyrics;
    std::optional<SettingsSection> activeSection;
    bool refreshing = false;
    juce::Slider* draggedSlider = nullptr;
    juce::Label playbackHeading;
    juce::Label desktopHeading;
    juce::Label shortcutsHeading;
    juce::Label aboutHeading;
    juce::Label playbackModeLabel;
    juce::ComboBox playbackMode;
    juce::Label playbackOverlapLabel;
    juce::Slider playbackOverlap;
    juce::Label playbackOverlapValue;
    juce::Label playbackTempoLabel;
    juce::Slider playbackTempo;
    juce::Label playbackTempoValue;
    juce::Label playbackStatus;
    juce::Label desktopLyricsHeading;
    juce::ToggleButton desktopVisible;
    juce::ToggleButton desktopPinned;
    juce::ToggleButton desktopLocked;
    juce::ToggleButton desktopClickThrough;
    juce::Label desktopFontLabel;
    LyricsFontPicker desktopFont;
    juce::Label desktopSizeLabel;
    juce::Slider desktopSize;
    juce::Label desktopSizeValue;
    juce::Label desktopLineSpacingLabel, desktopLineSpacingValue;
    juce::Slider desktopLineSpacing;
    juce::TextButton desktopReset { "Follow Skin" };
    juce::Label desktopOpacityLabel;
    juce::Slider desktopOpacity;
    juce::Label desktopOpacityValue;
    juce::Label desktopLinesLabel;
    juce::ComboBox desktopLines;
    juce::ToggleButton desktopTranslation;
    juce::ToggleButton desktopRomanization;
    LyricsComponent desktopPreview;
    LyricsAppearance previewAppearance;
    juce::Label desktopMenuHeading;
    juce::ToggleButton desktopMenuEnabled;
    juce::Label desktopCaptionLabel;
    juce::ComboBox desktopCaption;
    juce::Label desktopWidthLabel;
    juce::Slider desktopWidth;
    juce::Label desktopWidthValue;
    juce::Label desktopStatus;
    juce::Label shortcutsPlayPauseLabel;
    ShortcutRecorder shortcutsPlayPause;
    juce::Label shortcutsPlayPauseValue;
    juce::TextButton shortcutsPlayPauseClear;
    juce::Label shortcutsPreviousLabel;
    ShortcutRecorder shortcutsPrevious;
    juce::Label shortcutsPreviousValue;
    juce::TextButton shortcutsPreviousClear;
    juce::Label shortcutsNextLabel;
    ShortcutRecorder shortcutsNext;
    juce::Label shortcutsNextValue;
    juce::TextButton shortcutsNextClear;
    juce::Label shortcutsMainLabel;
    ShortcutRecorder shortcutsMain;
    juce::Label shortcutsMainValue;
    juce::TextButton shortcutsMainClear;
    juce::Label shortcutsLyricsLabel;
    ShortcutRecorder shortcutsLyrics;
    juce::Label shortcutsLyricsValue;
    juce::TextButton shortcutsLyricsClear;
    juce::TextButton shortcutsDefaults;
    juce::Label shortcutsStatus;
    juce::Label aboutVersion;
    juce::ToggleButton aboutWeekly;
    juce::TextButton aboutCheck;
    juce::Label aboutStatus;
    juce::TextEditor aboutNotes;
    juce::TextButton aboutRelease;
    juce::TextButton aboutDownload;
};
