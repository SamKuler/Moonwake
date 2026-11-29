#include "app/PlayerViewMode.h"
#include "state/AppStateStore.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/CurrentArtwork.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/SkinLayoutHost.h"
#include "ui/SkinInputScope.h"
#include "ui/MusicLibraryPanel.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/SkinTestControl.h"
#include "fixtures/TestComponentPeer.h"

namespace
{
bool awaitArtworkPresentation (const std::function<bool()>& ready)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
    while (! ready() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return ready();
}

int artworkPixelChanges (const juce::Image& first, const juce::Image& second)
{
    if (first.getBounds() != second.getBounds()) return -1;
    int changed = 0;
    for (int y = 0; y < first.getHeight(); y += 3)
        for (int x = 0; x < first.getWidth(); x += 3)
            if (first.getPixelAt (x, y) != second.getPixelAt (x, y)) ++changed;
    return changed;
}

juce::Image presentationCover()
{
    juce::Image image (juce::Image::RGB, 420, 420, true, juce::SoftwareImageType());
    juce::Graphics g (image);
    g.fillAll (juce::Colour (0xff1b4666));
    g.setColour (juce::Colour (0xfff0b077));
    g.fillEllipse (88, 42, 268, 268);
    g.setColour (juce::Colour (0xff85bbb2));
    g.fillRect (0, 282, 186, 138);
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (34.0f));
    g.drawText ("AFTER THE RAIN", 28, 346, 370, 46, juce::Justification::left);
    return image;
}

class ArtworkPresentationTests final : public juce::UnitTest
{
public:
    ArtworkPresentationTests() : UnitTest ("ArtworkPresentation", "skin") {}
    void runTest() override
    {
        beginTest ("Artwork selection survives application state round trips and older states use Cover");
        PlayerAppState stored;
        stored.artworkStyle = ArtworkStyle::vinyl;
        auto tree = AppStateStore::toValueTree (stored);
        expect (AppStateStore::fromValueTree (tree).artworkStyle == ArtworkStyle::vinyl);
        tree.removeProperty ("artworkStyle", nullptr);
        expect (AppStateStore::fromValueTree (tree).artworkStyle == ArtworkStyle::cover);

        juce::TemporaryFile temp;
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temp.getFile(), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        const auto skin = session->compiledSkin();
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), &session->animations(),
                                                     session.get(), false, session.get() };
        }, renderer);
        TestUiRoot window;
        window.setLookAndFeel (&adapter);
        SkinComponentBindings bindings;
        double progress = 0.0;
        std::vector<std::unique_ptr<juce::Component>> controls;
        AlbumArtworkComponent cover, thumbnail, backdrop (AlbumArtworkComponent::Display::ambience);
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            juce::Component* child = nullptr;
            if (descriptor.id == "artwork.cover") child = &cover;
            else if (descriptor.id == "artwork.ambience") child = &backdrop;
            else if (descriptor.id == "transport.artwork") child = &thumbnail;
            else
            {
                controls.push_back (makeSkinTestControl (descriptor.kind, progress));
                child = controls.back().get();
            }
            window.addAndMakeVisible (child);
            expect (bindings.bind (descriptor.id, *child, report), report.toText());
        }
        for (const auto& [id, text] : { std::pair { "nowPlaying.title", "After the Rain" },
                                       std::pair { "nowPlaying.artist", "Moonwake Sessions" },
                                       std::pair { "nowPlaying.album", "Night Windows" } })
            dynamic_cast<juce::Label*> (bindings.find (id))->setText (text, juce::dontSendNotification);
        for (const auto& [id, text] : { std::pair { "deck", "Player" }, { "artwork", "Artwork" },
                                       { "lyrics", "Lyrics" }, { "visualizer", "Visualizer" } })
            dynamic_cast<juce::Button*> (bindings.find ("player.view." + juce::String (id)))->setButtonText (text);
        SkinLayoutHost host (manager, bindings);
        window.addToDesktop (0);
        window.setVisible (true);
        session->animations().setReduceMotionEnabled (true);
        juce::Image preparedBlur;
        CurrentArtwork current ([] (const juce::File&, bool&) { return juce::Image {}; });
        current.onChange = [&] (const auto& id, const auto& title, const PreparedArtwork& images)
        {
            preparedBlur = images.ambience;
            for (auto* component : { &cover, &thumbnail, &backdrop })
                component->setImage (id, title, images.cover, images.ambience);
        };
        current.setImage ("presentation-fixture", "After the Rain", presentationCover());
        expect (awaitArtworkPresentation ([&] { return preparedBlur.isValid(); }));
        const auto captureRoot = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_ARTWORK_CAPTURE_DIR", {});
        beginTest ("Focused artwork fills the page, expands with its viewport and keeps controls stable");
        for (bool dark : { false, true })
        for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
        {
            SkinLayoutState state;
            state.listeningView = ListeningView::artwork;
            state.darkAppearance = dark;
            state.fullscreen = entry == SkinLayoutEntry::immersive;
            window.setSize (size.x, size.y);
            expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
            bindings.find ("app.status")->setVisible (false);
            const auto coverBounds = window.getLocalArea (&cover, cover.getLocalBounds());
            expect (std::min (coverBounds.getWidth(), coverBounds.getHeight()) > 355,
                    "Focused cover uses the available content height: " + coverBounds.toString());
            expect (backdrop.isShowing() && window.getLocalArea (&backdrop, backdrop.getLocalBounds()) == window.getLocalBounds());
            expect (bindings.find ("artwork.actions")->isShowing());
            expect (! backdrop.hitTest (10, 10));
            thumbnail.setSize (48, 48);
            thumbnail.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.mini");
            const auto thumbnails = thumbnail.createComponentSnapshot (thumbnail.getLocalBounds());
            expect (thumbnails.isValid());
            cover.setArtworkStyle (ArtworkStyle::cover);
            const auto coverImage = cover.createComponentSnapshot (cover.getLocalBounds());
            for (const auto style : { ArtworkStyle::cover, ArtworkStyle::vinyl })
            {
                cover.setArtworkStyle (style);
                expect (window.getLocalArea (&cover, cover.getLocalBounds()) == coverBounds);
                expectEquals (artworkPixelChanges (thumbnails, thumbnail.createComponentSnapshot (thumbnail.getLocalBounds())), 0);
                if (style == ArtworkStyle::vinyl)
                    expect (artworkPixelChanges (coverImage, cover.createComponentSnapshot (cover.getLocalBounds())) > 500);
                if (captureRoot.isNotEmpty())
                {
                    const auto name = juce::String (entry == SkinLayoutEntry::immersive ? "immersive-" : "listening-")
                        + (dark ? "dark-" : "light-") + juce::String (size.x) + "x" + juce::String (size.y)
                        + (style == ArtworkStyle::vinyl ? "-vinyl.png" : "-cover.png");
                    const auto file = juce::File (captureRoot).getChildFile (name);
                    file.getParentDirectory().createDirectory();
                    file.deleteFile();
                    auto stream = file.createOutputStream();
                    expect (stream != nullptr && juce::PNGImageFormat().writeImageToStream (
                        window.createComponentSnapshot (window.getLocalBounds()), *stream));
                }
            }
            auto lyricsState = state;
            lyricsState.listeningView = ListeningView::lyrics;
            const auto* artworkTab = bindings.find ("player.view.artwork");
            const auto tabBounds = window.getLocalArea (artworkTab, artworkTab->getLocalBounds());
            expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, lyricsState), report.toText());
            expect (window.getLocalArea (artworkTab, artworkTab->getLocalBounds()) == tabBounds);
        }
        beginTest ("Vinyl advances only during visible playback and honours reduced motion");
        SkinLayoutState state;
        state.listeningView = ListeningView::artwork;
        expect (host.apply (SkinLayoutEntry::listening, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
        cover.setArtworkStyle (ArtworkStyle::vinyl);
        const auto snapshot = [&] { return cover.createComponentSnapshot (cover.getLocalBounds()); };
        session->animations().setReduceMotionEnabled (false);
        cover.setPlaybackActive (true);
        auto before = snapshot();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
        const auto advanced = snapshot();
        expect (artworkPixelChanges (before, advanced) > 10);
        int changedLabelPixels = 0, changedSurfacePixels = 0;
        const auto centre = before.getBounds().getCentre().toFloat();
        const auto diameter = static_cast<float> (std::min (before.getWidth(), before.getHeight()));
        for (int y = 0; y < before.getHeight(); y += 3)
            for (int x = 0; x < before.getWidth(); x += 3)
            {
                const auto distance = juce::Point<float> (static_cast<float> (x), static_cast<float> (y)).getDistanceFrom (centre);
                if (before.getPixelAt (x, y) == advanced.getPixelAt (x, y)) continue;
                if (distance < diameter * 0.23f) ++changedLabelPixels;
                if (distance > diameter * 0.28f && distance < diameter * 0.47f) ++changedSurfacePixels;
            }
        expect (changedLabelPixels > 10, "The album label advances with the record");
        expectEquals (changedSurfacePixels, 0, "Disc illumination and tonearm stay fixed while the label rotates");
        if (captureRoot.isNotEmpty())
            for (const auto& [name, image] : { std::pair { "vinyl-playing-start.png", before },
                                             std::pair { "vinyl-playing-advanced.png", advanced } })
            {
                const auto file = juce::File (captureRoot).getChildFile (name);
                file.getParentDirectory().createDirectory();
                file.deleteFile();
                auto stream = file.createOutputStream();
                expect (stream != nullptr && juce::PNGImageFormat().writeImageToStream (image, *stream));
            }
        cover.setPlaybackActive (false);
        before = snapshot();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        expectEquals (artworkPixelChanges (before, snapshot()), 0);
        cover.setPlaybackActive (true);
        cover.setVisible (false);
        before = snapshot();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        expectEquals (artworkPixelChanges (before, snapshot()), 0);
        session->animations().setReduceMotionEnabled (true);
        cover.setVisible (true);
        cover.setPlaybackActive (true);
        before = snapshot();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        expectEquals (artworkPixelChanges (before, snapshot()), 0);
        beginTest ("Cover and Vinyl replace the same content area with a real intermediate fade");
        cover.setPlaybackActive (false);
        session->animations().setReduceMotionEnabled (false);
        const auto* duration = skin->tokens.find<int64_t> ("durations.pageChange");
        expect (duration != nullptr && *duration > 0);
        if (duration != nullptr && *duration > 0)
        {
            const auto initial = window.createComponentSnapshot (window.getLocalBounds());
            cover.setArtworkStyle (ArtworkStyle::cover);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (static_cast<int> (*duration / 2));
            const auto intermediate = window.createComponentSnapshot (window.getLocalBounds());
            juce::MessageManager::getInstance()->runDispatchLoopUntil (static_cast<int> (*duration + 30));
            const auto completed = window.createComponentSnapshot (window.getLocalBounds());
            expect (artworkPixelChanges (initial, intermediate) > 10);
            expect (artworkPixelChanges (intermediate, completed) > 10);
        }
        window.setLookAndFeel (nullptr);
    }
};
ArtworkPresentationTests artworkPresentationTests;

class ArtworkNavigationTests final : public juce::UnitTest
{
public:
    ArtworkNavigationTests() : UnitTest ("Artwork navigation", "skin") {}
    void runTest() override
    {
        beginTest ("Optional cover action accepts mouse, keyboard and accessibility activation with placeholder artwork");
        const auto temporary = juce::File ("/tmp").getChildFile ("moonwake-artwork-navigation-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { temporary.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (temporary.getChildFile ("skin"), report), report.toText());
        const auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        PlayerController controller (std::make_unique<LibraryAudioBackend>(), {}, temporary.getChildFile ("artwork"),
            temporary.getChildFile ("cache"), MusicSourceStore (temporary.getChildFile ("sources.xml")));
        MusicLibraryPanel library (controller, adapter);
        TestUiRoot root;
        root.setLookAndFeel (&adapter);
        SkinInputScope inputScope (root);
        library.addTo (root);
        AlbumArtworkComponent cover, decorative, ambience (AlbumArtworkComponent::Display::ambience);
        root.addAndMakeVisible (cover);
        root.setSize (400, 300);
        cover.setBounds (20, 20, 48, 48);
        cover.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.mini");
        cover.setImage ("placeholder", "Current track", {});
        root.addToDesktop (0);
        root.setVisible (true);
        auto* button = [&]() -> juce::Button*
        {
            for (auto* child : cover.getChildren()) if (auto* action = dynamic_cast<juce::Button*> (child)) return action;
            return nullptr;
        }();
        expect (button != nullptr);
        if (! button) return;
        expect (! button->isVisible() && ! button->isEnabled());
        int actions = 0, routes = 0;
        library.onPageChanged = [&] { ++routes; };
        const auto action = [&] { ++actions; library.showPlayer(); };
        const auto before = cover.createComponentSnapshot (cover.getLocalBounds());
        cover.setOpenAction (action);
        expectEquals (artworkPixelChanges (before, cover.createComponentSnapshot (cover.getLocalBounds())), 0);
        expect (button->getWantsKeyboardFocus() && button->getMouseCursor() == juce::MouseCursor::PointingHandCursor);
        SkinComponentBindings bindings;
        expect (bindings.bind ("transport.artwork", cover, report), report.toText());
        SkinLayoutHost layout (manager, bindings);
        const auto stops = layout.createKeyboardFocusTraverser()->getAllComponents (&root);
        expect (std::find (stops.begin(), stops.end(), button) != stops.end());
        const auto click = [&] (juce::Point<int> local)
        {
            const auto point = root.getLocalPoint (&cover, local).toFloat();
            const auto time = juce::Time::currentTimeMillis();
            auto* peer = root.getPeer();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point,
                juce::ModifierKeys::leftButtonModifier, 0, 0, time + 1);
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time + 2);
        };
        for (const auto size : { juce::Point<int> { 48, 48 }, juce::Point<int> { 84, 60 }, juce::Point<int> { 220, 140 } })
        {
            cover.setSize (size.x, size.y);
            expect (button->getBounds() == cover.getLocalBounds());
            library.showOnline();
            const auto actionCount = actions, routeCount = routes;
            click ({ size.x - 2, size.y - 2 });
            expect (awaitArtworkPresentation ([&] { return actions > actionCount; }));
            expectEquals (actions, actionCount + 1);
            expectEquals (routes, routeCount + 1);
            expect (library.page() == MusicLibraryPanel::Page::player);
        }
        library.showLibrary();
        const auto placeholderBeforeFocus = cover.createComponentSnapshot (cover.getLocalBounds());
        button->grabKeyboardFocus();
        const auto beforeKey = actions;
        expect (button->hasKeyboardFocus (false));
        expect (root.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        expect (awaitArtworkPresentation ([&] { return actions > beforeKey; }));
        expectEquals (actions, beforeKey + 1);
        expect (library.page() == MusicLibraryPanel::Page::player);
        expect (artworkPixelChanges (placeholderBeforeFocus, cover.createComponentSnapshot (cover.getLocalBounds())) > 0);
        library.showOnline();
        // Synthetic peers have no native window handle; use the button's actual handler directly.
        auto accessible = static_cast<juce::Component*> (button)->createAccessibilityHandler();
        expect (accessible != nullptr);
        if (accessible)
        {
            expect (accessible->getRole() == juce::AccessibilityRole::button);
            expectEquals (accessible->getTitle(), juce::String ("Show now playing"));
            const auto beforePress = actions;
            expect (accessible->getActions().invoke (juce::AccessibilityActionType::press));
            expect (awaitArtworkPresentation ([&] { return actions > beforePress; }));
            expectEquals (actions, beforePress + 1);
            expect (library.page() == MusicLibraryPanel::Page::player);
        }

        beginTest ("Action binding preserves artwork pixels and unbinding cancels a queued activation");
        cover.setOpenAction ({});
        cover.setImage ("cover", "Current track", presentationCover());
        const auto image = cover.createComponentSnapshot (cover.getLocalBounds());
        cover.setOpenAction (action);
        expectEquals (artworkPixelChanges (image, cover.createComponentSnapshot (cover.getLocalBounds())), 0);
        button->grabKeyboardFocus();
        root.getProperties().set (JuceSkinAdapter::focusVisibleProperty, true);
        const auto focusedImage = cover.createComponentSnapshot (cover.getLocalBounds());
        expect (artworkPixelChanges (image, focusedImage) > 0);
        const auto centre = image.getBounds().reduced (8);
        expectEquals (artworkPixelChanges (image.getClippedImage (centre), focusedImage.getClippedImage (centre)), 0);
        click (cover.getLocalBounds().getCentre());
        expectEquals (artworkPixelChanges (image, cover.createComponentSnapshot (cover.getLocalBounds())), 0);
        const auto beforeUnbind = actions;
        button->triggerClick();
        cover.setOpenAction ({});
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        expectEquals (actions, beforeUnbind);
        expect (! button->isVisible() && ! button->isEnabled());
        const auto unboundStops = layout.createKeyboardFocusTraverser()->getAllComponents (&root);
        expect (std::find (unboundStops.begin(), unboundStops.end(), button) == unboundStops.end());
        expect (cover.getComponentAt (10, 10) == &cover);
        expect (cover.getMouseCursor() == juce::MouseCursor::NormalCursor);
        expectEquals (artworkPixelChanges (image, cover.createComponentSnapshot (cover.getLocalBounds())), 0);
        ambience.setOpenAction (action);
        for (auto* item : { &decorative, &ambience })
            for (auto* child : item->getChildren())
                if (auto* control = dynamic_cast<juce::Button*> (child)) expect (! control->isVisible() && ! control->isEnabled());
        beginTest ("Returning through the deck and catalogue preserves the chosen playback view across restart");
        expect (controller.getPreferredListeningView() == ListeningView::deck);
        const auto defaultRevision = controller.getStateRevision();
        controller.rememberListeningView (ListeningView::deck);
        expectEquals (controller.getStateRevision(), defaultRevision);
        const auto stateFile = temporary.getChildFile ("state.xml");
        const auto pluginsFile = temporary.getChildFile ("plugins.xml");
        for (const auto view : { ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer })
        {
            controller.rememberListeningView (view);
            const auto revision = controller.getStateRevision();
            controller.rememberListeningView (ListeningView::deck);
            expect (controller.getPreferredListeningView() == view);
            expectEquals (controller.getStateRevision(), revision);
            library.showOnline();
            library.showLibrary();
            controller.setWorkspaceMode (WorkspaceMode::studio);
            expect (controller.getPreferredListeningView() == view);
            expect (controller.saveState (stateFile, pluginsFile), controller.getLastStatusMessage());
            PlayerController reopened (std::make_unique<LibraryAudioBackend>(), {}, temporary.getChildFile ("reopened-artwork"),
                temporary.getChildFile ("reopened-cache"), MusicSourceStore (temporary.getChildFile ("reopened-sources.xml")));
            expect (reopened.loadState (stateFile, pluginsFile), reopened.getLastStatusMessage());
            expect (reopened.getPreferredListeningView() == view);
            reopened.rememberListeningView (ListeningView::deck);
            expect (reopened.getPreferredListeningView() == view);
        }
        root.removeFromDesktop();
        root.setLookAndFeel (nullptr);
    }
} artworkNavigationTests;

class PageNavigationTests final : public juce::UnitTest
{
public:
    PageNavigationTests() : UnitTest ("Page navigation", "skin") {}
    void runTest() override
    {
        beginTest ("Back follows visited pages and repeated navigation does not create duplicate history");
        const auto temporary = juce::File ("/tmp").getChildFile ("moonwake-page-navigation-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { temporary.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        if (! manager.initialise (temporary.getChildFile ("skin"), report)) { expect (false, report.toText()); return; }
        const auto session = manager.activeSession();
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        PlayerController controller (std::make_unique<LibraryAudioBackend>(), {}, temporary.getChildFile ("artwork"),
            temporary.getChildFile ("cache"), MusicSourceStore (temporary.getChildFile ("sources.xml")));
        MusicLibraryPanel library (controller, adapter);
        expect (! library.canGoBack());
        library.showPlayer(); library.showOnline(); library.showOnline(); library.selectCollection ("favourites");
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::online);
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::player);
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::overview && ! library.canGoBack());
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::overview && ! library.canGoBack());
        const auto playlist = controller.createSavedPlaylist ("Navigation fixture");
        library.selectCollection ("playlist:" + playlist);
        library.setQuery ("saved query");
        library.showOnline(); library.selectCollection ("favourites");
        library.goBack(); library.goBack();
        expect (library.page() == MusicLibraryPanel::Page::collection);
        expectEquals (controller.getLibraryCollectionId(), "playlist:" + playlist);
        expectEquals (controller.getLibrarySearchQuery(), juce::String ("saved query"));
        library.goBack(); expect (library.page() == MusicLibraryPanel::Page::overview && ! library.canGoBack());

        beginTest ("Main page headers share one back position and reclaim it when history is empty");
        TestUiRoot window;
        window.setLookAndFeel (&adapter); library.addTo (window);
        SkinComponentBindings bindings;
        library.bind (bindings, report);
        double progress = 0;
        std::vector<std::unique_ptr<juce::Component>> controls;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            if (bindings.find (descriptor.id)) continue;
            controls.push_back (makeSkinTestControl (descriptor.kind, progress));
            window.addAndMakeVisible (*controls.back());
            expect (bindings.bind (descriptor.id, *controls.back(), report), report.toText());
        }
        for (const auto& [id, text] : { std::pair { "nowPlaying.eyebrow", "Now playing" },
                                       { "app.brand.title", "Moonwake" }, { "app.brand.eyebrow", "by Sam Kuler" } })
            dynamic_cast<juce::Label*> (bindings.find (id))->setText (text, juce::dontSendNotification);
        SkinLayoutHost host (manager, bindings);
        window.addToDesktop (0); window.setVisible (true);
        auto* back = dynamic_cast<juce::Button*> (bindings.find ("library.back"));
        expect (back != nullptr && window.getPeer()->getNativeHandle() == nullptr);
        if (! back) return;
        const auto apply = [&] (SkinLayoutEntry entry, bool dark)
        {
            SkinLayoutState state; state.darkAppearance = dark; state.navigationCanGoBack = library.canGoBack();
            expect (host.apply (entry, window.getLocalBounds(), 1, report, WorkspaceMode::listening, state), report.toText());
            library.updateNavigation (true);
        };
        const auto captures = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_NAVIGATION_CAPTURES", {});
        for (bool dark : { false, true })
        for (const auto width : { 1040, 1240 })
        {
            while (library.canGoBack()) library.goBack();
            window.setSize (width, 800);
            apply (SkinLayoutEntry::library, dark);
            expect (! back->isShowing() && ! back->isEnabled());
            const auto baseline = window.getLocalArea (bindings.find ("library.breadcrumb"), bindings.find ("library.breadcrumb")->getLocalBounds());
            juce::Rectangle<int> backBounds;
            std::vector<juce::Image> backImages;
            int titleX = -1;
            for (int page = 0; page < 4; ++page)
            {
                auto entry = SkinLayoutEntry::listening;
                if (page == 0) library.showPlayer();
                if (page == 1) { library.showOnline(); entry = SkinLayoutEntry::online; }
                if (page == 2) { library.selectCollection ("favourites"); entry = SkinLayoutEntry::collection; }
                if (page == 3) { library.showLibrary(); entry = SkinLayoutEntry::library; }
                apply (entry, dark);
                expect (back->isShowing() && back->isEnabled());
                backImages.push_back (back->createComponentSnapshot (back->getLocalBounds()));
                const auto bounds = window.getLocalArea (back, back->getLocalBounds());
                auto* title = bindings.find (page == 0 ? "nowPlaying.eyebrow" : "library.breadcrumb");
                const auto heading = window.getLocalArea (title, title->getLocalBounds());
                if (page == 0) { backBounds = bounds; titleX = heading.getX(); }
                expect (bounds == backBounds && heading.getX() == titleX && heading.getX() > baseline.getX());
                expect (bounds.getWidth() == 32 && bounds.getHeight() == 32 && ! bounds.intersects (heading));
                if (page == 2) expectEquals (dynamic_cast<juce::Label*> (title)->getText(), juce::String ("Favourites"));
                if (captures.isNotEmpty())
                {
                    const auto directory = juce::File (captures); directory.createDirectory();
                    auto output = directory.getChildFile ((dark ? "dark-" : "light-") + juce::String (width)
                        + "-page-" + juce::String (page) + ".png").createOutputStream();
                    expect (output && output->setPosition (0) && output->truncate().wasOk()
                        && juce::PNGImageFormat().writeImageToStream (window.createComponentSnapshot (window.getLocalBounds()), *output));
                }
            }
            for (const auto& image : backImages)
                expectEquals (artworkPixelChanges (image, backImages[2]), 0,
                    "Every page uses the same back icon contrast in the current theme");
            back->onClick();
            expect (library.page() == MusicLibraryPanel::Page::collection && controller.getLibraryCollectionId() == "favourites");
        }
        window.removeFromDesktop(); window.setLookAndFeel (nullptr);
    }
} pageNavigationTests;
}
