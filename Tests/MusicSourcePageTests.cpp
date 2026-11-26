#include <juce_core/juce_core.h>

#if JUCE_MAC
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/NativeTestWindow.h"
#include "fixtures/SkinTestControl.h"
#include "app/PlayerController.h"
#include "fixtures/WavServer.h"
#include "ui/OnlineMusicPanel.h"
#include "ui/settings/MusicSourcesPanel.h"
#include "ui/SkinLayoutHost.h"

namespace
{
template <typename T>
T* named (juce::Component& root, juce::String name)
{
    for (auto* child : root.getChildren())
    {
        if (auto* result = dynamic_cast<T*> (child))
            if (child->getTitle() == name || (dynamic_cast<juce::Button*> (child)
                && dynamic_cast<juce::Button*> (child)->getButtonText() == name)) return result;
        if (auto* nested = named<T> (*child, name)) return nested;
    }
    return nullptr;
}
const std::map<juce::String, juce::String> pageText {
    { "workspace.listening", workspaceDisplayName (WorkspaceMode::listening) }, { "workspace.studio", workspaceDisplayName (WorkspaceMode::studio) },
    { "app.deviceStatus", "Offline 16ch\n48.0 kHz" }, { "transport.volumeLabel", "Volume" },
    { "transport.volumeValue", "0.0 dB" }, { "transport.title", "No track loaded" }, { "nowPlaying.title", "No track loaded" },
    { "effects.title", "Effect chain" }, { "output.title", "Output" }, { "player.view.deck", "Deck" },
    { "player.view.lyrics", "Lyrics" }, { "player.view.artwork", "Artwork" }, { "player.view.visualizer", "Visualizer" },
    { "queue.title", "Play queue" },
    { "app.brand.title", "Moonwake" }, { "app.brand.eyebrow", "by Sam Kuler" },
    { "library.breadcrumb", "Online catalogue" }, { "settings.title", "Settings" },
    { "library.open", "Library" }, { "player.open", "Now playing" }, { "library.online", "Online" },
    { "library.browseFavourites", "Favourites" }, { "library.back", "Back" }, { "settings.open", "Settings" },
    { "settings.section.audio", "Audio" }, { "settings.section.calibration", "Calibration" },
    { "settings.section.music", "Music folders" }, { "settings.section.sources", "Music sources" },
    { "settings.section.loudness", "Loudness" }, { "settings.section.plugins", "Plug-ins" },
    { "settings.section.appearance", "Appearance" }
};
class PagePlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
};
class MusicSourcePageTests final : public juce::UnitTest
{
public:
    MusicSourcePageTests() : UnitTest ("Music source pages", "ui") {}
    void runTest() override
    {
        beginTest ("Empty catalogue, real WebDAV browse and saved-file import use the native source form");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* audio = backend.get();
        PagePlayer player (std::move (backend), {}, root.getChildFile ("art"), root.getChildFile ("audio"),
            MusicSourceStore (root.getChildFile ("sources.xml")), MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)));
        auto& service = player.musicSources();
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        if (! session) return;
        session->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        SkinLayoutHost* activeLayout = nullptr;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget t, const juce::String& style)
        {
            const auto name = style == "default" && activeLayout ? activeLayout->ancillaryStyleFor (t) : style;
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (t, name),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        juce::Component host;
        host.setLookAndFeel (&adapter);
        OnlineMusicPanel online (player, adapter);
        MusicSourcesPanel sources (service, adapter);
        double progress = 0;
        SkinComponentBindings bindings;
        std::vector<std::unique_ptr<juce::Component>> controls;
        for (const auto& desc : PlayerComponentCatalog::descriptors())
        {
            juce::Component* c = nullptr;
            if (desc.kind == SkinComponentKind::onlineCatalog) c = &online;
            else if (desc.kind == SkinComponentKind::musicSources) c = &sources;
            else { controls.push_back (makeSkinTestControl (desc.kind, progress)); c = controls.back().get(); }
            if (const auto it = pageText.find (desc.id); it != pageText.end())
            {
                if (auto* b = dynamic_cast<juce::Button*> (c)) b->setButtonText (it->second);
                if (auto* l = dynamic_cast<juce::Label*> (c)) l->setText (it->second, juce::dontSendNotification);
            }
            host.addAndMakeVisible (c); expect (bindings.bind (desc.id, *c, report), report.toText());
        }
        SkinLayoutHost layout (manager, bindings);
        activeLayout = &layout;
        host.setSize (1040, 700);
        host.addToDesktop (0); host.setVisible (true);
        activateNativeTestWindow (host);
        auto page = [&] (bool settings, bool dark = false)
        {
            SkinLayoutState state;
            state.settingsSection = SettingsSection::sources; state.darkAppearance = dark;
            expect (layout.apply (settings ? SkinLayoutEntry::settings : SkinLayoutEntry::online,
                host.getLocalBounds(), 1, report, WorkspaceMode::listening, state, session), report.toText());
            bindings.find ("app.status")->setVisible (false);
            if (settings) sources.sendLookAndFeelChange(); else online.sendLookAndFeelChange();
            online.refresh(); sources.refresh();
        };
        page (false);
        const auto completed = [&]
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
            while (service.view().busy && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (! service.view().busy); online.refresh(); sources.refresh();
        };
        const auto button = [&] (juce::Component& owner, const char* title) -> juce::Button&
        {
            auto* result = named<juce::Button> (owner, title);
            expect (result != nullptr, title);
            if (! result) throw std::runtime_error ("Missing action " + std::string (title));
            return *result;
        };
        const auto click = [&] (juce::Component& owner, const char* title)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            auto& b = button (owner, title);
            expect (b.isShowing() && b.isEnabled(), title);
            if (b.isShowing() && b.isEnabled()) { b.triggerClick(); juce::MessageManager::getInstance()->runDispatchLoopUntil (110); }
            completed();
        };
        const auto capture = [&] (juce::String name)
        {
            const auto output = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_SOURCE_CAPTURES", {});
            if (output.isEmpty()) return;
            auto file = juce::File (output).getChildFile (name + ".png");
            auto out = file.createOutputStream();
            expect (out && out->setPosition (0) && out->truncate().wasOk()
                && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (host.getLocalBounds()), *out));
        };
        for (auto mode : { WorkspaceMode::listening, WorkspaceMode::studio })
        {
            SkinLayoutState state;
            state.darkAppearance = mode == WorkspaceMode::studio;
            const bool listening = mode == WorkspaceMode::listening;
            expect (layout.apply (listening ? SkinLayoutEntry::listening : SkinLayoutEntry::studio,
                host.getLocalBounds(), 1, report, mode, state, session), report.toText());
            bindings.find ("app.status")->setVisible (false);
            for (auto* id : { "workspace.listening", "workspace.studio" })
                dynamic_cast<juce::Button*> (bindings.find (id))->setToggleState ((juce::String (id) == "workspace.listening") == listening, juce::dontSendNotification);
            capture (listening ? "listening-a" : "studio-b");
        }
        page (false);
        online.onManageSources = [&] (bool) { page (true); };
        expect (button (online, "Import extension").isShowing() && ! button (online, "Search").isShowing());
        click (online, "Music sources");
        auto* password = named<juce::TextEditor> (sources, "Password");
        auto* server = named<juce::TextEditor> (sources, "Server URL");
        auto* name = named<juce::TextEditor> (sources, "Name");
        auto* area = named<juce::ComboBox> (sources, "Music sources");
        auto* entries = named<SourceItemTable> (sources, "WebDAV directory");
        expect (password && server && name && area && entries);
        if (! password || ! name || ! server || ! area || ! entries) return;
        expect (password->getPasswordCharacter() != 0);
        name->grabKeyboardFocus(); host.getPeer()->handleKeyPress (juce::KeyPress ('N', {}, 'N'));
        expectEquals (name->getText(), juce::String ("N"));
        WavServer dav; dav.davListings = true;
        const auto address = "http://127.0.0.1:" + juce::String (dav.listener.getBoundPort());
        server->setText (address); name->setText ("Recordings");
        click (sources, "Browse");
        capture ("sources-unsaved");
        expect (entries->rowCount() == 1 && ! button (sources, "Import current folder").isEnabled());
        click (sources, "Save");
        expect (service.view().error.isEmpty(), service.view().error);
        expect (service.view().browsedConnectionId.isNotEmpty());
        entries->selectRow (0); click (sources, "Open folder"); entries->selectRow (0);
        click (sources, "Import selection");
        expect (std::any_of (player.getLibrary().getTracks().begin(), player.getLibrary().getTracks().end(),
            [] (const auto& t) { return t.source.kind == TrackSource::Kind::webdav && t.source.path.endsWith ("music.wav"); }),
            "A selected audio file imports through its saved WebDAV binding: " + service.view().error);
        click (sources, "Up"); expect (service.view().directory.isEmpty(), "Up returns to the connection root");
        const auto normalBounds = sources.getBounds();
        sources.setSize (380, 240);
        auto* viewport = dynamic_cast<juce::Viewport*> (sources.getChildComponent (0));
        expect (viewport && viewport->getViewedComponent()->getHeight() > viewport->getHeight());
        if (viewport)
        {
            button (sources, "Import current folder").grabKeyboardFocus();
            dispatchNativeFocusTestEvents (host, 30);
            expect (viewport->getViewPositionY() > 0, "Keyboard focus reveals the import action at the minimum panel size");
            name->grabKeyboardFocus(); dispatchNativeFocusTestEvents (host, 30);
            const auto field = viewport->getViewedComponent()->getLocalArea (name, name->getLocalBounds());
            expect (viewport->getViewArea().contains (field), "Returning to the editor reveals it in the same scroll view");
        }
        sources.setBounds (normalBounds);
        if (viewport) viewport->setViewPosition (0, 0);
        for (int w : { 1040, 1240 }) for (bool dark : { false, true })
        {
            host.setSize (w, w == 1040 ? 700 : 800); page (true, dark);
            auto* view = dynamic_cast<juce::Viewport*> (sources.getChildComponent (0));
            expect (view && sources.isShowing() && ! entries->getViewport()->isVerticalScrollBarShown());
            capture ("sources-" + juce::String (w) + (dark ? "-dark" : "-light"));
        }
        server->setText ("not a server"); click (sources, "Test");
        expect (service.view().error.isNotEmpty()); capture ("sources-error");
        {
            struct PaintCounter final : juce::Component { void paint (juce::Graphics&) override { ++calls; } int calls = 0; } counter;
            password->addAndMakeVisible (counter);
            counter.setBounds (password->getLocalBounds());
            session->animations().setReduceMotionEnabled (false);
            page (false);
            expectEquals (counter.calls, 0, "Leaving the password editor must not capture the outgoing form");
            expect (online.isShowing());
            page (true);
            session->animations().setReduceMotionEnabled (true);
        }

        beginTest ("Extension enablement opens search, playlist preview, page history and queue occurrence actions");
        area->setSelectedId (2, juce::sendNotificationSync);
        auto script = root.getChildFile ("recordings.js");
        auto text = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/sources/managed-catalogue.js").loadFileAsString();
        expect (script.replaceWithText (text.replace ("AUDIO_URL", address + "/music.wav")));
        service.inspect (script); completed(); click (sources, "Install"); click (sources, "Enabled");
        expect (service.view().configuration.importedSources.size() == 1 && service.view().configuration.importedSources.front().enabled);
        auto* q = named<juce::ComboBox> (sources, "Audio quality");
        expect (q && q->getNumItems() == 2);
        if (q) q->setSelectedId (2, juce::sendNotificationSync);
        capture ("sources-extensions");
        page (false);
        auto* query = named<juce::TextEditor> (online, "Search terms or playlist link");
        auto* results = named<SourceItemTable> (online, "Catalogue results");
        if (! query || ! results) { expect (false); return; }
        query->setText ("field"); click (online, "Search");
        expect (results->rowCount() == 1);
        click (online, "Next"); expect (service.view().page && service.view().page->cursor.isNotEmpty());
        click (online, "Previous"); expect (service.view().page && service.view().page->cursor.isEmpty());
        results->selectRow (0); click (online, "Add to queue"); click (online, "Add to queue");
        const auto& queue = player.getPlaylist().getTracks();
        expect (queue.size() == 2 && queue[0].id != queue[1].id && queue[0].source.identity() == queue[1].source.identity());
        for (int w : { 1040, 1240 }) for (bool dark : { false, true })
        {
            host.setSize (w, w == 1040 ? 700 : 800); page (false, dark); query->grabKeyboardFocus();
            expect (query->hasKeyboardFocus (false) && results->getSelectedRow() == 0);
            expect (! button (online, "Open source link").isEnabled());
            capture ("online-" + juce::String (w) + (dark ? "-dark" : "-light"));
        }
        click (online, "Play");
        juce::AudioBuffer<float> output (2, 256);
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
        bool heard = false;
        do
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            audio->render (output);
            heard = output.getMagnitude (0, 0, 256) > 0.001f;
        } while (! heard && juce::Time::getMillisecondCounterHiRes() < deadline);
        expect (heard, player.getViewState().remotePlaybackError);
        click (online, "Music sources"); page (false);
        expect (query->getText() == "field" && results->getSelectedRow() == 0);
        query->setText ("share/field"); click (online, "Preview playlist"); click (online, "Save as new");
        expect (player.getLibrary().getPlaylists().size() == 1 && player.getLibrary().getPlaylists().front().entries.size() == 3);
        click (online, "Update playlist");
        expect (player.getLibrary().getPlaylists().size() == 1);
        query->setText ("restricted"); click (online, "Preview playlist");
        expect (service.view().error.isNotEmpty()); capture ("online-error");
        page (true); area->setSelectedId (3, juce::sendNotificationSync); completed();
        expect (service.view().cacheUsage && service.view().cacheUsage->limit > 0);
        click (sources, "Clear unused audio");
        expect (service.view().error.isEmpty(), service.view().error);
        expect (! session->runtimeReport().hasErrors(), session->runtimeReport().toText());
        layout.clear(); host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
static MusicSourcePageTests musicSourcePageTests;
}
#endif
