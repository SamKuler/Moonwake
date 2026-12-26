#include "i18n/TranslationManager.h"
#include "app/ProductPaths.h"
#include "ui/MainComponent.h"
#include "ui/ConsoleChannelName.h"
#include "ui/HelpPanel.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestProfile.h"
#include "MoonwakeLanguages.h"

class TranslationTests final : public juce::UnitTest
{
    using Language = I18n::Language;

    class Bridge final : public NowPlayingBridge
    {
        void setCommandHandler (CommandHandler) override {}
        void publish (const NowPlayingSnapshot&) override {}
        void clear() override {}
    };

    static bool makeSilence (const juce::File& file)
    {
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
            .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
        if (! writer) return false;
        juce::AudioBuffer<float> samples (2, 48000 * 5);
        samples.clear();
        return writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
    }

public:
    TranslationTests() : UnitTest ("Bilingual interface", "ui") {}

    void runTest() override
    {
        const auto initial = I18n::isChinese() ? Language::simplifiedChinese : Language::english;
        juce::ScopeGuard restore { [initial] { I18n::setLanguage (initial); } };
        beginTest ("Every embedded entry resolves in both languages, including JUCE and built-in skin captions");
        {
            using namespace MoonwakeLanguages;
            juce::StringPairArray native;
            juce::StringArray ids;
            for (auto language : { Language::english, Language::simplifiedChinese })
            {
                I18n::setLanguage (language);
                int count = 0;
                for (int i = 0; i < namedResourceListSize; ++i)
                {
                    const juce::String name (originalFilenames[i]);
                    if (! name.endsWith ("." + juce::String (I18n::tag (language)) + ".json")) continue;
                    int bytes = 0;
                    const auto* data = getNamedResource (namedResourceList[i], bytes);
                    const auto json = juce::JSON::parse (juce::String::fromUTF8 (data, bytes));
                    const auto* object = json.getDynamicObject();
                    expect (object != nullptr, name);
                    if (object == nullptr) continue;
                    for (const auto& entry : object->getProperties())
                    {
                        const auto key = entry.name.toString();
                        const auto text = entry.value.toString();
                        expectEquals (I18n::tr (key), text, key);
                        if (language == Language::english) ids.add (key);
                        else expect (ids.contains (key), key);
                        if (key.startsWith ("native."))
                        {
                            if (language == Language::english) native.set (key, text);
                            expectEquals (juce::translate (native[key]), text, key);
                        }
                        ++count;
                    }
                }
                expect (count > 0 && count == ids.size() && native.size() > 0);
            }
        }
        beginTest ("Explicit language takes precedence and unknown system languages default to English");
        for (auto code : { "zh", "zh_CN", "zh-Hans", "zh-Hans-CN", "zh-SG", " ZH_Hans_SG " })
        {
            I18n::setLanguage (Language::system, code);
            expectEquals (I18n::tr ("player.settingsLabel"), juce::String::fromUTF8 ("设置"));
            expectEquals (juce::translate ("YOUR MUSIC"), juce::String::fromUTF8 ("我的音乐"));
            expectEquals (I18n::effectError ("Speaker is dormant."), juce::String::fromUTF8 ("扬声器未启用。"));
            expectEquals (I18n::effectError ("External plug-in error"), juce::String ("External plug-in error"));
        }
        I18n::setLanguage (Language::english, "zh-Hans");
        expect (! I18n::isChinese());
        expectEquals (juce::translate ("YOUR MUSIC"), juce::String ("YOUR MUSIC"));
        I18n::setLanguage (Language::system, "fr-FR");
        expectEquals (I18n::tr ("player.settingsLabel"), juce::String ("Settings"));
        expect (I18n::fromTag ("invalid") == Language::system);
        expect (I18n::fromTag ("zh-Hant-TW") == Language::system);
        for (auto code : { "zh-TW", "zh-HK", "zh-Hant", "zh-Hant-HK", "en_GB", "de-DE", "" })
        {
            I18n::setLanguage (Language::system, code);
            expect (! I18n::isChinese());
        }

        beginTest ("Change notification is scoped to live components and substitution never parses song data");
        int changes = 0;
        {
            juce::Component owner;
            auto child = std::make_unique<juce::Component>();
            I18n::bind (owner, [&] { if (I18n::isChinese()) child.reset(); });
            I18n::bind (*child, [&] { ++changes; });
            I18n::setLanguage (Language::simplifiedChinese, "en-US");
            expectEquals (changes, 1);
            ConsoleChannelState channel;
            channel.name = "Master";
            channel.kind = ConsoleChannelKind::master;
            expectEquals (consoleChannelDisplayName (channel), juce::String::fromUTF8 ("主控"));
            channel.kind = ConsoleChannelKind::virtualBus;
            expectEquals (consoleChannelDisplayName (channel), juce::String ("Master"));
            expectEquals (I18n::format ("player.activeEffects", {{ "active", "{total}" }, { "total", "4" }}),
                          juce::String::fromUTF8 ("已启用 {total} 个，共 4 个"));
        }
        I18n::setLanguage (Language::english);
        expectEquals (changes, 1);

        beginTest ("Preset selections, user names and unsaved edits survive repeated switches");
        {
            PresetControls presets ("Effect preset");
            presets.setState ({{ "a", "Settings" }, { "b", "Master" }}, "a");
            presets.selector.setSelectedId (2, juce::dontSendNotification);
            I18n::setLanguage (Language::simplifiedChinese);
            expectEquals (presets.selector.getSelectedId(), 2);
            expectEquals (presets.selector.getText(), juce::String ("Master"));
            presets.beginAction (PresetControls::Action::rename);
            const auto draft = juce::String::fromUTF8 ("试听 {noun} Mix");
            presets.selector.setText (draft, juce::dontSendNotification);
            for (int pass = 0; pass < 9; ++pass)
            {
                I18n::setLanguage (pass % 2 == 0 ? Language::english : Language::simplifiedChinese);
                expect (presets.isEditingName());
                expectEquals (presets.selector.getText(), draft);
                expectEquals (presets.selector.getTitle(), I18n::tr ("studio.effectPreset"));
            }
        }

        beginTest ("Older preferences remain readable and all choices round trip");
        auto isolated = ProductPaths::isolatedProfile();
        const auto root = ProductPaths::applicationDataRoot();
        expect (root.createDirectory().wasOk());
        const auto file = root.getChildFile ("DesktopPreferences.xml");
        DesktopPreferences prefs;
        prefs.weekly = prefs.menuBar = false;
        prefs.shortcuts.fill (DesktopShortcut {});
        auto oldXml = prefs.toXml();
        oldXml.removeAttribute ("language");
        expect (oldXml.writeTo (file));
        const auto legacy = DesktopPreferences::read (file);
        expect (legacy && legacy->language == Language::system);
        oldXml.setAttribute ("language", "unsupported");
        expect (oldXml.writeTo (file));
        const auto unknown = DesktopPreferences::read (file);
        expect (unknown && unknown->language == Language::system && ! unknown->menuBar && ! unknown->weekly);
        for (auto language : { Language::system, Language::simplifiedChinese, Language::english })
        {
            prefs.language = language;
            expect (prefs.toXml().writeTo (file));
            auto read = DesktopPreferences::read (file);
            expect (read && read->language == language);
        }

        beginTest ("Appearance selector updates an existing player without changing the device, queue or playback");
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        MainComponent main (std::move (backend), std::make_unique<Bridge>());
        main.setVisible (true); // No native peer or audio hardware.
        const auto until = juce::Time::getMillisecondCounterHiRes() + 15000;
        while (main.restoreStatus == MainComponent::RestoreStatus::loading && juce::Time::getMillisecondCounterHiRes() < until)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expect (main.restoreStatus == MainComponent::RestoreStatus::ready);
        if (main.restoreStatus != MainComponent::RestoreStatus::ready) return;
        expect (main.lyricsService->setOnlineLookupEnabled (false).wasOk());
        const auto song = root.getChildFile ("Settings.wav");
        expect (makeSilence (song));
        auto& player = main.controller;
        static_cast<void> (player.addFiles ({ song }));
        expect (player.setPlaying (true), player.getLastStatusMessage());
        juce::AudioBuffer<float> audio (2, 256);
        device->render (audio);
        main.refreshPlaylist();
        main.updateTransportState();
        const auto state = player.getViewState();
        expect (state.isPlaying && state.playlistSize == 1);
        const auto callbacks = device->callbackAttachments;
        const auto setups = device->setupChanges;
        main.appliedSkinSession->animations().setReduceMotionEnabled (true);
        const auto snapshots = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_TEST_I18N_IMAGES", {});
        const auto capture = [&] (const juce::String& page)
        {
            main.finishPresentationAnimations();
            const auto image = main.createComponentSnapshot (main.getLocalBounds());
            expect (image.isValid());
            if (snapshots.isEmpty()) return;
            const auto target = juce::File (snapshots).getChildFile (page + "-" + juce::String (main.getWidth()) + ".png");
            juce::FileOutputStream stream (target);
            expect (stream.openedOk() && stream.setPosition (0) && stream.truncate().wasOk());
            expect (juce::PNGImageFormat().writeImageToStream (image, stream));
        };
        main.settingsDrawerOpen = true;
        main.settingsSection = SettingsSection::appearance;
        main.applyWorkspaceVisuals();
        main.resized();
        auto* selector = dynamic_cast<juce::ComboBox*> (main.skinBindings.find ("settings.appearance.language"));
        expect (selector != nullptr);
        if (! selector) return;
        expectEquals (selector->getSelectedId(), static_cast<int> (Language::english));
        const auto layout = main.collectionLayoutBox.getSelectedId();
        HelpPanel guide (main.skinAdapter, HelpPanel::Section::guide, {});
        guide.setSize (720, 460);
        guide.applySkin (main.appliedSkinSession, false);
        guide.open (HelpTopics::Id::gettingStarted, true);
        auto* article = dynamic_cast<juce::Viewport*> (guide.findChildWithID ("help.article"));
        expect (article != nullptr);
        for (const auto language : { Language::simplifiedChinese, Language::english })
        {
            const bool chinese = language == Language::simplifiedChinese;
            selector->setSelectedId (static_cast<int> (language), juce::sendNotificationSync);
            const auto stored = DesktopPreferences::read (file);
            expect (stored && stored->language == language && ! stored->weekly && ! stored->menuBar);
            expectEquals (main.settingsTitleLabel.getText(), chinese ? juce::String::fromUTF8 ("设置") : juce::String ("Settings"));
            expectEquals (selector->getTitle(), chinese ? juce::String::fromUTF8 ("语言") : juce::String ("Language"));
            expectEquals (main.appearanceHeading.getText(), chinese ? juce::String::fromUTF8 ("外观") : juce::String ("Appearance"));
            expectEquals (main.collectionLayoutBox.getSelectedId(), layout);
            expectEquals (main.playlistTable.getHeader().getColumnName (1),
                          chinese ? juce::String::fromUTF8 ("歌曲") : juce::String ("Track"));
            expectEquals (main.settingsSectionButtons[0].getButtonText(), chinese ? juce::String::fromUTF8 ("音频") : juce::String ("Audio"));
            expectEquals (main.effectScopeBox.getItemText (0), I18n::tr ("studio.allChannels"));
            expectEquals (main.effectPresetControls.selector.getTextWhenNothingSelected(), I18n::tr ("player.unsavedPreset"));
            expectEquals (main.playlistTable.getHeader().getColumnName (2),
                          I18n::tr (main.playlistTable.getHeader().isColumnVisible (4) ? "player.artist" : "player.artistAlbum"));
            if (article != nullptr)
            {
                expectEquals (article->getTitle(), I18n::tr ("help.guide.gettingStarted.title"));
                const auto articleHeight = article->getViewedComponent()->getHeight();
                expect (articleHeight <= article->getHeight(), juce::String (I18n::tag (language))
                    + " welcome height " + juce::String (articleHeight) + " exceeds " + juce::String (article->getHeight()));
                for (const auto* topic : HelpTopics::search ({}))
                {
                    guide.open (topic->id, false);
                    expectEquals (article->getTitle(), topic->title);
                }
                guide.open (HelpTopics::Id::gettingStarted, true);
            }
            for (const int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                expect (selector->isVisible() && selector->getWidth() >= 128 && selector->getHeight() >= 28,
                        "Language control dimensions " + selector->getBounds().toString());
                const auto languageRect = main.getLocalArea (selector, selector->getLocalBounds());
                expect (! languageRect.intersects (main.getLocalArea (&main.collectionLayoutBox, main.collectionLayoutBox.getLocalBounds())));
                capture (I18n::tag (language));
            }
            const auto next = player.getViewState();
            expect (next.isPlaying && next.selectedTrackId == state.selectedTrackId && next.playlistSize == state.playlistSize);
            expectEquals (next.selectedTrackTitle, state.selectedTrackTitle);
            expect (next.positionSeconds >= state.positionSeconds);
            expect (callbacks == device->callbackAttachments && setups == device->setupChanges);
            if (! snapshots.isEmpty() && chinese)
            {
                for (const int width : { 1040, 1240 })
                {
                    main.setSize (width, width == 1040 ? 700 : 800);
                    for (size_t i = 0; i < settingsSectionNames.size(); ++i)
                    {
                        const auto section = static_cast<SettingsSection> (i);
                        if (section == SettingsSection::appearance || section == SettingsSection::music) continue;
                        main.setSettingsSection (section);
                        capture (settingsSectionNames[i].data());
                    }
                    main.closeDrawers();
                    main.musicLibraryPanel.showLibrary();
                    main.applyWorkspaceVisuals();
                    main.resized();
                    capture ("library");
                    main.musicLibraryPanel.showPlayer();
                    main.resized();
                    capture ("listening");
                    main.effectsDrawerOpen = true;
                    main.applyWorkspaceVisuals();
                    main.resized();
                    capture ("effects");
                    main.setWorkspaceMode (WorkspaceMode::studio);
                    capture ("studio");
                    main.setWorkspaceMode (WorkspaceMode::listening);
                    main.settingsDrawerOpen = true;
                    main.setSettingsSection (SettingsSection::appearance);
                    main.applyWorkspaceVisuals();
                    main.resized();
                }
            }
        }

        beginTest ("Relabelling menus preserves queued choices and does not submit audio or settings changes");
        const auto mode = player.getMonitorMode();
        const auto mix = player.getViewState().outputLayout;
        const auto transition = player.getPluginReconfigurationMode();
        const auto songTransition = player.getSongTransitionSettings();
        std::vector<std::pair<juce::ComboBox*, int>> choices;
        const auto choose = [&] (juce::ComboBox& box, int next)
        {
            expect (box.indexOfItemId (next) >= 0, box.getTitle());
            box.setSelectedId (next, juce::dontSendNotification);
            choices.emplace_back (&box, next);
        };
        choose (main.outputLayoutBox, static_cast<int> (OutputLayout::fiveOne) + 1);
        choose (main.monitoringBox, static_cast<int> (MonitorMode::binaural) + 1);
        choose (main.themeAccentBox, 3);
        choose (main.collectionLayoutBox, 2);
        choose (main.appearanceModeBox, 2);
        choose (main.effectScopeBox, 2);
        choose (main.audioSettingsPanel.sampleRateControl(), 10002);
        choose (main.pluginSettingsPanel.reconfigurationTransitionControl(), 2);
        for (auto id : { "settings.playback.mode", "settings.desktop.lines", "settings.menuBar.caption" })
        {
            auto* box = dynamic_cast<juce::ComboBox*> (main.skinBindings.find (id));
            expect (box != nullptr, id);
            if (box != nullptr) choose (*box, 2);
        }
        for (auto choice : { Language::simplifiedChinese, Language::english, Language::system })
        {
            main.setInterfaceLanguage (choice);
            expectEquals (selector->getSelectedId(), static_cast<int> (choice));
            expectEquals (selector->getItemText (0), I18n::tr ("player.followSystem"));
            for (const auto& [box, id] : choices)
                expectEquals (box->getSelectedId(), id, box->getTitle());
            expect (mode == player.getMonitorMode() && mix == player.getViewState().outputLayout);
            expect (transition == player.getPluginReconfigurationMode() && songTransition == player.getSongTransitionSettings());
            expect (callbacks == device->callbackAttachments && setups == device->setupChanges);
            expect (player.getViewState().isPlaying);
            const auto stored = DesktopPreferences::read (file);
            expect (stored && stored->language == choice);
        }
    }
};

static TranslationTests translationTests;
