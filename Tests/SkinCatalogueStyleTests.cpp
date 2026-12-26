#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "skin/SkinManager.h"
#include "skin/SkinRenderCompiler.h"
#include "ui/OnlineMusicPanel.h"
#include "ui/settings/MusicSourcesPanel.h"

#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
#include "fixtures/AccountService.h"
#endif

namespace
{
template<class T> T* namedControl (juce::Component& root, const juce::String& title)
{
    for (auto* child : root.getChildren())
    {
        if (auto* control = dynamic_cast<T*> (child); control && child->getTitle() == title) return control;
        if (auto* nested = namedControl<T> (*child, title)) return nested;
    }
    return nullptr;
}

juce::Image paintBody (juce::Component& component)
{
    juce::Image image (juce::Image::ARGB, component.getWidth(), component.getHeight(), true, juce::SoftwareImageType {});
    juce::Graphics g (image);
    component.paint (g);
    return image;
}

juce::Rectangle<int> inkBounds (const juce::Image& image, juce::Colour colour)
{
    const juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readOnly);
    juce::Rectangle<int> bounds;
    for (int y = 0; y < pixels.height; ++y)
        for (int x = 0; x < pixels.width; ++x)
            if (pixels.getPixelColour (x, y) == colour) bounds = bounds.getUnion ({ x, y, 1, 1 });
    return bounds;
}

void setPaint (CompiledSkin& skin, const juce::String& style, const char* colour, SkinValidationReport& report)
{
    auto document = juce::JSON::parse (R"({
        "apiVersion":1, "target":"surface",
        "layers":[{"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#000000FF"}]
    })");
    document.getProperty ("layers", {})[0].getDynamicObject()->setProperty ("fill", colour);
    if (auto validated = SkinSchemaValidator::validate (SkinSchemaDocument::render, document, "surface.json", report))
        if (auto program = SkinRenderCompiler::compileProgram (*validated, skin.tokens, report))
        {
            auto& entry = skin.renderers[style];
            if (style.startsWith ("surface.")) entry.renderer = *program;
            else entry.renderer.baseLayers = program->baseLayers;
        }
}

class SkinCatalogueStyleTests final : public juce::UnitTest
{
public:
    SkinCatalogueStyleTests() : UnitTest ("Skin catalogue styles", "skin") {}

    void runTest() override
    {
        beginTest ("Empty Online, its title bar and Sources each paint their own layer once");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const juce::ScopeGuard cleanup ([&] { expect (deleteTestDirectory (root)); });
        SkinManager manager;
        SkinValidationReport report;
        if (! expectReady (manager.initialise (root.getChildFile ("skins"), report), report)) return;
        auto skin = std::make_shared<CompiledSkin> (*manager.activeSession()->compiledSkin());
        const auto settings = SkinSchemaValidator::validate (SkinSchemaDocument::tokens, juce::JSON::parse (R"({
            "metrics": {
                "online.sidebarWidth":208, "online.resultsPadding":9, "online.searchActionWidth":28,
                "online.account.qrPadding":8, "online.account.qrSize":164, "online.linkThickness":3,
                "sources.controlHeight":36, "sources.pairWidth":600, "sources.folderToolbarHeight":40,
                "sources.scanStatusHeight":30, "sources.feedbackHeight":54, "sources.progressSize":24,
                "thumbnail.inset":3, "thumbnail.artistRadius":0, "thumbnail.contain":1
            },
            "colors": { "online.linkUnderline":"#EC1199FF" }
        })"), "tokens.json", report);
        if (! expectReady (settings.has_value(), report)) return;
        const auto tokens = SkinTokenStore::compile (*settings, &skin->tokens, report);
        if (! expectReady (tokens.has_value(), report)) return;
        skin->tokens = *tokens;
        setPaint (*skin, "onlineCatalog.listening", "#FF000080", report);
        setPaint (*skin, "onlineCatalog.studio", "#00FF0080", report);
        setPaint (*skin, "musicSources.listening", "#0000FF80", report);
        const auto surface = [&] (const char* owner, const char* slot, const char* colour)
        {
            const auto style = "surface." + juce::String (owner) + "." + slot;
            setPaint (*skin, style, colour, report);
            skin->renderers.at (owner).slotStyles[slot] = style;
        };
        surface ("onlineCatalog.listening", "toolbar.surface", "#334477FF");
        surface ("onlineCatalog.listening", "navigation.surface", "#22AA66FF");
        surface ("onlineCatalog.listening", "entity.surface", "#AABBCCFF");
        surface ("onlineCatalog.listening", "results.surface", "#FF7700FF");
        surface ("onlineCatalog.listening", "account.surface", "#664466FF");
        surface ("onlineCatalog.listening", "account.qrFrame", "#AA4400FF");
        surface ("onlineCatalog.listening", "thumbnail.placeholder", "#FF00FFFF");
        surface ("musicSources.listening", "navigation.surface", "#00FF00FF");
        surface ("musicSources.listening", "form.surface", "#007788FF");
        surface ("musicSources.listening", "folders.surface", "#FF00FFFF");
        surface ("musicSources.listening", "cache.surface", "#5533BBFF");
        surface ("musicSources.listening", "feedback.surface", "#FFFF00FF");
        if (! expectReady (! report.hasErrors(), report)) return;
        SkinSession session (skin, false);
        session.animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), &session.animations(),
                                                    &session, false, &session };
        }, renderer);
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        PlayerController player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"),
                                 root.getChildFile ("audio"), store, {}, {}, nullptr);
        juce::Component host;
        host.setLookAndFeel (&adapter);
        const juce::ScopeGuard detach ([&] { host.setLookAndFeel (nullptr); });
       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        auto accounts = std::make_shared<accountFixture::AccountService>();
        PlayerMusicSources service (player, store, MusicSourceRuntime (juce::File (MOONWAKE_RUNNER_PATH)),
                                    std::make_shared<accountFixture::MemoryCredentials>(), accountFixture::transportFor (accounts));
        const juce::ScopeGuard release ([&] { accounts->allowToken.signal(); });
       #else
        auto& service = player.musicSources();
       #endif
        OnlineMusicPanel online (player, adapter, service);
        auto& toolbar = online.toolbarComponent();
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel sources (player.musicSources(), adapter, folders);
        folders.taskButtons.onPhaseChanged = [&] { sources.resized(); };
        const auto place = [&] (juce::Component& component, const char* style, int width, int height)
        {
            component.getProperties().set (JuceSkinAdapter::styleProperty, style);
            host.addAndMakeVisible (component);
            component.setSize (width, height);
        };
        place (online, "onlineCatalog.listening", 860, 540);
        place (toolbar, "onlineCatalog.studio", 760, 44);
        place (sources, "musicSources.listening", 750, 540);
        const auto empty = paintBody (online);
        expectSingleLayer (empty.getPixelAt (10, 10), juce::Colour (0x80ff0000));
        expectSingleLayer (empty.getPixelAt (400, 250), juce::Colour (0x80ff0000));
        expectSingleLayer (paintBody (toolbar).getPixelAt (10, 10), juce::Colour (0x8000ff00));
        const auto initial = paintBody (sources);
        expectSingleLayer (initial.getPixelAt (749, 539), juce::Colour (0x800000ff));
        expect (initial.getPixelAt (5, 5) == juce::Colours::lime);
        expect (initial.getPixelAt (5, 180) == juce::Colours::magenta);

        beginTest ("Folder scan and cancel reuse the same control area and keep the status legible");
        SkinComponentBindings bindings;
        folders.bind (bindings, report);
        auto* scan = bindings.find ("settings.music.scan");
        auto* cancel = bindings.find ("settings.music.cancel");
        auto* status = bindings.find ("settings.music.status");
        if (! expectReady (scan && cancel && status, report)) return;
        folders.setScanState (true, "Scanning");
        expect (cancel->isVisible() && ! scan->isVisible() && cancel->getBounds() == scan->getBounds());
        expectEquals (cancel->getHeight(), 40);
        expectEquals (status->getHeight(), 30);
        expect (status->getY() >= cancel->getBottom());
        folders.setScanState (false, "Complete");

        beginTest ("The viewport scrolls navigation with its form and clips the cache behind the fixed task bar");
        auto* area = namedControl<juce::ComboBox> (sources, "Music Sources");
        auto* user = namedControl<juce::TextEditor> (sources, "User");
        auto* password = namedControl<juce::TextEditor> (sources, "Password");
        auto* task = namedControl<juce::Label> (sources, "Source task status");
        if (! expectReady (area && user && password && task, report)) return;
        auto* viewport = area->findParentComponentOfClass<SkinScrollViewport>();
        if (! expectReady (viewport != nullptr, report)) return;
        area->setSelectedItemIndex (1, juce::sendNotificationSync);
        expectEquals (user->getY(), password->getY());
        expect (password->getX() > user->getRight());
        sources.setSize (500, 250);
        expect (password->getY() > user->getBottom());
        expectEquals (user->getHeight(), 36);
        viewport->setViewPosition (0, 100);
        expect (viewport->getViewPositionY() > 50);
        const auto scrolled = paintBody (sources);
        expect (scrolled.getPixelAt (5, 5) == juce::Colour (0xff007788));
        expect (inkBounds (scrolled, juce::Colours::lime).isEmpty());
        area->setSelectedItemIndex (area->getNumItems() - 1, juce::sendNotificationSync);
        viewport->setViewPosition (0, 100);
        const auto cache = paintBody (sources);
        const auto bar = sources.getLocalArea (task, task->getLocalBounds());
        expectEquals (bar.getHeight(), 54);
        expect (cache.getPixelAt (bar.getCentreX(), bar.getCentreY()) == juce::Colours::yellow);
        expect (cache.getPixelAt (5, 5) == juce::Colour (0xff5533bb));
        expect (inkBounds (cache, juce::Colour (0xff5533bb)).getBottom() <= viewport->getBottom());

        beginTest ("Row artwork, the missing-image renderer and a real non-square cover keep separate content");
        juce::Rectangle<float> title (0.f, 0.f, 140.f, 32.f);
        const auto thumbnail = takeMusicThumbnail (title, adapter, online, SkinRenderTarget::table);
        expect (thumbnail == juce::Rectangle<float> (3.f, 3.f, 26.f, 26.f));
        expectWithinAbsoluteError (title.getX(), 32.f, .01f);
        const auto render = [&] (const juce::Image& artwork)
        {
            juce::Image image (juce::Image::ARGB, 32, 32, true);
            juce::Graphics g (image);
            drawMusicThumbnail (g, adapter, online, SkinRenderTarget::onlineCatalog, thumbnail, artwork,
                                "artist", juce::Colours::black);
            return image;
        };
        expect (render ({}).getPixelAt (4, 4) == juce::Colours::magenta);
        juce::Image cover (juce::Image::ARGB, 24, 12, true);
        cover.clear (cover.getBounds(), juce::Colours::cyan);
        const auto artwork = render (cover);
        expect (artwork.getPixelAt (4, 4).isTransparent());
        expect (artwork.getPixelAt (16, 16) == juce::Colours::cyan);

       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        exerciseCatalogue (root, service, online);
       #endif
        expect (! session.runtimeReport().hasErrors(), session.runtimeReport().toText());
    }

private:
    void expectSingleLayer (juce::Colour pixel, juce::Colour paint)
    {
        // SoftwareImageType stores 8-bit premultiplied channels. Compare after that same conversion.
        const juce::Colour expected (paint.getPixelARGB().getUnpremultiplied());
        expect (pixel == expected, "Expected " + expected.toString() + ", rendered " + pixel.toString());
    }

    bool expectReady (bool ready, const SkinValidationReport& report)
    {
        expect (ready, report.toText());
        return ready;
    }

   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    void exerciseCatalogue (const juce::File& root, PlayerMusicSources& service, OnlineMusicPanel& online)
    {
        beginTest ("Search and playlist views replace inactive regions and preserve the original artwork area");
        const auto script = root.getChildFile ("catalogue.js");
        expect (script.replaceWithText (R"JS(
            moonwake.register({name:'Archive',providers:[
                {id:'songs',name:'Songs',actions:['search','collections','playlist'],
                 account:{serviceUrl:'https://library.example/v1',clientId:'gallery',scope:'playlists.read'}}
            ]},async ({action}) => action === 'collections'
                ? {items:[{kind:'playlist',id:'weekly',name:'Weekly'}],nextCursor:null}
                : {id:'weekly',name:'Weekly',items:[
                    {id:'01',title:'Sea',artists:['Isla'],album:'Harbour',durationSeconds:88}],nextCursor:null});
        )JS"));
        const auto& view = service.view();
        const auto complete = [&] (bool awaitPrompt = false)
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
            while (view.busy && (! awaitPrompt || ! view.accountPrompt) && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            const bool ready = awaitPrompt ? view.accountPrompt.has_value() : ! view.busy && view.error.isEmpty();
            expect (ready, view.error);
            return ready;
        };
        service.inspect (script);
        if (! complete()) return;
        expect (service.acceptInspected().wasOk());
        if (view.configuration.importedSources.empty()) return;
        const auto id = view.configuration.importedSources.front().id;
        expect (service.setEnabled (id, true).wasOk());
        service.search (id, "songs", "Sea");
        if (! complete()) return;
        online.refresh();
        auto* table = namedControl<SourceItemTable> (online, "Catalogue results");
        auto* list = namedControl<juce::TreeView> (online, "Charts and playlists");
        expect (table && list && table->rowCount() == 1 && list->isVisible());
        if (! table || ! list) return;
        const auto search = paintBody (online);
        expect (search.getPixelAt (5, 5) == juce::Colour (0xff334477));
        expectEquals (list->getWidth(), 208);
        expectEquals (inkBounds (search, juce::Colour (0xff22aa66)).getWidth(), list->getWidth());
        expect (inkBounds (search, juce::Colour (0xffff7700)) == table->getBounds().expanded (9));
        expect (inkBounds (search, juce::Colour (0xffaabbcc)).isEmpty());

        beginTest ("Only the rendered artist text receives the skin's hover underline");
        auto* row = table->getComponentForRowNumber (0);
        expect (row != nullptr);
        if (! row) return;
        const auto artist = row->getLocalArea (table, table->getCellPosition (2, 0, true));
        const auto underlineAt = [&] (int x)
        {
            const auto point = juce::Point<int> (x, artist.getCentreY()).toFloat();
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(), point,
                {}, 1.f, 0.f, 0.f, 0.f, 0.f, row, row, now, point, now, 0, false);
            static_cast<juce::Component&> (*table).mouseMove (event);
            juce::Image image (juce::Image::ARGB, row->getWidth(), row->getHeight(), true, juce::SoftwareImageType {});
            juce::Graphics g (image);
            table->getTableListBoxModel()->paintRowBackground (g, 0, row->getWidth(), row->getHeight(), false);
            return inkBounds (image, juce::Colour (0xffec1199));
        };
        expectEquals (underlineAt (artist.getX() + 14).getHeight(), 3,
                      "Artist cell in row coordinates " + artist.toString());
        expect (underlineAt (artist.getRight() - 2).isEmpty());

        beginTest ("The independent toolbar replaces the inline background on the playlist page");
        online.syncToolbar();
        auto* action = namedControl<juce::Button> (online.toolbarComponent(), "Search catalogue");
        expect (action && action->getWidth() == 28);
        service.playlist (id, "songs", "weekly");
        if (! complete()) return;
        online.refresh();
        const auto detail = paintBody (online);
        expect (inkBounds (detail, juce::Colour (0xff334477)).isEmpty());
        expect (! inkBounds (detail, juce::Colour (0xffaabbcc)).isEmpty());
        expect (! inkBounds (detail, juce::Colours::magenta).isEmpty());
        expectSingleLayer (paintBody (online.toolbarComponent()).getPixelAt (5, 5), juce::Colour (0x8000ff00));

        beginTest ("Account framing leaves all QR pixels and the quiet zone intact at compact and normal sizes");
        service.connectAccount (id, "songs");
        if (! complete (true)) return;
        online.refresh();
        const auto qr = view.accountPrompt->qr;
        expect (qr.isValid());
        if (! qr.isValid()) return;
        for (auto size : { juce::Point<int> { 440, 248 }, juce::Point<int> { 860, 540 } })
        {
            online.setSize (size.x, size.y);
            const auto image = paintBody (online);
            const auto frame = inkBounds (image, juce::Colour (0xffaa4400));
            expect (image.getPixelAt (frame.getRight() + 1, frame.getCentreY()) == juce::Colour (0xff664466));
            expect (inkBounds (image, juce::Colour (0xff22aa66)).isEmpty());
            expect (inkBounds (image, juce::Colour (0xffff7700)).isEmpty());
            const auto code = frame.reduced (8);
            expect (! code.isEmpty() && code.getWidth() == code.getHeight() && code.getWidth() <= 164);
            const int scale = code.getWidth() / qr.getWidth();
            expect (scale >= 1 && code.getWidth() == scale * qr.getWidth());
            if (scale < 1) continue;
            int changed = 0;
            for (int y = 0; y < code.getHeight(); ++y)
                for (int x = 0; x < code.getWidth(); ++x)
                    if (image.getPixelAt (code.getX() + x, code.getY() + y) != qr.getPixelAt (x / scale, y / scale))
                        ++changed;
            expectEquals (changed, 0);
        }
        service.cancel();
    }
   #endif
};

SkinCatalogueStyleTests skinCatalogueStyleTests;
}
