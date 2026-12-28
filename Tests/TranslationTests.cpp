#include "i18n/TranslationManager.h"
#include "i18n/LibraryDiagnostics.h"
#include "app/ProductPaths.h"
#include "ui/MainComponent.h"
#include "ui/ConsoleChannelName.h"
#include "ui/HelpPanel.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestProfile.h"
#include "MoonwakeLanguages.h"
#include <set>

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
        const auto initial = I18n::currentLanguage();
        juce::ScopeGuard restore { [initial] { I18n::setLanguage (initial); } };
        beginTest ("Every embedded entry resolves in all languages, including JUCE and built-in skin captions");
        {
            using namespace MoonwakeLanguages;
            juce::StringPairArray native, diagnostics;
            const auto example = [] (juce::String text)
            {
                // Do not interpret the contents of an interpolated filename as another template.
                return text.replace ("{code}", "-1001").replace ("{count}", "42")
                           .replace ("{frames}", "64").replace ("{retained}", "120").replace ("{needed}", "130")
                           .replace ("{provider}", "ACME.co").replace ("{reason}", "External detail").replace ("{error}", "External error")
                           .replace ("{file}", "Lyrics {code}.lrc").replace ("{detail}", "A. Smith: Test {count}");
            };
            std::set<juce::String> englishIds, modules;
            std::set<int> optionIds;
            std::set<juce::String> labels;
            int resources = 0;
            for (const auto& option : I18n::languageOptions)
            {
                const auto language = option.id;
                expect (optionIds.insert (static_cast<int> (language)).second && static_cast<int> (language) > 0);
                expect (labels.insert (option.label()).second && option.label().isNotEmpty());
                expect (I18n::fromTag (I18n::tag (language)) == language);
                if (language == Language::system) continue;
                I18n::setLanguage (language);
                expect (I18n::currentLanguage() == language);
                expectEquals (I18n::effectError ("Safe mode. Choose Retry from the insert menu to load this plug-in."),
                              I18n::tr ("status.insert.safeMode"));
                expectEquals (I18n::effectError ("Previous load interrupted. Choose Retry from the insert menu after checking the plug-in."),
                              I18n::tr ("status.insert.interrupted"));
                expectEquals (I18n::effectError ("Could not save plug-in recovery information. Check the application data folder."),
                              I18n::tr ("status.insert.recoveryWriteFailed"));
                expectEquals (I18n::mediaError ("Account request cancelled."), I18n::tr ("status.source.accountCancelled"));
                expectEquals (I18n::mediaError ("Decode video frame (-12909)"),
                              I18n::format ("status.movie.decodeVideoFrame", {{ "code", "-12909" }}));
                expectEquals (I18n::mediaError ("The source request failed (network error -1001)."),
                              I18n::format ("status.source.networkError", {{ "code", "-1001" }}));
                expectEquals (I18n::mediaError ("The source returned an unsupported redirect (HTTP 307). Custom detail"),
                              I18n::format ("status.source.redirect", {{ "code", "307" }, { "reason", "Custom detail" }}));
                for (const auto* text : { "Third-party diagnostic", "The audio source returned HTTP custom.",
                                          "The audio source returned HTTP 404. Extra detail" })
                    expectEquals (I18n::mediaError (text), juce::String (text));
                std::set<juce::String> ids, files;
                for (int i = 0; i < namedResourceListSize; ++i)
                {
                    const juce::String name (originalFilenames[i]);
                    if (! name.endsWith ("." + juce::String (option.code) + ".json")) continue;
                    ++resources;
                    expect (files.insert (name.upToFirstOccurrenceOf (".", false, false)).second, name);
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
                        expect (ids.insert (key).second, name + ": " + key);
                        if (key.startsWith ("status.diag.") || key.startsWith ("status.movie.")
                            || key.startsWith ("status.source.") || key.startsWith ("library.config")
                            || key.startsWith ("help.document.") || key.startsWith ("help.provider.")
                            || key.startsWith ("help.systemLyrics.")
                            || (key.startsWith ("status.remote.") && key != "status.remote.numberedSource" && key != "status.remote.playbackAndDetails")
                            || key == "library.chooseProviderPlayback")
                        {
                            if (language == Language::english) diagnostics.set (key, example (text));
                            const auto source = diagnostics[key];
                            const auto translated = key.startsWith ("help.") ? I18n::lyricsError (source)
                                                                            : I18n::diagnostic (source);
                            expectEquals (translated, example (text), key + " / " + option.code);
                        }
                        if (key.startsWith ("native."))
                        {
                            if (language == Language::english) native.set (key, text);
                            expectEquals (juce::translate (native[key]), text, key);
                        }
                    }
                }
                if (language == Language::english)
                {
                    englishIds = ids;
                    modules = files;
                }
                expect (! ids.empty() && ids == englishIds && files == modules && native.size() > 0, option.code);
            }
            expectEquals (resources, namedResourceListSize, "Embedded catalogue has no matching language option");
        }
        beginTest ("Run-time errors keep the reason across language changes and preserve unknown details");
        {
            I18n::setLanguage (Language::english);
            auto configError = I18n::format ("library.configKept", {{ "reason", I18n::tr ("library.configUnsupported") }});
            auto faderError = I18n::tr ("status.chooseAFaderLevelBetween60And6");
            const auto credentialError = [] { return I18n::format ("library.webDavCredentialRemovalError",
                                                  {{ "reason", "Keychain error {code} -123" }}); };
            auto credentialMessage = credentialError();
            const auto webDavIds = { "library.offlineCopyRemovedMessage", "library.noNewWebDAVRecordingsToQueueMessage",
                "library.webdavConnectionRemovedMessage", "library.webdavConnectionSavedMessage", "library.webDavAddressInvalid",
                "library.webDavPasswordRequired", "library.webDavLocationRequired", "library.enterAConnectionNameMessage",
                "library.unknownWebDAVConnectionMessage", "library.chooseASupportedWebDAVAudioFileMessage" };
            std::vector<juce::String> webDavMessages;
            for (auto id : webDavIds) webDavMessages.push_back (I18n::tr (id));
            auto channelError = I18n::format ("status.remote.unsupportedChannelCount", {{ "count", "3" }});
            auto captureError = I18n::tr ("status.aPlugInFailedWhileSerializingItsState");
            const auto fileName = juce::String::fromUTF8 ("{count} - 森.lrc");
            auto lyricsError = I18n::format ("help.provider.file", {{ "file", fileName }});
            for (auto lang : { Language::simplifiedChinese, Language::japanese, Language::korean,
                               Language::spanish, Language::french, Language::english })
            {
                I18n::setLanguage (lang);
                configError = I18n::mediaError (configError);
                faderError = I18n::diagnostic (faderError);
                channelError = I18n::mediaError (channelError);
                captureError = I18n::diagnostic (captureError);
                expectEquals (faderError, I18n::tr ("status.chooseAFaderLevelBetween60And6"));
                credentialMessage = I18n::mediaError (credentialMessage);
                expectEquals (credentialMessage, credentialError());
                size_t webDavIndex = 0;
                for (auto id : webDavIds)
                {
                    auto& message = webDavMessages[webDavIndex++];
                    message = I18n::mediaError (message);
                    expectEquals (message, I18n::tr (id));
                }
                expectEquals (channelError, I18n::format ("status.remote.unsupportedChannelCount", {{ "count", "3" }}));
                expectEquals (captureError, I18n::tr ("status.aPlugInFailedWhileSerializingItsState"));
                const auto path = "Backup recovery failed: Session Backup recovery failed: A.xml";
                const auto stateFailure = juce::String ("Player state file is not valid XML: ") + path;
                const auto presetFailure = juce::String ("Could not read preset file: ") + path;
                for (const auto& primary : { stateFailure, presetFailure })
                {
                    const auto translated = I18n::diagnostic (primary);
                    expect (translated.contains (path));
                    expectEquals (I18n::sessionDiagnostic (primary), translated);
                    expectEquals (I18n::sessionDiagnostic (primary + " Backup recovery failed: " + primary + ".bak"),
                                  translated + " " + I18n::format ("status.diag.collectionStateRecovery",
                                      {{ "reason", I18n::diagnostic (primary + ".bak") }}));
                }
                const auto external = juce::String ("Driver failure. Backup recovery failed: ") + stateFailure;
                expectEquals (I18n::sessionDiagnostic (external), external);
                lyricsError = I18n::lyricsError (lyricsError);
                expectEquals (configError, I18n::format ("library.configKept", {{ "reason", I18n::tr ("library.configUnsupported") }}));
                expectEquals (lyricsError, I18n::format ("help.provider.file", {{ "file", fileName }}));
                for (const auto* raw : { "Vendor: Account request cancelled.", "Third-party {detail}", "Source 42",
                                         "Vendor: Choose a fader level between -60 and +6 dB.",
                                         "Playback source: User source\nCatalogue details: User details",
                                         "The audio source returned HTTP 403. More text", "Decode video frame (1.5)" })
                    expectEquals (I18n::diagnostic (raw), juce::String (raw));
                expectEquals (I18n::mediaError ("The source returned an unsupported redirect (HTTP 307). Account request cancelled."),
                              I18n::format ("status.source.redirect", {{ "code", "307" }, { "reason", I18n::tr ("status.source.accountCancelled") }}));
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
        const auto checkLocale = [&] (Language expected, const char* settings, const char* music,
                                     std::initializer_list<const char*> locales)
        {
            for (auto code : locales)
            {
                I18n::setLanguage (Language::system, code);
                expect (I18n::currentLanguage() == expected, code);
                expectEquals (I18n::tr ("player.settingsLabel"), juce::String::fromUTF8 (settings), code);
                expectEquals (juce::translate ("YOUR MUSIC"), juce::String::fromUTF8 (music), code);
                expectEquals (I18n::effectError ("Speaker is dormant."), I18n::tr ("status.speakerIsDormant"));
                expectEquals (I18n::effectError ("External plug-in error"), juce::String ("External plug-in error"));
            }
        };
        checkLocale (Language::japanese, "設定", "マイミュージック", { "ja", "ja-JP", " JA_jp.UTF-8 " });
        checkLocale (Language::korean, "설정", "내 음악", { "ko", "ko-KR", "ko_KR" });
        checkLocale (Language::spanish, "Ajustes", "TU MÚSICA", { "es", "es-ES", "es_MX", "es-419", "ES-ar" });
        checkLocale (Language::french, "Réglages", "MA MUSIQUE", { "fr", "fr-FR", "fr_CA", "FR-be" });
        I18n::setLanguage (Language::english, "zh-Hans");
        expect (I18n::currentLanguage() == Language::english);
        expectEquals (juce::translate ("YOUR MUSIC"), juce::String ("YOUR MUSIC"));
        I18n::setLanguage (Language::system, "de-DE");
        expectEquals (I18n::tr ("player.settingsLabel"), juce::String ("Settings"));
        expect (I18n::fromTag ("invalid") == Language::system);
        expect (I18n::fromTag ("zh-Hant-TW") == Language::system);
        for (auto code : { "zh-TW", "zh-HK", "zh-Hant", "zh-Hant-HK", "en_GB", "de-DE", "japan", "korean", "esoteric", "" })
        {
            I18n::setLanguage (Language::system, code);
            expect (I18n::currentLanguage() == Language::english);
        }

        beginTest ("Only resolved language changes notify, including switches between non-English languages");
        {
            int refreshes = 0;
            juce::Component owner;
            I18n::bind (owner, [&] { ++refreshes; });
            I18n::setLanguage (Language::system, "ja-JP");
            I18n::setLanguage (Language::japanese, "ko-KR");
            expectEquals (refreshes, 2);
            I18n::setLanguage (Language::system, "ko-KR");
            I18n::setLanguage (Language::spanish, "ja-JP");
            I18n::setLanguage (Language::system, "es-419");
            expectEquals (refreshes, 4);
            I18n::setLanguage (Language::system, "unsupported");
            expectEquals (refreshes, 5);
            expectEquals (juce::translate ("YOUR MUSIC"), juce::String ("YOUR MUSIC"));
        }
        beginTest ("Change notification is scoped to live components and substitution never parses song data");
        int changes = 0;
        {
            juce::Component owner;
            auto child = std::make_unique<juce::Component>();
            I18n::bind (owner, [&] { if (I18n::currentLanguage() == Language::simplifiedChinese) child.reset(); });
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
            const auto draft = juce::String::fromUTF8 ("试听 日本語 노래 {noun} Canción");
            presets.selector.setText (draft, juce::dontSendNotification);
            for (const auto& option : I18n::languageOptions)
            {
                if (option.id == Language::system) continue;
                I18n::setLanguage (option.id);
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
        for (const auto& option : I18n::languageOptions)
        {
            const auto language = option.id;
            prefs.language = language;
            expect (prefs.toXml().writeTo (file));
            auto read = DesktopPreferences::read (file);
            expect (read && read->language == language);
        }

        beginTest ("Appearance selector updates an existing player without changing the device, queue or playback");
        prefs.language = Language::english;
        expect (prefs.toXml().writeTo (file));
        I18n::setLanguage (Language::english);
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
            const auto filename = juce::String (I18n::tag (I18n::currentLanguage())) + "-" + page + "-"
                                + juce::String (main.getWidth()) + ".png";
            const auto target = juce::File (snapshots).getChildFile (filename);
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
        expectEquals (selector->getNumItems(), static_cast<int> (std::size (I18n::languageOptions)));
        std::vector<Language> cycle;
        for (const auto& option : I18n::languageOptions)
            if (option.id != Language::system && option.id != Language::english) cycle.push_back (option.id);
        cycle.push_back (Language::english);
        for (const auto language : cycle)
        {
            main.showStatus (I18n::tr ("library.configUnsupported"), true);
            selector->setSelectedId (static_cast<int> (language), juce::sendNotificationSync);
            expectEquals (main.statusLabel.getText(), I18n::tr ("library.configUnsupported"));
            expectEquals (main.statusLabel.getDescription(), I18n::tr ("player.error"));
            expectEquals (main.statusLabel.skinSeverity(), juce::String ("Error"));
            expect (main.statusFeedback.dismissCurrent());
            main.updateStatus();
            main.showStatus (I18n::tr ("player.success"));
            expectEquals (main.statusLabel.getDescription(), I18n::tr ("player.success"));
            expectEquals (main.statusLabel.skinSeverity(), juce::String ("Success"));
            expect (main.statusFeedback.dismissCurrent());
            main.updateStatus();
            const auto stored = DesktopPreferences::read (file);
            expect (I18n::currentLanguage() == language);
            expectEquals (main.homeButton.getButtonText(), I18n::tr ("player.home"));
            expectEquals (main.listeningHome.getTitle(), I18n::tr ("library.listeningHome"));
            expectEquals (main.globalSearch.getTitle(), I18n::tr ("player.searchMusic"));
            expectEquals (main.quickSearch.panel.getTitle(), I18n::tr ("player.quickSearch"));
            expectEquals (main.searchMusicButton.getButtonText(), I18n::tr ("library.search"));
            expectEquals (main.radioButton.getTitle(), I18n::tr ("player.playSimilar"));
            expectEquals (main.profilesButton.getButtonText(), I18n::tr ("studio.listeningPresets"));
            expectEquals (main.profilesButton.getTitle(), I18n::tr ("player.outputProfiles"));
            expect (stored && stored->language == language && ! stored->weekly && ! stored->menuBar);
            for (const auto& option : I18n::languageOptions)
            {
                const auto index = selector->indexOfItemId (static_cast<int> (option.id));
                expect (index >= 0);
                if (index >= 0) expectEquals (selector->getItemText (index), option.label());
            }
            auto volume = juce::String (juce::Decibels::gainToDecibels (static_cast<float> (state.volume)), 1);
            if (language == Language::spanish || language == Language::french)
                volume = volume.replaceCharacter ('.', ',');
            expectEquals (main.volumeValueLabel.getText(), volume + " dB");
            expectEquals (main.settingsTitleLabel.getText(), I18n::tr ("player.settingsLabel"));
            expectEquals (selector->getTitle(), I18n::tr ("player.language"));
            expectEquals (main.appearanceHeading.getText(), I18n::tr ("player.appearance"));
            expectEquals (main.collectionLayoutBox.getSelectedId(), layout);
            expectEquals (main.playlistTable.getHeader().getColumnName (1), I18n::tr ("player.trackLabel"));
            expectEquals (main.consoleRacks.getButtonText(), I18n::tr ("player.viewCompact"));
            expectEquals (juce::translate ("Channel"), I18n::tr ("native.channel"));
            expectEquals (juce::translate ("Preset"), I18n::tr ("native.preset"));
            if (auto* label = dynamic_cast<juce::Label*> (main.skinBindings.find ("effects.compare.status")))
                expectEquals (label->getText(), I18n::tr ("studio.noInserts"));
            else
                expect (false, "Missing insert count");
            expectEquals (main.meterModeBox.getTooltip(), I18n::tr ("player.meterMenu"));
            expectEquals (main.settingsSectionButtons[0].getButtonText(), I18n::tr ("player.audioSection"));
            const auto stereo = main.outputLayoutBox.indexOfItemId (static_cast<int> (OutputLayout::stereo) + 1);
            expect (stereo >= 0);
            if (stereo >= 0) expectEquals (main.outputLayoutBox.getItemText (stereo), I18n::tr ("studio.stereo"));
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
                capture ("appearance");
            }
            const auto next = player.getViewState();
            expect (next.isPlaying && next.selectedTrackId == state.selectedTrackId && next.playlistSize == state.playlistSize);
            expectEquals (next.selectedTrackTitle, state.selectedTrackTitle);
            expect (next.positionSeconds >= state.positionSeconds);
            expect (callbacks == device->callbackAttachments && setups == device->setupChanges);
            for (const int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                if (! snapshots.isEmpty())
                {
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
                }
                main.setWorkspaceMode (WorkspaceMode::studio);
                const auto* path = main.consoleMixer.visibleSignalPath();
                expect (path != nullptr, "Studio signal path missing on first frame");
                if (path != nullptr)
                {
                    expectEquals (path->mix.name, I18n::tr ("studio.stereo") + I18n::tr ("studio.mixSuffix"));
                    expectEquals (path->monitor.name, I18n::tr ("studio.direct"));
                }
                if (! snapshots.isEmpty()) capture ("studio");
                main.setWorkspaceMode (WorkspaceMode::listening);
                main.settingsDrawerOpen = true;
                main.setSettingsSection (SettingsSection::appearance);
                main.applyWorkspaceVisuals();
                main.resized();
            }
        }

        beginTest ("Player notices follow language changes without interpreting filenames or provider text");
        {
            const auto name = juce::String::fromUTF8 ("森 {file} - {count}.live.m3u8");
            main.showExportedFile (root.getChildFile (name));
            for (auto language : cycle)
            {
                I18n::setLanguage (language);
                expectEquals (main.statusLabel.getText(), I18n::format ("player.exported", {{ "file", name }}));
                expect (main.statusLabel.getText().contains (name));
                expectEquals (main.statusLabel.skinSeverity(), juce::String ("Success"));
            }
            expect (main.statusFeedback.dismissCurrent());
            main.updateStatus();
            for (auto key : { "player.couldNotStartPlaylistExport", "player.couldNotStartTheMusicImport",
                              "player.theSignalPathChangedReopenSignalPath", "player.systemPlayerControlIsUnavailable",
                              "player.unableToUpdateOutputChannel", "player.couldNotRemoveEffect",
                              "player.couldNotReorderEffect", "player.theSavedSessionCouldNotBeOpened" })
            {
                main.showStatus (I18n::tr (key), true);
                I18n::setLanguage (Language::simplifiedChinese);
                expectEquals (main.statusLabel.getText(), I18n::tr (key), key);
                expectEquals (main.statusLabel.skinSeverity(), juce::String ("Error"));
                I18n::setLanguage (Language::english);
                expectEquals (main.statusLabel.getText(), I18n::tr (key), key);
                expect (main.statusFeedback.dismissCurrent());
                main.updateStatus();
            }
            const auto vendor = "Provider: Could not start playlist export.";
            main.showStatus (vendor, true);
            I18n::setLanguage (Language::french);
            expectEquals (main.statusLabel.getText(), juce::String (vendor));
            expect (main.statusFeedback.dismissCurrent());
            main.updateStatus();
            I18n::setLanguage (Language::english);
        }

        beginTest ("Visible fader errors and pending autosave failures follow the current language");
        {
            const auto schedule = main.autoSaveScheduler;
            const auto revision = player.getStateRevision();
            const auto path = juce::String::fromUTF8 ("/Sessions/A. Smith: {count} Backup recovery failed: 森.xml");
            const auto writeFailure = [&] { return I18n::format ("status.diag.collectionStateTemp", {{ "detail", path }}); };
            main.handleAutoSaveCompletion (revision, false, writeFailure());
            const auto failure = player.setChannelMix ("master", 30.0f, false, false, false);
            expect (failure.failed());
            main.showStatus (failure.getErrorMessage(), true);
            I18n::setLanguage (Language::japanese);
            expectEquals (main.statusLabel.getText(), I18n::tr ("status.chooseAFaderLevelBetween60And6"));
            expect (main.statusFeedback.dismissCurrent());
            main.updateStatus();
            const auto checkSaveError = [&] (const juce::String& detail)
            {
                expectEquals (main.statusLabel.getText(), I18n::tr ("player.couldNotAutosaveMoonwakeState") + detail);
                expectEquals (main.statusLabel.skinSeverity(), juce::String ("Error"));
            };
            checkSaveError (writeFailure());
            I18n::setLanguage (Language::spanish);
            checkSaveError (writeFailure());
            main.handleAutoSaveCompletion (revision, false, "Existing state was preserved. Player state file not found: state.xml"
                                                            " Backup recovery failed: Player state file not found: state.xml.bak");
            checkSaveError (I18n::format ("status.diag.collectionStatePreserved",
                                {{ "reason", I18n::format ("status.diag.collectionStateMissing", {{ "detail", "state.xml" }}) }})
                            + " " + I18n::format ("status.diag.collectionStateRecovery",
                                {{ "reason", I18n::format ("status.diag.collectionStateMissing", {{ "detail", "state.xml.bak" }}) }}));
            main.handleAutoSaveCompletion (revision, false, I18n::tr ("player.theBackgroundStateWriterWasUnavailable"));
            I18n::setLanguage (Language::simplifiedChinese);
            checkSaveError (I18n::tr ("player.theBackgroundStateWriterWasUnavailable"));
            main.handleAutoSaveCompletion (revision, false, {});
            I18n::setLanguage (Language::korean);
            checkSaveError (I18n::tr ("player.unknownWriteError"));
            const auto vendor = "Driver: device {code} unavailable. Backup recovery failed: vendor error";
            main.handleAutoSaveCompletion (revision, false, vendor);
            I18n::setLanguage (Language::french);
            checkSaveError (vendor);
            expect (main.statusFeedback.dismissCurrent());
            main.updateStatus();
            I18n::setLanguage (Language::english);
            main.handleAutoSaveCompletion (revision, false, vendor);
            expect (main.statusFeedback.error() == nullptr);
            main.handleAutoSaveCompletion (revision, true, {});
            main.handleAutoSaveCompletion (revision, false, vendor);
            checkSaveError (vendor);
            main.handleAutoSaveCompletion (revision, true, {});
            expect (main.statusFeedback.error() == nullptr);
            main.autoSaveScheduler = schedule;
        }

        beginTest ("WebDAV notices follow language switches in the main window, including errors and dismissal");
        {
            const auto summary = []
            {
                return I18n::format ("library.offlineProgress", {{ "saved", "1" }, { "total", "3" }}) + " "
                     + I18n::format ("library.downloadCancelledOne", {{ "count", "1" }});
            };
            for (const bool failed : { false, true })
            {
                main.musicLibraryPanel.onOfflineStatus (summary, failed);
                for (const auto& option : I18n::languageOptions)
                {
                    if (option.id == Language::system) continue;
                    I18n::setLanguage (option.id);
                    expectEquals (main.statusLabel.getText(), summary());
                    expect ((main.statusFeedback.error() != nullptr) == failed);
                }
                expect (main.statusFeedback.dismissCurrent());
                main.updateStatus();
                I18n::setLanguage (Language::english);
                expect (main.statusFeedback.message().isEmpty());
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
        for (auto id : { "settings.playback.mode", "settings.desktop.lines", "settings.menuBar.caption", "settings.loudness.mode" })
        {
            auto* box = dynamic_cast<juce::ComboBox*> (main.skinBindings.find (id));
            expect (box != nullptr, id);
            if (box != nullptr) choose (*box, 2);
        }
        if (auto* target = dynamic_cast<juce::ComboBox*> (main.skinBindings.find ("settings.loudness.target")))
            choose (*target, 23);
        else
            expect (false, "Missing loudness target");
        cycle.push_back (Language::system);
        for (auto choice : cycle)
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

        beginTest ("Dismissed remote playback errors stay hidden across language switches without re-requesting the source");
        {
            main.setInterfaceLanguage (Language::english);
            std::atomic<int> requests { 0 };
            player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
            {
                ++requests;
                return juce::Result::fail ("The source request timed out.");
            });
            TrackMetadataResult remote;
            remote.ok = true;
            remote.track.id = "timeout-sonata";
            remote.track.title = "Timeout Sonata";
            remote.track.artist = "Remote Ensemble";
            remote.track.source.kind = TrackSource::Kind::catalog;
            remote.track.source.provider = "timeout-provider";
            remote.track.source.itemId = "track-1";
            static_cast<void> (player.importPreparedTracks ({ remote }, "all"));
            const auto waitForRemoteFailure = [&] (int expectedRequests)
            {
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
                while ((player.getViewState().loading || requests.load() < expectedRequests
                        || player.getViewState().remotePlaybackError.isEmpty())
                       && juce::Time::getMillisecondCounterHiRes() < deadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                main.updateTransportState();
            };
            expect (player.playLibraryTracks ({ remote.track.id }));
            waitForRemoteFailure (1);
            expectEquals (requests.load(), 1);
            expect (main.statusFeedback.error() != nullptr && main.statusShowing);
            expectEquals (main.statusLabel.getText(), I18n::tr ("status.source.timedOut"));

            // Undismissed playback error translates live without issuing another request.
            main.setInterfaceLanguage (Language::simplifiedChinese);
            expectEquals (requests.load(), 1);
            expect (main.statusFeedback.error() != nullptr && main.statusShowing);
            expectEquals (main.statusLabel.getText(), I18n::tr ("status.source.timedOut"));
            main.setInterfaceLanguage (Language::english);
            expectEquals (main.statusLabel.getText(), I18n::tr ("status.source.timedOut"));

            // Dismissing the error keeps it hidden across subsequent language switches.
            expect (main.statusFeedback.dismissCurrent());
            main.updateStatus();
            expect (main.statusFeedback.error() == nullptr && ! main.statusShowing);
            for (const auto lang : { Language::simplifiedChinese, Language::japanese, Language::korean,
                                     Language::spanish, Language::french })
            {
                main.setInterfaceLanguage (lang);
                main.updateTransportState();
                expect (main.statusFeedback.error() == nullptr && ! main.statusShowing, I18n::tag (lang));
                expectEquals (requests.load(), 1);
            }

            // A fresh playback failure with the same diagnostic pops up again in the active language.
            main.setInterfaceLanguage (Language::simplifiedChinese);
            expect (player.playLibraryTracks ({ remote.track.id }));
            waitForRemoteFailure (2);
            expectEquals (requests.load(), 2);
            expect (main.statusFeedback.error() != nullptr && main.statusShowing);
            expectEquals (main.statusLabel.getText(), I18n::tr ("status.source.timedOut"));
            expect (main.statusFeedback.dismissCurrent());
            main.updateStatus();
            player.setRemotePlaybackResolver ({});
        }

        beginTest ("Library collection filter preserves pending input typed in the same turn as a language switch");
        {
            main.setInterfaceLanguage (Language::english);
            const auto riverFile = root.getChildFile ("River.wav");
            const auto ridgeFile = root.getChildFile ("Ridge.wav");
            expect (makeSilence (riverFile) && makeSilence (ridgeFile));
            static_cast<void> (player.addFiles ({ riverFile, ridgeFile }));
            main.closeDrawers();
            main.musicLibraryPanel.selectCollection ("all");
            main.applyWorkspaceVisuals();
            main.resized();

            main.librarySearchEditor.setText ("Ri", true);
            const auto filterDeadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
            while (player.getLibrarySearchQuery() != "Ri"
                   && juce::Time::getMillisecondCounterHiRes() < filterDeadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expectEquals (player.getLibrarySearchQuery(), juce::String ("Ri"));
            expectEquals (main.musicLibraryPanel.getNumRows(), 2);

            bool switched = false;
            juce::MessageManager::callAsync ([&]
            {
                main.setInterfaceLanguage (Language::simplifiedChinese);
                switched = true;
            });
            main.librarySearchEditor.setCaretPosition (2);
            main.librarySearchEditor.insertTextAtCaret ("v");
            expectEquals (main.librarySearchEditor.getText(), juce::String ("Riv"));
            expectEquals (player.getLibrarySearchQuery(), juce::String ("Ri"));

            const auto switchDeadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
            while ((! switched || player.getLibrarySearchQuery() != "Riv")
                   && juce::Time::getMillisecondCounterHiRes() < switchDeadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);

            expect (switched && I18n::currentLanguage() == Language::simplifiedChinese);
            expectEquals (main.librarySearchEditor.getText(), juce::String ("Riv"));
            expectEquals (player.getLibrarySearchQuery(), juce::String ("Riv"));
            expectEquals (main.musicLibraryPanel.getNumRows(), 1);
            if (const auto* matched = main.musicLibraryPanel.trackAtRow (0))
                expect (matched->title.contains ("River"));
            main.librarySearchEditor.setText ({}, true);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        }

        beginTest ("Global search action feedback translates in place across language switches until selection or query changes");
        {
            main.setInterfaceLanguage (Language::english);
            main.closeDrawers();
            main.musicLibraryPanel.showSearch();
            main.applyWorkspaceVisuals();
            main.resized();

            main.globalSearch.query.setText ("Ri", false);
            main.globalSearch.search (false);
            expect (main.globalSearch.rows.size() >= 2);
            expectEquals (main.globalSearch.results.getSelectedRow(), 0);
            const auto beforeQueue = player.getViewState().playlistSize;
            main.globalSearch.append.onClick();
            expectEquals (player.getViewState().playlistSize, beforeQueue + 1);
            expectEquals (main.globalSearch.hint.getText(), juce::String ("Added to queue"));

            for (const auto lang : { Language::simplifiedChinese, Language::japanese, Language::korean,
                                     Language::spanish, Language::french })
            {
                main.setInterfaceLanguage (lang);
                expectEquals (main.globalSearch.query.getText(), juce::String ("Ri"));
                expectEquals (main.globalSearch.results.getSelectedRow(), 0);
                expectEquals (player.getViewState().playlistSize, beforeQueue + 1);
                expectEquals (main.globalSearch.hint.getText(), I18n::tr ("library.addedToQueue"), I18n::tag (lang));
            }

            // Changing selection or query clears the action feedback back to the shortcut hint.
            main.globalSearch.results.selectRow (1);
            expectEquals (main.globalSearch.hint.getText(),
                          I18n::tr ("library.selectKeys") + I18n::tr ("library.playKeys"));
            main.globalSearch.append.onClick();
            expectEquals (main.globalSearch.hint.getText(), I18n::tr ("library.addedToQueue"));
            main.globalSearch.query.setText ("River", false);
            main.globalSearch.search (false);
            expectEquals (main.globalSearch.hint.getText(),
                          I18n::tr ("library.selectKeys") + I18n::tr ("library.playKeys"));
        }
    }
};

static TranslationTests translationTests;
