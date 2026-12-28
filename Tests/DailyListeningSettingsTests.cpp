#include "ui/settings/DailyListeningSettingsPanel.h"
#include "i18n/TranslationManager.h"
#include "ui/settings/LyricsFontPreview.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestComponentPeer.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include <juce_core/juce_core.h>

namespace
{
class SettingsDesktopBackend final : public DesktopBackend
{
public:
    bool install (int, DesktopShortcut key) override { return key.key != 12; }
    void remove (int) override {}
    void refresh() override {}
    bool supported = true;
    bool supportsRecording() const override { return supported; }
    bool beginCapture (std::function<void(std::optional<DesktopShortcut>)> callback) override
    {
        capture = std::move (callback);
        return true;
    }
    void endCapture() override { capture = {}; }
    juce::String describe (DesktopShortcut key) const override { return "Key " + juce::String (key.key); }
    void enter (std::optional<DesktopShortcut> key)
    {
        const auto callback = capture;
        if (callback) callback (key);
    }
    std::function<void(std::optional<DesktopShortcut>)> capture;
};

template<typename T>
T& control (juce::Component& host, const char* id)
{
    return *dynamic_cast<T*> (host.findChildWithID (id));
}
}

class DailyListeningSettingsTests final : public juce::UnitTest
{
public:
    DailyListeningSettingsTests() : UnitTest ("DailyListeningSettings", "ui") {}

    void runTest() override
    {
        beginTest ("Transition display formats the same render decisions after a language change");
        const SongTransitionReport report { { "Crossfade: analysis unavailable", 1.5 }, { "Beat-aligned overlap", 0, false, true } };
        const auto initialLanguage = I18n::currentLanguage();
        I18n::setLanguage (I18n::Language::french);
        const auto french = DailyListeningSettingsPanel::transitionDescription (report);
        expect (french.contains ("1,5") && ! french.contains ("Crossfade") && ! french.contains ("Beat-aligned"));
        I18n::setLanguage (I18n::Language::japanese);
        const auto japanese = DailyListeningSettingsPanel::transitionDescription (report);
        expect (japanese.contains ("1.5") && japanese != french && ! japanese.contains ("Crossfade"));
        const auto gapless = DailyListeningSettingsPanel::transitionDescription (
            { { "Preparation failed: Example (0x20)", 0, true }, { "Keeping album continuity" } });
        expect (gapless.contains ("Example (0x20)") && ! gapless.contains ("Preparation failed")
                && ! gapless.contains ("Keeping album continuity"));
        I18n::setLanguage (initialLanguage);
        beginTest ("Create isolated settings fixtures");
        SkinValidationReport skinReport;
        const auto foundation = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, skinReport);
        const auto skin = foundation ? SkinCompiler::compile (*foundation, {}, skinReport) : nullptr;
        expect (skin != nullptr, skinReport.toText());
        if (! skin) return;
        const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getNonexistentChildFile ("moonwake-daily-settings", {}, false);
        expect (directory.createDirectory().wasOk());
        {
            PlayerController controller (std::make_unique<LibraryAudioBackend>());
            SettingsDesktopBackend* backend = nullptr;
            DesktopIntegration desktop (directory.getChildFile ("desktop.xml"), "0.13.0-dev", {},
                [&] (DesktopIntegration&)
                {
                    auto instance = std::make_unique<SettingsDesktopBackend>();
                    backend = instance.get();
                    return instance;
                });
            auto initial = desktop.preferences();
            initial.weekly = false;
            desktop.change (initial);
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
                { return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), nullptr, nullptr, false }; }, renderer);
            DesktopLyricsWindow lyrics (adapter);
            lyrics.onPreferencesChanged = [&] { controller.setDesktopLyricsPreferences (lyrics.preferences()); };
            TestUiRoot host;
            host.setBounds (0, 0, 800, 600);
            host.addToDesktop (0);
            host.setVisible (true);
            DailyListeningSettingsPanel panel (controller, desktop, lyrics, adapter);
            panel.addTo (host);
            panel.setActiveSection (SettingsSection::lyrics);
            LyricsAppearancePanel mainAppearance (adapter);
            mainAppearance.addTo (host);
            for (auto* child : host.getChildren()) child->setBounds (0, 0, 300, 40);
            auto combo = [&] (const char* id) -> juce::ComboBox& { return control<juce::ComboBox> (host, id); };
            auto slider = [&] (const char* id) -> juce::Slider& { return control<juce::Slider> (host, id); };
            auto button = [&] (const char* id) -> juce::TextButton& { return control<juce::TextButton> (host, id); };
            auto toggle = [&] (const char* id) -> juce::ToggleButton& { return control<juce::ToggleButton> (host, id); };
            auto label = [&] (const char* id) -> juce::Label& { return control<juce::Label> (host, id); };

            beginTest ("Playback mode controls its effective parameters and persists their values");
            expect (! slider ("settings.playback.overlap").isEnabled());
            expect (! slider ("settings.playback.tempo").isEnabled());
            combo ("settings.playback.mode").setSelectedId (2, juce::sendNotificationSync);
            expect (slider ("settings.playback.overlap").isEnabled());
            expect (! slider ("settings.playback.tempo").isEnabled());
            combo ("settings.playback.mode").setSelectedId (3, juce::sendNotificationSync);
            slider ("settings.playback.overlap").setValue (7.5, juce::sendNotificationSync);
            slider ("settings.playback.tempo").setValue (4.5, juce::sendNotificationSync);
            const auto transitions = controller.getSongTransitionSettings();
            expect (transitions.mode == SongTransitionMode::intelligent);
            expectWithinAbsoluteError (transitions.overlapSeconds, 7.5, 0.001);
            expectWithinAbsoluteError (transitions.maximumTempoChangePercent, 4.5, 0.001);

            beginTest ("Transition drags commit once on release and survive concurrent refresh");
            for (const auto* id : { "settings.playback.overlap", "settings.playback.tempo" })
            {
                auto& input = slider (id);
                const auto before = controller.getSongTransitionSettings();
                const auto revision = controller.getStateRevision();
                const auto next = input.getValue() + 1.0;
                const auto valueID = juce::String (id) + "Value";
                auto& visibleValue = label (valueID.toRawUTF8());
                const auto previousText = visibleValue.getText();
                input.onDragStart();
                input.setValue (next, juce::sendNotificationSync);
                expect (visibleValue.getText() != previousText);
                expectEquals (visibleValue.getText(), input.getTextFromValue (next));
                panel.refresh();
                expectEquals (visibleValue.getText(), input.getTextFromValue (next));
                expect (controller.getSongTransitionSettings() == before);
                expectEquals (controller.getStateRevision(), revision);
                expectWithinAbsoluteError (input.getValue(), next, 0.001);
                input.onDragEnd();
                expectEquals (controller.getStateRevision(), revision + 1);
                input.onValueChange();
                expectEquals (controller.getStateRevision(), revision + 1);
                expectWithinAbsoluteError (input.getValue(), next, 0.001);
            }
            controller.setSongTransitionSettings (transitions);
            panel.refresh();

            beginTest ("Desktop font search commits through the keyboard and updates the inline lyrics");
            auto& preview = control<LyricsComponent> (host, "settings.desktop.preview");
            expect (preview.hasTranslation() && preview.hasRomanization());
            auto& mainPreview = control<LyricsComponent> (host, "settings.appearance.lyrics.preview");
            expect (preview.getWantsKeyboardFocus() == mainPreview.getWantsKeyboardFocus());
            expect (! lyrics.isOnDesktop());
            auto families = juce::Font::findAllTypefaceNames();
            families.sort (true);
            expect (! families.isEmpty());
            const auto dispatchUntil = [] (const auto& ready)
            {
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
                while (! ready() && juce::Time::getMillisecondCounterHiRes() < deadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
                return ready();
            };
            const auto chooseDesktopFont = [&] (const juce::String& query)
            {
                auto& picker = combo ("settings.desktop.font");
                expect (picker.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
                juce::Component* dialog = nullptr;
                const auto opened = dispatchUntil ([&]
                {
                    dialog = juce::Component::getCurrentlyModalComponent();
                    return dialog && host.isParentOf (dialog);
                });
                expect (opened, "The desktop font picker did not open in the settings host");
                if (! opened) return;
                juce::TextEditor* editor = nullptr;
                juce::TableListBox* list = nullptr;
                for (auto* child : dialog->getChildren())
                {
                    if (auto* field = dynamic_cast<juce::TextEditor*> (child)) editor = field;
                    if (auto* table = dynamic_cast<juce::TableListBox*> (child)) list = table;
                }
                expect (editor != nullptr && list != nullptr);
                if (editor == nullptr || list == nullptr) return;
                auto* rows = list->getListBoxModel();
                const auto unfiltered = rows->getNumRows();
                editor->setText (query);
                const auto filtered = dispatchUntil ([&]
                {
                    return rows->getNumRows() > 0 && rows->getNumRows() < unfiltered && rows->getNameForRow (0) == query;
                });
                expect (filtered, "The font list did not filter to " + query);
                if (! filtered) return;
                expect (editor->hasKeyboardFocus (false));
                expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::downKey)));
                expect (list->hasKeyboardFocus (true) && list->getSelectedRow() == 0);
                expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
                expect (! picker.isPopupActive());
            };
            if (! families.isEmpty())
            {
                const auto family = families[0];
                chooseDesktopFont (family);
                expectEquals (lyrics.preferences().appearance.fontFamily, family);
                expectEquals (controller.getDesktopLyricsPreferences().appearance.fontFamily, family);
                expectEquals (preview.getFontFamily(), family);
            }
            expect (! lyrics.isOnDesktop());

            beginTest ("The shared editor retains pending edits during desktop preference refreshes");
            const auto previousAppearance = lyrics.preferences().appearance;
            slider ("settings.desktop.size").setValue (32, juce::sendNotificationSync);
            slider ("settings.desktop.lineSpacing").setValue (12.5, juce::sendNotificationSync);
            expectWithinAbsoluteError (preview.getAppearance().textSizePoints.value_or (0.0f), 32.0f, 0.001f);
            expect (lyrics.preferences().appearance == previousAppearance);
            panel.refresh();
            expectWithinAbsoluteError (slider ("settings.desktop.size").getValue(), 32.0, 0.001);
            expectWithinAbsoluteError (preview.getAppearance().lineGapPoints.value_or (0.0f), 12.5f, 0.001f);
            slider ("settings.desktop.opacity").setValue (62, juce::sendNotificationSync);
            expect (lyrics.preferences().appearance == previousAppearance);
            const auto beforeCommit = controller.getStateRevision();
            panel.setActiveSection (SettingsSection::appearance);
            expectEquals (controller.getStateRevision(), beforeCommit + 1);
            panel.setActiveSection (SettingsSection::lyrics);
            expectWithinAbsoluteError (lyrics.preferences().appearance.textSizePoints.value_or (0.0f), 32.0f, 0.001f);
            expect (mainPreview.getAppearance() == LyricsAppearance {});

            beginTest ("Both lyric editors render the same document with matching appearance and annotations");
            mainAppearance.setAppearance (lyrics.preferences().appearance);
            mainAppearance.setAnnotationsVisible (lyrics.preferences().translation, lyrics.preferences().romanization);
            for (auto* view : { &preview, &mainPreview })
            {
                view->getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.document");
                view->setLookAndFeel (&adapter);
                view->setSize (500, 360);
            }
            const auto framesDiffer = [] (const juce::Image& first, const juce::Image& second)
            {
                for (int y = 0; y < first.getHeight(); ++y)
                    for (int x = 0; x < first.getWidth(); ++x)
                        if (first.getPixelAt (x, y) != second.getPixelAt (x, y)) return true;
                return false;
            };
            const auto sharedFrame = preview.createComponentSnapshot (preview.getLocalBounds());
            expect (! framesDiffer (sharedFrame, mainPreview.createComponentSnapshot (mainPreview.getLocalBounds())));
            slider ("settings.desktop.opacity").setValue (45, juce::sendNotificationSync);
            combo ("settings.desktop.lines").setSelectedId (1, juce::sendNotificationSync);
            expectWithinAbsoluteError (lyrics.getAlpha(), 0.45f, 0.001f);
            expect (! framesDiffer (sharedFrame, preview.createComponentSnapshot (preview.getLocalBounds())));
            slider ("settings.desktop.opacity").setValue (62, juce::sendNotificationSync);
            toggle ("settings.desktop.translation").setToggleState (false, juce::sendNotificationSync);
            const auto untranslatedFrame = preview.createComponentSnapshot (preview.getLocalBounds());
            expect (framesDiffer (sharedFrame, untranslatedFrame));
            toggle ("settings.desktop.romanization").setToggleState (true, juce::sendNotificationSync);
            expect (framesDiffer (untranslatedFrame, preview.createComponentSnapshot (preview.getLocalBounds())));
            mainAppearance.setAnnotationsVisible (false, true);
            expect (! framesDiffer (preview.createComponentSnapshot (preview.getLocalBounds()),
                                    mainPreview.createComponentSnapshot (mainPreview.getLocalBounds())));
            expectEquals (label ("settings.desktop.sizeValue").getText(), slider ("settings.desktop.size").getTextFromValue (32));
            expectEquals (label ("settings.desktop.opacityValue").getText(), juce::String ("62%"));
            combo ("settings.desktop.lines").setSelectedId (3, juce::sendNotificationSync);
            toggle ("settings.desktop.translation").setToggleState (false, juce::sendNotificationSync);
            toggle ("settings.desktop.romanization").setToggleState (true, juce::sendNotificationSync);
            expectEquals (lyrics.preferences().lines, 3);
            expectWithinAbsoluteError (lyrics.preferences().appearance.textSizePoints.value_or (0.0f), 32.0f, 0.001f);
            expectWithinAbsoluteError (lyrics.preferences().opacity, 0.62f, 0.001f);
            expect (! lyrics.preferences().translation && lyrics.preferences().romanization);
            expect (preview.getAppearance() == lyrics.preferences().appearance);
            expectWithinAbsoluteError (lyrics.preferences().appearance.lineGapPoints.value_or (-1.0f), 12.5f, 0.001f);
            expect (! preview.isTranslationVisible() && preview.isRomanizationVisible());
            expect (controller.getDesktopLyricsPreferences() == lyrics.preferences());
            const auto stateFile = directory.getChildFile ("player.xml");
            expect (controller.saveState (stateFile, directory.getChildFile ("plugins.xml")));
            PlayerAppState loaded;
            juce::String error;
            expect (AppStateStore::readFromFile (stateFile, loaded, error), error);
            expect (loaded.songTransition == transitions);
            expect (loaded.desktopLyrics == lyrics.preferences());
            chooseDesktopFont ("Follow Skin");
            expect (lyrics.preferences().appearance.fontFamily.isEmpty() && preview.getFontFamily().isEmpty());
            expectWithinAbsoluteError (lyrics.preferences().appearance.textSizePoints.value_or (0.0f), 32.0f, 0.001f);

            beginTest ("Follow Skin clears desktop appearance while preserving window and annotation preferences");
            const auto beforeReset = lyrics.preferences();
            button ("settings.desktop.reset").onClick();
            auto expectedReset = beforeReset;
            expectedReset.appearance = {};
            expect (lyrics.preferences() == expectedReset);
            expect (preview.getAppearance() == LyricsAppearance {});
            expect (! button ("settings.desktop.reset").isEnabled());
            expect (controller.getDesktopLyricsPreferences() == expectedReset);

            beginTest ("External lyrics and playback changes refresh controls without writing over shared state");
            auto external = lyrics.preferences();
            external.locked = external.clickThrough = true;
            external.lines = 1;
            external.appearance.fontFamily = "Uninstalled test font";
            lyrics.applyPreferences (external);
            controller.setSongTransitionSettings ({ SongTransitionMode::gapless, 3.5, 2.0 });
            panel.refresh();
            expect (toggle ("settings.desktop.locked").getToggleState());
            expect (toggle ("settings.desktop.clickThrough").getToggleState());
            expectEquals (combo ("settings.desktop.lines").getSelectedId(), 1);
            expectEquals (combo ("settings.desktop.font").getText(), external.appearance.fontFamily);
            expect (lyrics.preferences() == external);
            expectEquals (combo ("settings.playback.mode").getSelectedId(), 1);

            beginTest ("Menu bar and update preferences use the shared persistent desktop service");
            combo ("settings.menuBar.caption").setSelectedId (3, juce::sendNotificationSync);
            slider ("settings.menuBar.width").setValue (278, juce::sendNotificationSync);
            toggle ("settings.menuBar.enabled").setToggleState (false, juce::sendNotificationSync);
            toggle ("settings.about.weekly").setToggleState (true, juce::sendNotificationSync);
            expect (! combo ("settings.menuBar.caption").isEnabled());
            expect (! slider ("settings.menuBar.width").isEnabled());
            {
                DesktopIntegration reopened (directory.getChildFile ("desktop.xml"), "0.13.0-dev", {},
                    [] (DesktopIntegration&) { return std::make_unique<SettingsDesktopBackend>(); });
                expect (! reopened.preferences().menuBar && reopened.preferences().weekly == ! UpdateService::managedByStore);
                expect (reopened.preferences().caption == DesktopPreferences::Caption::lyric);
                expectEquals (reopened.preferences().captionWidth, 278);
            }
            auto prefs = desktop.preferences();
            prefs.weekly = false;
            prefs.menuBar = true;
            prefs.caption = DesktopPreferences::Caption::song;
            desktop.change (prefs);
            panel.refresh();
            expect (toggle ("settings.menuBar.enabled").getToggleState());
            expect (! toggle ("settings.about.weekly").getToggleState());
            expectEquals (combo ("settings.menuBar.caption").getSelectedId(), 2);

            beginTest ("Caption width drag keeps stored width until release while keyboard edits commit immediately");
            auto& width = slider ("settings.menuBar.width");
            const auto storedWidth = desktop.preferences().captionWidth;
            width.onDragStart();
            width.setValue (225, juce::sendNotificationSync);
            expectEquals (label ("settings.menuBar.widthValue").getText(), juce::String ("225 pt"));
            panel.refresh();
            expectEquals (label ("settings.menuBar.widthValue").getText(), juce::String ("225 pt"));
            expectEquals (desktop.preferences().captionWidth, storedWidth);
            expectWithinAbsoluteError (width.getValue(), 225.0, 0.001);
            width.onDragEnd();
            expectEquals (desktop.preferences().captionWidth, 225);
            width.setValue (226, juce::sendNotificationSync);
            expectEquals (desktop.preferences().captionWidth, 226);

            beginTest ("Editing one field preserves external changes that arrive before the next refresh");
            prefs.captionWidth = 194;
            desktop.change (prefs);
            toggle ("settings.about.weekly").setToggleState (true, juce::sendNotificationSync);
            expectEquals (desktop.preferences().captionWidth, 194);
            auto newerLyrics = lyrics.preferences();
            newerLyrics.lines = 2;
            lyrics.applyPreferences (newerLyrics);
            slider ("settings.desktop.opacity").setValue (58, juce::sendNotificationSync);
            expectEquals (lyrics.preferences().lines, 2);
            controller.setSongTransitionSettings ({ SongTransitionMode::crossfade, 9.5, 2.0 });
            combo ("settings.playback.mode").setSelectedId (3, juce::sendNotificationSync);
            expectWithinAbsoluteError (controller.getSongTransitionSettings().overlapSeconds, 9.5, 0.001);
            prefs = desktop.preferences();
            prefs.weekly = false;
            desktop.change (prefs);

            beginTest ("Shortcut icon actions retain accessible names and expose each current binding separately");
            const std::array<const char*, 5> actions { "playPause", "previous", "next", "main", "lyrics" };
            for (size_t index = 0; index < actions.size(); ++index)
            {
                const auto id = "settings.shortcuts." + juce::String (actions[index]);
                auto& record = button (id.toRawUTF8());
                auto& clear = button ((id + "Clear").toRawUTF8());
                auto& value = label ((id + "Value").toRawUTF8());
                expectEquals (value.getText(), desktop.shortcutDescription (static_cast<int> (index)));
                expect (value.getTitle().isNotEmpty());
                expect (record.getTitle().contains (label ((id + "Label").toRawUTF8()).getText()));
                expectEquals (record.getTooltip(), record.getTitle());
                expectEquals (clear.getTooltip(), clear.getTitle());
                expect (! record.getToggleState());
            }
            for (const auto* id : { "settings.shortcuts.defaults", "settings.about.check",
                                   "settings.about.release", "settings.about.download" })
                expect (button (id).getTooltip().isNotEmpty() && button (id).getTitle().isNotEmpty());

            beginTest ("Unsupported platforms keep preferences and do not report conflicts");
            backend->supported = false;
            panel.refresh();
            expectEquals (label ("settings.shortcuts.status").getText(), I18n::tr ("help.settings.noShortcuts"));
            expectEquals (label ("settings.shortcuts.playPauseValue").getText(), I18n::tr ("studio.unavailableLabel"));
            for (const auto* id : { "settings.shortcuts.playPause", "settings.shortcuts.playPauseClear", "settings.shortcuts.defaults" })
                expect (! button (id).isEnabled());
            expect (desktop.preferences().shortcuts == DesktopPreferences::defaults);
            backend->supported = true;
            panel.refresh();
            beginTest ("Shortcut recording retains existing binding on invalid input and shows registration failures");
            panel.setActiveSection (SettingsSection::shortcuts);
            const auto prior = desktop.preferences().shortcuts[0];
            button ("settings.shortcuts.playPause").onClick();
            expectEquals (desktop.recordingIndex(), 0);
            expect (button ("settings.shortcuts.playPause").getToggleState());
            expectEquals (label ("settings.shortcuts.playPauseValue").getText(), juce::String ("Press keys..."));
            backend->enter (DesktopShortcut { 11, 0 });
            panel.refresh();
            expect (desktop.preferences().shortcuts[0] == prior);
            expectEquals (desktop.recordingIndex(), 0);
            expectEquals (label ("settings.shortcuts.status").getText(), desktop.recordingError());
            backend->enter (DesktopShortcut { 12, 1 });
            panel.refresh();
            expectEquals (desktop.recordingIndex(), -1);
            expect (! desktop.shortcutsActive()[0]);
            expect (! button ("settings.shortcuts.playPause").getToggleState());
            expectEquals (label ("settings.shortcuts.playPauseValue").getText(), desktop.shortcutDescription (0));
            expect (desktop.preferences().shortcuts[0] == DesktopShortcut { 12, 1 });
            expect (label ("settings.shortcuts.status").getText().contains ("Play / pause"));
            button ("settings.shortcuts.playPauseClear").onClick();
            expectEquals (desktop.preferences().shortcuts[0].key, -1);
            expect (! button ("settings.shortcuts.playPauseClear").isEnabled());
            expectEquals (label ("settings.shortcuts.playPauseValue").getText(), juce::String ("Not set"));
            button ("settings.shortcuts.defaults").onClick();
            expect (desktop.preferences().shortcuts == DesktopPreferences::defaults);
            expect (desktop.shortcutsActive()[0]);

            beginTest ("Moving keyboard focus to another settings control cancels capture");
            button ("settings.shortcuts.playPause").onClick();
            expect (button ("settings.shortcuts.playPause").hasKeyboardFocus (true));
            expectEquals (desktop.recordingIndex(), 0);
            button ("settings.shortcuts.defaults").grabKeyboardFocus();
            expect (button ("settings.shortcuts.defaults").hasKeyboardFocus (true));
            expectEquals (desktop.recordingIndex(), -1);
            expect (! backend->capture);

            beginTest ("Leaving shortcut settings cancels capture and preserves its previous binding");
            button ("settings.shortcuts.next").onClick();
            expectEquals (desktop.recordingIndex(), 2);
            panel.setActiveSection (SettingsSection::lyrics);
            expectEquals (desktop.recordingIndex(), -1);
            expect (! backend->capture);
            expect (desktop.preferences().shortcuts == DesktopPreferences::defaults);
            panel.setActiveSection (SettingsSection::shortcuts);
            button ("settings.shortcuts.next").onClick();
            panel.setActiveSection (std::nullopt);
            expectEquals (desktop.recordingIndex(), -1);

            beginTest ("About shows installed version and keeps download unavailable before a release check");
            expect (label ("settings.about.version").getText().contains (desktop.installedVersion()));
            expect (! button ("settings.about.download").isEnabled());
            expect (button ("settings.about.check").isEnabled() == ! UpdateService::managedByStore);
            expect (toggle ("settings.about.weekly").isEnabled() == ! UpdateService::managedByStore);
            expect (control<juce::TextEditor> (host, "settings.about.notes").isReadOnly());
            expect (control<juce::TextEditor> (host, "settings.about.notes").isEmpty());
            int opened = 0;
            panel.onOpenLicences = [&] { ++opened; };
            button ("settings.about.licences").onClick();
            expectEquals (opened, 1);

            beginTest ("Desktop preferences expose the storage error and clear it after retry");
            const auto blocked = directory.getChildFile ("blocked");
            expect (blocked.replaceWithText ("file blocks preference directory"));
            DesktopIntegration failing (blocked.getChildFile ("desktop.xml"), "0.13.0-dev", {},
                [] (DesktopIntegration&) { return std::make_unique<SettingsDesktopBackend>(); });
            DailyListeningSettingsPanel failurePanel (controller, failing, lyrics, adapter);
            juce::Component failureHost;
            failurePanel.addTo (failureHost);
            auto& menu = control<juce::ToggleButton> (failureHost, "settings.menuBar.enabled");
            auto& storageStatus = control<juce::Label> (failureHost, "settings.menuBar.status");
            menu.setToggleState (false, juce::sendNotificationSync);
            expect (! failing.preferences().menuBar);
            expect (failing.error().isNotEmpty());
            expectEquals (storageStatus.getText(), failing.error());

            expect (blocked.deleteFile());
            menu.onClick();
            expect (failing.error().isEmpty());
            expect (storageStatus.getText().isEmpty());
            const auto saved = juce::XmlDocument::parse (blocked.getChildFile ("desktop.xml"));
            expect (saved != nullptr && ! saved->getBoolAttribute ("menuBar", true));
        }
        expect (directory.deleteRecursively());
    }
};

static DailyListeningSettingsTests dailyListeningSettingsTests;
