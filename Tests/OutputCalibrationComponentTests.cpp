#include "ui/OutputCalibrationComponent.h"
#include "i18n/TranslationManager.h"
#include "ui/JuceSkinAdapter.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinManager.h"
#include "skin/SkinLayoutEngine.h"
#include "fixtures/TestComponentPeer.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TemporaryDirectoryCleanup.h"

namespace
{
template <typename Control>
Control* calibrationControl (juce::Component& component, const juce::String& title)
{
    if (component.getTitle() == title)
        if (auto* found = dynamic_cast<Control*> (&component)) return found;
    for (auto* child : component.getChildren())
        if (auto* found = calibrationControl<Control> (*child, title)) return found;
    return nullptr;
}
class OutputCalibrationComponentTests final : public juce::UnitTest
{
public:
    OutputCalibrationComponentTests() : UnitTest ("OutputCalibrationComponent", "skin") {}
    void runTest() override
    {
        beginTest ("calibration fixtures compile with complete public slot geometry");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        struct Faults final : SkinRuntimeFaultSink
        {
            void reportRenderFault (const SkinDiagnostic&, SkinRenderStatus) override { ++count; }
            int count = 0;
        } faults;
        SkinRenderer renderer;
        auto activeSkin = skin;
        auto theme = juce::String ("studio");
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { activeSkin->resolveStyle (target,
                style.isEmpty() ? skinRenderTargetName (target) + "." + theme : style), nullptr, &faults, true };
        }, renderer);
        OutputCalibrationComponent calibration;
        calibration.setLookAndFeel (&adapter);
        calibration.getProperties().set (JuceSkinAdapter::styleProperty, "outputCalibration.studio");
        calibration.setSize (329, 300);
        auto settings = defaultOutputCalibration();
        int changes = 0, tests = 0;
        OutputChannelCalibration received;
        CalibrationTestSignal signal;
        auto changeResult = juce::Result::ok();
        calibration.onChange = [&] (const auto& next) { ++changes; received = next; return changeResult; };
        calibration.onTestChange = [&] (auto next, bool) { ++tests; signal = next; return juce::Result::ok(); };
        calibration.setState (OutputLayout::nineOneSix, settings, {});
        auto* channel = calibrationControl<juce::ComboBox> (calibration, "Calibration speaker");
        auto* trim = calibrationControl<juce::TextEditor> (calibration, "Speaker trim in decibels");
        auto* delay = calibrationControl<juce::TextEditor> (calibration, "Speaker delay in milliseconds");
        auto* tone = calibrationControl<juce::TextEditor> (calibration, "Sine frequency in hertz");
        auto* start = calibrationControl<juce::TextButton> (calibration, "Start or stop calibration test signal");
        auto* polarity = calibrationControl<juce::TextButton> (calibration, "Speaker polarity");
        expect (channel && trim && delay && tone && start && polarity);
        if (! channel || ! trim || ! delay || ! tone || ! start || ! polarity)
        { calibration.setLookAndFeel (nullptr); return; }

        beginTest ("refresh exposes all sixteen speakers without emitting calibration or test actions");
        expectEquals (channel->getNumItems(), 16);
        expectEquals (changes, 0);
        expectEquals (tests, 0);
        for (int index = 0; index < 16; ++index)
        {
            channel->setSelectedItemIndex (index, juce::sendNotificationSync);
            expect (channel->getText().isNotEmpty());
            expectEquals (tests, 0);
        }
        channel->setSelectedItemIndex (0, juce::sendNotificationSync);

        beginTest ("Test frequency limits follow the device and backend errors follow the interface language");
        {
            const auto previous = I18n::currentLanguage();
            juce::ScopeGuard language { [previous] { I18n::setLanguage (previous); } };
            OutputCalibrationComponent form;
            form.setState (OutputLayout::stereo, settings, {}, 44100);
            auto* frequency = calibrationControl<juce::TextEditor> (form, "Sine frequency in hertz");
            auto* kind = calibrationControl<juce::ComboBox> (form, "Calibration test signal");
            auto* testButton = calibrationControl<juce::TextButton> (form, "Start or stop calibration test signal");
            int attempts = 0;
            form.onTestChange = [&] (auto&, bool)
            {
                ++attempts;
                return juce::Result::fail ("This speaker has no physical output. Connect it to an output port in Settings before starting a test.");
            };
            expect (frequency && kind && testButton);
            if (frequency && kind && testButton)
            {
                kind->setSelectedId (2, juce::sendNotificationSync);
                expect (frequency->getTooltip().contains ("19845"));
                frequency->setText ("20000", false);
                testButton->onClick();
                expectEquals (attempts, 0);
                form.setState (OutputLayout::stereo, settings, {}, 48000);
                expect (frequency->getTooltip().contains ("20000"));
                expect (calibrationControl<juce::Label> (form, I18n::tr ("studio.calibrationError")
                    + I18n::format ("studio.frequencyEnter20To20000Hz", {{ "max", "20000" }})) == nullptr);
                testButton->onClick();
                expectEquals (attempts, 1);
                I18n::setLanguage (I18n::Language::simplifiedChinese);
                expect (calibrationControl<juce::Label> (form, I18n::tr ("studio.calibrationError")
                    + I18n::tr ("status.diag.audioUnrouted")) != nullptr);
                expectEquals (attempts, 1);
                kind->setSelectedId (1, juce::sendNotificationSync);
                form.setState (OutputLayout::stereo, settings, {}, 44100);
                expect (! frequency->isEnabled());
                expectEquals (frequency->getText(), juce::String ("1000"));
                testButton->onClick();
                expectEquals (attempts, 2);
            }
        }

        beginTest ("Calibration accepts localized trim, Q and test levels without weakening range checks");
        {
            const auto previous = I18n::currentLanguage();
            juce::ScopeGuard restore { [previous] { I18n::setLanguage (previous); } };
            I18n::setLanguage (I18n::Language::spanish);
            OutputChannelCalibration accepted;
            CalibrationTestSignal requested;
            int starts = 0;
            OutputCalibrationComponent form;
            form.setState (OutputLayout::stereo, settings, {});
            form.onChange = [&] (const auto& next) { accepted = next; return juce::Result::ok(); };
            form.onTestChange = [&] (auto& next, bool starting)
            {
                if (starting) { requested = next; ++starts; }
                return juce::Result::ok();
            };
            auto* trimBox = calibrationControl<juce::TextEditor> (form, I18n::tr ("studio.speakerTrimInDecibels"));
            auto* qBox = calibrationControl<juce::TextEditor> (form, I18n::tr ("studio.equalizerQ"));
            auto* levelBox = calibrationControl<juce::TextEditor> (form, I18n::tr ("studio.testSignalLevelInDbfs"));
            auto* testButton = calibrationControl<juce::TextButton> (form, I18n::tr ("studio.startOrStopCalibrationTestSignal"));
            expect (trimBox && qBox && levelBox && testButton);
            if (trimBox && qBox && levelBox && testButton)
            {
                for (const auto& [entry, expected] : std::initializer_list<std::pair<const char*, float>> {
                        { "−24", -24.f }, { "-1,5", -1.5f }, { "-2.5", -2.5f }, { "−24,1", -2.5f } })
                {
                    trimBox->setText (juce::String::fromUTF8 (entry), false);
                    trimBox->onReturnKey();
                    expectEquals (accepted.trimDb, expected);
                }
                trimBox->setText ("-1.5", false);
                trimBox->onReturnKey();
                expectEquals (accepted.trimDb, -1.5f);
                qBox->setText ("0,", false);
                I18n::setLanguage (I18n::Language::english);
                expectEquals (qBox->getText(), juce::String ("0,"));
                I18n::setLanguage (I18n::Language::french);
                expectEquals (trimBox->getText(), juce::String ("-1,5"));
                qBox->setText ("0,7", false);
                qBox->onReturnKey();
                expectWithinAbsoluteError (accepted.equalizer.bands[2].q, 0.7, 1e-8);
                qBox->setText ("0.8", false);
                qBox->onReturnKey();
                expectWithinAbsoluteError (accepted.equalizer.bands[2].q, 0.8, 1e-8);
                levelBox->setText (juce::String::fromUTF8 ("−60"), false);
                testButton->onClick();
                expectEquals (requested.levelDbFS, -60.0f);
                testButton->onClick();
                levelBox->setText (juce::String::fromUTF8 ("−12"), false);
                testButton->onClick();
                expectEquals (requested.levelDbFS, -12.0f);
                testButton->onClick();
                for (const auto* invalid : { "−11,9", "−60,1", "−12oops" })
                {
                    levelBox->setText (juce::String::fromUTF8 (invalid), false);
                    testButton->onClick();
                }
                expectEquals (starts, 2);
            }
        }

        beginTest ("invalid numeric drafts remain visible and never turn into zero");
        trim->setText ("not a number", false);
        trim->onReturnKey();
        expectEquals (changes, 0);
        calibration.setState (OutputLayout::nineOneSix, settings, {});
        expectEquals (trim->getText(), juce::String ("not a number"));
        start->onClick();
        expectEquals (tests, 0);
        trim->setText ("-3.25", false);
        delay->setText ("12.75", false);
        trim->onReturnKey();
        expectEquals (changes, 1);
        expectWithinAbsoluteError (received.trimDb, -3.25f, 0.001f);
        expectWithinAbsoluteError (received.delayMs, 12.75, 0.001);

        beginTest ("failed changes preserve input for correction and retry");
        changeResult = juce::Result::fail ("Audio device unavailable. Retry after reconnecting.");
        trim->setText ("-4.5", false);
        trim->onReturnKey();
        expectEquals (trim->getText(), juce::String ("-4.5"));
        changeResult = juce::Result::ok();
        trim->onReturnKey();
        expectWithinAbsoluteError (received.trimDb, -4.5f, 0.001f);

        beginTest ("LFE identifies a low frequency tone and Start/Stop is explicit");
        const auto layout = toAudioChannelSet (OutputLayout::nineOneSix);
        const auto lfe = layout.getChannelIndexForType (juce::AudioChannelSet::LFE);
        channel->setSelectedItemIndex (lfe, juce::sendNotificationSync);
        expectEquals (tone->getText(), juce::String ("60"));
        start->onClick();
        expectEquals (tests, 1);
        expect (signal.kind == CalibrationTestSignal::Kind::sine);
        expect (signal.channel == juce::AudioChannelSet::LFE);
        expectWithinAbsoluteError (signal.frequencyHz, 60.0, 0.001);
        start->onClick();
        expectEquals (tests, 2);
        expect (signal.kind == CalibrationTestSignal::Kind::off);

        beginTest ("Escape from every numeric editor stops a running test and discards its draft");
        {
            TestUiRoot root;
            OutputCalibrationComponent form;
            form.setLookAndFeel (&adapter);
            form.getProperties().set (JuceSkinAdapter::styleProperty, "outputCalibration.studio");
            root.setBounds (0, 0, 400, 500);
            root.addAndMakeVisible (form);
            form.setBounds (root.getLocalBounds());
            root.addToDesktop (0);
            root.setVisible (true);
            CalibrationTestSignal current;
            form.onTestChange = [&] (auto next, bool) { current = next; return juce::Result::ok(); };
            for (const auto* title : { "Speaker trim in decibels", "Speaker delay in milliseconds",
                                      "Test signal level in dBFS", "Sine frequency in hertz" })
            {
                current = { CalibrationTestSignal::Kind::sine, juce::AudioChannelSet::left, -24.0f, 880.0 };
                form.setState (OutputLayout::stereo, defaultOutputCalibration(), current);
                auto* editor = calibrationControl<juce::TextEditor> (form, title);
                expect (editor != nullptr);
                if (editor == nullptr) continue;
                editor->grabKeyboardFocus();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                expect (editor->hasKeyboardFocus (false));
                editor->setText ("invalid", false);
                expect (root.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey)));
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                expect (current.kind == CalibrationTestSignal::Kind::off, title);
                expect (editor->getText() != "invalid", title);
            }

            beginTest ("discarding calibration edits clears validation errors even when the model is unchanged");
            auto* draftTrim = calibrationControl<juce::TextEditor> (form, "Speaker trim in decibels");
            auto* draftDelay = calibrationControl<juce::TextEditor> (form, "Speaker delay in milliseconds");
            auto* draftLevel = calibrationControl<juce::TextEditor> (form, "Test signal level in dBFS");
            auto* draftFrequency = calibrationControl<juce::TextEditor> (form, "Sine frequency in hertz");
            auto* startButton = calibrationControl<juce::TextButton> (form, "Start or stop calibration test signal");
            expect (draftTrim && draftDelay && draftLevel && draftFrequency && startButton);
            if (draftTrim && draftDelay && draftLevel && draftFrequency && startButton)
            {
                form.setState (OutputLayout::stereo, defaultOutputCalibration(), {});
                draftTrim->setText ("invalid", false);
                draftTrim->onReturnKey();
                form.setState (OutputLayout::stereo, defaultOutputCalibration(), {});
                form.discardEdits();
                expectEquals (draftTrim->getText(), juce::String ("0.0"));
                expectEquals (draftDelay->getText(), juce::String ("0.00"));
                expect (calibrationControl<juce::Label> (form, "Ready: Left") != nullptr);
                startButton->onClick();
                expect (current.kind == CalibrationTestSignal::Kind::sine);
                startButton->onClick();

                beginTest ("Escape while stopped restores the last accepted test parameters without starting a test");
                draftLevel->setText ("-42", false);
                draftFrequency->setText ("220", false);
                draftLevel->grabKeyboardFocus();
                expect (root.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                form.setState (OutputLayout::stereo, defaultOutputCalibration(), {});
                draftLevel->setText ("invalid", false);
                expect (root.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey)));
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                expectEquals (draftLevel->getText(), juce::String ("-42.0"));
                expectEquals (draftFrequency->getText(), juce::String ("220"));
                expect (current.kind == CalibrationTestSignal::Kind::off);
            }
            form.setLookAndFeel (nullptr);
        }

        beginTest ("test parameter commits display the configuration accepted by the engine");
        {
            AudioEngine engine (std::make_unique<LibraryAudioBackend>());
            expect (engine.initialise().isEmpty());
            expect (engine.setOutputLayout (OutputLayout::fiveOne).isEmpty());
            TestUiRoot root;
            root.setBounds (0, 0, 400, 500);
            root.addToDesktop (0);
            root.setVisible (true);
            OutputCalibrationComponent form;
            form.setLookAndFeel (&adapter);
            form.getProperties().set (JuceSkinAdapter::styleProperty, "outputCalibration.studio");
            root.addAndMakeVisible (form);
            form.setBounds (root.getLocalBounds());
            int calibrationCommits = 0;
            form.onChange = [&] (const auto& value)
            {
                ++calibrationCommits;
                const auto error = engine.setOutputCalibration (value.channel, value.trimDb, value.delayMs, value.inverted);
                return error.isEmpty() ? juce::Result::ok() : juce::Result::fail (error);
            };
            form.onTestChange = [&] (auto&& next, bool)
            {
                const auto error = engine.setCalibrationTestSignal (next);
                if (error.isNotEmpty()) return juce::Result::fail (error);
                next = engine.getCalibrationTestSignal();
                return juce::Result::ok();
            };
            const auto poll = [&]
            {
                form.setState (OutputLayout::fiveOne, engine.getOutputCalibration(), engine.getCalibrationTestSignal());
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            };
            poll();
            auto* speaker = calibrationControl<juce::ComboBox> (form, "Calibration speaker");
            auto* kind = calibrationControl<juce::ComboBox> (form, "Calibration test signal");
            auto* levelEditor = calibrationControl<juce::TextEditor> (form, "Test signal level in dBFS");
            auto* frequencyEditor = calibrationControl<juce::TextEditor> (form, "Sine frequency in hertz");
            auto* trimEditor = calibrationControl<juce::TextEditor> (form, "Speaker trim in decibels");
            auto* startButton = calibrationControl<juce::TextButton> (form, "Start or stop calibration test signal");
            expect (speaker && kind && levelEditor && frequencyEditor && trimEditor && startButton);
            if (speaker && kind && levelEditor && frequencyEditor && trimEditor && startButton)
            {
                const auto key = [&] (int code)
                {
                    expect (root.getPeer()->handleKeyPress (juce::KeyPress (code)));
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                };
                kind->grabKeyboardFocus();
                key (juce::KeyPress::downKey);
                startButton->triggerClick();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
                expect (engine.getCalibrationTestSignal().kind == CalibrationTestSignal::Kind::sine);
                frequencyEditor->grabKeyboardFocus();
                frequencyEditor->setText ("invalid", false);
                kind->grabKeyboardFocus();
                key (juce::KeyPress::upKey);
                poll();
                expectEquals (kind->getSelectedId(), 2, "A rejected mode change must still display the running sine test.");
                expectEquals (frequencyEditor->getText(), juce::String ("invalid"));
                frequencyEditor->grabKeyboardFocus();
                frequencyEditor->setText ("440", false);
                key (juce::KeyPress::returnKey);
                expectWithinAbsoluteError (engine.getCalibrationTestSignal().frequencyHz, 440.0, 0.001);
                startButton->triggerClick();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (30);

                speaker->setSelectedItemIndex (toAudioChannelSet (OutputLayout::fiveOne).getChannelIndexForType (juce::AudioChannelSet::LFE), juce::sendNotificationSync);
                startButton->triggerClick();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
                frequencyEditor->grabKeyboardFocus();
                frequencyEditor->setText ("1000", false);
                key (juce::KeyPress::returnKey);
                poll();
                expect (frequencyEditor->hasKeyboardFocus (false));
                expectWithinAbsoluteError (engine.getCalibrationTestSignal().frequencyHz, 60.0, 0.001);
                expectEquals (frequencyEditor->getText(), juce::String ("60"));

                beginTest ("formatted test parameters retain their accepted precision when focus moves");
                levelEditor->grabKeyboardFocus();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                levelEditor->setText ("-24.125", false);
                key (juce::KeyPress::returnKey);
                const auto exactLevel = engine.getCalibrationTestSignal().levelDbFS;
                key (juce::KeyPress::tabKey);
                expectEquals (engine.getCalibrationTestSignal().levelDbFS, exactLevel);

                beginTest ("polling updates an unchanged focused value and preserves a later unsubmitted draft");
                auto changedSignal = engine.getCalibrationTestSignal();
                changedSignal.frequencyHz = 80.0;
                expect (engine.setCalibrationTestSignal (changedSignal).isEmpty());
                poll();
                expectEquals (frequencyEditor->getText(), juce::String ("80"));
                frequencyEditor->setText ("35", false);
                changedSignal.frequencyHz = 90.0;
                expect (engine.setCalibrationTestSignal (changedSignal).isEmpty());
                poll();
                expectEquals (frequencyEditor->getText(), juce::String ("35"));
                key (juce::KeyPress::escapeKey);
                expectEquals (frequencyEditor->getText(), juce::String ("90"));

                beginTest ("stopped test parameter recovery clears validation errors");
                levelEditor->grabKeyboardFocus();
                levelEditor->setText ("invalid", false);
                key (juce::KeyPress::returnKey);
                levelEditor->setText ("-42", false);
                key (juce::KeyPress::returnKey);
                expect (calibrationControl<juce::Label> (form, "Ready: LFE") != nullptr);

                beginTest ("temporary focus loss during relayout does not commit calibration drafts");
                trimEditor->grabKeyboardFocus();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                trimEditor->setText ("-7.5", false);
                trimEditor->setHighlightedRegion ({ 1, 3 });
                const auto beforeRelayout = calibrationCommits;
                root.removeChildComponent (&form);
                root.addAndMakeVisible (form);
                form.setBounds (0, 0, 350, 450);
                trimEditor->grabKeyboardFocus();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
                expectEquals (calibrationCommits, beforeRelayout);
                expectEquals (trimEditor->getText(), juce::String ("-7.5"));
                expect (trimEditor->getHighlightedRegion() == juce::Range<int> (1, 3));
                key (juce::KeyPress::tabKey);
                expectEquals (calibrationCommits, beforeRelayout + 1, "A real focus move still commits the valid draft.");

                beginTest ("a stopped host response preserves test parameters until an explicit restart");
                bool explicitStart = false;
                form.onTestChange = [&] (auto& next, bool starting)
                {
                    explicitStart = starting;
                    if (! explicitStart && next.kind != CalibrationTestSignal::Kind::off)
                    {
                        next.kind = CalibrationTestSignal::Kind::off;
                        return juce::Result::ok();
                    }
                    const auto error = engine.setCalibrationTestSignal (next);
                    if (error.isNotEmpty()) return juce::Result::fail (error);
                    next = engine.getCalibrationTestSignal();
                    return juce::Result::ok();
                };
                speaker->setSelectedItemIndex (0, juce::sendNotificationSync);
                for (const auto testKind : { CalibrationTestSignal::Kind::pinkNoise, CalibrationTestSignal::Kind::sine })
                    for (const auto returnKey : { false, true })
                    {
                        expect (engine.setCalibrationTestSignal ({ testKind, juce::AudioChannelSet::left, -30.0f, 1000.0 }).isEmpty());
                        poll();
                        auto* editor = testKind == CalibrationTestSignal::Kind::sine ? frequencyEditor : levelEditor;
                        editor->grabKeyboardFocus();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                        levelEditor->setText ("-36", false);
                        frequencyEditor->setText ("440", false);
                        engine.stopCalibrationTestSignal();
                        if (returnKey) key (juce::KeyPress::returnKey);
                        else
                        {
                            trimEditor->grabKeyboardFocus();
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
                        }
                        expect (! explicitStart);
                        expect (engine.getCalibrationTestSignal().kind == CalibrationTestSignal::Kind::off);
                        expectEquals (startButton->getButtonText(), juce::String ("Start test"));
                        expectEquals (kind->getSelectedId(), testKind == CalibrationTestSignal::Kind::pinkNoise ? 1 : 2);
                        expectEquals (levelEditor->getText(), juce::String ("-36.0"));
                        expectEquals (frequencyEditor->getText(), juce::String ("440"));
                        form.discardEdits();
                        expectEquals (kind->getSelectedId(), testKind == CalibrationTestSignal::Kind::pinkNoise ? 1 : 2);
                        startButton->triggerClick();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
                        expect (explicitStart);
                        expect (engine.getCalibrationTestSignal().kind == testKind);
                        expectWithinAbsoluteError (engine.getCalibrationTestSignal().levelDbFS, -36.0f, 0.001f);
                        expectWithinAbsoluteError (engine.getCalibrationTestSignal().frequencyHz, 440.0, 0.001);
                        startButton->triggerClick();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
                        expect (! explicitStart);
                        expect (engine.getCalibrationTestSignal().kind == CalibrationTestSignal::Kind::off);
                    }
            }
            form.setLookAndFeel (nullptr);
        }

        beginTest ("each theme places controls and paints normal, selected and disabled states through Skin");
        const auto directory = juce::File::getCurrentWorkingDirectory().getChildFile ("build/calibration-ui-tests");
        expect (directory.createDirectory());
        for (const auto& nextTheme : { juce::String ("studio"), juce::String ("listening"), juce::String ("default") })
        {
            theme = nextTheme;
            activeSkin = theme == "default" ? foundation : skin;
            calibration.getProperties().set (JuceSkinAdapter::styleProperty, "outputCalibration." + theme);
            for (const auto width : { 180, 329 })
            {
                calibration.setSize (width, 240);
                calibration.resized();
                expect (channel->getWidth() >= 60 && trim->getWidth() >= 60);
                for (const auto disabled : { false, true })
                {
                    calibration.setEnabled (! disabled);
                    juce::Image image (juce::Image::ARGB, width, 240, true);
                    juce::Graphics graphics (image);
                    calibration.paintEntireComponent (graphics, true);
                    const auto output = directory.getChildFile (theme + "-" + juce::String (width) + (disabled ? "-disabled.png" : "-normal.png")).createOutputStream();
                    if (output) { juce::PNGImageFormat png; expect (png.writeImageToStream (image, *output)); }
                }
            }
        }
        expectEquals (faults.count, 0);
        calibration.setLookAndFeel (nullptr);
    }
};
OutputCalibrationComponentTests outputCalibrationComponentTests;

class ChannelStripControlsTests final : public juce::UnitTest
{
public:
    ChannelStripControlsTests() : UnitTest ("ChannelStripControls", "skin") {}
    void runTest() override
    {
        beginTest ("legacy calibration renderer falls back only when its channel strip settings are visible");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getNonexistentChildFile ("moonwake-channel-strip-skins", {});
        const juce::ScopeGuard cleanup { [&root] { deleteTestDirectory (root); } };
        SkinValidationReport report;
        SkinManager manager;
        if (! manager.initialise (root, report))
        {
            expect (false, report.toText());
            return;
        }
        const auto current = manager.activeSession();
        const auto oldSkin = std::make_shared<CompiledSkin> (*current->compiledSkin());
        for (auto& [name, style] : oldSkin->renderers)
            if (style.renderer.target == SkinRenderTarget::outputCalibration && style.renderer.rowLayout)
                style.renderer.rowLayout->base.slots.erase ("calibration.eqBypass");
        const auto legacy = std::make_shared<SkinSession> (oldSkin, false);
        constexpr auto entry = SkinLayoutEntry::settings;
        constexpr auto workspace = WorkspaceMode::studio;
        const juce::Rectangle<float> bounds (0, 0, 1040, 700);
        SkinLayoutState state;
        state.settingsSection = SettingsSection::audio;
        expect (manager.sessionForCalibrationPage (entry, bounds, workspace, state, legacy) == legacy);
        state.settingsSection = SettingsSection::calibration;
        expect (manager.sessionForCalibrationPage (entry, bounds, workspace, state, current) == current);
        const auto controlsOnly = std::make_shared<CompiledSkin> (*current->compiledSkin());
        for (auto& [name, style] : controlsOnly->renderers)
            if (style.renderer.target == SkinRenderTarget::outputCalibration && style.renderer.rowLayout)
                style.renderer.rowLayout->base.slots.erase ("calibration.eqResponse");
        const auto withoutChart = std::make_shared<SkinSession> (controlsOnly, false);
        expect (manager.sessionForCalibrationPage (entry, bounds, workspace, state, withoutChart) == withoutChart);
        const auto fallback = manager.sessionForCalibrationPage (entry, bounds, workspace, state, legacy);
        expect (fallback != legacy && fallback != current);
        if (fallback == legacy || fallback == current) return;

        beginTest ("matching viewport breakpoint can supply an EQ slot missing from the base geometry");
        const auto responsiveSkin = std::make_shared<CompiledSkin> (*current->compiledSkin());
        const auto layout = SkinLayoutEngine::resolve (responsiveSkin->layouts.at (entry), bounds, 1.0f,
                                                       report, workspace, responsiveSkin.get(), state);
        const auto* node = layout ? layout->component ("output.calibration") : nullptr;
        expect (node != nullptr, report.toText());
        if (node != nullptr)
        {
            const auto width = static_cast<float> (node->bounds.getSmallestIntegerContainer().getWidth());
            for (auto& [name, style] : responsiveSkin->renderers)
            {
                if (style.renderer.target != SkinRenderTarget::outputCalibration || ! style.renderer.rowLayout) continue;
                auto& row = *style.renderer.rowLayout;
                auto slot = row.base.slots.extract ("calibration.eqBypass");
                expect (! slot.empty());
                SkinRowLayoutDefinition::Breakpoint narrow;
                narrow.maxWidth = width - layout->scrollBarWidth * 0.5f;
                narrow.values.slots.insert (std::move (slot));
                row.breakpoints.push_back (std::move (narrow));
            }
            const auto responsive = std::make_shared<SkinSession> (responsiveSkin, false);
            expect (manager.sessionForCalibrationPage (entry, bounds, workspace, state, responsive) == responsive);
        }

        beginTest ("band controls fit narrow and wide skin layouts and edit the selected speaker only");
        const auto active = std::make_shared<CompiledSkin> (*current->compiledSkin());
        const auto* plotStyle = active->resolveStyle (SkinRenderTarget::outputCalibration, "outputCalibration.studio");
        auto& caption = active->renderers.at (plotStyle->slotStyles.at ("calibration.eqBandLabel")).renderer;
        const auto textLayer = std::ranges::find (caption.baseLayers, juce::String ("label"), &SkinRenderLayer::id);
        expect (textLayer != caption.baseLayers.end());
        if (textLayer != caption.baseLayers.end()) textLayer->id = "caption";
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { active->resolveStyle (target, style), nullptr, nullptr, true };
        }, renderer);
        OutputCalibrationComponent form;
        form.setLookAndFeel (&adapter);
        form.getProperties().set (JuceSkinAdapter::styleProperty, "outputCalibration.studio");
        auto settings = defaultOutputCalibration();
        form.setState (OutputLayout::stereo, settings, {});
        auto* speaker = calibrationControl<juce::ComboBox> (form, "Calibration speaker");
        auto* band = calibrationControl<juce::ComboBox> (form, "Equalizer band");
        auto* bypass = calibrationControl<juce::TextButton> (form, "Bypass speaker equalizer");
        auto* filter = calibrationControl<juce::TextButton> (form, "Equalizer band filter type");
        auto* bandBypass = calibrationControl<juce::TextButton> (form, "Bypass selected equalizer band");
        auto* hz = calibrationControl<juce::TextEditor> (form, "Equalizer frequency in hertz");
        auto* gain = calibrationControl<juce::TextEditor> (form, "Equalizer gain in decibels");
        auto* gainDial = calibrationControl<ConsoleKnob> (form, "Band gain");
        auto* q = calibrationControl<juce::TextEditor> (form, "Equalizer Q");
        auto* response = calibrationControl<juce::Component> (form, "Speaker EQ response");
        expect (speaker && band && bypass && filter && bandBypass && hz && gain && gainDial && q && response);
        if (speaker && band && bypass && filter && bandBypass && hz && gain && gainDial && q && response)
        {
            for (const auto width : { 180, 329 })
            {
                form.setSize (width, 240);
                for (const auto* control : std::array<juce::Component*, 4> { band, hz, gain, q })
                {
                    expect (control->getWidth() >= 60);
                    expect (control->getRight() <= width);
                }
                expect (bypass->getWidth() >= 24 && bypass->getHeight() >= 18);
                expect (bandBypass->getWidth() >= 24 && bandBypass->getHeight() >= 24);
                expect (filter->getWidth() >= 52 && filter->getHeight() >= 24);
                expect (response->getBottom() <= bypass->getY() && bypass->getBottom() <= band->getY());
                expect (band->getRight() <= filter->getX() && filter->getRight() <= bandBypass->getX());
                expect (bandBypass->getRight() <= band->getParentComponent()->getWidth());
                expect (bandBypass->getBottom() <= gain->getY());
                expect (! hz->getBounds().intersects (gain->getBounds()));
                expect (! hz->getBounds().intersects (q->getBounds()));
                expect (! gain->getBounds().intersects (q->getBounds()));
                expect (response->getHeight() >= 90);
                expect (! response->getBounds().intersects (q->getBounds()));
            }

            const auto speakerSettings = [&] (juce::AudioChannelSet::ChannelType channel) -> OutputChannelCalibration&
            {
                return *std::find_if (settings.begin(), settings.end(), [channel] (const auto& setting)
                    { return setting.channel == channel; });
            };
            const auto& left = speakerSettings (juce::AudioChannelSet::left);
            const auto& right = speakerSettings (juce::AudioChannelSet::right);
            form.onChange = [&] (const auto& value)
            {
                speakerSettings (value.channel) = value;
                return juce::Result::ok();
            };

            const auto initialLanguage = I18n::currentLanguage();
            band->setSelectedItemIndex (7, juce::sendNotificationAsync);
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            expectEquals (band->getSelectedItemIndex(), 7);
            I18n::setLanguage (initialLanguage);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expectEquals (band->getSelectedItemIndex(), 7);
            hz->setText ("9800", false);
            gain->setText ("-4.5", false);
            q->setText ("0.8", false);
            gain->onReturnKey();
            expect (left.equalizer.bands[7] == OutputEqBand { 9800.0, -4.5, 0.8, OutputEqType::highShelf });
            expect (right.equalizer == OutputEqualizer {});
            const auto activeCurve = response->createComponentSnapshot (response->getLocalBounds());
            bypass->setToggleState (true, juce::dontSendNotification);
            bypass->onClick();
            expect (left.equalizer.bypassed);
            expect (! right.equalizer.bypassed);
            const auto flatCurve = response->createComponentSnapshot (response->getLocalBounds());
            auto curveChanged = false;
            for (int y = 0; y < flatCurve.getHeight() && ! curveChanged; ++y)
                for (int x = 0; x < flatCurve.getWidth() && ! curveChanged; ++x)
                    curveChanged = flatCurve.getPixelAt (x, y) != activeCurve.getPixelAt (x, y);
            expect (curveChanged);

            q->setText ("45", false);
            band->setSelectedItemIndex (2, juce::sendNotificationSync);
            expectEquals (band->getSelectedItemIndex(), 7);
            expect (left.equalizer.bands[7] == OutputEqBand { 9800.0, -4.5, 0.8, OutputEqType::highShelf });
            form.discardEdits();
            speaker->setSelectedItemIndex (1, juce::sendNotificationSync);
            expectEquals (gain->getText().getDoubleValue(), 0.0);
            expect (! bypass->getToggleState());
            speaker->setSelectedItemIndex (0, juce::sendNotificationSync);
            expectEquals (gain->getText().getDoubleValue(), -4.5);
            expect (bypass->getToggleState());

            beginTest ("Band bypass is independent of speaker EQ bypass and survives switching bands and speakers");
            const auto activeLeft = [&] { return form.hasActiveProcessing (juce::AudioChannelSet::left); };
            bandBypass->setToggleState (true, juce::sendNotificationSync);
            expect (left.equalizer.bypassed && left.equalizer.bands[7].bypassed);
            bypass->setToggleState (false, juce::sendNotificationSync);
            expect (!left.equalizer.bypassed && left.equalizer.bands[7].bypassed && !activeLeft());
            band->setSelectedItemIndex (1, juce::sendNotificationSync);
            expect (!bandBypass->getToggleState());
            band->setSelectedItemIndex (7, juce::sendNotificationSync);
            expect (bandBypass->getToggleState());
            expect (form.selectSpeaker (juce::AudioChannelSet::right));
            expect (!bandBypass->getToggleState() && right.equalizer == OutputEqualizer {});
            expect (form.selectSpeaker (juce::AudioChannelSet::left));
            expect (bandBypass->getToggleState());
            bandBypass->setToggleState (false, juce::sendNotificationSync);
            expect (activeLeft() && !left.equalizer.bands[7].bypassed);

            beginTest ("Pass filters are active at zero gain and keep their stored gain across frequency edits");
            auto& filterBand = speakerSettings (juce::AudioChannelSet::left).equalizer.bands[7];
            for (const auto type : { OutputEqType::highPass, OutputEqType::lowPass })
            {
                filterBand = { 180.0, 0.0, 0.75, type };
                form.setState (OutputLayout::stereo, settings, {});
                expect (activeLeft() && gain->isEnabled() && gainDial->isEnabled());
                gain->setText ("6", false);
                gain->onReturnKey();
                expect (filterBand.slopeDbPerOctave == 6 && !q->isEnabled());
                gainDial->slider().setValue (1, juce::sendNotificationSync);
                expect (filterBand.slopeDbPerOctave == 12 && q->isEnabled());
                filterBand.gainDb = -4.5;
                form.setState (OutputLayout::stereo, settings, {});
                hz->setText ("240", false);
                hz->onReturnKey();
                expect (filterBand == OutputEqBand { 240.0, -4.5, 0.75, type });
                bandBypass->setToggleState (true, juce::sendNotificationSync);
                expect (!activeLeft() && !left.equalizer.bypassed);
            }
            filterBand.type = OutputEqType::peak;
            form.setState (OutputLayout::stereo, settings, {});
            expect (gain->isEnabled() && gainDial->isEnabled());
            expectEquals (gainDial->getValue(), -4.5);
            expectEquals (gain->getText().getDoubleValue(), -4.5);
            expect (right.equalizer == OutputEqualizer {});

            beginTest ("A rejected band switch restores the displayed power state");
            form.onChange = [] (const auto&) { return juce::Result::fail ("Device unavailable"); };
            bandBypass->setToggleState (false, juce::sendNotificationSync);
            expect (bandBypass->getToggleState() && !activeLeft());
        }
        form.setLookAndFeel (nullptr);
    }
};
ChannelStripControlsTests channelStripControlsTests;
}
