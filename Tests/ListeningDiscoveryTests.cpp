#include "ui/MainComponent.h"
#include "app/ProductPaths.h"
#include "i18n/TranslationManager.h"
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
        beginTest ("Restoring focus after a pointer choice outside the page keeps the keyboard outline hidden");
        {
            main.homeButton.grabKeyboardFocus();
            expect (main.homeButton.hasKeyboardFocus (false));
            expect (! JuceSkinAdapter::hasVisibleKeyboardFocus (main.homeButton));
            auto* peer = host.getPeer();
            peer->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
            auto* target = juce::Component::getCurrentlyFocusedComponent();
            expect (target && target != &main.homeButton && JuceSkinAdapter::hasVisibleKeyboardFocus (*target));

            // A menu receives the click outside the page and returns focus to its opener.
            juce::Component popup;
            host.addAndMakeVisible (popup);
            popup.setBounds (20, 20, 80, 36);
            popup.setMouseClickGrabsKeyboardFocus (false);
            const auto point = popup.getBounds().getCentre().toFloat();
            const auto time = juce::Time::currentTimeMillis();
            const auto mouse = juce::MouseInputSource::InputSourceType::mouse;
            peer->handleMouseEvent (mouse, point, {}, 0, 0, time);
            peer->handleMouseEvent (mouse, point, juce::ModifierKeys::leftButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (mouse, point, {}, 0, 0, time + 2);
            main.homeButton.grabKeyboardFocus();
            expect (main.homeButton.hasKeyboardFocus (false));
            expect (! JuceSkinAdapter::hasVisibleKeyboardFocus (main.homeButton));
        }

        beginTest ("The Studio insert switch hides its keyboard outline on pointer input without losing focus");
        {
            main.setSize (1240, 800);
            main.setWorkspaceMode (WorkspaceMode::studio);
            main.finishPresentationAnimations();
            auto* mode = dynamic_cast<RackIconButton*> (main.consoleMixer.findChildWithID ("console.insertTiles"));
            if (! mode || ! mode->isShowing())
                mode = dynamic_cast<RackIconButton*> (main.consoleMixer.findChildWithID ("console.insertNames"));
            if (! mode || ! mode->isShowing()) { expect (false, "Expected the insert mode button"); return; }
            const auto paint = [&]
            {
                juce::Image image (juce::Image::ARGB, mode->getWidth(), mode->getHeight(), true);
                juce::Graphics g (image);
                mode->paintButton (g, false, false);
                return image;
            };
            const auto plain = paint();
            const auto matchesPlain = [&]
            {
                const auto image = paint();
                for (int y = 0; y < image.getHeight(); ++y)
                    for (int x = 0; x < image.getWidth(); ++x)
                        if (plain.getPixelAt (x, y) != image.getPixelAt (x, y)) return false;
                return true;
            };
            auto* peer = host.getPeer();
            peer->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
            mode->grabKeyboardFocus();
            expect (JuceSkinAdapter::hasVisibleKeyboardFocus (*mode) && ! matchesPlain());
            main.setStatusError (StatusFeedback::ErrorSource::operation, "Unavailable");
            main.finishPresentationAnimations();
            juce::String copied;
            const juce::ScopedValueSetter<decltype (main.copyStatusText)> interceptClipboard (
                main.copyStatusText, [&] (const juce::String& text) { copied = text; });
            const auto point = host.getLocalArea (&main.statusLabel, main.statusLabel.getLocalBounds()).getCentre().toFloat();
            const auto mouse = juce::MouseInputSource::InputSourceType::mouse;
            const auto time = juce::Time::currentTimeMillis();
            peer->handleMouseEvent (mouse, point, {}, 0, 0, time);
            peer->handleMouseEvent (mouse, point, juce::ModifierKeys::leftButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (mouse, point, {}, 0, 0, time + 2);
            expect (copied == main.statusLabel.getText());
            expect (mode->hasKeyboardFocus (false) && matchesPlain());
            main.setStatusError (StatusFeedback::ErrorSource::operation, {});
            main.setWorkspaceMode (WorkspaceMode::listening);
            main.finishPresentationAnimations();
        }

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
        const auto checkNoticeClearance = [&] (juce::Component& target)
        {
            const auto bounds = [&main] (const auto& c) { return main.getLocalArea (&c, c.getLocalBounds()); };
            const auto original = bounds (target);
            for (const auto count : { 1, 20 })
            {
                main.setStatusError (StatusFeedback::ErrorSource::operation,
                                     juce::String::repeatedString ("Recording unavailable ", count));
                main.finishPresentationAnimations();
                expect (reachable (target) && ! bounds (main.statusLabel).intersects (bounds (target)));
                expect (reachable (main.statusActions));
            }
            main.setStatusError (StatusFeedback::ErrorSource::operation, {});
            main.finishPresentationAnimations();
            expect (bounds (target) == original && reachable (target));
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
            main.setStatusError (StatusFeedback::ErrorSource::operation, juce::String::repeatedString ("Unavailable recording ", 12));
            main.finishPresentationAnimations();
            const auto banner = main.getLocalArea (&main.statusLabel, main.statusLabel.getLocalBounds());
            expect (main.statusLabel.isShowing() && reachable (main.statusActions));
            for (const auto* id : { "library.browsePlaylists", "library.browseAlbums", "library.browseArtists",
                                    "library.browseFolders", "library.browseSongs", "library.gridSearch" })
            {
                auto* control = main.skinBindings.find (id);
                expect (control && reachable (*control)
                        && ! banner.intersects (main.getLocalArea (control, control->getLocalBounds())), id);
            }
            main.setStatusError (StatusFeedback::ErrorSource::operation, {});
            main.finishPresentationAnimations();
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
            if (field) checkNoticeClearance (*field);
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey)));
            main.finishPresentationAnimations();
            expect (main.listeningHome.isShowing() && ! main.globalSearch.isShowing());
            main.musicLibraryPanel.goForward();
            main.finishPresentationAnimations();
            expect (main.globalSearch.isShowing());
            main.musicLibraryPanel.goBack();
            main.finishPresentationAnimations();
            main.setStatusError (StatusFeedback::ErrorSource::queueSkip, {}, []
            {
                return I18n::format ("player.queueSkippedOne", {{ "title", juce::String::repeatedString ("Winter Light ", 24) }});
            });
            const auto beforeQueue = main.getLocalArea (&main.statusLabel, main.statusLabel.getLocalBounds());
            main.setQueueOpen (true);
            main.finishPresentationAnimations();
            expect (! main.radioButton.isShowing() && reachable (main.queueActionsButton));
            expect (! main.queueBrowseLibraryButton.isShowing() && reachable (main.emptyQueueLabel));
            if (auto* search = main.listeningHome.findChildWithID ("home.search"))
                expect (reachable (*search));
            const auto* drawer = main.skinLayoutHost.queueDrawer();
            expect (drawer && drawer->getWidth() == queueWidth && drawer->getRight() < main.getWidth());
            capture (prefix + "-queue");
            const auto notice = main.getLocalArea (&main.statusLabel, main.statusLabel.getLocalBounds());
            expect (notice == beforeQueue);
            expect (drawer && ! notice.intersects (main.getLocalArea (drawer, drawer->getLocalBounds())));
            expect (notice.contains (main.getLocalArea (&main.statusActions, main.statusActions.getLocalBounds()))
                    && reachable (main.statusActions));
            main.setSize (width + 1, main.getHeight());
            main.finishPresentationAnimations();
            const auto resized = main.getLocalArea (&main.statusLabel, main.statusLabel.getLocalBounds());
            expectEquals (resized.getWidth(), notice.getWidth());
            expect (std::abs (resized.toFloat().getCentreX() - main.getLocalBounds().toFloat().getCentreX()) <= 0.5f);
            main.setStatusError (StatusFeedback::ErrorSource::queueSkip, {});
            main.setSize (width, main.getHeight());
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

            main.controller.setCompactCollection (true);
            main.musicLibraryPanel.selectCollection ("all");
            main.finishPresentationAnimations();
            checkNoticeClearance (main.librarySearchEditor);
            main.controller.setCompactCollection (false);
            main.musicLibraryPanel.showPlayer();
            main.showSettings (SettingsSection::audio);
            main.finishPresentationAnimations();
            checkNoticeClearance (main.listeningPresetControls.selector);
            main.settingsCloseButton.onClick();
            main.setListeningView (ListeningView::visualizer);
            main.finishPresentationAnimations();
            checkNoticeClearance (main.visualizerView);
            main.setListeningView (ListeningView::deck);
            main.setWorkspaceMode (WorkspaceMode::studio);
            main.finishPresentationAnimations();
            const auto checkNotice = [&] (const juce::String& label)
            {
                main.setStatusError (StatusFeedback::ErrorSource::operation, "Recording unavailable");
                main.finishPresentationAnimations();
                const auto bounds = [&main] (const auto& c) { return main.getLocalArea (&c, c.getLocalBounds()); };
                const auto shortNotice = bounds (main.statusLabel);
                expect (reachable (main.statusActions) && reachable (main.outputLayoutBox));
                main.setStatusError (StatusFeedback::ErrorSource::operation,
                                     juce::String::repeatedString ("Recording unavailable ", 16));
                main.finishPresentationAnimations();
                const auto expanded = bounds (main.statusLabel);
                expect (expanded.getHeight() > shortNotice.getHeight() && reachable (main.statusActions));
                for (const auto* id : { "effects.outputLayout", "console.monitoring", "effects.preset.select", "effects.preset.actions" })
                {
                    auto* control = main.skinBindings.find (id);
                    expect (control && reachable (*control) && ! expanded.intersects (bounds (*control)), id);
                }
                if (main.effectsDrawerOpen) expect (! expanded.intersects (bounds (main.effectRackViewport)));
                capture (prefix + "-" + label + "-notice");
                main.setStatusError (StatusFeedback::ErrorSource::operation, {});
                main.finishPresentationAnimations();
            };
            checkNotice ("studio");
            main.effectsButton.setToggleState (true, juce::dontSendNotification);
            main.effectsButton.onClick();
            main.finishPresentationAnimations();
            const auto rack = main.effectRackViewport.getBounds();
            expect (main.effectsDrawerOpen && ! rack.isEmpty());
            checkNotice ("effects");
            expect (main.effectRackViewport.getBounds() == rack);
            main.effectsCloseButton.onClick();
            main.setWorkspaceMode (WorkspaceMode::listening);
            main.finishPresentationAnimations();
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
        beginTest ("Return on a still-missing file advances to the next playable row with one notice");
        main.musicLibraryPanel.showPlayer();
        const auto missing = root.getChildFile ("Removed.wav");
        expect (file.copyFileTo (missing));
        auto& player = main.controller;
        player.importPreparedTracks ({ TrackMetadataReader().read (missing) }, "all");
        const auto presentId = player.getLibrary().findTrackByFile (file)->id;
        const auto missingId = player.getLibrary().findTrackByFile (missing)->id;
        expect (missing.deleteFile());
        expect (player.playLibraryTracks ({ presentId, missingId, presentId }));
        main.setQueueOpen (true);
        const auto failedId = player.getPlaylist().getTrack (1)->id;
        const auto successor = player.getPlaylist().getTrack (2)->id;
        const auto timeout = juce::Time::getMillisecondCounterHiRes() + 4000;
        while (! player.getPlaylist().playbackFailed (failedId) && juce::Time::getMillisecondCounterHiRes() < timeout)
        {
            main.timerCallback (1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        }
        main.refreshPlaylist();
        expect (player.isPlaying() && main.queueEntryAtRow (1) && main.queueEntryAtRow (1)->failed);
        for (const bool paused : { false, true })
        {
            if (paused) expect (player.setPlaying (false));
            main.returnKeyPressed (1);
            main.timerCallback (1);
            expect (player.isPlaying() && player.getLoadedTrackId() == successor);
            expect (main.statusFeedback.dismissCurrent());
            expect (main.statusFeedback.error() == nullptr);
        }

        beginTest ("Retry at the end of the queue reports only the load error");
        expect (player.moveTrack (1, 2));
        main.refreshPlaylist();
        main.returnKeyPressed (2);
        main.timerCallback (1);
        expect (! player.isPlaying() && main.statusFeedback.message() == player.getLastStatusMessage());
        expect (main.statusFeedback.dismissCurrent());
        expect (main.statusFeedback.error() == nullptr);

        beginTest ("A failed shuffle repeat retains the keyboard selection when its buffered pass ends");
        {
            player.clearPlaylist();
            const auto playing = root.getChildFile ("Loop.wav");
            const auto hidden = root.getChildFile ("Loop offline.wav");
            expect (file.copyFileTo (playing));
            player.importPreparedTracks ({ TrackMetadataReader().read (playing) }, "all");
            player.setRepeatMode (RepeatMode::all);
            player.setShuffleEnabled (true);
            expect (player.playLibraryTracks ({ player.getLibrary().findTrackByFile (playing)->id, presentId }));
            const auto first = player.getLoadedTrackId();
            const auto second = player.getPlaylist().getTrack (1)->id;
            main.refreshPlaylist();
            main.finishPresentationAnimations();
            main.playlistTable.grabKeyboardFocus();
            main.playlistTable.selectRow (0);
            expect (playing.moveFileTo (hidden));
            juce::AudioBuffer<float> pcm (2, 256);
            const auto untilHandoff = juce::Time::getMillisecondCounterHiRes() + 5000;
            while (player.getLoadedTrackId() == first && juce::Time::getMillisecondCounterHiRes() < untilHandoff)
            {
                device->render (pcm);
                main.timerCallback (1);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
            }
            const auto* selected = main.queueEntryAtRow (main.playlistTable.getSelectedRow());
            expect (player.getLoadedTrackId() == second && selected && selected->track.id == first && selected->failed);
            expect (hidden.moveFileTo (playing));
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
            expect (player.getLoadedTrackId() == first && player.isPlaying());
            player.setRepeatMode (RepeatMode::off);
        }

        beginTest ("A selected shuffle row follows a failed preload to the end and Return retries it");
        player.clearPlaylist();
        const auto release = std::make_shared<juce::WaitableEvent> (true);
        player.setRemotePlaybackResolver ([release] (const TrackSource&, const std::atomic_bool& cancelled, ResolvedMusicResource&)
        {
            while (! cancelled && ! release->wait (10)) {}
            return juce::Result::fail ("Playback source: The source request timed out.\nCatalogue details: Fixture {code}");
        });
        TrackMetadataResult remote;
        remote.ok = true;
        remote.track.source.kind = TrackSource::Kind::catalog;
        remote.track.source.provider = "fixture";
        remote.track.source.itemId = "offline";
        player.importPreparedTracks ({ remote }, "all");
        player.setShuffleEnabled (true);
        expect (player.playLibraryTracks ({ presentId }));
        std::vector<juce::String> added;
        expect (player.enqueueLibraryTracks ({ remote.track.id, presentId }, true, {}, &added));
        main.refreshPlaylist();
        main.finishPresentationAnimations();
        main.playlistTable.grabKeyboardFocus();
        main.playlistTable.selectRow (1);
        release->signal();
        if (added.size() != 2) { expect (false, "Expected two upcoming rows"); return; }
        expect (main.queueEntryAtRow (1) && main.queueEntryAtRow (1)->track.id == added.front());
        const auto untilFailed = juce::Time::getMillisecondCounterHiRes() + 4000;
        while (! player.getPlaylist().playbackFailed (added.front()) && juce::Time::getMillisecondCounterHiRes() < untilFailed)
        {
            main.timerCallback (1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        }
        main.timerCallback (1);
        const auto* moved = main.queueEntryAtRow (2);
        expect (moved && moved->failed && moved->track.id == added.front());
        {
            const auto original = I18n::currentLanguage();
            juce::ScopeGuard restoreLanguage { [original] { I18n::setLanguage (original); } };
            for (const auto language : { I18n::Language::english, I18n::Language::simplifiedChinese })
            {
                I18n::setLanguage (language);
                main.updateStatus();
                const auto details = I18n::format ("status.remote.playbackAndDetails",
                    {{ "playback", I18n::tr ("status.source.timedOut") }, { "details", "Fixture {code}" }});
                expect (main.statusLabel.isShowing() && main.statusLabel.getText().endsWith (details),
                        main.statusLabel.getText());
            }
        }
        expectEquals (main.playlistTable.getSelectedRow(), 2);
        expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (player.getLoadedTrackId(), added.front());
        const auto retryDeadline = juce::Time::getMillisecondCounterHiRes() + 4000;
        while (player.getViewState().loading && juce::Time::getMillisecondCounterHiRes() < retryDeadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        main.timerCallback (1);
        const auto* retry = main.queueEntryAtRow (main.playlistTable.getSelectedRow());
        expect (retry && retry->failed && retry->track.id == added.front());
        expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (player.getLoadedTrackId(), added.front());

        beginTest ("A remote failure followed by a missing local file leaves one visible error");
        player.clearPlaylist();
        player.setShuffleEnabled (false);
        expect (file.deleteFile());
        expect (player.enqueueLibraryTracks ({ remote.track.id, presentId }, false));
        main.refreshPlaylist();
        main.returnKeyPressed (0);
        const auto limit = juce::Time::getMillisecondCounterHiRes() + 4000;
        while (player.getViewState().loading && juce::Time::getMillisecondCounterHiRes() < limit)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        main.timerCallback (1);
        expect (! player.isPlaying() && player.getLoadedTrackId().isEmpty());
        expect (std::ranges::count_if (player.getPlaybackQueue(), &PlaybackQueueEntry::failed) == 2);
        expect (main.statusFeedback.error() && main.statusFeedback.message().contains (file.getFullPathName())
                && main.statusFeedback.message().contains ("Fixture {code}"));
        expect (main.statusFeedback.dismissCurrent() && main.statusFeedback.error() == nullptr);
        host.removeFromDesktop();
    }
};

static ListeningDiscoveryTests listeningDiscoveryTests;
