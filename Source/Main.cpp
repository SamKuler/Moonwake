#include "i18n/TranslationManager.h"
#include <juce_gui_extra/juce_gui_extra.h>

#include "app/ProductIdentity.h"
#include "app/ProductPaths.h"
#include "state/SessionBackup.h"
#include "app/RemotePlaybackService.h"
#include "plugins/PluginControlScope.h"
#include "ui/PlayerWindow.h"

#if JUCE_MAC
 #include "app/MenuBarIcons_mac.h"
#elif JUCE_WINDOWS
 #include "app/WindowsApplicationIdentity.h"
#endif

class MoonwakeApplication final : public juce::JUCEApplication, private juce::Timer
#if JUCE_MAC
    , private juce::MenuBarModel
#endif
{
public:
    const juce::String getApplicationName() override { return MoonwakeIdentity::productName; }
    const juce::String getApplicationVersion() override { return MoonwakeIdentity::version; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise (const juce::String& commandLine) override
    {
       #if JUCE_WINDOWS
        const auto identity = WindowsApplicationIdentity::initialise();
       #endif
       #if JUCE_MAC
        const auto restored = SessionBackup::installPending (ProductPaths::applicationDataRoot());
       #endif
        const auto profile = ProductPaths::applicationDataRoot();
        auto preferences = DesktopPreferences::read (profile.getChildFile ("DesktopPreferences.xml"));
        if (! preferences) preferences = DesktopPreferences::read (profile.getChildFile ("DesktopPreferences.xml.bak"));
        I18n::setLanguage (preferences ? preferences->language : I18n::Language::system);
       #if JUCE_MAC
        if (! restored.canOpenSession)
        {
            juce::NativeMessageBox::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                I18n::tr ("player.restoreInterrupted"), restored.message(), nullptr,
                juce::ModalCallbackFunction::create ([] (int) { juce::JUCEApplicationBase::quit(); }));
            return;
        }
        commands.registerAllCommandsForTarget (this);
        commands.setFirstCommandTarget (this);
       #endif
        const bool firstLaunch = commandLine.trim().isEmpty()
            && ! profile.getChildFile ("state.xml").exists()
            && ! profile.getChildFile ("state.xml.bak").exists()
            && ! profile.getChildFile ("DesktopPreferences.xml").exists();
        mainWindow = std::make_unique<PlayerWindow> (getApplicationName());
       #if JUCE_MAC
        I18n::bind (*mainWindow, [this] { rebuildMenu(); });
       #endif
        mainWindow->importCommandLine (commandLine);
        if (firstLaunch) mainWindow->showHelp (HelpTopics::Id::gettingStarted, true);
       #if JUCE_MAC
        if (const auto message = restored.message(); message.isNotEmpty())
            mainWindow->showStatus (message, restored.failed);
       #endif
       #if JUCE_WINDOWS
        if (identity.failed())
        {
            juce::Logger::writeToLog (identity.getErrorMessage());
            mainWindow->showStatus (identity.getErrorMessage(), true);
        }
       #endif
    }

    void shutdown() override
    {
       #if JUCE_MAC
        juce::MenuBarModel::setMacMainMenu (nullptr);
       #endif
        mainWindow.reset();
    }

    void systemRequestedQuit() override
    {
        if (! std::exchange (quitRequested, true))
            juce::MessageManager::callAsync ([this] { finishQuitWhenIdle(); });
    }

    void anotherInstanceStarted (const juce::String& commandLine) override
    {
        if (quitRequested || mainWindow == nullptr)
            return;
        mainWindow->setVisible (true);
        mainWindow->toFront (true);
        mainWindow->importCommandLine (commandLine);
    }

private:
    void finishQuitWhenIdle()
    {
        if (PluginControlScope::isActive())
        {
            startTimer (20);
            return;
        }

        stopTimer();
        mainWindow.reset();
        RemotePlaybackService::afterPendingCleanup ([] { juce::JUCEApplicationBase::quit(); });
    }

    void timerCallback() override { finishQuitWhenIdle(); }

    bool quitRequested = false;

   #if JUCE_MAC
    static constexpr juce::CommandID settingsCommand = 0x4d5753;
    juce::ApplicationCommandManager commands;
    void getAllCommands (juce::Array<juce::CommandID>& ids) override
    {
        juce::JUCEApplication::getAllCommands (ids);
        ids.add (settingsCommand);
    }
    void getCommandInfo (juce::CommandID id, juce::ApplicationCommandInfo& info) override
    {
        if (id != settingsCommand) { juce::JUCEApplication::getCommandInfo (id, info); return; }
        info.setInfo (I18n::tr ("player.settings"), I18n::tr ("player.openMoonwakeSettings"), I18n::tr ("player.application"), 0);
        info.addDefaultKeypress (',', juce::ModifierKeys::commandModifier);
    }
    bool perform (const juce::ApplicationCommandTarget::InvocationInfo& info) override
    {
        if (info.commandID != settingsCommand) return juce::JUCEApplication::perform (info);
        if (mainWindow) mainWindow->showSettings();
        return true;
    }
    MenuBarIcons menuIcons;
    void rebuildMenu()
    {
        // JUCE caches a copy of the application menu for native file dialogs.
        // Reinstall the model so closing a dialog restores the new language.
        if (juce::MenuBarModel::getMacMainMenu() == this)
            juce::MenuBarModel::setMacMainMenu (nullptr);
        applicationMenu.clear();
        addCommand (applicationMenu, -1, 30, I18n::tr ("player.aboutMoonwake"), "info.circle");
        applicationMenu.addCommandItem (&commands, settingsCommand, I18n::tr ("player.settings"));
        menuIcons.set (-1, I18n::tr ("player.settings"), "gearshape");
        applicationMenu.addSeparator();
        addCommand (applicationMenu, -1, 33, I18n::tr ("player.exportWorkspace"), "square.and.arrow.up");
        addCommand (applicationMenu, -1, 34, I18n::tr ("player.importWorkspace"), "square.and.arrow.down");
        applicationMenu.addSeparator();
        addCommand (applicationMenu, -1, 31, I18n::tr ("player.exportEncryptedBackup"), "lock");
        addCommand (applicationMenu, -1, 32, I18n::tr ("player.restoreFromBackup"), "arrow.counterclockwise");
        applicationMenu.addSeparator();
        juce::MenuBarModel::setMacMainMenu (this, &applicationMenu);
        menuIcons.attach();
    }
    juce::PopupMenu applicationMenu;
    void addCommand (juce::PopupMenu& menu, int group, int id, const juce::String& label,
                     const char* symbol, bool enabled = true)
    {
        menuIcons.set (group, label, symbol);
        menu.addItem (id, label, enabled);
    }
    juce::StringArray getMenuBarNames() override { return { I18n::tr ("player.playback"), I18n::tr ("player.view"), I18n::tr ("player.help") }; }
    juce::PopupMenu getMenuForIndex (int index, const juce::String&) override
    {
        juce::PopupMenu menu;
        if (index == 0)
        {
            addCommand (menu, index, 40, I18n::tr ("player.playPause"), "playpause.fill", mainWindow && mainWindow->isPlaybackActionEnabled (DesktopAction::playPause));
            addCommand (menu, index, 41, I18n::tr ("player.previous"), "backward.end.fill", mainWindow && mainWindow->isPlaybackActionEnabled (DesktopAction::previous));
            addCommand (menu, index, 42, I18n::tr ("player.next"), "forward.end.fill", mainWindow && mainWindow->isPlaybackActionEnabled (DesktopAction::next));
            menu.addSeparator();
            juce::PopupMenu players;
            const auto selected = mainWindow ? mainWindow->selectedSystemPlayer() : juce::String{};
            players.addItem (60, I18n::tr ("player.automatic"), true, selected.isEmpty());
            players.addSeparator();
            int item = 61;
            for (const auto& target : SystemPlayers::targets())
                players.addItem (item++, target.name, true, selected == target.id);
            menu.addSubMenu (I18n::tr ("player.systemPlayer"), players, mainWindow != nullptr);
            addCommand (menu, index, 24, I18n::tr ("player.videoForCurrentSong"), "film");
        }
        else if (index == 1)
        {
            const auto selected = mainWindow ? mainWindow->interfaceLanguage() : I18n::Language::system;
            juce::PopupMenu languages;
            for (const auto& option : I18n::languageOptions)
                languages.addItem (1000 + static_cast<int> (option.id), option.label(), true, selected == option.id);
            menu.addSubMenu (I18n::tr ("player.language"), languages);
            menu.addSeparator();
            addCommand (menu, index, 26, I18n::tr ("player.quickSearch"), "magnifyingglass", mainWindow != nullptr);
            if (MusicSourceRuntime::available)
            {
                addCommand (menu, index, 2, I18n::tr ("player.onlineCatalogue"), "globe");
                menu.addSeparator();
            }
            addCommand (menu, index, 20, I18n::tr ("player.showHideDesktopLyrics"), "text.quote");
            addCommand (menu, index, 21, I18n::tr ("player.unlockDesktopLyrics"), "lock.open");
            menu.addSeparator();
            addCommand (menu, index, 1, I18n::tr ("player.visualizer"), "waveform");
            juce::PopupMenu plots;
            for (const auto plot : visualiserPlots)
                plots.addItem (4 + static_cast<int> (plot), I18n::format ("player.newPlotWindow", {{ "plot", visualiserPlotTitle (plot) }}),
                               mainWindow != nullptr);
            menu.addSubMenu (I18n::tr ("player.analysisWindows"), plots);
        }
        else if (index == 2)
        {
            addCommand (menu, index, 50, I18n::tr ("player.moonwakeHelp"), "questionmark.circle");
            addCommand (menu, index, 51, I18n::tr ("player.keyboardShortcuts"), "keyboard");
            menu.addSeparator();
            addCommand (menu, index, 52, I18n::tr ("player.checkSignalPath"), "arrow.triangle.branch");
            addCommand (menu, index, 53, I18n::tr ("player.sendFeedback"), "envelope");
            addCommand (menu, index, 54, I18n::tr ("player.exportDiagnostics"), "square.and.arrow.up");
            addCommand (menu, index, 25, I18n::tr ("player.copyAudioDiagnostics"), "doc.on.doc", mainWindow != nullptr);
            menu.addSeparator();
            addCommand (menu, index, 55, I18n::tr ("player.privacyPolicy"), "hand.raised");
            addCommand (menu, index, 56, I18n::tr ("player.thirdPartyLicences"), "doc.text");
            if (! UpdateService::managedByStore)
                addCommand (menu, index, 23, I18n::tr ("player.checkForUpdates"), "arrow.triangle.2.circlepath");
        }
        return menu;
    }
    void menuItemSelected (int item, int) override
    {
        if (! mainWindow) return;
        if (juce::isPositiveAndBelow (item - 4, static_cast<int> (visualiserPlots.size())))
            mainWindow->showVisualizerWindow (static_cast<VisualiserPlot> (item - 4));
        if (item == 1) mainWindow->showVisualizer();
        if (item == 2) mainWindow->showOnlineCatalogue();
        if (item == 26) mainWindow->showQuickSearch();
        if (item == 20) mainWindow->toggleDesktopLyrics();
        if (item == 21) mainWindow->unlockDesktopLyrics();
        if (item == 23) mainWindow->checkForUpdates();
        if (item == 24) mainWindow->showVideoOptions();
        if (item == 25) mainWindow->copyAudioDiagnostics();
        if (item == 30) mainWindow->showSettings (SettingsSection::about);
        if (item == 31 || item == 32) mainWindow->chooseSessionBackup (item == 32);
        if (item == 33 || item == 34) mainWindow->chooseSessionBackup (item == 34, SessionBackup::Scope::workspace);
        if (item == 50) mainWindow->showHelp();
        if (item == 51) mainWindow->showHelp (HelpTopics::Id::shortcuts);
        if (item == 52) mainWindow->checkSignalPath();
        if (item == 53) mainWindow->showHelp (HelpTopics::Id::support);
        if (item == 54) mainWindow->exportDiagnostics();
        if (item == 55) mainWindow->showHelp (HelpTopics::Id::privacy);
        if (item == 56) mainWindow->showHelp (HelpTopics::Id::licences);
        if (item == 60) mainWindow->chooseSystemPlayer ({});
        for (const auto& option : I18n::languageOptions)
            if (item == 1000 + static_cast<int> (option.id))
            {
                mainWindow->setInterfaceLanguage (option.id);
                return;
            }
        if (item > 60)
        {
            const auto targets = SystemPlayers::targets();
            if (static_cast<size_t> (item - 61) < targets.size())
                mainWindow->chooseSystemPlayer (targets[static_cast<size_t> (item - 61)].id);
        }
        if (item == 40) mainWindow->performPlaybackAction (DesktopAction::playPause);
        if (item == 41) mainWindow->performPlaybackAction (DesktopAction::previous);
        if (item == 42) mainWindow->performPlaybackAction (DesktopAction::next);
    }
   #endif
    std::unique_ptr<PlayerWindow> mainWindow;
};

#if JUCE_MAC && defined (MOONWAKE_SIGNED_CHECKS)
int runSignedBundleChecks (int, char**);

int main (int argc, char** argv)
{
    // Run checks before JUCE forwards the command line to an existing player.
    if (argc > 1 && std::strcmp (argv[1], "--moonwake-check") == 0)
        return runSignedBundleChecks (argc, argv);
    juce::JUCEApplicationBase::createInstance = [] () -> juce::JUCEApplicationBase* { return new MoonwakeApplication(); };
    return juce::JUCEApplicationBase::main (JUCE_MAIN_FUNCTION_ARGS);
}
#else
START_JUCE_APPLICATION (MoonwakeApplication)
#endif
