#include "ui/MainComponent.h"
#include "app/ProductPaths.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestProfile.h"
#include "fixtures/TestComponentPeer.h"

class ListeningDiscoveryTests final : public juce::UnitTest
{
    class Bridge final : public NowPlayingBridge
    {
        void setCommandHandler (CommandHandler) override {}
        void publish (const NowPlayingSnapshot&) override {}
        void clear() override {}
    };

public:
    ListeningDiscoveryTests() : UnitTest ("Listening discovery navigation", "ui") {}

    void runTest() override
    {
        beginTest ("The default skin opens with an isolated offline device");
        auto isolated = ProductPaths::isolatedProfile();
        const auto root = ProductPaths::applicationDataRoot();
        expect (root.createDirectory().wasOk());
        DesktopPreferences prefs;
        prefs.weekly = prefs.menuBar = false;
        prefs.shortcuts.fill (DesktopShortcut {});
        expect (prefs.toXml().writeTo (root.getChildFile ("DesktopPreferences.xml")));
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        TestUiRoot host;
        MainComponent main (std::move (backend), std::make_unique<Bridge>());
        host.setSize (1240, 800);
        host.addAndMakeVisible (main);
        host.addToDesktop (0);
        host.setVisible (true);
        const auto until = juce::Time::getMillisecondCounterHiRes() + 12000;
        while (main.restoreStatus == MainComponent::RestoreStatus::loading && juce::Time::getMillisecondCounterHiRes() < until)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expect (main.restoreStatus == MainComponent::RestoreStatus::ready);
        main.musicLibraryPanel.showPlayer();
        expect (main.appliedSkinSession != nullptr);
        if (! main.appliedSkinSession) return;
        main.appliedSkinSession->animations().setReduceMotionEnabled (true);
        beginTest ("Output options in the listening preset menu save a setup for the active device");
        auto& presets = main.listeningPresetControls;
        juce::PopupMenu presetMenu;
        if (auto select = presets.appendOutputOptions (presetMenu))
            for (juce::PopupMenu::MenuItemIterator it (presetMenu); it.next();)
            {
                const auto& item = it.getItem();
                if (item.text == "Remember setup for this output" && item.isEnabled)
                    select (item.itemID);
            }
        expect (main.controller.hasDeviceProfile());
        beginTest ("Home, search and Radio keep the player, device and navigation history intact");
        const auto version = main.controller.getPlaybackQueueVersion();
        const auto setups = device->setupChanges;
        const auto capture = [&] (const juce::String& name)
        {
            const auto directory = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_DISCOVERY_CAPTURE_DIR", {});
            if (directory.isEmpty()) return;
            auto file = juce::File (directory).getChildFile (name + ".png");
            auto stream = file.createOutputStream();
            expect (stream && juce::PNGImageFormat().writeImageToStream (main.createComponentSnapshot (main.getLocalBounds()), *stream));
        };
        const auto reachable = [&] (juce::Component& c)
        {
            const auto point = main.getLocalArea (&c, c.getLocalBounds()).getCentre();
            auto* hit = main.getComponentAt (point);
            return c.isShowing() && !c.getBounds().isEmpty() && (hit == &c || (hit && c.isParentOf (hit)));
        };
        for (int width : { 1040, 1240 })
        {
            const juce::String prefix (width);
            main.setSize (width, width == 1040 ? 700 : 800);
            main.controller.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
            main.resized();
            main.finishPresentationAnimations();
            expect (reachable (main.homeButton) && reachable (main.searchMusicButton) && ! main.profilesButton.isShowing());
            main.setQueueOpen (true);
            main.finishPresentationAnimations();
            const auto* artworkQueue = main.skinLayoutHost.queueDrawer();
            expect (artworkQueue && artworkQueue->getWidth() > 0);
            const auto queueWidth = artworkQueue ? artworkQueue->getWidth() : 0;
            capture (prefix + "-artwork-queue");
            main.setQueueOpen (false);
            main.finishPresentationAnimations();
            main.homeButton.onClick();
            main.finishPresentationAnimations();
            expect (main.homeButton.getToggleState() && reachable (main.listeningHome));
            expect (!main.skinBindings.find ("library.grid")->isShowing());
            capture (prefix + "-home");
            main.listeningHome.onOpenLibrary();
            main.finishPresentationAnimations();
            expect (!main.listeningHome.isShowing() && main.skinBindings.find ("library.grid")->isShowing());
            main.musicLibraryPanel.goBack();
            main.finishPresentationAnimations();
            expect (main.listeningHome.isShowing());

            main.searchMusicButton.onClick();
            main.finishPresentationAnimations();
            expect (main.musicLibraryPanel.page() == MusicLibraryPanel::Page::search);
            expect (reachable (main.globalSearch) && reachable (main.homeButton) && reachable (main.playPauseButton));
            expect (main.searchMusicButton.getToggleState() && ! main.onlineMusicPanel.isShowing()
                    && !main.listeningHome.isShowing() && !main.homeButton.getToggleState());
            expect (main.canChangePresentation());
            capture (prefix + "-search");
            auto* field = juce::Component::getCurrentlyFocusedComponent();
            expect (field && main.globalSearch.isParentOf (field));
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey)));
            main.finishPresentationAnimations();
            expect (main.listeningHome.isShowing() && ! main.globalSearch.isShowing());
            main.musicLibraryPanel.goForward();
            main.finishPresentationAnimations();
            expect (main.globalSearch.isShowing());
            main.musicLibraryPanel.goBack();
            main.finishPresentationAnimations();
            main.setQueueOpen (true);
            main.finishPresentationAnimations();
            expect (! main.radioButton.isShowing() && reachable (main.queueActionsButton));
            expect (! main.queueBrowseLibraryButton.isShowing() && reachable (main.emptyQueueLabel));
            if (auto* search = main.listeningHome.findChildWithID ("home.search"))
                expect (reachable (*search));
            const auto* drawer = main.skinLayoutHost.queueDrawer();
            expect (drawer && drawer->getWidth() == queueWidth && drawer->getRight() < main.getWidth());
            capture (prefix + "-queue");
            expect (main.keyPressed (juce::KeyPress ('K', juce::ModifierKeys::commandModifier, 0)));
            main.finishPresentationAnimations();
            expect (reachable (main.quickSearch.panel) && main.queueOpen && ! main.canChangePresentation());
            expect (! reachable (main.homeButton));
            capture (prefix + "-quick");
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (! main.quickSearch.isVisible() && main.queueOpen && reachable (main.queueActionsButton));
            main.setQueueOpen (false);
            main.finishPresentationAnimations();
            main.musicLibraryPanel.goBack();
            main.finishPresentationAnimations();
            expect (main.musicLibraryPanel.page() == MusicLibraryPanel::Page::player);
        }
        expect (main.controller.getPlaybackQueueVersion() == version);
        expectEquals (device->setupChanges, setups);
        beginTest ("Home adds files to the library without implicitly queuing the imported folder");
        main.homeButton.onClick();
        main.finishPresentationAnimations();
        const auto file = root.getChildFile ("Tidal pools.wav");
        std::unique_ptr<juce::OutputStream> output = file.createOutputStream();
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (output, juce::AudioFormatWriterOptions()
            .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
        juce::AudioBuffer<float> samples (2, 48000);
        samples.clear();
        expect (writer && writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples()));
        writer.reset();
        main.importFilesAndFolders ({ file });
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 4000;
        while (main.controller.getLibrary().getTracks().empty() && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expect (main.controller.getLibrary().getTracks().size() == 1);
        expect (main.controller.getPlaylist().isEmpty() && !main.controller.isPlaying());
        capture ("imported-home");

        beginTest ("Search is a stable page across results, playback and history");
        for (int width : { 1040, 1240 })
        {
            main.setSize (width, width == 1040 ? 700 : 800);
            main.controller.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
            main.showGlobalSearch();
            main.finishPresentationAnimations();
            auto& panel = main.globalSearch;
            auto* field = dynamic_cast<SearchHistoryEditor*> (juce::Component::getCurrentlyFocusedComponent());
            expect (field && panel.isParentOf (field));
            if (! field) return;
            const auto input = main.getLocalArea (field, field->getLocalBounds());
            const auto page = panel.getBounds();
            capture (juce::String (width) + "-suggestions");
            field->setText ("Tidal");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            expect (panel.getBounds() == page && page.getHeight() > 300);
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
            expect (panel.isShowing() && main.controller.isPlaying() && main.controller.getPlaylist().size() == 1);
            main.controller.setPlaying (false);
            expect (main.getLocalArea (field, field->getLocalBounds()) == input && reachable (*field));
            capture (juce::String (width) + "-results");
            main.showQuickSearch();
            auto* quick = dynamic_cast<SearchHistoryEditor*> (juce::Component::getCurrentlyFocusedComponent());
            expect (quick && main.quickSearch.isParentOf (quick) && quick->isEmpty());
            if (! quick) return;
            quick->setText ("pools");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            expect (field->getText() == "Tidal" && main.controller.musicSources().globalSearchView().query == "Tidal");
            expect (main.controller.musicSources().globalSearchView (SearchSurface::quick).results.size() == 1);
            capture (juce::String (width) + "-quick-results");
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (! main.quickSearch.isVisible() && field->hasKeyboardFocus (false) && field->getText() == "Tidal");
            main.showQuickSearch();
            quick->setText ("pools");
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
            expect (! main.quickSearch.isVisible() && field->getText() == "Tidal" && main.controller.isPlaying());
            main.controller.setPlaying (false);
            main.homeButton.onClick();
            main.musicLibraryPanel.goBack();
            main.finishPresentationAnimations();
            expect (panel.isShowing() && field->getText() == "Tidal");
            main.showGlobalSearch();
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (field->isEmpty() && panel.getBounds() == page && reachable (*field));
            capture (juce::String (width) + "-history");
            main.musicLibraryPanel.goBack();
        }
        if (juce::SystemStats::getEnvironmentVariable ("MOONWAKE_DISCOVERY_CAPTURE_DIR", {}).isNotEmpty())
        {
            main.musicLibraryPanel.showPlayer();
            main.setWorkspaceMode (WorkspaceMode::studio);
            main.controller.setPlaying (true);
            juce::AudioBuffer<float> block (2, 256);
            for (int n = 0; n < 8; ++n) device->render (block);
            main.refreshPlaylist();
            main.updateTransportState();
            for (int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                main.controller.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
                main.resized();
                for (const auto* name : { "source", "input", "spatial", "mixer" })
                {
                    auto* path = main.consoleViews.findChildWithID ("console.path");
                    auto* stage = path ? dynamic_cast<juce::Button*> (path->findChildWithID (juce::String ("console.path.") + name)) : nullptr;
                    expect (stage && stage->isShowing(), name);
                    if (stage) stage->onClick();
                    for (int n = 0; n < 4; ++n) device->render (block);
                    main.consoleMixer.refreshMeters();
                    main.updateTransportState();
                    main.finishPresentationAnimations();
                    capture (juce::String (width) + "-" + name);
                    if (juce::String (name) == "mixer")
                    {
                        main.setQueueOpen (true);
                        main.finishPresentationAnimations();
                        main.appliedSkinSession->animations().setReduceMotionEnabled (true);
                        main.updateTransportState();
                        capture (juce::String (width) + "-mixer-queue");
                        main.setQueueOpen (false);
                        main.finishPresentationAnimations();
                    }
                    if (main.consoleMixer.showingSource())
                    {
                        auto* panel = main.consoleMixer.findChildWithID ("console.source");
                        auto* toggle = panel ? dynamic_cast<juce::Button*> (panel->findChildWithID ("source.effectsDisclosure")) : nullptr;
                        if (toggle)
                        {
                            toggle->onClick();
                            capture (juce::String (width) + "-source-collapsed");
                            toggle->onClick();
                        }
                    }
                }
            }
        }
        host.removeFromDesktop();
    }
};

static ListeningDiscoveryTests listeningDiscoveryTests;
