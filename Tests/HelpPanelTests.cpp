#include "ui/MainComponent.h"
#include "app/ProductPaths.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestProfile.h"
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
        main.closeHelp();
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
            main.closeHelp();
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
                main.appliedSkinSession->animations().setReduceMotionEnabled (true);
                window.setSize (width == 1040 ? 720 : 880, width == 1040 ? 460 : 600);
                const auto capture = [&] (const juce::String& name)
                {
                    if (captures.isEmpty()) return;
                    main.finishPresentationAnimations();
                    const auto file = juce::File (captures).getChildFile (juce::String (theme == AppearanceMode::dark ? "dark-" : "light-")
                        + juce::String (width) + "-" + name.replaceCharacter (' ', '-') + ".png");
                    juce::FileOutputStream out (file);
                    expect (out.openedOk() && out.setPosition (0) && out.truncate().wasOk());
                    auto& target = window.isVisible() ? help : static_cast<juce::Component&> (main);
                    const auto snapshot = target.createComponentSnapshot (target.getLocalBounds(), true, 1.0f);
                    expect (juce::PNGImageFormat().writeImageToStream (snapshot, out));
                };
                main.musicLibraryPanel.selectCollection ("daily");
                capture ("Daily Mix");
                main.showMusicSources();
                capture ("Sources");
                for (const auto* topic : HelpTopics::search ({}))
                {
                    main.showHelp (topic->id, topic->id == Id::gettingStarted);
                    expect (search->isEmpty() && article->isVisible() && ! article->getBounds().isEmpty());
                    expect (article->getViewPositionY() == 0);
                    expect (! topics->getBounds().intersects (article->getBounds()));
                    int selected = 0;
                    for (auto* row : topics->getViewedComponent()->getChildren())
                        if (auto* button = dynamic_cast<juce::TextButton*> (row); button && button->getToggleState())
                            ++selected;
                    expectEquals (selected, 1);
                    for (auto* button : { primary, secondary })
                        if (button->isVisible())
                        {
                            expect (help.getLocalBounds().contains (button->getBounds()));
                            expect (! button->getBounds().intersects (article->getBounds()));
                        }
                    if (captures.isNotEmpty() && (topic->id == Id::gettingStarted || topic->id == Id::shortcuts
                        || topic->id == Id::support || topic->id == Id::privacy || topic->id == Id::noSound || topic->id == Id::extensions))
                        capture (topic->title);
                }
                expect (help.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
                expect (! window.isVisible());
            }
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
        const auto input = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_LICENCE_DIR", {});
        const auto folder = input.isEmpty() ? root.getChildFile ("licenses")
                                            : juce::File::getCurrentWorkingDirectory().getChildFile (input);
        const auto single = folder.getChildFile ("signalsmith-linear/LICENSE.txt");
        const auto webp = folder.getChildFile ("juce-dependencies/modules/juce_graphics/image_formats/libwebp");
        if (input.isEmpty())
        {
            expect (single.getParentDirectory().createDirectory().wasOk() && webp.createDirectory().wasOk());
            expect (single.replaceWithText ("Example licence"));
            expect (webp.getChildFile ("COPYING").replaceWithText ("Example copyright"));
            expect (webp.getChildFile ("PATENTS").replaceWithText ("Example patent grant"));
            expect (folder.getChildFile ("manifest.json").replaceWithText ("{}"));
        }
        std::optional<HelpPanel::Action> dispatched;
        HelpPanel panel (adapter, [&] (auto action) { dispatched = action; }, folder);
        panel.setLookAndFeel (&adapter);
        auto* search = dynamic_cast<juce::TextEditor*> (panel.findChildWithID ("help.search"));
        auto* topics = dynamic_cast<juce::Viewport*> (panel.findChildWithID ("help.topics"));
        auto* article = panel.findChildWithID ("help.article");
        auto* licence = dynamic_cast<juce::TextEditor*> (panel.findChildWithID ("help.licence"));
        auto* files = dynamic_cast<juce::TextButton*> (panel.findChildWithID ("help.primary"));
        auto* back = dynamic_cast<juce::TextButton*> (panel.findChildWithID ("help.secondary"));
        if (! search || ! topics || ! article || ! licence || ! files || ! back) { expect (false); return; }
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
                panel.open (HelpTopics::Id::licences, false);
                expect (article->isVisible() && ! licence->isVisible() && files->isEnabled());
                expect (panel.getLocalBounds().contains (files->getBounds()) && panel.getLocalBounds().contains (back->getBounds()));
                expect (! files->getBounds().intersects (back->getBounds()));
                expect ((row ("FFmpeg") != nullptr) == folder.getChildFile ("object-audio/ffmpeg").isDirectory());
                expect ((row ("Distribution notices") != nullptr) == folder.getChildFile ("THIRD_PARTY_NOTICES.md").existsAsFile());
                capture ("overview");
                auto* component = row ("Signalsmith Linear");
                if (! component) { expect (false); return; }
                component->onClick();
                expect (component->getToggleState() && licence->isVisible() && licence->isReadOnly() && ! article->isVisible());
                expect (! licence->getBounds().isEmpty() && ! topics->getBounds().intersects (licence->getBounds()));
                expect (! licence->getBounds().intersects (files->getBounds()));
                capture ("component");
                licence->selectAll();
                expectEquals (licence->getHighlightedText(), single.loadFileAsString().replace ("\r\n", "\n"));
                if (row ("FFmpeg"))
                {
                    filter ("FFmpeg");
                    expectEquals (licence->getText(), folder.getChildFile ("object-audio/ffmpeg/COPYING.LGPLv2.1").loadFileAsString());
                    capture ("ffmpeg");
                }
            }
        }

        beginTest ("Search groups related notices and keeps the folder and return actions available");
        filter ("WEBP");
        expect (row ("libwebp") && row ("libwebp")->getToggleState() && ! row ("Signalsmith Linear"));
        for (auto* name : { "COPYING", "PATENTS" })
        {
            const auto notice = webp.getChildFile (name).loadFileAsString().replace ("\r\n", "\n");
            expect (notice.isNotEmpty() && licence->getText().contains (notice));
        }
        filter ("missing component");
        expect (! article->isVisible() && ! licence->isVisible() && back->isVisible() && files->isVisible());
        files->onClick();
        expect (dispatched == HelpPanel::Action::licences);
        back->onClick();
        filter ("third-party licences");
        search->onReturnKey();
        expect (row ("Signalsmith Linear") && search->isEmpty());
        back->onClick();
        expect (search->getText() == "third-party licences" && ! row ("Signalsmith Linear"));
        panel.setLookAndFeel (nullptr);
    }
};
static LicenceBrowserTests licenceBrowserTests;
