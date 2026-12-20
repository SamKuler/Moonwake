#include "ui/settings/MusicSourcesPanel.h"
#include "ui/SkinLayoutHost.h"
#include "skin/SkinManager.h"
#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestComponentPeer.h"
#include "fixtures/SkinTestControl.h"
#include <cmath>

namespace
{
template<class T> T* sourceControl (juce::Component& owner, const juce::String& title)
{
    for (auto* c : owner.getChildren())
    {
        if (auto* value = dynamic_cast<T*> (c); value && (c->getTitle() == title || c->getName() == title)) return value;
        if (auto* value = sourceControl<T> (*c, title)) return value;
    }
    return nullptr;
}
class UnifiedSourcesTests final : public juce::UnitTest
{
public:
    UnifiedSourcesTests() : UnitTest ("UnifiedSources", "ui") {}
    void runTest() override
    {
        beginTest ("Folders shares Sources navigation and keeps one local directory model");
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-unified-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup { [&] { root.deleteRecursively(); } };
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        MusicSourceStore sourceStore (root.getChildFile ("sources.xml"));
        MusicSourceConfiguration configuration;
        ImportedMusicSource extension;
        extension.id = "fixture"; extension.name = "Playback extension"; extension.version = "1.0"; extension.enabled = true;
        extension.scriptFile = root.getChildFile ("fixture.js"); extension.digest = "fixture";
        extension.providers.emplace ("test", MusicSourceProvider { "Test provider", { "resolve" }, { "128k" } });
        configuration.importedSources.push_back (extension);
        expect (sourceStore.save (configuration).wasOk());
        PlayerController player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"), root.getChildFile ("audio"), sourceStore);
        if (! MusicSourceRuntime::available)
        {
            expect (player.musicSources().setAudioCachePolicy (true, 2).wasOk());
            MusicSourceConfiguration saved;
            expect (sourceStore.load (saved).wasOk() && saved.preloadTracks == 2);
            expect (saved.importedSources.size() == 1 && saved.importedSources.front().id == extension.id);
            expect (player.musicSources().view().configuration.importedSources.empty());
        }
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root.getChildFile ("skins"), report), report.toText());
        auto session = manager.activeSession();
        SkinRenderer renderer;
        SkinLayoutHost* currentLayout = nullptr;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            auto name = style;
            if (name == "default" && currentLayout) name = currentLayout->ancillaryStyleFor (target);
            return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, name),
                &session->animations(), session.get(), false, session.get() };
        }, renderer);
        TestUiRoot host;
        host.setLookAndFeel (&adapter);
        host.setSize (1240, 800); host.addToDesktop (0); host.setVisible (true);
        MusicDirectoriesPanel folders (adapter);
        MusicSourcesPanel sources (player.musicSources(), adapter, folders);
        host.addAndMakeVisible (sources); folders.addTo (host);
        SkinComponentBindings bindings;
        folders.bind (bindings, report);
        expect (bindings.bind ("settings.sources.panel", sources, report));
        std::vector<std::unique_ptr<juce::Component>> controls;
        double progress = 0;
        const std::map<juce::String, juce::String> captions {
            { "settings.title", "Settings" }, { "settings.section.audio", "Audio" },
            { "settings.section.calibration", "Channel Strip" }, { "settings.section.loudness", "Loudness" },
            { "settings.section.music", "Music Folders" }, { "settings.section.sources", "Music Sources" },
            { "settings.section.plugins", "Plug-ins" }, { "settings.section.appearance", "Appearance" },
            { "app.brand", "Moonwake" }, { "library.open", "Library" }, { "player.open", "Now Playing" }
        };
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        {
            if (bindings.find (descriptor.id)) continue;
            auto c = makeSkinTestControl (descriptor.kind, progress);
            if (auto label = captions.find (descriptor.id); label != captions.end())
            {
                if (auto* b = dynamic_cast<juce::Button*> (c.get())) b->setButtonText (label->second);
                if (auto* l = dynamic_cast<juce::Label*> (c.get())) l->setText (label->second, juce::dontSendNotification);
            }
            host.addAndMakeVisible (*c); bindings.bind (descriptor.id, *c, report); controls.push_back (std::move (c));
        }
        SkinLayoutHost layout (manager, bindings);
        currentLayout = &layout;
        folders.taskButtons.onPhaseChanged = [&] { sources.resized(); };
        folders.onContentHeightChanged = [&] { sources.resized(); };
        const auto apply = [&] (bool dark)
        {
            SkinLayoutState state; state.settingsSection = SettingsSection::sources; state.darkAppearance = dark;
            expect (layout.apply (SkinLayoutEntry::settings, host.getLocalBounds(), 1, report, WorkspaceMode::listening, state, session), report.toText());
            sources.resized();
            hideTestNotification (bindings);
            dynamic_cast<juce::Button*> (bindings.find ("settings.section.sources"))->setToggleState (true, juce::dontSendNotification);
        };
        auto* area = sourceControl<juce::ComboBox> (sources, "Music Sources");
        expect (area != nullptr); if (! area) return;
        expectEquals (area->getSelectedId(), 4);
        auto* list = dynamic_cast<juce::ListBox*> (bindings.find ("settings.music.directories"));
        auto* scan = dynamic_cast<juce::Button*> (bindings.find ("settings.music.scan"));
        auto* cancel = dynamic_cast<juce::Button*> (bindings.find ("settings.music.cancel"));
        auto* add = dynamic_cast<juce::Button*> (bindings.find ("settings.music.add"));
        auto* remove = dynamic_cast<juce::Button*> (bindings.find ("settings.music.remove"));
        auto* automatic = dynamic_cast<juce::Button*> (bindings.find ("settings.music.automatic"));
        int added = 0, scans = 0, cancellations = 0; juce::String removed, changed;
        folders.onAdd = [&] { ++added; };
        folders.onRemove = [&] (const juce::String& id) { removed = id; };
        folders.onAutomaticChanged = [&] (const juce::String& id, bool) { changed = id; };
        folders.onScan = [&] { ++scans; folders.setScanState (true, "Scanning local music folders"); };
        folders.onCancel = [&] { ++cancellations; folders.setScanState (false, "Scan cancelled"); };
        const std::vector<MusicDirectory> watched { { "one", root.getChildFile ("Music"), true },
            { "two", root.getChildFile ("Recordings with a longer folder name"), false } };
        for (const auto& skin : { SkinSelection { "builtin.default", "1.1.0" }, SkinSelection { "builtin.foundation", "1.0.0" } })
        {
            if (skin.id == "builtin.foundation") manager.restoreFoundation();
            else expect (manager.activate (skin, false, report), report.toText());
            session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
            const auto& declared = session->compiledSkin()->layouts.at (SkinLayoutEntry::settings).settingsSections;
            expect (std::find (declared.begin(), declared.end(), SettingsSection::music) == declared.end());
            for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
                for (const bool dark : { false, true })
            {
                host.setSize (size.x, size.y); folders.refresh ({}); apply (dark);
                expect (sources.isShowing() && list->isShowing());
                expect (! bindings.find ("settings.section.music")->isVisible());
                const auto traversal = layout.createKeyboardFocusTraverser()->getAllComponents (&host);
                const auto sourceNavigation = std::find (traversal.begin(), traversal.end(), bindings.find ("settings.section.sources"));
                const auto firstAction = std::find (traversal.begin(), traversal.end(), add);
                expect (sourceNavigation != traversal.end() && firstAction != traversal.end() && sourceNavigation < firstAction,
                        "Settings navigation precedes nested folder actions");
                auto* folderTab = sourceControl<juce::TextButton> (sources, "Folders settings");
                const auto tab = std::find (traversal.begin(), traversal.end(), folderTab);
                if (folderTab && folderTab->isShowing())
                    expect (tab != traversal.end() && tab < firstAction, "Source tabs precede local folder controls");
                expect (add->isEnabled() && ! scan->isEnabled() && ! remove->isEnabled());
                folders.refresh (watched); list->selectRow (1);
                expectEquals (folders.selectedDirectoryId(), juce::String ("two"));
                for (auto* button : { add, scan, remove, automatic })
                {
                    expectEquals (button->getHeight(), 32);
                    expect (button->getParentComponent()->getLocalBounds().contains (button->getBounds()));
                }
                for (auto* button : { add, scan, remove, cancel })
                {
                    expectEquals (button->getWidth(), 32);
                    expect (button->getTitle().isNotEmpty() && button->getTooltip().isNotEmpty());
                }
                expect (! add->getBounds().intersects (scan->getBounds()));
                expect (! scan->getBounds().intersects (remove->getBounds()));
                expect (list->getParentComponent()->getLocalBounds().contains (list->getBounds()));
                scan->onClick();
                expect (cancel->isShowing() && ! scan->isVisible());
                expect (cancel->getBounds() == scan->getBounds());
                expect (! add->isEnabled() && ! remove->isEnabled());
                cancel->onClick();
                expect (scan->isShowing() && ! cancel->isVisible());
                area->setSelectedId (1, juce::sendNotificationSync);
                expect (! list->isShowing());
                area->setSelectedId (4, juce::sendNotificationSync);
                expect (list->isShowing()); expectEquals (folders.selectedDirectoryId(), juce::String ("two"));
                const auto output = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_UNIFIED_CAPTURES", {});
                if (output.isNotEmpty())
                {
                    auto file = juce::File (output).getChildFile (skin.id + "-" + juce::String (size.x) + (dark ? "-dark" : "-light") + ".png");
                    auto stream = file.createOutputStream();
                    expect (stream && stream->setPosition (0) && stream->truncate().wasOk() && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (host.getLocalBounds()), *stream));
                }
                if (! MusicSourceRuntime::available)
                {
                    expect (area->indexOfItemId (2) < 0 && ! sources.isInterestedInFileDrag ({ extension.scriptFile.getFullPathName() }));
                    expect (player.musicSources().view().configuration.importedSources.empty());
                    continue;
                }
                area->setSelectedId (2, juce::sendNotificationSync);
                auto* guide = sourceControl<juce::TextButton> (sources, "Music source developer guide");
                auto* import = sourceControl<juce::TextButton> (sources, "Import extension");
                expect (guide && import && guide->isShowing() && import->isShowing()
                        && ! guide->getBounds().intersects (import->getBounds()));
                bool opened = false;
                sources.onOpenExtensionGuide = [&] { opened = true; };
                if (guide) guide->onClick();
                sources.onOpenExtensionGuide = {};
                expect (opened);
                auto* enabled = sourceControl<juce::ToggleButton> (sources, "Enable extension");
                expect (enabled != nullptr);
                if (enabled)
                {
                    const auto bounds = enabled->getBounds();
                    for (const bool on : { false, true })
                    {
                        enabled->triggerClick();
                        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000.0;
                        while (enabled->getToggleState() != on && juce::Time::getMillisecondCounterHiRes() < deadline)
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                        expect (player.musicSources().view().configuration.importedSources.front().enabled == on);
                        expect (enabled->getToggleState() == on);
                        expectEquals (enabled->getButtonText(), juce::String (on ? "Enabled" : "Enable"));
                        expect (enabled->getBounds() == bounds);
                        SkinRenderContext context; context.bounds = context.contentBounds = enabled->getLocalBounds().toFloat();
                        context.state.selected = on; context.state.enabled = true;
                        context.primaryText = enabled->getButtonText();
                        const auto text = adapter.textStyleFor (*enabled, SkinRenderTarget::toggleButton, context);
                        expect (text.has_value());
                        if (text) expect (text->bounds.getWidth() >= juce::GlyphArrangement::getStringWidth (text->font, context.primaryText));
                        if (output.isNotEmpty() && size.x == 1040)
                        {
                            auto file = juce::File (output).getChildFile (skin.id + (dark ? "-dark" : "-light") + (on ? "-enabled" : "-disabled") + ".png");
                            auto stream = file.createOutputStream();
                            expect (stream && stream->setPosition (0) && stream->truncate().wasOk() && juce::PNGImageFormat().writeImageToStream (host.createComponentSnapshot (host.getLocalArea (&sources, sources.getLocalBounds())), *stream));
                        }
                    }
                }
                area->setSelectedId (4, juce::sendNotificationSync);
            }
        }
        beginTest ("Long folder lists scroll to the selected item and shrink after removal");
        std::vector<MusicDirectory> many;
        for (int i = 0; i < 30; ++i) many.push_back ({ juce::String (i), root.getChildFile ("recording-" + juce::String (i)), true });
        folders.refresh (many); list->selectRow (29);
        expect (list->getViewport()->getViewPositionY() > 0);
        expectEquals (folders.selectedDirectoryId(), juce::String ("29"));
        const auto expandedHeight = list->getHeight();
        folders.refresh (watched); list->selectRow (1);
        expect (list->getHeight() < expandedHeight);
        expectEquals (list->getViewport()->getViewPositionY(), 0);

        beginTest ("Nested folder scrolling consumes the boundary event before the outer page");
        folders.refresh (many);
        sources.setSize (380, 240);
        auto* outer = sourceControl<juce::Viewport> (sources, "Music source settings");
        auto* inner = list->getViewport();
        expect (outer != nullptr);
        if (outer)
        {
            outer->setViewPosition (0, 0);
            inner->setViewPosition (0, 100000);
            const auto end = inner->getViewPositionY();
            const auto point = host.getLocalPoint (inner, juce::Point<int> (20, 20)).toFloat();
            auto* peer = host.getPeer();
            const auto time = juce::Time::currentTimeMillis();
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0.0f, 0.0f, time);
            inner->setViewPosition (0, end - 1);
            peer->handleMouseWheel (juce::MouseInputSource::InputSourceType::mouse, point, time + 1,
                                   { 0.0f, -0.25f, false, true, false });
            expectEquals (inner->getViewPositionY(), end);
            expectEquals (outer->getViewPositionY(), 0);
            peer->handleMouseWheel (juce::MouseInputSource::InputSourceType::mouse, point, time + 2,
                                   { 0.0f, -0.25f, false, true, false });
            expect (outer->getViewPositionY() > 0);
        }
        sources.setSize (620, 480);
        folders.refresh (watched); list->selectRow (1);

        beginTest ("Embedded folder actions retain the selected directory and source form state");
        add->onClick(); remove->onClick(); automatic->onClick();
        expectEquals (added, 1); expect (scans > 0 && scans == cancellations);
        expectEquals (removed, juce::String ("two")); expectEquals (changed, juce::String ("two"));
        area->setSelectedId (1, juce::sendNotificationSync);
        auto* server = sourceControl<juce::TextEditor> (sources, "Server URL");
        expect (server != nullptr);
        if (server)
        {
            server->setText ("https://example.test/music", false);
            area->setSelectedId (4, juce::sendNotificationSync);
            area->setSelectedId (1, juce::sendNotificationSync);
            expectEquals (server->getText(), juce::String ("https://example.test/music"));
        }
        beginTest ("Unknown source work uses a compact aligned activity indicator");
        area->setSelectedId (MusicSourceRuntime::available ? 2 : 1, juce::sendNotificationSync);
        player.musicSources().inspectAudioCache(); sources.refresh();
        auto* activity = sourceControl<juce::ProgressBar> (sources, "Source task progress");
        auto* taskStatus = sourceControl<juce::Label> (sources, "Source task status");
        expect (activity && activity->isShowing());
        if (activity && taskStatus)
        {
            expectEquals (activity->getWidth(), 18); expectEquals (activity->getHeight(), 18);
            expectEquals (activity->getBounds().getCentreY(), taskStatus->getBounds().getCentreY());
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
        sources.refresh();
        beginTest ("Settings subpage titles share the same height, origin and font metrics");
        const auto findSourceHeading = [&] (auto&& self, juce::Component& owner) -> juce::Label*
        {
            for (auto* child : owner.getChildren())
            {
                if (auto* label = dynamic_cast<juce::Label*> (child); label && label->getText() == "Music Sources") return label;
                if (auto* found = self (self, *child)) return found;
            }
            return nullptr;
        };
        const std::map<SettingsSection, juce::String> contentIds {
            { SettingsSection::audio, "settings.audio.routing" }, { SettingsSection::calibration, "output.calibration" },
            { SettingsSection::loudness, "settings.loudness.status" }, { SettingsSection::plugins, "settings.plugins.knownList" },
            { SettingsSection::lyrics, "settings.appearance.lyrics.heading" },
            { SettingsSection::appearance, "settings.skins.library" }, { SettingsSection::sources, "settings.sources.panel" }
        };
        for (const auto& skin : { SkinSelection { "builtin.default", "1.1.0" }, SkinSelection { "builtin.foundation", "1.0.0" } })
        {
            if (skin.id == "builtin.foundation") manager.restoreFoundation();
            else expect (manager.activate (skin, false, report), report.toText());
            session = manager.activeSession(); session->animations().setReduceMotionEnabled (true);
            std::map<std::pair<SettingsSection, bool>, int> previousWidths;
            for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800), juce::Point<int> (1600, 900) })
                for (const bool dark : { false, true })
            {
                host.setSize (size.x, size.y);
                juce::Point<int> titleOrigin;
                float fontHeight = 0;
                for (const auto& [section, id] : std::initializer_list<std::pair<SettingsSection, const char*>> {
                    { SettingsSection::audio, "settings.audio.heading" }, { SettingsSection::calibration, "settings.calibration.title" },
                    { SettingsSection::loudness, "settings.loudness.heading" }, { SettingsSection::plugins, "settings.plugins.formats" },
                    { SettingsSection::lyrics, "settings.lyrics.heading" },
                    { SettingsSection::appearance, "settings.appearance.heading" }, { SettingsSection::sources, "settings.sources.panel" } })
                {
                    SkinLayoutState state; state.settingsSection = section; state.darkAppearance = dark;
                    expect (layout.apply (SkinLayoutEntry::settings, host.getLocalBounds(), 1, report, WorkspaceMode::listening, state, session), report.toText());
                    auto* heading = section == SettingsSection::sources ? findSourceHeading (findSourceHeading, sources) : dynamic_cast<juce::Label*> (bindings.find (id));
                    expect (heading && heading->isShowing(), id);
                    if (! heading) continue;
                    const auto bounds = host.getLocalArea (heading, heading->getLocalBounds());
                    SkinRenderContext context; context.bounds = context.contentBounds = heading->getLocalBounds().toFloat();
                    const auto text = adapter.textStyleFor (*heading, SkinRenderTarget::label, context);
                    if (section == SettingsSection::audio) { titleOrigin = bounds.getPosition(); if (text) fontHeight = text->font.getHeight(); }
                    expectEquals (bounds.getHeight(), 32, skin.id + " " + id);
                    expect (bounds.getPosition() == titleOrigin, skin.id + " " + id + " title origin " + bounds.toString() + " vs " + titleOrigin.toString());
                    if (text) expectWithinAbsoluteError (text->font.getHeight(), fontHeight, 0.1f, skin.id + " " + id);
                    auto* content = bindings.find (contentIds.at (section));
                    auto& previousWidth = previousWidths[{ section, dark }];
                    expect (content->getWidth() > previousWidth + 100, skin.id + " " + contentIds.at (section)
                        + " grows with the viewport at " + juce::String (size.x));
                    previousWidth = content->getWidth();
                    if (section == SettingsSection::appearance)
                    {
                        layout.finishAnimations();
                        const auto backgroundKey = skin.id == "builtin.default"
                            ? (dark ? "colors.studio.background" : "colors.listening.background") : "colors.background";
                        const auto* background = session->compiledSkin()->tokens.find<juce::Colour> (backgroundKey);
                        const auto luminance = [] (juce::Colour colour)
                        {
                            const auto linear = [] (float value)
                            { return value <= 0.04045f ? static_cast<double> (value / 12.92f)
                                                      : std::pow ((value + 0.055) / 1.055, 2.4); };
                            return 0.2126 * linear (colour.getFloatRed()) + 0.7152 * linear (colour.getFloatGreen())
                                + 0.0722 * linear (colour.getFloatBlue());
                        };
                        expect (background != nullptr);
                        if (background != nullptr)
                            for (const auto* actionId : { "settings.skins.import", "settings.skins.remove", "settings.skins.preview" })
                            {
                                auto* action = bindings.find (actionId);
                                const bool enabled = action->isEnabled();
                                action->setEnabled (false);
                                const auto image = action->createComponentSnapshot (action->getLocalBounds());
                                double contrast = 1.0;
                                const auto floor = luminance (*background);
                                for (int y = 0; y < image.getHeight(); ++y)
                                    for (int x = 0; x < image.getWidth(); ++x)
                                    {
                                        const auto ink = luminance (background->overlaidWith (image.getPixelAt (x, y)));
                                        contrast = std::max (contrast, (std::max (ink, floor) + 0.05) / (std::min (ink, floor) + 0.05));
                                    }
                                expect (contrast >= 1.5, skin.id + " " + actionId + " disabled icon contrast " + juce::String (contrast, 2));
                                action->setEnabled (enabled);
                            }
                    }
                    if (section == SettingsSection::appearance || section == SettingsSection::lyrics)
                    {
                        auto lastY = bounds.getY();
                        const std::array groups = section == SettingsSection::appearance
                            ? std::array { "settings.skins.heading", "settings.appearance.themeHeading" }
                            : std::array { "settings.appearance.lyrics.heading", "settings.desktop.lyricsHeading" };
                        for (const auto* group : groups)
                        {
                            auto* label = bindings.find (group);
                            const auto geometry = host.getLocalArea (label, label->getLocalBounds());
                            expect (label->isShowing() && geometry.getY() > lastY && geometry.getX() == titleOrigin.x, group);
                            lastY = geometry.getY();
                            SkinRenderContext groupContext;
                            groupContext.bounds = groupContext.contentBounds = label->getLocalBounds().toFloat();
                            const auto groupText = adapter.textStyleFor (*label, SkinRenderTarget::label, groupContext);
                            expect (groupText && groupText->font.getHeight() < fontHeight, group);
                        }
                    }
                }
            }
        }
        layout.clear(); host.removeFromDesktop(); host.setLookAndFeel (nullptr);
    }
};
UnifiedSourcesTests unifiedSourcesTests;
}
