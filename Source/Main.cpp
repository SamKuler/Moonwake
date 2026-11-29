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
        mainWindow = std::make_unique<PlayerWindow> (getApplicationName());
        mainWindow->importCommandLine (commandLine);
       #if JUCE_MAC
        juce::MenuBarModel::setMacMainMenu (this);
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
    juce::StringArray getMenuBarNames() override { return { "View" }; }
    juce::PopupMenu getMenuForIndex (int, const juce::String&) override
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Visualizer");
        juce::PopupMenu plots;
        for (const auto plot : visualiserPlots)
            plots.addItem (4 + static_cast<int> (plot), "New " + juce::String (visualiserPlotTitles[static_cast<size_t> (plot)]) + " window",
                           mainWindow != nullptr);
        menu.addSubMenu ("Analysis windows", plots);
        menu.addItem (2, "Online catalogue");
        menu.addItem (3, juce::String::fromUTF8 ("Music sources…"));
        return menu;
    }
    void menuItemSelected (int item, int) override
    {
        if (! mainWindow) return;
        if (juce::isPositiveAndBelow (item - 4, static_cast<int> (visualiserPlots.size())))
            mainWindow->showVisualizerWindow (static_cast<VisualiserPlot> (item - 4));
        if (item == 1) mainWindow->showVisualizer();
        if (item == 2) mainWindow->showOnlineCatalogue();
        if (item == 3) mainWindow->showMusicSources();
    }
   #endif
    std::unique_ptr<PlayerWindow> mainWindow;
};

START_JUCE_APPLICATION (MoonwakeApplication)
