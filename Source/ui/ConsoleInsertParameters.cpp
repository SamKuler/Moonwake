#include "ConsoleInsertParameters.h"
#include "ConsoleInspectorComponent.h"
#include "ConsoleKnob.h"
#include "ConsolePalette.h"
#include "JuceSkinAdapter.h"
#include "app/PlayerController.h"
#include "plugins/PluginControlScope.h"

namespace
{
using Parameter = juce::AudioProcessorParameter;

// Both the floating editor and the compact controls edit the same hosted processor.
// Keep the node alive until all outstanding gestures for its parameters have ended.
struct ParameterControl
{
    explicit ParameterControl (Parameter& p)
        : parameter (p), knob (p.getName (18), 0, 1, p.getDefaultValue(), ConsoleKnob::Scale::linear, {}, 3)
    {
        knob.setHelp (p.getName (100));
        auto& slider = knob.slider();
        const auto steps = p.getNumSteps();
        if (p.isDiscrete() && steps > 1)
            slider.setRange (0, 1, 1.0 / (steps - 1));
        slider.textFromValueFunction = [this] (double value)
        {
            const PluginControlScope control;
            auto text = parameter.getText (static_cast<float> (value), 24).trim();
            if (text.isEmpty()) text = juce::String (value, 3);
            const auto unit = parameter.getLabel().trim();
            return unit.isEmpty() || text.endsWithIgnoreCase (unit) ? text : text + " " + unit;
        };
        slider.valueFromTextFunction = [this] (const juce::String& text)
        {
            const PluginControlScope control;
            return parameter.getValueForText (text);
        };
        slider.onDragStart = [this] { begin(); };
        slider.onDragEnd = [this] { end(); };
        knob.onChange = [this] (double value)
        {
            const PluginControlScope control;
            const bool discreteEdit = ! changing;
            if (discreteEdit) begin();
            parameter.setValueNotifyingHost (static_cast<float> (value));
            if (discreteEdit) end();
        };
        knob.setValue (p.getValue());
    }

    ~ParameterControl()
    {
        end();
        knob.slider().onDragEnd = nullptr;
    }

    void begin()
    {
        if (changing) return;
        const PluginControlScope control;
        changing = true;
        parameter.beginChangeGesture();
    }

    void end()
    {
        if (! changing) return;
        const PluginControlScope control;
        changing = false;
        parameter.endChangeGesture();
    }

    Parameter& parameter;
    ConsoleKnob knob;
    bool changing = false;
};

class InsertParameters final : public juce::Component, private juce::Timer
{
public:
    InsertParameters (PlayerController& player, ConsoleInspectorComponent& inspector,
                      const ConsoleChannelId& channel, int slot)
        : controller (player), owner (inspector), channelId (channel), slotId (slot)
    {
        setTitle ("Insert parameters");
        updateProcessor();
        startTimerHz (15);
    }

    ~InsertParameters() override { stopTimer(); }

    void resized() override
    {
        const int count = static_cast<int> (controls.size());
        auto area = getLocalBounds().reduced (4, 0);
        for (int i = 0; i < count; ++i)
        {
            const int width = area.getWidth() / (count - i);
            controls[static_cast<size_t> (i)]->knob.setBounds (area.removeFromLeft (width));
        }
    }

    void lookAndFeelChanged() override
    {
        const ConsolePalette palette (owner);
        for (auto& control : controls)
        {
            control->knob.applySkin (owner, SkinRenderTarget::surface, "inspector.knob", "inspector.field", "inspector.label");
            control->knob.setAccent (palette.plugin (pluginIdentifier));
        }
    }

    void paint (juce::Graphics& g) override
    {
        if (! controls.empty()) return;
        const ConsolePalette palette (owner);
        if (const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
            g.setFont (skin->fontForTokens (owner, SkinRenderTarget::surface,
                                             "fonts.workspaceControl", "metrics.textSecondary", g.getCurrentFont()));
        g.setColour (palette.ink2);
        g.drawText (node ? "No automatable parameters" : "Plug-in unavailable",
                    getLocalBounds(), juce::Justification::centred);
    }

private:
    void timerCallback() override
    {
        if (PluginControlScope::isActive()) return;
        if (! isShowing())
        {
            if (node && controller.retainChannelPluginForEditor (channelId, slotId) != node)
            {
                const PluginControlScope scope;
                controls.clear();
                node = nullptr;
            }
            return;
        }
        updateProcessor();
        const PluginControlScope scope;
        for (auto& control : controls)
            if (! control->changing)
            {
                const auto value = control->parameter.getValue();
                if (! juce::exactlyEqual (value, static_cast<float> (control->knob.getValue())))
                    control->knob.setValue (value);
            }
    }

    void updateProcessor()
    {
        const PluginControlScope scope;
        auto current = controller.retainChannelPluginForEditor (channelId, slotId);
        if (current == node) return;
        controls.clear();
        node = std::move (current);
        if (node)
        {
            auto& processor = *node->getProcessor();
            if (const auto* channel = controller.getConsoleState().findChannel (channelId))
                if (const auto* slot = channel->inserts.getSlotById (slotId))
                    pluginIdentifier = slot->pluginIdentifier;
            const auto* bypass = processor.getBypassParameter();
            for (auto* p : processor.getParameters())
            {
                if (p == bypass || ! p->isAutomatable() || (p->getCategory() >> 16) == 2) continue;
                auto& knob = controls.emplace_back (std::make_unique<ParameterControl> (*p))->knob;
                knob.setExplicitFocusOrder (static_cast<int> (controls.size()));
                addAndMakeVisible (knob);
                if (controls.size() == 4) break;
            }
        }
        lookAndFeelChanged();
        resized();
        repaint();
    }

    PlayerController& controller;
    ConsoleInspectorComponent& owner;
    const ConsoleChannelId channelId;
    const int slotId;
    juce::AudioProcessorGraph::Node::Ptr node;
    juce::String pluginIdentifier;
    std::vector<std::unique_ptr<ParameterControl>> controls;
};
}

std::unique_ptr<juce::Component> makeConsoleInsertParameters (PlayerController& controller,
                                                            ConsoleInspectorComponent& owner,
                                                            const ConsoleChannelId& channel, int slot)
{
    return std::make_unique<InsertParameters> (controller, owner, channel, slot);
}
