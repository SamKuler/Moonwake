#include "i18n/TranslationManager.h"
#include "MainComponent.h"
#include "app/SupportDiagnostics.h"

void MainComponent::showHelp (std::optional<HelpTopics::Id> topic, bool welcome)
{
    using Section = HelpPanel::Section;
    const auto show = [&] (std::unique_ptr<HelpWindow>& window, Section section)
    {
        if (! window)
            window = std::make_unique<HelpWindow> (skinAdapter, section, [this] (auto action) { performHelpAction (action); });
        window->applySkin (appliedSkinSession ? appliedSkinSession : skinManager.activeSession(), controller.isDarkAppearance());
        window->show (*this, topic, welcome);
    };
    tooltipWindow.hideTip();
    if (desktopIntegration) desktopIntegration->cancelShortcutRecording();
    if (topic == HelpTopics::Id::privacy) show (privacyWindow, Section::privacy);
    else if (topic == HelpTopics::Id::licences) show (licencesWindow, Section::licences);
    else show (helpWindow, Section::guide);
}

void MainComponent::performHelpAction (HelpPanel::Action action)
{
    using Action = HelpPanel::Action;
    switch (action)
    {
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
                example ? I18n::tr ("player.saveExtensionExample") : I18n::tr ("player.saveSourceAPIGuide"), suggested, "*" + file.getFileExtension());
            using Browser = juce::FileBrowserComponent;
            sourceGuideChooser->launchAsync (Browser::saveMode | Browser::canSelectFiles | Browser::warnAboutOverwriting,
                [safe = juce::Component::SafePointer<MainComponent> (this), file] (const juce::FileChooser& chooser)
                {
                    const auto destination = chooser.getResult();
                    if (! safe || destination == juce::File{}) return;
                    if (! destination.hasFileExtension (file.getFileExtension()))
                        return safe->showStatus (I18n::tr ("player.saveTheFileWithThe") + file.getFileExtension() + I18n::tr ("player.extension"), true);
                    juce::TemporaryFile temporary (destination);
                    if (! file.copyFileTo (temporary.getFile()) || ! temporary.overwriteTargetFileWithTemporary())
                        safe->showStatus (I18n::tr ("player.couldNotSave") + file.getFileName() + ".", true);
                    else safe->showStatus (I18n::tr ("player.saved") + destination.getFileName() + ".");
                });
           #endif
            break;
        }
        case Action::feedback:
        {
            if (! juce::URL ("https://github.com/SamKuler/Moonwake/issues/new").launchInDefaultBrowser())
            {
                showStatus (I18n::tr ("player.couldNotOpenGitHubVisitGithubCom"), true);
            }
            break;
        }
        case Action::privacy: showHelp (HelpTopics::Id::privacy); break;
        case Action::licences: showHelp (HelpTopics::Id::licences); break;
        case Action::showLicenceFiles:
        {
            const auto folder = HelpTopics::licenceDirectory();
            if (! folder.isDirectory())
                showStatus (I18n::tr ("player.theLicenceFolderIsMissingFromThis"), true);
            else if (! folder.startAsProcess())
                showStatus (I18n::tr ("player.couldNotOpenTheLicenceFolder"), true);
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
        showStatus (I18n::tr ("player.aDiagnosticsExportIsAlreadyInProgress"));
        return;
    }
    const auto suggested = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                               .getChildFile ("Moonwake Diagnostics.json");
    diagnosticsChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.exportDiagnosticsLabel"), suggested, "*.json");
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
                safe->showStatus (I18n::tr ("player.saveDiagnosticsAsAJsonFile"), true);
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
                    safe->showStatus (result.failed() ? result.getErrorMessage() : I18n::tr ("player.diagnosticsSavedLocally"), result.failed());
                });
            });
        });
}
