#include <juce_gui_extra/juce_gui_extra.h>

#include "app/ProductIdentity.h"
#include "app/RemotePlaybackService.h"
#include "plugins/PluginControlScope.h"
#include "ui/PlayerWindow.h"

#if JUCE_WINDOWS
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
        commands.registerAllCommandsForTarget (this);
        commands.setFirstCommandTarget (this);
        applicationMenu.addItem (30, "About Moonwake");
        applicationMenu.addCommandItem (&commands, settingsCommand);
        applicationMenu.addSeparator();
        juce::MenuBarModel::setMacMainMenu (this, &applicationMenu);
       #endif
        mainWindow = std::make_unique<PlayerWindow> (getApplicationName());
        mainWindow->importCommandLine (commandLine);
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
        info.setInfo ("Settings...", "Open Moonwake settings", "Application", 0);
        info.addDefaultKeypress (',', juce::ModifierKeys::commandModifier);
    }
    bool perform (const juce::ApplicationCommandTarget::InvocationInfo& info) override
    {
        if (info.commandID != settingsCommand) return juce::JUCEApplication::perform (info);
        if (mainWindow) mainWindow->showSettings();
        return true;
    }
    juce::PopupMenu applicationMenu;
    juce::StringArray getMenuBarNames() override { return { "Playback", "View", "Help" }; }
    juce::PopupMenu getMenuForIndex (int index, const juce::String&) override
    {
        juce::PopupMenu menu;
        if (index == 0)
        {
            menu.addItem (40, "Play / Pause", mainWindow && mainWindow->isPlaybackActionEnabled (DesktopAction::playPause));
            menu.addItem (41, "Previous", mainWindow && mainWindow->isPlaybackActionEnabled (DesktopAction::previous));
            menu.addItem (42, "Next", mainWindow && mainWindow->isPlaybackActionEnabled (DesktopAction::next));
            menu.addSeparator();
            menu.addItem (24, juce::String::fromUTF8 ("Video for Current Song…"));
        }
        else if (index == 1)
        {
            menu.addItem (2, "Online Catalogue");
            menu.addSeparator();
            menu.addItem (20, "Show / Hide Desktop Lyrics");
            menu.addItem (21, "Unlock Desktop Lyrics");
            menu.addSeparator();
            menu.addItem (1, "Visualizer");
            juce::PopupMenu plots;
            for (const auto plot : visualiserPlots)
                plots.addItem (4 + static_cast<int> (plot), "New " + juce::String (visualiserPlotTitles[static_cast<size_t> (plot)]) + " Window",
                               mainWindow != nullptr);
            menu.addSubMenu ("Analysis Windows", plots);
        }
        else if (index == 2) menu.addItem (23, juce::String::fromUTF8 ("Check for Updates…"));
        return menu;
    }
    void menuItemSelected (int item, int) override
    {
        if (! mainWindow) return;
        if (juce::isPositiveAndBelow (item - 4, static_cast<int> (visualiserPlots.size())))
            mainWindow->showVisualizerWindow (static_cast<VisualiserPlot> (item - 4));
        if (item == 1) mainWindow->showVisualizer();
        if (item == 2) mainWindow->showOnlineCatalogue();
        if (item == 20) mainWindow->toggleDesktopLyrics();
        if (item == 21) mainWindow->unlockDesktopLyrics();
        if (item == 23) mainWindow->checkForUpdates();
        if (item == 24) mainWindow->showVideoOptions();
        if (item == 30) mainWindow->showSettings (SettingsSection::about);
        if (item == 40) mainWindow->performPlaybackAction (DesktopAction::playPause);
        if (item == 41) mainWindow->performPlaybackAction (DesktopAction::previous);
        if (item == 42) mainWindow->performPlaybackAction (DesktopAction::next);
    }
   #endif
    std::unique_ptr<PlayerWindow> mainWindow;
};

START_JUCE_APPLICATION (MoonwakeApplication)
