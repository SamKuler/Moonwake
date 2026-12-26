#include "ui/SkinEffectChainViewport.h"
#include "ui/RackIconButton.h"
#include "ui/JuceSkinAdapter.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace
{
class SkinEffectChainViewportTests final : public juce::UnitTest
{
public:
    SkinEffectChainViewportTests() : UnitTest ("SkinEffectChainViewport", "skin") {}

    void runTest() override
    {
        beginTest ("restored rack switches retain model values while disabled and the first click changes only its row");
        for (const auto secondBypassed : { false, true })
        {
            juce::Component rack;
            RackIconButton first { "First" }, second { "Second" };
            rack.addAndMakeVisible (first);
            rack.addAndMakeVisible (second);
            first.setClickingTogglesState (true);
            second.setClickingTogglesState (true);
            first.setBounds (0, 0, 32, 32);
            second.setBounds (40, 0, 32, 32);
            const auto clickSynchronously = [] (RackIconButton& button)
            {
                button.setTriggeredOnMouseDown (true);
                const auto now = juce::Time::getCurrentTime();
                const juce::Point<float> position { 8, 8 };
                const juce::MouseEvent down { juce::Desktop::getInstance().getMainMouseSource(),
                    position, juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0,
                    &button, &button, now, position, now, 1, false };
                static_cast<juce::Component&> (button).mouseDown (down);
                static_cast<juce::Component&> (button).mouseUp (down);
            };
            bool firstModel = true, secondModel = secondBypassed;
            int clicks = 0;
            const auto refresh = [&]
            {
                first.setModelToggleState (firstModel);
                second.setModelToggleState (secondModel);
            };
            first.onClick = [&] { ++clicks; firstModel = first.getToggleState(); refresh(); };
            second.onClick = [&] { ++clicks; secondModel = second.getToggleState(); refresh(); };
            rack.setEnabled (false);
            first.setEnabled (false);
            refresh();
            expect (first.getToggleState());
            expect (second.getToggleState() == secondModel);
            first.setEnabled (true);
            rack.setEnabled (true);
            expect (first.getToggleState());
            expectEquals (clicks, 0);
            clickSynchronously (first);
            expectEquals (clicks, 1);
            expect (! firstModel && ! first.getToggleState());
            expect (secondModel == secondBypassed && second.getToggleState() == secondBypassed);
            rack.setEnabled (false);
            firstModel = true;
            secondModel = ! secondBypassed;
            refresh();
            rack.setEnabled (true);
            expect (first.getToggleState() && second.getToggleState() == secondModel);
            clickSynchronously (second);
            expectEquals (clicks, 2);
            expect (firstModel && first.getToggleState());
            expect (secondModel == secondBypassed && second.getToggleState() == secondBypassed);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
            expectEquals (clicks, 2);
            expect (first.getToggleState() && second.getToggleState() == secondBypassed);
        }

        beginTest ("revealing effect rows and nested controls uses content coordinates and preserves horizontal scroll");
        SkinEffectChainViewport viewport;
        juce::Component content, row;
        juce::TextButton button { "Editor" };
        viewport.setBounds (0, 0, 200, 120);
        viewport.setViewedComponent (&content, false);
        content.setSize (400, 800);
        content.addAndMakeVisible (row);
        row.setBounds (0, 600, 380, 64);
        row.addAndMakeVisible (button);
        button.setBounds (12, 16, 80, 32);
        viewport.setViewPosition (30, 0);
        viewport.reveal (row);
        expect (viewport.getViewArea().contains (row.getBounds().withX (viewport.getViewPositionX()).withWidth (1)));
        expectEquals (viewport.getViewPositionX(), 30);
        const auto afterRow = viewport.getViewPosition();
        viewport.reveal (button);
        expect (viewport.getViewPosition() == afterRow, "Controls within a visible row must not move the viewport.");
        viewport.setViewPosition (30, 700);
        viewport.reveal (button);
        expectEquals (viewport.getViewPositionY(), 616);
        expectEquals (viewport.getViewPositionX(), 30);
        viewport.reveal (row);
        expectEquals (viewport.getViewPositionY(), 600);
        juce::Component unrelated;
        viewport.reveal (unrelated);
        expectEquals (viewport.getViewPositionY(), 600);
        beginTest ("footer geometry is independent of plugin row height and exposes chain context");
        SkinRenderProgram program;
        program.target = SkinRenderTarget::effectChain;
        program.rowLayout.emplace();
        const auto binding = [] (const SkinRenderPropertyDescriptor& descriptor, double value)
        { return SkinRenderPropertyBinding { value, descriptor.fallback, &descriptor, false, {}, {}, 0, {} }; };
        program.rowLayout->base.rowHeight = binding (skinRowLayoutMetricDescriptor ("rowHeight"), 32);
        program.rowLayout->base.slots["chain.add"] = {
            binding (skinRowLayoutFrameDescriptor ("x"), 0), binding (skinRowLayoutFrameDescriptor ("y"), 14),
            binding (skinRowLayoutFrameDescriptor ("width"), 200), binding (skinRowLayoutFrameDescriptor ("height"), 34) };
        int buttonX = 0;
        for (const auto* slot : { "slot.bypass", "slot.editor", "slot.remove", "slot.scope" })
        {
            program.rowLayout->base.slots[slot] = {
                binding (skinRowLayoutFrameDescriptor ("x"), buttonX), binding (skinRowLayoutFrameDescriptor ("y"), 0),
                binding (skinRowLayoutFrameDescriptor ("width"), 28), binding (skinRowLayoutFrameDescriptor ("height"), 28) };
            buttonX += 40;
        }
        SkinRenderContext context;
        context.bounds = context.contentBounds = { 0, 0, 200, 120 };
        SkinValidationReport report;
        const auto resolved = resolveSkinRowLayout (program, context, report);
        expect (resolved.has_value(), report.toText());
        const auto footerContext = skinRenderContextForCompositeSlot (SkinRenderTarget::effectChain,
            "chain.add", SkinRenderTarget::textButton);
        expect (footerContext.contains ("chain.slotCount"));
        expect (! footerContext.contains ("slot.name"));
        expect (! footerContext.contains ("slot.byline"));
        const auto slotContext = skinRenderContextForCompositeSlot (SkinRenderTarget::effectChain,
            "slot.name", SkinRenderTarget::label);
        expect (slotContext.at ("slot.byline") == SkinExpressionType::string);
        expect (slotContext.at ("text.secondary") == SkinExpressionType::string);
        program.rowLayout->base.slots["chain.add"].width = binding (skinRowLayoutFrameDescriptor ("width"), 201);
        report = {};
        expect (! resolveSkinRowLayout (program, context, report));

        beginTest ("rack footer follows natural content height and legacy presentation releases it");
        SkinResolvedRowLayout layout;
        layout.slots["chain.add"] = { 0, 14, 380, 34 };
        expectEquals (viewport.footerExtent (layout), 0);
        viewport.getProperties().set (JuceSkinAdapter::presentationProperty, "rack");
        viewport.layoutFooter (layout, 664);
        expectEquals (viewport.footerExtent (layout), 48);
        auto* footer = dynamic_cast<juce::TextButton*> (content.getChildComponent (content.getNumChildComponents() - 1));
        expect (footer != nullptr && footer->getBounds() == juce::Rectangle<int> (0, 678, 380, 34));
        if (footer)
        {
            int opens = 0;
            viewport.onAddEffect = [&] (juce::Component& anchor) { expect (&anchor == footer); ++opens; };
            footer->onClick();
            expectEquals (opens, 1);
            viewport.layoutFooter (layout, 60);
            expectEquals (footer->getY(), 74);
        }
        viewport.getProperties().remove (JuceSkinAdapter::presentationProperty);
        viewport.layoutFooter (layout, 60);
        expectEquals (content.getNumChildComponents(), 1);
        viewport.setViewedComponent (nullptr, false);
        viewport.reveal (row);
    }
};

SkinEffectChainViewportTests skinEffectChainViewportTests;
}
