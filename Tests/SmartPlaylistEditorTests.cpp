#include "fixtures/TestComponentPeer.h"
#include "i18n/TranslationManager.h"
#include "ui/SmartPlaylistEditor.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"

namespace
{
juce::Component* findEditorControl (juce::Component& root, const juce::String& name)
{
    if (root.getName() == name) return &root;
    if (auto* button = dynamic_cast<juce::Button*> (&root); button != nullptr && button->getButtonText() == name) return button;
    for (auto* child : root.getChildren())
        if (auto* found = findEditorControl (*child, name)) return found;
    return nullptr;
}
class SmartPlaylistEditorTests final : public juce::UnitTest
{
public:
    SmartPlaylistEditorTests() : UnitTest ("SmartPlaylistEditor", "skin") {}
    void runTest() override
    {
        const auto waitFor = [] (const auto& ready)
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000.0;
            while (! ready() && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            return ready();
        };
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        beginTest ("editor and rule geometry are supplied by both workspace skins at supported window sizes");
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        for (const auto* theme : { "listening", "studio" })
            for (const auto size : { juce::Point<int> (1040, 700), juce::Point<int> (1240, 800) })
            {
                const auto* editorStyle = skin->resolveStyle (SkinRenderTarget::smartPlaylistEditor, "smartPlaylistEditor." + juce::String (theme));
                expect (editorStyle != nullptr);
                if (! editorStyle) continue;
                SkinRenderContext context;
                context.bounds = context.contentBounds = { 0, 0, static_cast<float> (size.x), static_cast<float> (size.y) };
                const auto layout = resolveSkinRowLayout (editorStyle->renderer, context, report);
                expect (layout.has_value(), report.toText());
                if (! layout) continue;
                for (const auto& [slot, frame] : layout->slots)
                    expect (context.bounds.contains (frame), slot);
                const auto* ruleStyle = skin->resolveStyle (SkinRenderTarget::smartPlaylistRuleList,
                                                           editorStyle->slotStyles.at ("editor.rules"));
                expect (ruleStyle != nullptr);
                if (! ruleStyle) continue;
                context.bounds = context.contentBounds = layout->slots.at ("editor.rules").withPosition (0, 0);
                context.bounds.setWidth (context.bounds.getWidth() - 16);
                const auto row = resolveSkinRowLayout (ruleStyle->renderer, context, report);
                expect (row.has_value(), report.toText());
                if (row)
                {
                    expect (! row->slots.at ("rule.field").intersects (row->slots.at ("rule.operator")));
                    expect (! row->slots.at ("rule.operator").intersects (row->slots.at ("rule.value")));
                    expect (! row->slots.at ("rule.value").intersects (row->slots.at ("rule.remove")));
                }
            }
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const auto&, SkinRenderTarget target, const juce::String& style)
        { return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style) }; }, renderer);
        TestUiRoot host;
        host.setBounds (0, 0, 1040, 700);
        host.addToDesktop (0);
        host.setVisible (true);
        SmartPlaylistEditor editor (adapter);
        SmartPlaylistRules original;
        original.rules.push_back ({ SmartPlaylistField::artist, SmartPlaylistOperator::contains, "Example" });
        int previewed = 0, saved = 0;
        const auto count = [&] (const SmartPlaylistRules& rules) { ++previewed; return static_cast<int> (rules.rules.size()) * 3; };
        beginTest ("preview reads draft rules and cancel does not call persistence");
        editor.show (host, "Artists", original, count,
                     [&] (const auto&, const auto&) { ++saved; return juce::Result::ok(); });
        expect (previewed > 0);
        expectEquals (dynamic_cast<juce::Label*> (findEditorControl (editor, "Matching tracks and rule validation"))->getText(), juce::String ("3 matching tracks"));
        beginTest ("Switching language leaves the rule editor, selection and draft intact");
        {
            // Use the existing test peer. Relabelling should never rebuild a row.
            juce::Component::SafePointer<juce::TextEditor> input (dynamic_cast<juce::TextEditor*> (findEditorControl (editor, "Rule value")));
            juce::Component::SafePointer<juce::ComboBox> field (dynamic_cast<juce::ComboBox*> (findEditorControl (editor, "Rule 1 field")));
            juce::Component::SafePointer<juce::ComboBox> comparison (dynamic_cast<juce::ComboBox*> (findEditorControl (editor, "Rule comparison")));
            if (input) input->setHighlightedRegion ({ 1, 4 });
            const auto beforeSwitch = previewed;
            const auto initial = I18n::currentLanguage();
            juce::ScopeGuard restoreLanguage { [initial] { I18n::setLanguage (initial); } };
            for (const auto& option : I18n::languageOptions)
            {
                if (option.id == I18n::Language::system) continue;
                I18n::setLanguage (option.id);
                expect (input && field && comparison);
                if (! input || ! field || ! comparison) continue;
                expectEquals (input->getText(), juce::String ("Example"));
                expect (input->getHighlightedRegion() == juce::Range<int> (1, 4));
                expectEquals (field->getSelectedId(), static_cast<int> (SmartPlaylistField::artist) + 1);
                expectEquals (comparison->getSelectedId(), static_cast<int> (SmartPlaylistOperator::contains) + 1);
                expectEquals (field->getText(), I18n::tr ("library.artist"));
                expectEquals (comparison->getText(), I18n::tr ("library.contains"));
                const auto* preview = dynamic_cast<juce::Label*> (findEditorControl (editor, I18n::tr ("library.matchingTracksAndRuleValidation")));
                expect (preview && preview->getText() == I18n::format ("library.matchingTrackCount", {{ "count", "3" }}));
                expectEquals (previewed, beforeSwitch);
                expectEquals (saved, 0);
            }
        }
        dynamic_cast<juce::TextButton*> (findEditorControl (editor, "Cancel"))->onClick();
        expect (waitFor ([&] { return ! editor.isVisible(); }));
        expectEquals (saved, 0);
        expectEquals (original.rules[0].textValue, juce::String ("Example"));
        beginTest ("Sample rate rules distinguish local grouping from the decimal separator");
        {
            const auto previous = I18n::currentLanguage();
            juce::ScopeGuard restore { [previous] { I18n::setLanguage (previous); } };
            I18n::setLanguage (I18n::Language::spanish);
            SmartPlaylistRules rates;
            rates.rules.push_back ({ SmartPlaylistField::sampleRate, SmartPlaylistOperator::equals, {}, 48000.0 });
            double parsed = 0.0;
            editor.show (host, "Rates", rates, [&] (const SmartPlaylistRules& rules)
            {
                parsed = rules.rules.front().numberValue;
                return 3;
            }, [] (const auto&, const auto&) { return juce::Result::ok(); });
            auto* input = dynamic_cast<juce::TextEditor*> (findEditorControl (editor, I18n::tr ("library.ruleValue")));
            auto* validation = dynamic_cast<juce::Label*> (findEditorControl (editor, I18n::tr ("library.matchingTracksAndRuleValidation")));
            expect (input && validation);
            if (input && validation)
            {
                const auto enter = [input] (const char* text)
                {
                    input->setText (juce::String::fromUTF8 (text), false);
                    input->onTextChange();
                };
                enter ("44.100");
                expectEquals (parsed, 44100.0);
                I18n::setLanguage (I18n::Language::english);
                expectEquals (input->getText(), juce::String ("44100"));
                enter ("44101");
                expectEquals (parsed, 44101.0);
                I18n::setLanguage (I18n::Language::spanish);
                enter ("44.100,5");
                expectEquals (parsed, 44100.5);
                enter ("44.10.0");
                expectEquals (validation->getText(), I18n::tr ("library.ruleSampleRateRequired"));
                I18n::setLanguage (I18n::Language::french);
                expectEquals (input->getText(), juce::String ("44.10.0"));
                enter ("44 100,25");
                expectEquals (parsed, 44100.25);
                I18n::setLanguage (I18n::Language::english);
                expectEquals (input->getText(), juce::String ("44100.25"));
                I18n::setLanguage (I18n::Language::french);
                enter ("48 000");
                expectEquals (parsed, 48000.0);
                enter ("44 10");
                expectEquals (validation->getText(), I18n::tr ("library.ruleSampleRateRequired"));
            }
            editor.close();
            expect (waitFor ([&] { return ! editor.isVisible(); }));
        }
        beginTest ("Queued sample rate edits keep their input language through preview and save");
        {
            const auto previous = I18n::currentLanguage();
            juce::ScopeGuard restore { [previous] { I18n::setLanguage (previous); } };
            I18n::setLanguage (I18n::Language::spanish);
            SmartPlaylistRules rates;
            rates.rules.push_back ({ SmartPlaylistField::sampleRate, SmartPlaylistOperator::equals, {}, 48000.0 });
            double previewRate = 0.0, savedRate = 0.0;
            int rateSaves = 0;
            const auto showRates = [&]
            {
                editor.show (host, "Rates", rates, [&] (const SmartPlaylistRules& rules)
                {
                    previewRate = rules.rules.front().numberValue;
                    return 3;
                }, [&] (const auto&, const SmartPlaylistRules& rules)
                {
                    savedRate = rules.rules.front().numberValue;
                    ++rateSaves;
                    return juce::Result::ok();
                });
                return dynamic_cast<juce::TextEditor*> (findEditorControl (editor, I18n::tr ("library.ruleValue")));
            };
            const auto drainChanges = [&]
            {
                auto delivered = std::make_shared<bool> (false);
                juce::MessageManager::callAsync ([delivered] { *delivered = true; });
                expect (waitFor ([&] { return *delivered; }));
            };
            auto* input = showRates();
            auto* saveRates = dynamic_cast<juce::TextButton*> (findEditorControl (editor, I18n::tr ("library.savePlaylist")));
            auto* validation = dynamic_cast<juce::Label*> (findEditorControl (editor, I18n::tr ("library.matchingTracksAndRuleValidation")));
            expect (input && saveRates && validation);
            if (! input || ! saveRates || ! validation) { editor.close(); return; }

            input->setText ("44.100", true);
            expectEquals (previewRate, 48000.0);
            I18n::setLanguage (I18n::Language::english);
            expectEquals (input->getText(), juce::String ("44100"));
            expectEquals (previewRate, 44100.0);
            drainChanges();
            expectEquals (previewRate, 44100.0);
            expect (saveRates->isEnabled());
            saveRates->onClick();
            expect (waitFor ([&] { return ! editor.isVisible(); }));
            expectEquals (rateSaves, 1);
            expectEquals (savedRate, 44100.0);

            beginTest ("A pending decimal survives relabelling and backspace without changing the rate");
            I18n::setLanguage (I18n::Language::spanish);
            input = showRates();
            expect (input != nullptr);
            if (! input) { editor.close(); return; }
            input->setText ("44.100,", true);
            input->setCaretPosition (input->getTotalNumChars());
            I18n::setLanguage (I18n::Language::english);
            expectEquals (input->getText(), juce::String ("44100."));
            expectEquals (input->getCaretPosition(), input->getTotalNumChars());
            expectEquals (previewRate, 44100.0);
            expect (input->deleteBackwards (false));
            expectEquals (input->getText(), juce::String ("44100"));
            drainChanges();
            expectEquals (input->getText(), juce::String ("44100"));
            expectEquals (previewRate, 44100.0);

            input->setText ("44,100.", true);
            I18n::setLanguage (I18n::Language::spanish);
            expectEquals (input->getText(), juce::String ("44100,"));
            input->insertTextAtCaret ("5");
            drainChanges();
            expectEquals (input->getText(), juce::String ("44100,5"));
            expectEquals (previewRate, 44100.5);

            beginTest ("Malformed grouping stays invalid even when the new locale accepts the text");
            input->setText ("44.1", true);
            I18n::setLanguage (I18n::Language::english);
            expect (! saveRates->isEnabled());
            drainChanges();
            expectEquals (input->getText(), juce::String ("44.1"));
            expectEquals (validation->getText(), I18n::tr ("library.ruleSampleRateRequired"));
            expect (! saveRates->isEnabled());
            saveRates->onClick();
            expectEquals (rateSaves, 1);
            expect (editor.isVisible());

            beginTest ("Save validates the latest edit before queued text notifications run");
            input->setText ("44,100.25", true);
            I18n::setLanguage (I18n::Language::spanish);
            expectEquals (input->getText(), juce::String ("44100,25"));
            expectEquals (previewRate, 44100.25);
            expect (saveRates->isEnabled());
            input->setText ("44.10.0", true);
            saveRates->onClick();
            expectEquals (rateSaves, 1);
            expect (! saveRates->isEnabled());
            expectEquals (validation->getText(), I18n::tr ("library.ruleSampleRateRequired"));
            input->setText ("48.000,5", true);
            I18n::setLanguage (I18n::Language::english);
            expect (saveRates->isEnabled());
            input->setText ("96,000.5", true);
            saveRates->onClick();
            drainChanges();
            expect (waitFor ([&] { return ! editor.isVisible(); }));
            expectEquals (rateSaves, 2);
            expectEquals (savedRate, 96000.5);
            expectEquals (previewRate, 96000.5);
        }
        beginTest ("external preview refresh coalesces and preserves the active rule input");
        int currentCount = 1;
        int refreshed = 0;
        editor.show (host, "Artists", original,
                     [&] (const SmartPlaylistRules&) { ++refreshed; return currentCount; },
                     [&] (const auto&, const auto&) { ++saved; return juce::Result::ok(); });
        auto* singlePreview = dynamic_cast<juce::Label*> (findEditorControl (editor, "Matching tracks and rule validation"));
        expect (singlePreview != nullptr && singlePreview->getText() == "1 matching track");
        auto* value = dynamic_cast<juce::TextEditor*> (findEditorControl (editor, "Rule value"));
        expect (value != nullptr);
        juce::Component::SafePointer<juce::Component> originalInput (value);
        if (value != nullptr)
        {
            value->grabKeyboardFocus();
            value->setHighlightedRegion ({ 1, 4 });
        }
        const auto beforeRefresh = refreshed;
        currentCount = 9;
        editor.refreshPreview();
        editor.refreshPreview();
        editor.refreshPreview();
        expect (waitFor ([&] { return refreshed > beforeRefresh; }), "Preview refresh must reach the message thread");
        expectEquals (refreshed, beforeRefresh + 1);
        expect (originalInput != nullptr && originalInput == findEditorControl (editor, "Rule value"));
        if (value != nullptr)
        {
            expect (value->hasKeyboardFocus (true));
            expect (value->getHighlightedRegion() == juce::Range<int> (1, 4));
            expectEquals (value->getText(), juce::String ("Example"));
        }
        expectEquals (dynamic_cast<juce::Label*> (findEditorControl (editor, "Matching tracks and rule validation"))->getText(), juce::String ("9 matching tracks"));
        // Exercise the real closing animation. Neither a refresh during the
        // fade nor one after it completes may evaluate the discarded draft.
        expect (waitFor ([&] { return juce::approximatelyEqual (editor.getAlpha(), 1.0f); }));
        editor.close();
        editor.refreshPreview();
        expect (waitFor ([&] { return ! editor.isVisible(); }));
        editor.refreshPreview();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expectEquals (refreshed, beforeRefresh + 1);

        beginTest ("Tab stays inside the editor and Escape restores the invoking control");
        juce::TextButton opener { "New smart playlist" };
        host.addAndMakeVisible (opener);
        opener.setBounds (0, 0, 160, 36);
        opener.grabKeyboardFocus();
        expect (opener.hasKeyboardFocus (true));
        editor.show (host, "Artists", original, count,
                     [&] (const auto&, const auto&) { ++saved; return juce::Result::ok(); });
        auto* nameControl = findEditorControl (editor, "Playlist name");
        auto* cancelControl = findEditorControl (editor, "Cancel");
        expect (nameControl != nullptr && cancelControl != nullptr);
        if (nameControl != nullptr && cancelControl != nullptr)
        {
            cancelControl->grabKeyboardFocus();
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
            expect (nameControl->hasKeyboardFocus (true));
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0));
            expect (cancelControl->hasKeyboardFocus (true));
            for (int step = 0; step < 24; ++step)
            {
                host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
                const auto* focused = juce::Component::getCurrentlyFocusedComponent();
                expect (focused != nullptr && editor.isParentOf (focused));
            }
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::escapeKey));
            expect (waitFor ([&] { return ! editor.isVisible(); }));
            expect (opener.hasKeyboardFocus (true));
        }
        editor.close();

        beginTest ("failed saves retain draft and allow retry, while successful saves close");
        editor.show (host, "Artists", original, count,
                     [&] (const auto& name, const auto& rules)
                     {
                         ++saved;
                         expectEquals (name, juce::String ("Edited artists"));
                         expect (rules == original);
                         return saved == 1 ? juce::Result::fail ("Storage unavailable") : juce::Result::ok();
                     });
        auto* name = dynamic_cast<juce::TextEditor*> (findEditorControl (editor, "Playlist name"));
        name->setText ("Edited artists", false);
        auto* save = dynamic_cast<juce::TextButton*> (findEditorControl (editor, "Save playlist"));
        save->onClick();
        expect (editor.isVisible());
        expectEquals (name->getText(), juce::String ("Edited artists"));
        expectEquals (dynamic_cast<juce::Label*> (findEditorControl (editor, "Matching tracks and rule validation"))->getText(), juce::String ("Storage unavailable"));
        save->onClick();
        expect (waitFor ([&] { return ! editor.isVisible(); }));
        expectEquals (saved, 2);
        beginTest ("invalid name and rules block saving through model validation");
        original.rules[0].textValue.clear();
        editor.show (host, "Artists", original, count, [&] (const auto&, const auto&) { ++saved; return juce::Result::ok(); });
        expect (! save->isEnabled());
        save->onClick();
        expectEquals (saved, 2);
        editor.close();

        beginTest ("sixteen-rule editing keeps new and remaining rows visible, focused and intact across save and cancel");
        const auto activate = [&] (juce::TextButton& button)
        {
            expect (button.isEnabled(), button.getButtonText());
            button.grabKeyboardFocus();
            expect (button.hasKeyboardFocus (true), button.getButtonText());
            expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
        };
        const auto fieldAt = [&] (int ordinal)
        {
            return dynamic_cast<juce::ComboBox*> (findEditorControl (
                editor, "Rule " + juce::String (ordinal) + " field"));
        };
        const auto ruleCount = [&]
        {
            int total = 0;
            const auto visit = [&] (auto&& self, juce::Component& component) -> void
            {
                if (dynamic_cast<juce::ComboBox*> (&component) != nullptr
                    && component.getName().startsWith ("Rule ") && component.getName().endsWith (" field"))
                    ++total;
                for (auto* child : component.getChildren()) self (self, *child);
            };
            visit (visit, editor);
            return total;
        };
        const auto valueAt = [&] (int ordinal) -> juce::TextEditor*
        {
            auto* field = fieldAt (ordinal);
            return field != nullptr ? dynamic_cast<juce::TextEditor*> (
                findEditorControl (*field->getParentComponent(), "Rule value")) : nullptr;
        };
        {
            beginTest ("Save reads the visible match mode, field, comparison and boolean before their callbacks");
            using Field = SmartPlaylistField;
            using Op = SmartPlaylistOperator;
            SmartPlaylistRules pair, previewDraft, savedDraft;
            pair.rules.push_back ({ Field::artist, Op::contains, "Artist" });
            pair.rules.push_back ({ Field::favourite, Op::equals, {} });
            int previews = 0;
            const auto showPair = [&]
            {
                editor.show (host, "Choices", pair,
                    [&] (const auto& rules) { previewDraft = rules; return ++previews; },
                    [&] (const auto&, const auto& rules) { savedDraft = rules; return juce::Result::ok(); });
            };
            const auto rowChoice = [&] (int ordinal, const juce::String& caption) -> juce::ComboBox*
            {
                if (auto* selector = fieldAt (ordinal))
                    for (auto* child : selector->getParentComponent()->getChildren())
                        if (child->isVisible() && child->getName() == caption)
                            return dynamic_cast<juce::ComboBox*> (child);
                return nullptr;
            };
            showPair();
            auto* mode = dynamic_cast<juce::ComboBox*> (findEditorControl (editor, "Match rules"));
            auto* firstField = fieldAt (1);
            auto* firstComparison = rowChoice (1, "Rule comparison");
            auto* choice = rowChoice (2, "Rule value");
            expect (mode && firstField && firstComparison && choice);
            if (! mode || ! firstField || ! firstComparison || ! choice) { editor.close(); return; }
            mode->setSelectedId (2, juce::sendNotificationAsync);
            firstField->setSelectedId (static_cast<int> (Field::album) + 1, juce::sendNotificationAsync);
            firstComparison->setSelectedId (static_cast<int> (Op::notEquals) + 1, juce::sendNotificationAsync);
            choice->setSelectedId (2, juce::sendNotificationAsync);
            expect (previewDraft == pair);
            save->onClick();
            auto expected = pair;
            expected.match = SmartPlaylistMatch::any;
            expected.rules[0].field = Field::album;
            expected.rules[0].comparison = Op::notEquals;
            expected.rules[1].boolValue = false;
            expect (savedDraft == expected && previewDraft == expected);
            expect (waitFor ([&] { return ! editor.isVisible(); }));

            beginTest ("Queued changes to removed rows cannot touch the erased last row or a shifted neighbour");
            for (const int ordinal : { 2, 1 })
            {
                showPair();
                auto* selector = fieldAt (ordinal);
                auto* op = rowChoice (ordinal, "Rule comparison");
                auto* remove = selector ? dynamic_cast<juce::TextButton*> (
                    findEditorControl (*selector->getParentComponent(), "Remove")) : nullptr;
                expect (selector && op && remove);
                if (! selector || ! op || ! remove) { editor.close(); return; }
                const auto beforeRemoval = previews;
                op->setSelectedId (static_cast<int> (Op::notEquals) + 1, juce::sendNotificationAsync);
                if (auto* option = rowChoice (ordinal, "Rule value"))
                    option->setSelectedId (2, juce::sendNotificationAsync);
                else if (auto* text = valueAt (ordinal))
                    text->setText ("Discarded", true);
                const auto nextField = ordinal == 2 ? Field::available : Field::album;
                selector->setSelectedId (static_cast<int> (nextField) + 1, juce::sendNotificationAsync);
                remove->onClick();
                expect (waitFor ([&] { return ruleCount() == 1; }));
                expectEquals (previews, beforeRemoval + 1);
                auto remaining = pair;
                remaining.rules.erase (remaining.rules.begin() + (ordinal - 1));
                expect (previewDraft == remaining);
                save->onClick();
                expect (savedDraft == remaining);
                expect (waitFor ([&] { return ! editor.isVisible(); }));
            }
        }
        const auto expectRowVisible = [&] (juce::ComboBox& field)
        {
            auto* row = field.getParentComponent();
            juce::Viewport* viewport = nullptr;
            for (auto* ancestor = row->getParentComponent(); ancestor != nullptr; ancestor = ancestor->getParentComponent())
                if ((viewport = dynamic_cast<juce::Viewport*> (ancestor)) != nullptr) break;
            expect (viewport != nullptr, "Rules are presented inside a scrollable viewport.");
            if (viewport != nullptr && viewport->getViewedComponent() != nullptr)
            {
                expect (viewport->getViewPositionY() > 0, "A long rule list must scroll to its focused last row.");
                expect (viewport->getViewArea().contains (
                    viewport->getViewedComponent()->getLocalArea (row, row->getLocalBounds())),
                    "The focused rule's entire control row must be visible.");
            }
        };
        SmartPlaylistRules persisted;
        persisted.rules.push_back ({ SmartPlaylistField::artist, SmartPlaylistOperator::contains, "Initial artist" });
        SmartPlaylistRules previewRules;
        auto expectedRules = persisted;
        int boundarySaves = 0;
        juce::String persistedName { "Many rules" };
        const auto previewBoundary = [&] (const SmartPlaylistRules& rules)
        {
            previewRules = rules;
            return static_cast<int> (rules.rules.size());
        };
        const auto saveBoundary = [&] (const juce::String& playlistName, const SmartPlaylistRules& rules)
        {
            ++boundarySaves;
            persistedName = playlistName;
            persisted = rules;
            return juce::Result::ok();
        };
        editor.show (host, persistedName, persisted, previewBoundary, saveBoundary);
        auto* firstValue = valueAt (1);
        expect (firstValue != nullptr);
        if (firstValue == nullptr) { editor.close(); return; }
        firstValue->setText ("Retained artist", true);
        expectedRules.rules[0].textValue = "Retained artist";
        expect (waitFor ([&] { return previewRules == expectedRules; }));
        auto* addRule = dynamic_cast<juce::TextButton*> (findEditorControl (editor, "Add rule"));
        expect (addRule != nullptr);
        if (addRule == nullptr) { editor.close(); return; }
        for (int ordinal = 2; ordinal <= 16; ++ordinal)
        {
            activate (*addRule);
            expect (waitFor ([&] { return ruleCount() == ordinal && fieldAt (ordinal) != nullptr
                && fieldAt (ordinal)->hasKeyboardFocus (true); }), "New rule receives keyboard focus.");
            auto* addedValue = valueAt (ordinal);
            expect (addedValue != nullptr);
            if (addedValue == nullptr) { editor.close(); return; }
            const auto text = "Title token " + juce::String (ordinal);
            addedValue->setText (text, true);
            expectedRules.rules.push_back ({ SmartPlaylistField::title, SmartPlaylistOperator::contains, text });
            expect (waitFor ([&] { return previewRules == expectedRules; }), "Edited values survive later row additions.");
        }
        expectEquals (ruleCount(), 16);
        expect (! addRule->isEnabled());
        auto* lastField = fieldAt (16);
        expect (lastField != nullptr);
        if (lastField == nullptr) { editor.close(); return; }
        expect (lastField->hasKeyboardFocus (true));
        expectRowVisible (*lastField);

        beginTest ("Tab and Shift-Tab reveal each existing rule without rebuilding the draft");
        fieldAt (1)->grabKeyboardFocus();
        for (int ordinal = 2; ordinal <= 16; ++ordinal)
        {
            for (int control = 0; control < 4; ++control)
                host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
            auto* field = fieldAt (ordinal);
            expect (field != nullptr && field->hasKeyboardFocus (true));
            auto* row = field->getParentComponent();
            for (auto* ancestor = row->getParentComponent(); ancestor != nullptr; ancestor = ancestor->getParentComponent())
                if (auto* viewport = dynamic_cast<juce::Viewport*> (ancestor))
                {
                    expect (viewport->getViewArea().contains (row->getBounds()), "Tab must reveal the entire focused rule.");
                    break;
                }
        }
        expectRowVisible (*lastField);
        for (int step = 0; step < 60; ++step)
            host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0));
        expect (fieldAt (1)->hasKeyboardFocus (true));
        for (auto* ancestor = fieldAt (1)->getParentComponent(); ancestor != nullptr; ancestor = ancestor->getParentComponent())
            if (auto* viewport = dynamic_cast<juce::Viewport*> (ancestor))
                expectEquals (viewport->getViewPositionY(), 0);
        expect (previewRules == expectedRules);
        lastField->grabKeyboardFocus();
        expectRowVisible (*lastField);
        for (auto* ancestor = lastField->getParentComponent(); ancestor != nullptr; ancestor = ancestor->getParentComponent())
            if (auto* viewport = dynamic_cast<juce::Viewport*> (ancestor)) viewport->setViewPosition (0, 0);
        host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey));
        auto* comparisonFocus = juce::Component::getCurrentlyFocusedComponent();
        expect (comparisonFocus != nullptr && comparisonFocus->getName() == "Rule comparison");
        expectRowVisible (*lastField);
        auto* removeLast = dynamic_cast<juce::TextButton*> (findEditorControl (*lastField->getParentComponent(), "Remove"));
        expect (removeLast != nullptr);
        if (removeLast == nullptr) { editor.close(); return; }
        activate (*removeLast);
        expectedRules.rules.pop_back();
        expect (waitFor ([&] { return ruleCount() == 15 && fieldAt (16) == nullptr
            && fieldAt (15) != nullptr && fieldAt (15)->hasKeyboardFocus (true); }));
        expect (addRule->isEnabled());
        expect (previewRules == expectedRules);
        if (auto* remainingLast = fieldAt (15)) expectRowVisible (*remainingLast);
        auto* saveMany = dynamic_cast<juce::TextButton*> (findEditorControl (editor, "Save playlist"));
        expect (saveMany != nullptr);
        if (saveMany == nullptr) { editor.close(); return; }
        activate (*saveMany);
        expect (waitFor ([&] { return ! editor.isVisible(); }));
        expectEquals (boundarySaves, 1);
        expect (persisted == expectedRules);
        expectEquals (persistedName, juce::String ("Many rules"));
        editor.show (host, persistedName, persisted, previewBoundary, saveBoundary);
        expectEquals (ruleCount(), 15);
        auto* unsavedValue = valueAt (1);
        expect (unsavedValue != nullptr);
        if (unsavedValue == nullptr) { editor.close(); return; }
        unsavedValue->setText ("Unsaved replacement", true);
        expect (waitFor ([&] { return previewRules.rules[0].textValue == "Unsaved replacement"; }));
        auto* cancelMany = dynamic_cast<juce::TextButton*> (findEditorControl (editor, "Cancel"));
        expect (cancelMany != nullptr);
        if (cancelMany == nullptr) { editor.close(); return; }
        activate (*cancelMany);
        expect (waitFor ([&] { return ! editor.isVisible(); }));
        expectEquals (boundarySaves, 1);
        expect (persisted == expectedRules, "Cancel must preserve every previously saved rule.");
        editor.show (host, persistedName, persisted, previewBoundary, saveBoundary);
        expectEquals (ruleCount(), 15);
        for (int ordinal = 1; ordinal <= 15; ++ordinal)
        {
            const auto* restoredValue = valueAt (ordinal);
            expect (restoredValue != nullptr);
            if (restoredValue != nullptr)
                expectEquals (restoredValue->getText(), expectedRules.rules[static_cast<size_t> (ordinal - 1)].textValue);
        }
        editor.close();
    }
};
static SmartPlaylistEditorTests smartPlaylistEditorTests;
}
