#include "i18n/TranslationManager.h"
#include "app/ProductPaths.h"
#include "ui/MainComponent.h"
#include "ui/ConsoleChannelName.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestProfile.h"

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
        beginTest ("Explicit language takes precedence and unknown system languages default to English");
        for (auto code : { "zh_CN", "zh-Hans", "zh-Hans-CN", "zh-SG" })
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
        expect (DesktopPreferences::read (file).has_value() && DesktopPreferences::read (file)->language == Language::system);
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
                    main.setSettingsSection (SettingsSection::audio);
                    capture ("audio");
                    main.setSettingsSection (SettingsSection::sources);
                    capture ("sources");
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
    }
};

static TranslationTests translationTests;
