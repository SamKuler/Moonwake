#include "ui/MainComponent.h"
#include "app/ProductPaths.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestProfile.h"
#include "fixtures/TestComponentPeer.h"
#include "fixtures/NativeTestWindow.h"

class HelpPanelTests final : public juce::UnitTest
{
    class Bridge final : public NowPlayingBridge
    {
        void setCommandHandler (CommandHandler) override {}
        void publish (const NowPlayingSnapshot&) override {}
        void clear() override {}
    };
public:
    HelpPanelTests() : UnitTest ("HelpPanel", "ui") {}
    void runTest() override
    {
        using Id = HelpTopics::Id;
        beginTest ("Help opens in one independently sized window and leaves device routing intact");
        auto isolated = ProductPaths::isolatedProfile();
        const auto root = ProductPaths::applicationDataRoot();
        expect (root.createDirectory().wasOk());
        DesktopPreferences prefs;
        prefs.weekly = prefs.menuBar = false;
        prefs.shortcuts.fill (DesktopShortcut {});
        expect (prefs.toXml().writeTo (root.getChildFile ("DesktopPreferences.xml")));
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        MainComponent main (std::move (backend), std::make_unique<Bridge>());
        main.setVisible (true);
        main.showHelp (Id::gettingStarted, true);
        const auto until = juce::Time::getMillisecondCounterHiRes() + 6000;
        while (main.restoreStatus == MainComponent::RestoreStatus::loading && juce::Time::getMillisecondCounterHiRes() < until)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expect (main.restoreStatus == MainComponent::RestoreStatus::ready);
        auto& window = *main.helpWindow;
        auto& help = *window.getContentComponent();
        expect (window.isVisible() && help.getTopLevelComponent() == &window && ! main.isParentOf (&help));
        expect (window.isResizable() && ! window.isCurrentlyModal());
        expect (main.activeLayoutState.onlineCatalogue == MusicSourceRuntime::available);
        const auto topicsForEdition = HelpTopics::search ({});
        const bool hasGuide = std::any_of (topicsForEdition.begin(), topicsForEdition.end(),
            [] (auto* topic) { return topic->id == Id::extensions; });
        expect (hasGuide == MusicSourceRuntime::available);
        const auto callbacks = device->callbackAttachments;
        const auto size = main.getBounds();
        const auto mix = main.controller.getOutputLayout();
        auto* search = dynamic_cast<juce::TextEditor*> (help.findChildWithID ("help.search"));
        auto* primary = dynamic_cast<juce::TextButton*> (help.findChildWithID ("help.primary"));
        auto* secondary = dynamic_cast<juce::TextButton*> (help.findChildWithID ("help.secondary"));
        auto* article = dynamic_cast<juce::Viewport*> (help.findChildWithID ("help.article"));
        auto* topics = dynamic_cast<juce::Viewport*> (help.findChildWithID ("help.topics"));
        if (! search || ! primary || ! secondary || ! article || ! topics) { expect (false); return; }
        expect (primary->isVisible() && secondary->isVisible());
        secondary->onClick();
        expect (window.isVisible() && main.settingsDrawerOpen && main.settingsSection == SettingsSection::audio);
        expect (main.getBounds() == size);
        expect (main.keyPressed (juce::KeyPress (juce::KeyPress::F1Key)));
        expect (window.isVisible() && main.helpWindow.get() == &window);
        beginTest ("Search drops old actions and articles and the selected result opens the matching settings");
        for (const auto& [query, expected] : std::array {
            std::pair { "signal flow", Id::mixerFlow }, std::pair { "LUFS", Id::metering },
            std::pair { "Pre-FX calibration", Id::vuCalibration }, std::pair { "post-fader send", Id::sendsAndBuses },
            std::pair { "monitor dim", Id::masterMonitoring } })
        {
            search->setText (query, false);
            search->onTextChange();
            const auto results = HelpTopics::search (query);
            expect (! results.empty() && results.front()->id == expected && article->getTitle() == results.front()->title, query);
        }
        search->setText ("no such topic 12345", false);
        search->onTextChange();
        expect (! primary->isVisible() && ! secondary->isVisible() && ! article->isVisible());
        search->setText ("vst3 troubleshooting", false);
        search->onTextChange();
        expect (article->isVisible() && primary->isVisible() && ! secondary->isVisible());
        primary->onClick();
        expect (window.isVisible() && main.settingsSection == SettingsSection::plugins);
        const auto filteredTopic = article->getTitle();
        window.closeButtonPressed();
        expect (! window.isVisible());
        main.showHelp();
        expect (main.helpWindow.get() == &window && window.isVisible());
        expect (search->getText() == "vst3 troubleshooting" && article->getTitle() == filteredTopic);

        beginTest ("About opens independent readers without replacing the filtered help page");
        main.showSettings (SettingsSection::about);
        main.finishPresentationAnimations();
        auto* privacy = dynamic_cast<juce::Button*> (main.skinBindings.find ("settings.about.privacy"));
        auto* licences = dynamic_cast<juce::Button*> (main.skinBindings.find ("settings.about.licences"));
        if (! privacy || ! licences) { expect (false); return; }
        privacy->onClick();
        licences->onClick();
        if (! main.privacyWindow || ! main.licencesWindow) { expect (false); return; }
        expect (window.isVisible() && main.privacyWindow->isVisible() && main.licencesWindow->isVisible());
        expect (main.privacyWindow->getContentComponent()->findChildWithID ("help.topics") == nullptr);
        main.privacyWindow->closeButtonPressed();
        main.licencesWindow->closeButtonPressed();
       #if ! JUCE_MAC
        for (auto id : { "help.privacy", "help.licences" })
        {
            auto* link = dynamic_cast<juce::Button*> (help.findChildWithID (id));
            if (! link || ! link->isVisible()) { expect (false); return; }
            link->onClick();
        }
        expect (main.privacyWindow->isVisible() && main.licencesWindow->isVisible());
        main.privacyWindow->closeButtonPressed();
        main.licencesWindow->closeButtonPressed();
       #endif
        main.showHelp();
        expect (window.isVisible() && ! main.licencesWindow->isVisible() && ! main.privacyWindow->isVisible());
        expect (search->getText() == "vst3 troubleshooting" && article->getTitle() == filteredTopic);

        beginTest ("A guide shortcut clears filtering and restores the article scroll position on reopen");
        main.showHelp (Id::shortcuts);
        window.setBounds (80, 80, 720, 460);
        expect (search->isEmpty() && article->getViewedComponent()->getHeight() > article->getHeight());
        article->setViewPosition (0, 90);
        const auto scroll = article->getViewPositionY();
        expect (scroll > 0);
        const auto helpBounds = window.getBounds();
        main.setSize (1040, 700);
        main.finishPresentationAnimations();
        expect (window.getBounds() == helpBounds);
        expect (window.keyPressed (juce::KeyPress ('w', juce::ModifierKeys::commandModifier, 0)));
        expect (! window.isVisible() && main.isVisible());
        main.showHelp();
        expect (window.getBounds() == helpBounds && article->getViewPositionY() == scroll);
        expect (main.controller.getOutputLayout() == mix && device->callbackAttachments == callbacks);

        beginTest ("The sources guide and catalogue follow the edition and library navigation stays local");
        window.closeButtonPressed();
        main.showMusicSources();
        main.finishPresentationAnimations();
        auto& sources = main.musicSourcesPanel;
        const auto child = [] (auto&& self, juce::Component& parent, const juce::String& name) -> juce::Component*
        {
            for (auto* c : parent.getChildren())
            {
                if (c->getTitle() == name) return c;
                if (auto* match = self (self, *c, name)) return match;
            }
            return nullptr;
        };
        auto* extensions = dynamic_cast<juce::Button*> (child (child, sources, "Extensions settings"));
        auto* guide = dynamic_cast<juce::Button*> (child (child, sources, "Music source developer guide"));
        expect ((extensions != nullptr) == MusicSourceRuntime::available);
        expect ((guide != nullptr) == MusicSourceRuntime::available);
        if (extensions && guide)
        {
            extensions->onClick();
            main.finishPresentationAnimations();
            expect (guide->isVisible() && sources.isVisible() && ! guide->getBounds().isEmpty());
            guide->onClick();
            expect (window.isVisible() && primary->isVisible() && secondary->isVisible());
            window.closeButtonPressed();
            expect (guide->isVisible() && sources.isVisible() && main.settingsSection == SettingsSection::sources);
        }
        main.showOnlineCatalogue();
        expect ((main.musicLibraryPanel.page() == MusicLibraryPanel::Page::online) == MusicSourceRuntime::available);
        std::vector<TrackMetadataResult> prepared;
        for (const auto& name : { "Daybreak", "Tidal Lines", "Cloud Cover", "Midnight Ferry", "After the Rain", "Open Water" })
        {
            TrackMetadataResult entry;
            entry.ok = true;
            entry.track = TrackItem (root.getChildFile (juce::String (name) + ".wav"), name, 187.0 + 7.0 * static_cast<double> (prepared.size()));
            entry.track.artist = prepared.size() % 2 == 0 ? "Example Ensemble" : "North";
            entry.track.album = prepared.size() % 2 == 0 ? "First Light" : "At Sea";
            prepared.push_back (entry);
        }
        main.controller.importPreparedTracks (prepared, "all");
        const auto& songs = main.controller.getLibrary().getTracks();
        expect (songs.size() == prepared.size());
        if (! songs.empty()) main.controller.setTrackFavourites ({ songs.front().id }, true);
        main.musicLibraryPanel.showLibrary();
        main.musicLibraryPanel.selectCollection ("daily");
        main.finishPresentationAnimations();
        expect (main.musicLibraryPanel.currentTracks().size() == prepared.size());
        expect (main.controller.getPlaylist().getTracks().empty() && device->callbackAttachments == callbacks);

        beginTest ("Reading, navigation and action targets stay separate across themes and window sizes");
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_HELP_CAPTURES", {});
        for (const auto theme : { AppearanceMode::dark, AppearanceMode::light })
        {
            main.appearanceModeBox.setSelectedId (static_cast<int> (theme) + 1, juce::sendNotificationSync);
            for (const int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                main.finishPresentationAnimations();
                if (! main.appliedSkinSession) { expect (false, "Help requires an active skin session"); return; }
                main.appliedSkinSession->animations().setReduceMotionEnabled (true);
                window.setSize (width == 1040 ? 720 : 880, width == 1040 ? 460 : 600);
                const auto capture = [&] (juce::Component& target, const juce::String& name)
                {
                    if (captures.isEmpty()) return;
                    main.finishPresentationAnimations();
                    const auto file = juce::File (captures).getChildFile (juce::String (theme == AppearanceMode::dark ? "dark-" : "light-")
                        + juce::String (width) + "-" + name.replaceCharacter (' ', '-') + ".png");
                    juce::FileOutputStream out (file);
                    expect (out.openedOk() && out.setPosition (0) && out.truncate().wasOk());
                    const auto snapshot = target.createComponentSnapshot (target.getLocalBounds(), true, 1.0f);
                    expect (juce::PNGImageFormat().writeImageToStream (snapshot, out));
                };
                main.musicLibraryPanel.selectCollection ("daily");
                capture (main, "Daily Mix");
                main.showMusicSources();
                capture (main, "Sources");
                main.showSettings (SettingsSection::about);
                main.finishPresentationAnimations();
                for (auto* control : { privacy, licences })
                {
                    const auto centre = main.getLocalPoint (control, control->getLocalBounds().getCentre());
                    expect (main.getComponentAt (centre) == control, control->getComponentID() + " must receive clicks");
                }
                capture (main, "About");
                privacy->onClick();
                main.privacyWindow->setSize (window.getWidth(), window.getHeight());
                capture (*main.privacyWindow->getContentComponent(), "Privacy Policy");
                main.privacyWindow->closeButtonPressed();
                for (const auto* topic : HelpTopics::search ({}))
                {
                    main.showHelp (topic->id, topic->id == Id::gettingStarted);
                    expect (search->isEmpty() && article->isVisible() && ! article->getBounds().isEmpty());
                    expect (article->getViewPositionY() == 0);
                    expect (article->getTitle() == topic->title);
                    if (topic->id == Id::gettingStarted)
                        expect (article->getViewedComponent()->getHeight() <= article->getHeight(), "Welcome fits at minimum size");
                    expect (! topics->getBounds().intersects (article->getBounds()));
                    int selected = 0;
                    for (auto* row : topics->getViewedComponent()->getChildren())
                        if (auto* button = dynamic_cast<juce::TextButton*> (row); button && button->getToggleState())
                        {
                            expect (topics->getViewArea().contains (button->getBounds()));
                            ++selected;
                        }
                    expectEquals (selected, 1);
                    for (auto* button : { primary, secondary })
                        if (button->isVisible())
                        {
                            expect (help.getLocalBounds().contains (button->getBounds()));
                            expect (! button->getBounds().intersects (article->getBounds()));
                        }
                    if (captures.isNotEmpty() && (topic->id == Id::gettingStarted || topic->id == Id::shortcuts
                        || topic->id == Id::support || topic->id == Id::noSound || topic->id == Id::extensions
                        || topic->id == Id::vuCalibration || topic->id == Id::sendsAndBuses || topic->id == Id::mixerFlow))
                        capture (help, topic->title);
                }
                main.showHelp (Id::gettingStarted);
                int headings = 0;
                int bottom = 0;
                for (auto* item : topics->getViewedComponent()->getChildren())
                {
                    if (! item->isVisible()) continue;
                    if (dynamic_cast<juce::Label*> (item)) ++headings;
                    expect (item->getY() >= bottom);
                    bottom = item->getBottom();
                }
                expectEquals (headings, hasGuide ? 5 : 4);
                expect (help.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
                expect (! window.isVisible());
            }
        }
        beginTest ("Clearing ranked matches restores all groups and the guide order through keyboard dispatch");
        {
            TestUiRoot host;
            HelpPanel guidePanel (main.skinAdapter, HelpPanel::Section::guide, [] (auto) {});
            host.setSize (720, 460);
            host.addAndMakeVisible (guidePanel);
            host.addToDesktop (0);
            host.setVisible (true);
            guidePanel.setBounds (host.getLocalBounds());
            guidePanel.applySkin (main.appliedSkinSession, false);
            guidePanel.open ({}, false);
            guidePanel.focusSearch();
            auto* field = dynamic_cast<juce::TextEditor*> (guidePanel.findChildWithID ("help.search"));
            auto* page = guidePanel.findChildWithID ("help.article");
            if (! field || ! page) { expect (false); return; }
            const auto typeQuery = [&]
            {
                host.getPeer()->handleKeyPress (juce::KeyPress ('A', {}, 'a'));
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                expect (page->getTitle() != topicsForEdition.front()->title);
            };
            typeQuery();
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey));
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (field->isEmpty() && page->getTitle() == topicsForEdition.front()->title);
            typeQuery();
            const auto ranked = page->getTitle();
            field->setText ({});
            guidePanel.setSize (880, 600);
            expect (page->getTitle() == ranked);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            for (const auto* topic : topicsForEdition)
            {
                expect (page->getTitle() == topic->title);
                host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::downKey));
            }
            host.removeFromDesktop();
        }
       #if JUCE_MAC || JUCE_WINDOWS
        if (juce::SystemStats::getEnvironmentVariable ("MOONWAKE_HELP_NATIVE", {}) == "1")
        {
            beginTest ("The native help window moves separately and returns focus on close");
            main.addToDesktop (juce::ComponentPeer::windowHasTitleBar);
            activateNativeTestWindow (main);
            const auto playerBounds = main.getBounds();
            main.showHelp (Id::shortcuts);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (180);
            expect (window.isOnDesktop() && window.getPeer() != main.getPeer() && search->hasKeyboardFocus (true));
            auto* peer = window.getPeer();
            const auto firstBounds = window.getBounds();
            window.setTopLeftPosition (firstBounds.getPosition().translated (32, 10));
            main.showHelp();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (90);
            expect (peer == window.getPeer() && window.getBounds() != firstBounds && main.getBounds() == playerBounds);
            window.closeButtonPressed();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (180);
            expect (! window.isVisible() && main.getPeer()->isFocused());
            main.removeFromDesktop();
        }
       #endif
    }
};
static HelpPanelTests helpPanelTests;

class LicenceBrowserTests final : public juce::UnitTest
{
public:
    LicenceBrowserTests() : UnitTest ("LicenceBrowser", "ui") {}

    void runTest() override
    {
        beginTest ("Bundled components open their original notices in a selectable, read-only panel");
        auto isolated = ProductPaths::isolatedProfile();
        const auto root = ProductPaths::applicationDataRoot();
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        {
            HelpPanel privacy (adapter, HelpPanel::Section::privacy, {});
            privacy.applySkin (session, false);
            privacy.setSize (420, 240);
            privacy.open ({}, false);
            auto* viewport = dynamic_cast<juce::Viewport*> (privacy.findChildWithID ("help.article"));
            if (! viewport) { expect (false); return; }
            viewport->setViewPosition (0, 36);
            expectEquals (viewport->getViewPositionY(), 36);
            const auto previous = I18n::currentLanguage();
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            expectEquals (viewport->getViewPositionY(), 36);
            I18n::setLanguage (previous);
        }
        const auto input = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_LICENCE_DIR", {});
        const auto folder = input.isEmpty() ? root.getChildFile ("licenses")
                                            : juce::File::getCurrentWorkingDirectory().getChildFile (input);
        const auto single = folder.getChildFile ("signalsmith-linear/LICENSE.txt");
        const auto webp = folder.getChildFile ("juce-dependencies/modules/juce_graphics/image_formats/libwebp");
        if (input.isEmpty())
        {
            expect (single.getParentDirectory().createDirectory().wasOk() && webp.createDirectory().wasOk());
            expect (single.replaceWithText ("Example licence"));
            expect (webp.getChildFile ("COPYING").replaceWithText (juce::String::repeatedString ("Example copyright\n", 48)));
            expect (webp.getChildFile ("PATENTS").replaceWithText ("Example patent grant"));
            expect (folder.getChildFile ("manifest.json").replaceWithText ("{}"));
        }
        std::optional<HelpPanel::Action> dispatched;
        HelpPanel panel (adapter, HelpPanel::Section::licences, [&] (auto action) { dispatched = action; }, folder);
        panel.setLookAndFeel (&adapter);
        auto* search = dynamic_cast<juce::TextEditor*> (panel.findChildWithID ("help.search"));
        auto* topics = dynamic_cast<juce::Viewport*> (panel.findChildWithID ("help.topics"));
        auto* article = panel.findChildWithID ("help.article");
        auto* licence = dynamic_cast<juce::TextEditor*> (panel.findChildWithID ("help.licence"));
        auto* files = dynamic_cast<juce::TextButton*> (panel.findChildWithID ("help.files"));
        if (! search || ! topics || ! article || ! licence || ! files) { expect (false); return; }
        const auto filter = [&] (const juce::String& query)
        {
            search->setText (query, false);
            search->onTextChange();
        };
        const auto row = [&] (const juce::String& name)
        {
            for (auto* item : topics->getViewedComponent()->getChildren())
                if (item->isVisible() && item->getTitle() == name) return dynamic_cast<juce::TextButton*> (item);
            return static_cast<juce::TextButton*> (nullptr);
        };

        const auto output = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_LICENCE_CAPTURES", {});
        for (bool dark : { false, true })
        {
            panel.applySkin (session, dark);
            for (int width : { 720, 880 })
            {
                panel.setSize (width, width == 720 ? 460 : 600);
                const auto capture = [&] (const juce::String& name)
                {
                    if (output.isEmpty()) return;
                    const auto target = juce::File::getCurrentWorkingDirectory().getChildFile (output);
                    expect (target.createDirectory().wasOk());
                    const auto file = target.getChildFile (juce::String (dark ? "dark-" : "light-") + juce::String (width)
                                                            + "-" + name + ".png");
                    juce::FileOutputStream out (file);
                    expect (out.openedOk() && out.setPosition (0) && out.truncate().wasOk());
                    expect (juce::PNGImageFormat().writeImageToStream (panel.createComponentSnapshot (panel.getLocalBounds()), out));
                };
                filter ({});
                panel.open (HelpTopics::Id::licences, false);
                expect (! article->isVisible() && licence->isVisible() && files->isEnabled());
                expect (panel.getLocalBounds().contains (files->getBounds()));
                expect (! files->getBounds().intersects (topics->getBounds()));
                expect ((row ("libwebm") != nullptr) == folder.getChildFile ("object-audio/libwebm").isDirectory());
                capture ("catalogue");
                auto* component = row ("Signalsmith Linear");
                if (! component) { expect (false); return; }
                component->onClick();
                expect (component->getToggleState() && licence->isVisible() && licence->isReadOnly() && ! article->isVisible());
                expect (! licence->getBounds().isEmpty() && ! topics->getBounds().intersects (licence->getBounds()));
                expect (! licence->getBounds().intersects (files->getBounds()));
                capture ("component");
                licence->selectAll();
                expectEquals (licence->getHighlightedText(), single.loadFileAsString().replace ("\r\n", "\n"));
                if (input.isNotEmpty())
                {
                    filter ("VST3 SDK");
                    const auto sdk = folder.getChildFile ("juce-dependencies/modules/juce_audio_processors_headless/format_types/VST3_SDK");
                    const auto terms = sdk.getChildFile ("LICENSE.txt").loadFileAsString().replace ("\r\n", "\n");
                    expect (terms.isNotEmpty() && licence->getText() == terms, "The VST3 SDK terms should appear once");
                    capture ("vst3");
                    filter ("JUCE");
                    capture ("juce");
                    filter ({});
                }
                if (row ("libwebm"))
                {
                    filter ("libwebm");
                    const auto notice = folder.getChildFile ("object-audio/libwebm/LICENSE.TXT").loadFileAsString();
                    const auto terms = folder.getChildFile ("object-audio/libwebm/PATENTS.TXT").loadFileAsString();
                    expect (notice.isNotEmpty() && terms.isNotEmpty() && licence->getText() == notice + "\n\n" + terms);
                    capture ("libwebm");
                }
            }
        }

        beginTest ("Search keeps related notices and the original folder accessible");
        filter ("WEBP");
        expect (row ("libwebp") && row ("libwebp")->getToggleState() && ! row ("Signalsmith Linear"));
        for (auto* name : { "COPYING", "PATENTS" })
        {
            const auto notice = webp.getChildFile (name).loadFileAsString().replace ("\r\n", "\n");
            expect (notice.isNotEmpty() && licence->getText().contains (notice));
        }
        filter ("missing component");
        expect (! article->isVisible() && ! licence->isVisible() && files->isVisible());
        files->onClick();
        expect (dispatched == HelpPanel::Action::showLicenceFiles);
        beginTest ("Escape restores matching rows and keyboard navigation follows the focused control");
        TestUiRoot host;
        host.setSize (panel.getWidth(), panel.getHeight());
        host.addAndMakeVisible (panel);
        host.addToDesktop (0);
        host.setVisible (true);
        panel.focusSearch();
        const auto press = [&] (int code)
        {
            host.getPeer()->handleKeyPress (juce::KeyPress (code));
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        };
        expect (search->hasKeyboardFocus (true));
        press (juce::KeyPress::escapeKey);
        expect (search->isEmpty() && row ("Signalsmith Linear") && licence->isVisible(), "Escape clears both filter and field");

        filter ({});
        const auto entries = HelpTopics::licenceCatalogue (folder);
        if (entries.size() < 2) { expect (false); return; }
        auto* first = row (entries.front().title);
        auto* second = row (entries[1].title);
        if (! first || ! second) { expect (false); return; }
        press (juce::KeyPress::downKey);
        expect (second->getToggleState() && search->hasKeyboardFocus (true), "Down in search selects the next match");
        first->onClick();
        first->grabKeyboardFocus();
        press (juce::KeyPress::downKey);
        expect (second->getToggleState() && second->hasKeyboardFocus (true), "Down in the list moves selection and focus together");
        const auto initialLanguage = I18n::currentLanguage();
        I18n::setLanguage (I18n::Language::simplifiedChinese);
        second = row (entries[1].title);
        expect (second && second->getToggleState() && second->hasKeyboardFocus (true));
        I18n::setLanguage (initialLanguage);
        auto* longNotice = row ("libwebp");
        if (! longNotice) { expect (false); return; }
        longNotice->onClick();
        panel.focusSearch();
        press (juce::KeyPress::returnKey);
        expect (licence->hasKeyboardFocus (true));
        const auto firstLine = [&] { return licence->getCaretRectangleForCharIndex (0).getY(); };
        const auto top = firstLine();
        press (juce::KeyPress::downKey);
        expect (firstLine() < top && longNotice->getToggleState() && licence->hasKeyboardFocus (true),
                "Down scrolls the current notice without changing component");
        const auto scrolled = firstLine();
        I18n::setLanguage (I18n::Language::simplifiedChinese);
        expectEquals (firstLine(), scrolled);
        I18n::setLanguage (initialLanguage);
        longNotice = row ("libwebp");
        if (! longNotice) { expect (false); return; }
        press (juce::KeyPress::upKey);
        expect (firstLine() == top && longNotice->getToggleState() && licence->hasKeyboardFocus (true),
                "Up restores the first line of the same notice");
        host.removeFromDesktop();
        panel.setLookAndFeel (nullptr);
    }
};
static LicenceBrowserTests licenceBrowserTests;
