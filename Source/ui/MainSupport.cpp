#include "MainComponent.h"
#include "app/SupportDiagnostics.h"

void MainComponent::showHelp (std::optional<HelpTopics::Id> topic, bool welcome)
{
    if (! helpWindow)
        helpWindow = std::make_unique<HelpWindow> (skinAdapter, [this] (auto action) { performHelpAction (action); });
    if (auto* focus = juce::Component::getCurrentlyFocusedComponent(); focus && isParentOf (focus))
        focusBeforeHelp = focus;
    tooltipWindow.hideTip();
    if (desktopIntegration) desktopIntegration->cancelShortcutRecording();
    helpWindow->applySkin (appliedSkinSession ? appliedSkinSession : skinManager.activeSession(), controller.isDarkAppearance());
    helpWindow->show (*this, topic, welcome);
}

void MainComponent::closeHelp()
{
    if (! helpWindow || ! helpWindow->isVisible()) return;
    const bool restore = helpWindow->isActiveWindow();
    helpWindow->setVisible (false);
    if (restore && isShowing() && getPeer())
    {
        getTopLevelComponent()->toFront (true);
        if (focusBeforeHelp && focusBeforeHelp->isShowing() && focusBeforeHelp->isEnabled())
            focusBeforeHelp->grabKeyboardFocus();
    }
    focusBeforeHelp = nullptr;
}

void MainComponent::performHelpAction (HelpPanel::Action action)
{
    using Action = HelpPanel::Action;
    switch (action)
    {
        case Action::close: closeHelp(); break;
        case Action::saveSourceExample:
        case Action::saveSourceReference:
        {
           #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
            const bool example = action == Action::saveSourceExample;
            const auto file = juce::File::getSpecialLocation (juce::File::currentApplicationFile)
                .getChildFile ("Contents/Resources/ExtensionGuide")
                .getChildFile (example ? "MoonwakeLyrics.js" : "MusicSourceAPI.md");
            const auto suggested = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                .getChildFile (file.getFileName());
            sourceGuideChooser = std::make_unique<juce::FileChooser> (
                example ? "Save extension example" : "Save Source API guide", suggested, "*" + file.getFileExtension());
            using Browser = juce::FileBrowserComponent;
            sourceGuideChooser->launchAsync (Browser::saveMode | Browser::canSelectFiles | Browser::warnAboutOverwriting,
                [safe = juce::Component::SafePointer<MainComponent> (this), file] (const juce::FileChooser& chooser)
                {
                    const auto destination = chooser.getResult();
                    if (! safe || destination == juce::File{}) return;
                    if (! destination.hasFileExtension (file.getFileExtension()))
                        return safe->showStatus ("Save the file with the " + file.getFileExtension() + " extension.", true);
                    juce::TemporaryFile temporary (destination);
                    if (! file.copyFileTo (temporary.getFile()) || ! temporary.overwriteTargetFileWithTemporary())
                        safe->showStatus ("Could not save " + file.getFileName() + ".", true);
                    else safe->showStatus ("Saved " + destination.getFileName() + ".");
                });
           #endif
            break;
        }
        case Action::feedback:
        {
            if (! juce::URL ("https://github.com/SamKuler/Moonwake/issues/new").launchInDefaultBrowser())
            {
                showStatus ("Could not open GitHub. Visit github.com/SamKuler/Moonwake/issues.", true);
            }
            break;
        }
        case Action::licences:
        {
            const auto folder = HelpTopics::licenceDirectory();
            if (! folder.isDirectory())
                showStatus ("The licence folder is missing from this installation.", true);
            else if (! folder.startAsProcess())
                showStatus ("Could not open the licence folder.", true);
            break;
        }
        case Action::addMusic: chooseFiles(); break;
        case Action::sources: showSettings (SettingsSection::sources); break;
        case Action::audio: showSettings (SettingsSection::audio); break;
        case Action::signalPath: checkSignalPath(); break;
        case Action::plugins: showSettings (SettingsSection::plugins); break;
        case Action::shortcuts: showSettings (SettingsSection::shortcuts); break;
        case Action::diagnostics: exportDiagnostics(); break;
       #if JUCE_MAC
        case Action::exportWorkspace: case Action::importWorkspace:
            chooseSessionBackup (action == Action::importWorkspace, SessionBackup::Scope::workspace);
            break;
        case Action::backup: case Action::restore:
            chooseSessionBackup (action == Action::restore);
            break;
       #else
        case Action::exportWorkspace: case Action::importWorkspace:
        case Action::backup: case Action::restore: break;
       #endif
    }
}

void MainComponent::checkSignalPath()
{
    if (isShowing() && getPeer()) getTopLevelComponent()->toFront (true);
    if (deviceStatusLabel.isShowing()) showSignalPath (deviceStatusLabel);
    else if (miniOptionsButton.isShowing()) showSignalPath (miniOptionsButton);
    else showSignalPath (*this);
}

void MainComponent::exportDiagnostics()
{
    if (diagnosticsBusy)
    {
        showStatus ("A diagnostics export is already in progress.");
        return;
    }
    const auto suggested = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                               .getChildFile ("Moonwake Diagnostics.json");
    diagnosticsChooser = std::make_unique<juce::FileChooser> ("Export Diagnostics", suggested, "*.json");
    using Browser = juce::FileBrowserComponent;
    diagnosticsBusy = true;
    diagnosticsChooser->launchAsync (Browser::saveMode | Browser::canSelectFiles | Browser::warnAboutOverwriting,
        [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::FileChooser& chooser)
        {
            if (! safe) return;
            const auto file = chooser.getResult();
            if (file == juce::File{}) { safe->diagnosticsBusy = false; return; }
            if (! file.hasFileExtension ("json"))
            {
                safe->diagnosticsBusy = false;
                safe->showStatus ("Save diagnostics as a .json file.", true);
                return;
            }
            const auto snapshot = SupportDiagnostics::capture (safe->controller.getViewState(),
                safe->controller.getAudioInitialisationError().isNotEmpty(), safe->statusFeedback.error() != nullptr);
            safe->diagnosticsJob = std::async (std::launch::async, [safe, snapshot, file]
            {
                const auto result = SupportDiagnostics::exportFile (snapshot, file);
                juce::MessageManager::callAsync ([safe, result]
                {
                    if (! safe) return;
                    safe->diagnosticsBusy = false;
                    safe->showStatus (result.failed() ? result.getErrorMessage() : "Diagnostics saved locally.", result.failed());
                });
            });
        });
}
