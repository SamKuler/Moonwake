#pragma once

#include "MainComponent.h"
#include "UiValueAnimation.h"

class PlayerWindow final : public juce::DocumentWindow, private juce::Timer
{
public:
    explicit PlayerWindow (juce::String name);
    ~PlayerWindow() override;
    void closeButtonPressed() override;
    void resized() override;
    void moved() override;
    void mouseDown (const juce::MouseEvent&) override;
    void showMusicSources() { if (content) content->showMusicSources(); }
    void showQuickSearch() { if (content) content->showQuickSearch(); }
    void showOnlineCatalogue() { if (content) content->showOnlineCatalogue(); }
    void showVisualizerWindow (VisualiserPlot plot) { if (content) content->showVisualizerWindow (plot); }
    void showVisualizer() { if (content) content->showVisualizer(); }
    void toggleDesktopLyrics() { if (content) content->toggleDesktopLyrics(); }
    void unlockDesktopLyrics() { if (content) content->unlockDesktopLyrics(); }
    void setInterfaceLanguage (I18n::Language language) { if (content) content->setInterfaceLanguage (language); }
    I18n::Language interfaceLanguage() const { return content ? content->interfaceLanguage() : I18n::Language::system; }
    void showSettings (SettingsSection section = SettingsSection::audio) { if (content) content->showSettings (section); }
    bool isPlaybackActionEnabled (DesktopAction action) const { return content && content->isPlaybackActionEnabled (action); }
    void performPlaybackAction (DesktopAction action) { if (content) content->performPlaybackAction (action); }
    void showLyricsSettings() { if (content) content->showLyricsSettings(); }
   #if JUCE_MAC
    void chooseSessionBackup (bool importing, SessionBackup::Scope scope = SessionBackup::Scope::session)
    { if (content) content->chooseSessionBackup (importing, scope); }
   #endif
    void checkForUpdates() { if (content) content->checkForUpdates(); }
    void showHelp (std::optional<HelpTopics::Id> topic = {}, bool welcome = false) { if (content) content->showHelp (topic, welcome); }
    juce::String selectedSystemPlayer() const { return content ? content->selectedSystemPlayer() : juce::String{}; }
    void chooseSystemPlayer (const juce::String& id) { if (content) content->chooseSystemPlayer (id); }
    void checkSignalPath() { if (content) content->checkSignalPath(); }
    void exportDiagnostics() { if (content) content->exportDiagnostics(); }
    void copyAudioDiagnostics() { if (content) content->copyAudioDiagnostics(); }
    void showVideoOptions() { if (content) content->showVideoOptions(); }
    void showTransitionOptions() { if (content) content->showTransitionOptions(); }
    void importCommandLine (const juce::String&);
    void showStatus (const juce::String&, bool isError = false);
    void present (PlayerPresentation);
    void setMiniPinned (bool);
    void restore();

private:
    void applyWindowedPresentation (PlayerPresentation);
    void timerCallback() override;
    void reconcilePresentation();
    void rememberNormalBounds();
    juce::BorderSize<int> getContentComponentBorder() const override;
    void setContentResizeLimits (const PlayerWindowSizing&);
    void updateContentPresentation();
   #if JUCE_MAC
    void installFullScreenObserver();
    void applyAppearance (bool dark);
    void applyWindowChrome();
    void beginNativeWindowDrag();
    std::function<void()> removeFullScreenObserver;
   #endif
    MainComponent* content = nullptr;
    PlayerPresentation presentation = PlayerPresentation::normal;
    PlayerPresentation beforeMini = PlayerPresentation::normal;
    juce::Rectangle<int> normalBounds;
    PlayerPresentation requestedPresentation = PlayerPresentation::normal;
    std::optional<bool> nativeFullScreenRequest;
    std::unique_ptr<juce::ImageComponent> miniSnapshot;
    UiValueAnimation miniResizeAnimation;
    bool changing = false, miniPinned = false;
    bool fullScreenTransitioning = false, windowedPropertiesDirty = false;
};
