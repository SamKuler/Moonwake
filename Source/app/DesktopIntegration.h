#pragma once
#include "UpdateService.h"
#include "i18n/TranslationManager.h"
#include <array>
#include <optional>

enum class DesktopAction { playPause, previous, next, showMain, toggleLyrics, unlockLyrics, settings, about };
struct DesktopSnapshot
{
    juce::String song, lyric;
    bool playing{}, canPlayPause{}, canPrevious{}, canNext{}, lyricsVisible{}, lyricsLocked{};
    bool operator== (const DesktopSnapshot&) const = default;
};
struct DesktopShortcut
{
    int key = -1, mods = 0;
    bool operator== (const DesktopShortcut&) const = default;
};
struct MenuBarAppearance
{
    juce::String symbol = "waveform";
    double tracking = 0, scrollSpeed = 30, pauseSeconds = 1.5, lyricEnd = 0.85;
    bool operator== (const MenuBarAppearance& other) const
    {
        return symbol == other.symbol && juce::exactlyEqual (tracking, other.tracking)
            && juce::exactlyEqual (scrollSpeed, other.scrollSpeed) && juce::exactlyEqual (pauseSeconds, other.pauseSeconds)
            && juce::exactlyEqual (lyricEnd, other.lyricEnd);
    }
};
struct DesktopPreferences
{
    enum class Caption { icon, song, lyric };
    I18n::Language language = I18n::Language::system;
    Caption caption = Caption::icon;
    int captionWidth = 210;
    bool weekly = ! UpdateService::managedByStore, menuBar = true;
    juce::int64 lastCheck = 0;
    bool retryPending = false;
    bool updateDue (juce::int64 now) const;
    static constexpr std::array<DesktopShortcut,5> defaults {{{49,7},{123,7},{124,7},{46,7},{37,7}}};
    std::array<DesktopShortcut,5> shortcuts = defaults;
    [[nodiscard]] juce::XmlElement toXml() const;
    static std::optional<DesktopPreferences> read (const juce::File&);
};
class DesktopIntegration;
class DesktopBackend
{
public:
    virtual ~DesktopBackend() = default;
    virtual bool install (int index, DesktopShortcut) = 0;
    virtual void remove (int index) = 0;
    virtual void refresh() = 0;
    virtual void advanceCaption (std::optional<double>) {}
    virtual bool supportsRecording() const { return false; }
    virtual bool beginCapture (std::function<void(std::optional<DesktopShortcut>)>) { return false; }
    virtual void endCapture() {}
    virtual juce::String describe (DesktopShortcut) const { return {}; }
};
class DesktopIntegration : private juce::Timer
{
public:
    using Factory = std::function<std::unique_ptr<DesktopBackend>(DesktopIntegration&)>;
    DesktopIntegration (juce::File preferencesFile, juce::String version,
                        std::function<void(DesktopAction)>, Factory = {}, UpdateService::Transport = {});
    ~DesktopIntegration() override;
    void update (DesktopSnapshot, std::optional<double> lyricProgress = std::nullopt);
    void perform (DesktopAction);
    void showSettings();
    void checkForUpdates();
    void startShortcutRecording (int index);
    void cancelShortcutRecording();
    int recordingIndex() const { return recording; }
    juce::String shortcutDescription (int index) const;
    juce::String recordingError() const { return captureError; }
    bool supportsShortcutRecording() const { return backend->supportsRecording(); }
    void change (DesktopPreferences);
    void setMenuBarAppearance (MenuBarAppearance);
    const MenuBarAppearance& menuBarAppearance() const { return menuStyle; }
    const DesktopPreferences& preferences() const { return prefs; }
    const DesktopSnapshot& snapshot() const { return state; }
    std::optional<double> lyricProgress() const { return captionProgress; }
    const juce::String& installedVersion() const { return updates.installedVersion(); }
    const UpdateService::Result& release() const { return result; }
    const auto& shortcutsActive() const { return active; }
    juce::String error() const { return storageError; }
private:
    void timerCallback() override;
    void configureAutomaticUpdates();
    void checkReleases (bool automatic);
    void save();
    void load();
    void apply (const std::array<DesktopShortcut,5>& previous);
    juce::File file;
    UpdateService updates;
    std::function<void(DesktopAction)> dispatch;
    DesktopPreferences prefs;
    MenuBarAppearance menuStyle;
    DesktopSnapshot state;
    std::optional<double> captionProgress;
    UpdateService::Result result;
    std::array<bool,5> active{};
    juce::String storageError, captureError;
    int recording = -1;
    bool recoveryPending = false;
    bool automaticCheck = false;
    std::unique_ptr<DesktopBackend> backend;
};
std::unique_ptr<DesktopBackend> makeDesktopBackend (DesktopIntegration&);
