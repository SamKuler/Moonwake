#include "ui/settings/LyricsAppearancePanel.h"
#include "ui/settings/LyricsFontPreview.h"
#include "fixtures/TestComponentPeer.h"
#include <algorithm>

class LyricsAppearancePanelTests final : public juce::UnitTest
{
public:
    LyricsAppearancePanelTests() : UnitTest ("LyricsAppearancePanel", "lyrics") {}

    void runTest() override
    {
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([] (const juce::Component&, SkinRenderTarget, const juce::String&)
            { return JuceSkinAdapter::RuntimeBinding {}; }, renderer);
        LyricsAppearancePanel panel (adapter);
        LyricsAppearance live, saved;
        int commits = 0;
        panel.onAppearancePreview = [&] (const LyricsAppearance& next) { live = next; };
        panel.onAppearanceChanged = [&] (const LyricsAppearance& next)
        {
            ++commits;
            saved = next;
            return juce::Result::ok();
        };

        beginTest ("Preview cues keep original text and annotations together without repeated translations");
        for (const auto& languages : { juce::StringArray { "zh-CN", "en-US" }, juce::StringArray { "en-US" },
                                      juce::StringArray { "ja-JP", "en" }, juce::StringArray { "ko-KR", "fr" } })
        {
            const auto sample = makeLyricsFontPreview (languages);
            expectEquals (static_cast<int> (sample->lines.size()), 2);
            expect (sample->plainText.isEmpty());
            for (const auto& cue : sample->lines)
            {
                expect (cue.text.isNotEmpty() && cue.translation.isNotEmpty() && cue.romanization.isNotEmpty());
                for (const auto& other : sample->lines) expect (cue.translation != other.text);
            }
            expect (sample->lines[0].text != sample->lines[1].text);
            expect (sample->lines[0].translation != sample->lines[1].translation);
        }

        beginTest ("Dragging previews every change and persists once when the gesture ends");
        panel.dragging = true;
        for (int size : { 24, 30, 36 }) panel.textSize.setValue (size, juce::sendNotificationSync);
        expectEquals (commits, 0);
        expect (! panel.isTimerRunning());
        expectWithinAbsoluteError (live.textSizePoints.value_or (0.0f), 36.0f, 0.0001f);
        expect (panel.preview.getAppearance() == live);
        panel.refreshAppearance ({});
        expectWithinAbsoluteError (panel.textSize.getValue(), 36.0, 0.001);
        expect (panel.preview.getAppearance() == live);
        panel.textSize.onDragEnd();
        expectEquals (commits, 1);
        expect (saved == live);

        beginTest ("Keyboard changes are combined while the preview updates immediately");
        panel.lineSpacing.setValue (12, juce::sendNotificationSync);
        panel.lineSpacing.setValue (18, juce::sendNotificationSync);
        expectEquals (commits, 1);
        expect (panel.isTimerRunning());
        expectWithinAbsoluteError (live.lineGapPoints.value_or (-1.0f), 18.0f, 0.0001f);
        panel.refreshAppearance (saved);
        expectWithinAbsoluteError (panel.lineSpacing.getValue(), 18.0, 0.001);
        expect (panel.isTimerRunning());
        panel.timerCallback();
        expectEquals (commits, 2);
        expect (! panel.isTimerRunning());
        expect (saved == live);

        beginTest ("Follow skin resets the entire appearance in one save");
        panel.reset.onClick();
        expectEquals (commits, 3);
        expect (saved == LyricsAppearance {} && live == saved);
        expect (panel.preview.getAppearance() == saved);
        expect (! panel.reset.isEnabled());

        beginTest ("Blur changes preserve typography and use the same commit and rollback as sliders");
        panel.setBlur (LyricsAppearance::Blur::deep);
        expect (saved.blur == LyricsAppearance::Blur::deep && live == saved);
        expect (panel.reset.isEnabled());
        panel.reset.onClick();
        expect (saved.blur == LyricsAppearance::Blur::standard && live == saved);

        beginTest ("A failed commit restores both controls and the live lyric preview");
        const LyricsAppearance previous { {}, 1.25f, 1.4f, 32.0f, 14.0f };
        panel.setAppearance (previous);
        panel.onAppearanceChanged = [] (const LyricsAppearance&) { return juce::Result::fail ("Storage unavailable"); };
        panel.setBlur (LyricsAppearance::Blur::off);
        expect (live == previous && panel.preview.getAppearance() == previous);
        panel.textSize.setValue (38, juce::sendNotificationSync);
        expectWithinAbsoluteError (live.textSizePoints.value_or (0.0f), 38.0f, 0.0001f);
        panel.commitPendingChanges();
        expect (live == previous && panel.preview.getAppearance() == previous);
        expectWithinAbsoluteError (panel.textSize.getValue(), 32.0, 0.001);
        expectWithinAbsoluteError (panel.lineSpacing.getValue(), 14.0, 0.001);
        panel.reset.onClick();
        expect (live == previous && panel.preview.getAppearance() == previous);
        expect (panel.reset.isEnabled());

        beginTest ("Modifier clicks restore each field without dragging or changing other overrides");
        for (const auto location : { LyricsAppearancePanel::Location::appearance, LyricsAppearancePanel::Location::desktop })
        {
            LyricsAppearancePanel editor (adapter, location);
            const LyricsAppearance customized { "Georgia", 1.25f, 1.4f, 32.0f, 14.0f };
            editor.setAppearance (customized);
            LyricsAppearance persisted;
            int writes = 0;
            editor.onAppearanceChanged = [&] (const LyricsAppearance& next)
            {
                persisted = next;
                ++writes;
                return juce::Result::ok();
            };
            const auto resetGesture = [] (juce::Component& control, int modifier, int clicks = 1)
            {
                const auto now = juce::Time::getCurrentTime();
                const juce::MouseEvent event { juce::Desktop::getInstance().getMainMouseSource(), { 10, 10 },
                    juce::ModifierKeys::leftButtonModifier | modifier, 0, 0, 0, 0, 0,
                    &control, &control, now, { 10, 10 }, now, clicks, false };
                control.mouseDown (event);
                control.mouseDrag (event);
                control.mouseUp (event);
            };
            resetGesture (editor.textSize, juce::ModifierKeys::altModifier);
            expectEquals (writes, 1);
            expect (! persisted.textSizePoints && juce::exactlyEqual (persisted.textScale, 1.0f));
            expect (persisted.fontFamily == customized.fontFamily && persisted.lineGapPoints == customized.lineGapPoints);
            expect (editor.preview.getAppearance() == persisted && ! editor.isTimerRunning());
            resetGesture (editor.lineSpacing, juce::ModifierKeys::commandModifier);
            expectEquals (writes, 2);
            expect (! persisted.lineGapPoints && juce::exactlyEqual (persisted.lineSpacingScale, 1.0f));
            resetGesture (editor.fontPicker, juce::ModifierKeys::commandModifier);
            expectEquals (writes, 3);
            expect (persisted == LyricsAppearance {} && ! editor.fontPicker.isPopupActive());
            expect (! editor.reset.isEnabled());
            resetGesture (editor.textSize, juce::ModifierKeys::altModifier);
            expectEquals (writes, 3);

            editor.setAppearance (customized);
            resetGesture (editor.lineSpacing, 0, 2);
            expectEquals (writes, 4);
            expect (! persisted.lineGapPoints && persisted.textSizePoints == customized.textSizePoints);
            editor.setAppearance (customized);
            editor.onAppearanceChanged = [] (const LyricsAppearance&) { return juce::Result::fail ("Storage unavailable"); };
            resetGesture (editor.textSize, juce::ModifierKeys::altModifier);
            expect (editor.preview.getAppearance() == customized);
            expectWithinAbsoluteError (editor.textSize.getValue(), 32.0, 0.001);
        }

        beginTest ("Annotation controls update the preview and restore visibility after a failed save");
        panel.setAnnotationsVisible (true, false);
        panel.onTranslationChanged = [] (bool) { return juce::Result::fail ("Storage unavailable"); };
        panel.translation.setToggleState (false, juce::sendNotificationSync);
        expect (panel.translation.getToggleState() && panel.preview.isTranslationVisible());
        bool savedRomanization = false;
        panel.onRomanizationChanged = [&] (bool value) { savedRomanization = value; return juce::Result::ok(); };
        panel.romanization.setToggleState (true, juce::sendNotificationSync);
        expect (savedRomanization && panel.preview.isRomanizationVisible());

        beginTest ("ComboBox popovers remain exposed above nested focus containers and reopen after dismissal");
        {
            panel.onAppearanceChanged = [] (const LyricsAppearance&) { return juce::Result::ok(); };
            TestUiRoot root;
            root.setBounds (0, 0, 800, 600);
            juce::Component content;
            content.setBounds (40, 48, 720, 520);
            content.setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
            root.addAndMakeVisible (content);
            panel.addTo (content);
            SkinComponentBindings bindings;
            SkinValidationReport report;
            panel.bind (bindings, report);
            expect (! report.hasErrors());
            auto* selector = dynamic_cast<juce::ComboBox*> (bindings.find ("settings.appearance.lyrics.font"));
            expect (selector != nullptr);
            if (selector != nullptr)
            {
                selector->setBounds (20, 20, 280, 32);
                root.addToDesktop (0);
                root.setVisible (true);
                const auto dispatch = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (30); };
                auto accessibility = selector->createAccessibilityHandler();
                expect (accessibility != nullptr);
                const auto exposedFocusChildren = [] (juce::Component& parent)
                {
                    std::vector<juce::Component*> result;
                    auto traverser = parent.createFocusTraverser();
                    if (traverser != nullptr)
                        for (auto* child : traverser->getAllComponents (&parent))
                            if (auto handler = child->createAccessibilityHandler(); handler != nullptr
                                && handler->getCurrentState().isFocusable() && ! handler->isIgnored()
                                && handler->isVisibleWithinParent()) result.push_back (child);
                    return result;
                };
                const auto checkState = [&] (bool open)
                {
                    dispatch();
                    expect (selector->isPopupActive() == open);
                    expect (panel.fontPicker.search.isShowing() == open);
                    const auto* modal = juce::Component::getCurrentlyModalComponent();
                    expect ((modal != nullptr && modal->isParentOf (&panel.fontPicker.search)) == open);
                    if (auto* handler = accessibility.get())
                    {
                        expect (handler->getCurrentState().isExpanded() == open);
                        expect (handler->getCurrentState().isCollapsed() != open);
                    }
                    if (open && modal != nullptr)
                    {
                        expect (modal->getParentComponent() == &root);
                        expect (! content.isParentOf (modal));
                        expect (root.getLocalArea (&content, content.getLocalBounds().reduced (12)).contains (modal->getBounds()));
                        const auto rootChildren = exposedFocusChildren (root);
                        expect (std::find (rootChildren.begin(), rootChildren.end(), modal) != rootChildren.end(),
                                "The top-level accessibility traversal must expose the modal outside the blocked content focus container");
                        expect (std::find (rootChildren.begin(), rootChildren.end(), &content) == rootChildren.end());
                        const auto dialogChildren = exposedFocusChildren (*juce::Component::getCurrentlyModalComponent());
                        expect (std::find (dialogChildren.begin(), dialogChildren.end(), &panel.fontPicker.search) != dialogChildren.end());
                        expect (std::any_of (dialogChildren.begin(), dialogChildren.end(), [] (juce::Component* child)
                            { return dynamic_cast<juce::TableListBox*> (child) != nullptr; }),
                            "The exposed modal must retain the font list as a traversable child");
                    }
                };
                const auto keyboardOpen = [&]
                {
                    expect (selector->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
                    checkState (true);
                };
                keyboardOpen();
                content.setBounds (24, 36, 680, 500);
                selector->resized();
                checkState (true);
                expect (panel.fontPicker.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey), &panel.fontPicker.search));
                checkState (false);

                const auto now = juce::Time::getCurrentTime();
                const juce::MouseEvent press { juce::Desktop::getInstance().getMainMouseSource(), { 260, 16 },
                    juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, selector, selector, now, { 260, 16 }, now, 1, false };
                selector->mouseDown (press);
                selector->mouseUp (press);
                checkState (true);
                const auto chooseFont = [&] (const juce::String& family)
                {
                    panel.fontPicker.search.setText (family);
                    dispatch();
                    expect (panel.fontPicker.keyPressed (juce::KeyPress (juce::KeyPress::returnKey), &panel.fontPicker.search));
                    if (auto* modal = juce::Component::getCurrentlyModalComponent())
                        for (auto* child : modal->getChildren())
                            if (auto* table = dynamic_cast<juce::TableListBox*> (child))
                                expect (table->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
                    checkState (false);
                };
                expect (! panel.fontPicker.families.isEmpty());
                if (! panel.fontPicker.families.isEmpty())
                {
                    const auto family = panel.fontPicker.families[0];
                    panel.onAppearanceChanged = [] (const LyricsAppearance&) { return juce::Result::fail ("Storage unavailable"); };
                    chooseFont (family);
                    expect (panel.preview.getAppearance() == previous && live == previous);
                    expectEquals (selector->getText(), juce::String ("Follow Skin"));

                    keyboardOpen();
                    panel.onAppearanceChanged = [&] (const LyricsAppearance& next)
                    {
                        saved = next;
                        return juce::Result::ok();
                    };
                    chooseFont (family);
                    expectEquals (saved.fontFamily, family);
                    expect (panel.preview.getAppearance() == saved && live == saved);
                    keyboardOpen();
                    chooseFont ("Follow Skin");
                    expect (saved == previous && panel.preview.getAppearance() == previous);
                }
                else panel.fontPicker.dismissPopup();
                keyboardOpen();
                if (auto* modal = juce::Component::getCurrentlyModalComponent()) modal->inputAttemptWhenModal();
                checkState (false);

                expect (selector->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
                expect (selector->isPopupActive());
                selector->setVisible (false);
                checkState (false);
                selector->setVisible (true);
                keyboardOpen();
                panel.fontPicker.dismissPopup();
                checkState (false);
                if (auto* handler = accessibility.get())
                    expect (handler->getActions().invoke (juce::AccessibilityActionType::showMenu));
                checkState (true);
                panel.fontPicker.dismissPopup();
                checkState (false);
                root.removeFromDesktop();
            }
        }
    }
};

static LyricsAppearancePanelTests lyricsAppearancePanelTests;
